/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Mega Drive in the Sega/IBM Teradrive: 68000, Z80 with 16 KB
 *          of RAM, 315-5313 VDP with 128 KB, YM3438 and the bus between
 *          them.  After genesis.c of BlastEm by Michael Pavone, without
 *          the add-ons and other machines, and with Beige as the host.
 *
 *          GNU General Public License version 3 or later, see COPYING.
 *
 * Authors: Michael Pavone,
 *          Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2013-2026 Michael Pavone.
 *          Copyright 2026 Marcos Alves.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "io.h"
#include "m68k.h"
#include "megadrive.h"
#include "psg.h"
#include "vdp.h"
#include "ym2612.h"
#include "z80.h"

#define MCLKS_PER_68K         7
#define MCLKS_PER_YM          7
#define MCLKS_PER_Z80         15
#define MCLKS_PER_PSG         (MCLKS_PER_Z80 * 16)
#define Z80_INT_PULSE_MCLKS   2573 /* measured value is ~171.5 Z80 clocks */
/* Both processors at once: how long the 68000 keeps one of the two whole
   divisors around its real one. */
#define DUAL_SLICE            (MCLKS_LINE / 4)

/* One cycle of the 68000's clock as it runs now */
#define MCLKS_68K_NOW(md)     ((md)->m68k_opts.gen.clock_divider)

#define MAX_SOUND_CYCLES      (MCLKS_PER_YM * OPN2_NUM_OPERATORS * 6 * 4)
#define REFRESH_INTERVAL      (128 * MCLKS_PER_68K)
#define REFRESH_DELAY         (2 * MCLKS_PER_68K)

/* The cycle counters are 32 bits wide: wind them all back before they wrap. */
#define ADJUST_BUFFER         (8 * MCLKS_LINE * 313)
#define MAX_NO_ADJUST         0x80000000u

/* What an access to the Teradrive's side takes at least longer than one to
   memory of its own.  Not measured. */
#define HOST_DELAY(md)        (3 * MCLKS_68K_NOW(md))

#define VERSION_REG           0x20 /* Japanese, 60 Hz, nothing on the expansion port, no version */

#define WORK_RAM_SIZE         0x10000
#define Z80_RAM_SIZE          0x4000

#define CART_PAGE             0x80000
#define CART_PAGES            8

/* First-order low-pass filter behind both sound chips, as in a Mega Drive 1 */
#define LOWPASS_HZ            3390.0
#define SOUND_FIFO            8192 /* samples, a power of two */

struct audio_source {
    int      used;
    double   step;  /* output samples per input sample */
    double   pos;
    double   alpha;
    double   last[2];
    double   prev[2];
    uint32_t write;
    int16_t  fifo[SOUND_FIFO][2];
};

struct megadrive_t {
    system_header   header; /* must be first */
    m68k_context   *m68k;
    m68k_options    m68k_opts;
    z80_context    *z80;
    z80_options    *z80_opts;
    vdp_context    *vdp;
    ym2612_context *ym;
    psg_context    *psg;
    sega_io         io;

    uint16_t       *rom;      /* in the host's byte order */
    uint32_t        rom_mask; /* pages */
    uint8_t         bank[CART_PAGES];
    uint8_t         sram_ctl;
    uint8_t        *sram;
    uint32_t        sram_start;
    uint32_t        sram_end;
    uint32_t        sram_size;
    uint8_t         sram_lanes; /* 1: odd, 2: even bytes, 3: both */
    uint8_t         sram_switched;
    uint8_t         sram_dirty;

    uint16_t        work_ram[WORK_RAM_SIZE / 2];
    uint8_t         zram[Z80_RAM_SIZE];

    uint32_t        run_until;
    uint32_t        frame_end;
    uint32_t        last_frame;
    uint32_t        last_sync_cycle;
    uint32_t        refresh_counter;
    uint16_t        z80_bank_reg;
    uint8_t         bus_busy;
    uint8_t         frozen;

    const megadrive_host_t *host;
    uint8_t         held;        /* the 68000 is in reset */
    uint8_t         cart_hidden; /* the host is at 0, not the cartridge */
    uint8_t         wind_back;   /* a picture ended: the counters may be wound back */
    uint8_t         dual;        /* the PC runs too: out of reach, and gives the 68000 its clock */
    uint8_t         yield;       /* the run under way ends at held_cycle */
    uint8_t         in_run;      /* inside megadrive_run() */
    double          dual_mclks;  /* master clocks to one of the 68000's then */
    double          dual_error;  /* what the slices so far took too long */
    uint8_t         running;     /* inside m68k_execute()... */
    uint32_t        exec_target; /* ...which ends here */
    uint32_t        held_cycle;
    uint32_t        yield_at;
    uint16_t        lock[2];     /* A14000h */

    uint16_t        pad_state[2];

    audio_source    sources[2];
    uint32_t        sound_read;
    int             sample_rate;

    pixel_t         fb[NUM_FRAMEBUFFERS][MD_FRAME_HEIGHT * LINEBUF_SIZE];
    megadrive_frame_fn     frame;
    void           *priv;
};

/* The VDP and the sound chips ask for things without saying who they are. */
static megadrive_t *md_current;

#ifdef ENABLE_MEGADRIVE_LOG
int megadrive_do_log = ENABLE_MEGADRIVE_LOG;
#else
int megadrive_do_log = 0;
#endif

extern void pclog_ex(const char *fmt, va_list ap);

static void
md_log(const char *fmt, ...)
{
    va_list ap;

    if (megadrive_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

void
warning(const char *fmt, ...)
{
    va_list ap;

    if (megadrive_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

void
fatal_error(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);

    if (md_current != NULL)
        md_current->frozen = 1;
}

/* Nothing answers at that address: the bus cycle never ends. */
static void
md_freeze(megadrive_t *md, const char *what, uint32_t addr)
{
    if (!md->frozen)
        md_log("Mega Drive: stuck, %s %06X, PC %06X\n", what, addr, md->m68k->pc);
    md->frozen = 1;
    /* The instruction under way is the last: to the end of the run at once, or
       those after it would still be carried out. */
    if (md->running && (md->m68k->cycles < md->exec_target))
        md->m68k->cycles = md->exec_target;
}

/* Picture ********************************************************************/

pixel_t *
render_get_framebuffer(uint8_t which, uint32_t *pitch)
{
    *pitch = LINEBUF_SIZE * sizeof(pixel_t);
    return md_current->fb[which & 1];
}

void
render_framebuffer_updated(uint8_t which, int width)
{
    megadrive_t *md  = md_current;
    vdp_context *vdp = md->vdp;
    megadrive_frame_t   frame;

    frame.pixels    = md->fb[which & 1];
    frame.pitch     = LINEBUF_SIZE;
    frame.width     = width;
    frame.height    = vdp->border_top + vdp->inactive_start + vdp->border_bot;
    frame.x         = BORDER_LEFT;
    frame.y         = vdp->border_top;
    frame.w         = width - HORIZ_BORDER;
    frame.h         = vdp->inactive_start;
    frame.interlace = !!(vdp->regs[REG_MODE_4] & BIT_INTERLACE);
    frame.field     = which == FRAMEBUFFER_EVEN;

    if (md->frame != NULL)
        md->frame(&frame, md->priv);
}

/* Sound **********************************************************************/

audio_source *
render_audio_source(const char *name, uint64_t master_clock, uint64_t sample_divider, uint8_t channels)
{
    audio_source *src = &md_current->sources[md_current->sources[0].used];

    (void) name;
    (void) channels;
    memset(src, 0, sizeof(*src));
    src->used = 1;
    render_audio_adjust_clock(src, master_clock, sample_divider);

    return src;
}

void
render_audio_adjust_clock(audio_source *src, uint64_t master_clock, uint64_t sample_divider)
{
    double dt = (double) sample_divider / (double) master_clock;
    double rc = 1.0 / (LOWPASS_HZ * 2.0 * 3.14159265358979323846);

    src->step  = dt * md_current->sample_rate;
    src->alpha = dt / (dt + rc);
}

void
render_put_stereo_sample(audio_source *src, int16_t left, int16_t right)
{
    double in[2] = { left, right };

    for (int c = 0; c < 2; c++) {
        src->prev[c] = src->last[c];
        src->last[c] += (in[c] - src->last[c]) * src->alpha;
    }

    /* Both chips run faster than the host's sample rate, but not by much for
       the YM3438: take the value at the exact moment of each output sample. */
    src->pos += src->step;
    while (src->pos >= 1.0) {
        double   back = (src->pos -= 1.0) / src->step;
        int16_t *out  = src->fifo[src->write++ & (SOUND_FIFO - 1)];

        for (int c = 0; c < 2; c++)
            out[c] = (int16_t) lrint(src->last[c] + (src->prev[c] - src->last[c]) * back);
    }
}

void
render_free_source(audio_source *src)
{
    src->used = 0;
}

int
megadrive_sound(megadrive_t *md, int32_t *buffer, int len)
{
    uint32_t ready = md->sources[0].write - md->sound_read;

    if ((md->sources[1].write - md->sound_read) < ready)
        ready = md->sources[1].write - md->sound_read;
    if (ready > SOUND_FIFO) {
        /* Nobody listened for too long */
        md->sound_read += ready - SOUND_FIFO;
        ready = SOUND_FIFO;
    }
    if ((uint32_t) len > ready)
        len = (int) ready;

    for (int i = 0; i < len; i++, md->sound_read++) {
        for (int s = 0; s < 2; s++) {
            const int16_t *in = md->sources[s].fifo[md->sound_read & (SOUND_FIFO - 1)];

            buffer[i * 2] += in[0];
            buffer[i * 2 + 1] += in[1];
        }
    }

    return len;
}

/* Time ***********************************************************************/

static uint16_t
md_open_bus(system_header *system)
{
    return ((megadrive_t *) system)->m68k->prefetch;
}

/* The delay cycles are themselves time in which the counter runs, so they have
   to be fed back into it. */
static uint32_t
md_refresh_advance(megadrive_t *md, uint32_t elapsed)
{
    uint32_t delay = 0;

    md->refresh_counter += elapsed;
    while (md->refresh_counter >= REFRESH_INTERVAL) {
        md->refresh_counter -= REFRESH_INTERVAL;
        md->refresh_counter += REFRESH_DELAY;
        delay += REFRESH_DELAY;
    }

    return delay;
}

static void
md_refresh(megadrive_t *md)
{
    m68k_context *m68k = md->m68k;

    m68k->cycles += md_refresh_advance(md, m68k->cycles - md->last_sync_cycle);
    md->last_sync_cycle = m68k->cycles;
}

/* Before an access during which a refresh costs nothing */
static void
md_refresh_free_access(megadrive_t *md)
{
    m68k_context *m68k   = md->m68k;
    uint32_t      before = m68k->cycles - 4 * MCLKS_68K_NOW(md);

    if (before < md->last_sync_cycle)
        return;

    m68k->cycles += md_refresh_advance(md, before - md->last_sync_cycle);
    md->last_sync_cycle = m68k->cycles;
    md->refresh_counter = (md->refresh_counter + 4 * MCLKS_68K_NOW(md)) % REFRESH_INTERVAL;
}

/* After it: the counter ran on */
static void
md_refresh_no_wait(megadrive_t *md)
{
    m68k_context *m68k = md->m68k;

    md->refresh_counter = (md->refresh_counter + m68k->cycles - md->last_sync_cycle) % REFRESH_INTERVAL;
    md->last_sync_cycle = m68k->cycles;
}

/* When the 68000 has to stop next: for an interrupt or to let the rest catch up */
static void
md_next_stop(megadrive_t *md)
{
    m68k_context *m68k = md->m68k;
    vdp_context  *vdp  = md->vdp;
    uint8_t       mask = m68k->status & 0x7;

    if (m68k->sync_cycle - m68k->cycles > MCLKS_LINE)
        m68k->sync_cycle = m68k->cycles + MCLKS_LINE;
    m68k->int_cycle = CYCLE_NEVER;
    if (mask < 6) {
        uint32_t next = vdp_next_vint(vdp);

        if (next != CYCLE_NEVER) {
            m68k->int_cycle    = next;
            m68k->int_priority = 6;
        }
        if (mask < 4) {
            next = vdp_next_hint(vdp);
            if (next != CYCLE_NEVER) {
                if (next < m68k->cycles)
                    next = m68k->cycles;
                if (next < m68k->int_cycle) {
                    m68k->int_cycle    = next;
                    m68k->int_priority = 4;
                }
            }
        }
        if ((mask < 2) && (vdp->regs[REG_MODE_3] & BIT_EINT_EN)) {
            next = CYCLE_NEVER;
            for (int i = 0; i < 3; i++) {
                uint32_t port = io_next_interrupt(&md->io.ports[i], m68k->cycles);

                if (port < next)
                    next = port;
            }
            if (next != CYCLE_NEVER) {
                if (next < m68k->cycles)
                    next = m68k->cycles;
                if (next < m68k->int_cycle) {
                    m68k->int_cycle    = next;
                    m68k->int_priority = 2;
                }
            }
        }
    }
    if ((m68k->int_cycle > m68k->cycles) && (m68k->int_pending == INT_PENDING_SR_CHANGE))
        m68k->int_pending = INT_PENDING_NONE;

    if ((m68k->status & M68K_STATUS_TRACE) || m68k->trace_pending) {
        m68k->target_cycle = m68k->cycles + 1;
        return;
    }

    if (m68k->should_return)
        m68k->sync_cycle = m68k->cycles;

    /* The 286 looks at the handshake bits meanwhile: stop on time, and change
       divisors often. */
    if (md->dual && md->in_run) {
        uint32_t end = m68k->cycles + DUAL_SLICE;

        if (end > md->run_until)
            end = md->run_until;
        if (end < m68k->sync_cycle)
            m68k->sync_cycle = end;
    }

    m68k->target_cycle = m68k->int_cycle < m68k->sync_cycle ? m68k->int_cycle : m68k->sync_cycle;
    /* A change of the status register can bring an interrupt from the past. */
    if (m68k->target_cycle < m68k->cycles)
        m68k->target_cycle = m68k->cycles;
    if (m68k->target_cycle == m68k->int_cycle) {
        /* Delays by the Z80 and by refresh are added when things catch up.
           Do that more often right before an interrupt, for its latency. */
        uint32_t left = m68k->target_cycle - m68k->cycles;

        if (left > 32 * MCLKS_PER_68K)
            m68k->target_cycle = m68k->sync_cycle = m68k->int_cycle - 32 * MCLKS_PER_68K;
        else if (left > 16 * MCLKS_PER_68K)
            m68k->target_cycle = m68k->sync_cycle = m68k->int_cycle - 16 * MCLKS_PER_68K;
        else
            m68k->target_cycle = m68k->sync_cycle = m68k->cycles;
    }
}

static void
md_sync_z80(megadrive_t *md, uint32_t cycles)
{
    z80_context *z80 = md->z80;

    if (z80->int_cycle == CYCLE_NEVER) {
        z80->int_cycle     = vdp_next_vint_z80(md->vdp);
        z80->int_end_cycle = z80->int_cycle + Z80_INT_PULSE_MCLKS;
        z80->int_value     = 0xff;
        z80_sync_cycle(z80, z80->sync_cycle);
    }
    z80_run(z80, cycles);
}

static void
md_sync_sound(megadrive_t *md, uint32_t target)
{
    while ((target > md->psg->cycles) && ((target - md->psg->cycles) > MAX_SOUND_CYCLES)) {
        uint32_t cur = md->psg->cycles + MAX_SOUND_CYCLES;

        psg_run(md->psg, cur);
        ym_run(md->ym, cur);
    }
    psg_run(md->psg, target);
    ym_run(md->ym, target);
}

/* Bring everything up to where the 68000 is */
static m68k_context *
md_sync(m68k_context *m68k, uint32_t address)
{
    megadrive_t *md = m68k->system;
    uint32_t     cycles;

    (void) address;

    if (md->bus_busy || md->held) /* the refreshes of an idle bus hold up nobody */
        md_refresh_no_wait(md);
    else
        md_refresh(md);

    cycles = m68k->cycles;
    md_sync_z80(md, cycles);
    md_sync_sound(md, cycles);
    vdp_run_context(md->vdp, cycles);
    for (int i = 0; i < 3; i++)
        io_run(&md->io.ports[i], cycles);

    if (md->vdp->frame != md->last_frame) {
        md->last_frame = md->vdp->frame;
        md->wind_back  = cycles > MAX_NO_ADJUST;
    }
    /* Not while m68k_execute() counts up to where it ends. */
    if (md->wind_back && !md->running) {
        const uint32_t deduction = cycles - ADJUST_BUFFER;

        md->wind_back = 0;
        vdp_adjust_cycles(md->vdp, deduction);
        for (int i = 0; i < 3; i++)
            io_adjust_cycles(&md->io.ports[i], cycles, deduction);
        m68k->cycles -= deduction;
        z80_adjust_cycles(md->z80, deduction);
        ym_adjust_cycles(md->ym, deduction);
        md->psg->cycles -= deduction;
        md->last_sync_cycle -= deduction;
        md->run_until -= deduction;
    }

    md->frame_end = m68k->sync_cycle = vdp_cycles_to_frame_end(md->vdp);
    md_next_stop(md);
    if (m68k->target_cycle == m68k->cycles)
        m68k->target_cycle++;

    return m68k;
}

static m68k_context *
md_int_ack(m68k_context *m68k)
{
    megadrive_t *md = m68k->system;

    vdp_run_context(md->vdp, m68k->cycles);
    vdp_int_ack(md->vdp);

    /* Interrupts are acknowledged with VPA, a slow 6800 cycle: 9 to 18 cycles
       have been measured, of which the processor has counted 4. */
    m68k->cycles += 5 + ((m68k->cycles / MCLKS_68K_NOW(md)) % 10);

    return m68k;
}

/* The 68000 waited until the VDP's time: whole cycles of its own clock */
static void
md_wait_vdp(megadrive_t *md)
{
    const uint32_t clock = MCLKS_68K_NOW(md);
    uint32_t       diff  = md->vdp->cycles - md->m68k->cycles;
    uint32_t       wait  = diff / clock * clock;

    if (wait < diff)
        wait += clock;
    md->m68k->cycles += wait;
}

/* The Teradrive's own addresses */
static uint16_t
md_host_read(megadrive_t *md, uint32_t addr, int word)
{
    uint32_t wait = 0;
    uint16_t ret;

    if ((md->held || md->frozen) && md->running)
        return 0xffff; /* the prefetch of an instruction that ended its run */

    md->m68k->cycles += HOST_DELAY(md);
    ret = md->host->read(addr, word, &wait, md->priv);
    md->m68k->cycles += wait;

    return ret;
}

static void
md_host_write(megadrive_t *md, uint32_t addr, uint16_t value, int word)
{
    uint32_t wait = 0;

    if ((md->held || md->frozen) && md->running)
        return;

    md->m68k->cycles += HOST_DELAY(md);
    md->host->write(addr, value, word, &wait, md->priv);
    /* It may have ended the run, which moved the time. */
    if (!md->held)
        md->m68k->cycles += wait;
}

static int
md_host_at(const megadrive_t *md, uint32_t addr)
{
    if (md->host == NULL)
        return 0;
    if (md->dual)
        return (addr & 0xfffffc) == 0xae0000;
    if (addr < 0x800000)
        return md->cart_hidden;

    return ((addr & 0xfffffc) == 0xae0000) || ((addr >= 0xaf0000) && (addr < 0xc00000));
}

/* What the VDP asks for */
uint16_t
read_dma_value(uint32_t address)
{
    megadrive_t *md = md_current;

    address *= 2;
    if (((address >= 0xa00000) && (address < 0xb00000)) || ((address >= 0xc00000) && (address <= 0xe00000)))
        return 0;

    /* The PC's memory: the VDP has the bus, and the 68000's time stands still.
       That it is fast enough for the VDP, which takes what is there when it
       reads, has not been measured. */
    if (md_host_at(md, address))
        return md->host->read(address, 1, NULL, md->priv);
    /* Out of reach while the PC runs as well; the VDP does not ask for an answer. */
    if (md->dual && (address >= 0xb00000) && (address < 0xc00000))
        return 0xffff;

    return read_word(address, (void **) md->m68k->mem_pointers, &md->m68k->opts->gen, md->m68k);
}

void
vdp_dma_started(void)
{
}

/* The VDP and PSG, C00000h-DFFFFFh *******************************************/

static void
md_vdp_dead(megadrive_t *md)
{
    /* Reading the data port when it is set up for writing never ends. */
    if (md->header.enter_debugger) {
        md->header.enter_debugger = 0;
        md_freeze(md, "VDP data port", 0xc00000);
    }
}

static void *
md_vdp_writew(uint32_t port, void *priv, uint16_t value)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;
    vdp_context  *vdp  = md->vdp;
    int           dma  = 0;

    if (port & 0x2700e0) {
        md_freeze(md, "write to", 0xc00000 | port);
        return m68k;
    }
    port &= 0x1f;

    md_refresh_free_access(md);
    md_sync(m68k, 0);

    if (port < 0x10) {
        uint32_t before = vdp->cycles;

        if (port < 4)
            vdp_data_port_write(vdp, value);
        else if (port < 8) {
            int blocked;

            vdp_run_context_full(vdp, m68k->cycles);
            before  = vdp->cycles;
            blocked = vdp_control_port_write(vdp, value, m68k->cycles);
            if (blocked) {
                while (blocked) {
                    while (vdp->flags & FLAG_DMA_RUN) {
                        dma = 1;
                        vdp_run_dma_done(vdp, md->frame_end);
                        if (vdp->cycles >= md->frame_end) {
                            md_wait_vdp(md);
                            md->bus_busy = 1;
                            md_sync(m68k, 0);
                            md->bus_busy = 0;
                        }
                    }
                    if (blocked < 0)
                        blocked = vdp_control_port_write(vdp, value, m68k->cycles);
                    else
                        blocked = 0;
                }
            } else {
                m68k->sync_cycle = md->frame_end = vdp_cycles_to_frame_end(vdp);
                md_next_stop(md);
            }
        } else
            md_freeze(md, "write to HV counter", 0xc00000 | port);

        if (vdp->cycles != before) {
            md_wait_vdp(md);
            /* The Z80 cannot have the bus until this is done. */
            md->bus_busy = 1;
            md_sync_z80(md, vdp->cycles);
            md->bus_busy = 0;
        }
    } else if (port < 0x18)
        psg_write(md->psg, value);
    else if (port < 0x1c)
        vdp_test_port_select(vdp, value);
    else {
        uint8_t fast;
        uint8_t old = vdp->test_regs[1] & 1;

        vdp_test_port_write(vdp, value);
        fast = vdp->test_regs[1] & 1;
        if (fast != old) {
            /* Test register 1 bit 0 gives the Z80 the 68000's clock. */
            md->z80->opts->gen.clock_divider = fast ? MCLKS_PER_YM : MCLKS_PER_Z80;
            md->psg->clock_inc               = fast ? MCLKS_PER_YM * 16 : MCLKS_PER_PSG;
            psg_adjust_master_clock(md->psg, MD_CLOCK);
        }
    }

    if (dma) {
        md->refresh_counter = 0;
        md->last_sync_cycle = m68k->cycles;
    } else
        md_refresh_no_wait(md);

    return m68k;
}

static void *
md_vdp_writeb(uint32_t port, void *priv, uint8_t value)
{
    return md_vdp_writew(port, priv, (port & 0x1f) < 0x10 ? value | (value << 8) : ((port & 1) ? value : 0));
}

static uint16_t
md_vdp_readw(uint32_t port, void *priv)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;
    uint32_t      before;
    uint16_t      ret = 0xffff;

    if (port & 0x2700e0) {
        md_freeze(md, "read from", 0xc00000 | port);
        return ret;
    }
    port &= 0x1f;

    md_refresh_free_access(md);
    md_sync(m68k, 0);

    before = m68k->cycles;
    if (port < 4) {
        ret = vdp_data_port_read(md->vdp, &m68k->cycles, MCLKS_68K_NOW(md));
        md_vdp_dead(md);
    } else if (port < 8)
        ret = vdp_control_port_read(md->vdp);
    else if (port < 0x10)
        ret = vdp_hv_counter_read(md->vdp);
    else if (port < 0x18)
        md_freeze(md, "read from PSG", 0xc00000 | port);
    else
        ret = m68k->prefetch;

    if (m68k->cycles != before) {
        md->bus_busy = 1;
        md_sync_z80(md, m68k->cycles);
        md->bus_busy = 0;
    }
    md_refresh_no_wait(md);

    return ret;
}

static uint8_t
md_vdp_readb(uint32_t port, void *priv)
{
    uint16_t ret = md_vdp_readw(port, priv);

    return (port & 1) ? ret : (ret >> 8);
}

/* The Z80's side *************************************************************/

/* The 68000 waits for the Z80, unless it is off the bus and the host makes no
   access either: then there is nobody to wait. */
static void
md_z80_holds_68k(megadrive_t *md, uint32_t clocks)
{
    if (!md->held || !md->in_run)
        md->m68k->cycles += clocks;
}

/* It gets the 68000's bus: both wait for that. */
static void
md_z80_arbitrate(megadrive_t *md)
{
    md->z80->cycles += 3 * MCLKS_PER_Z80;
    md_z80_holds_68k(md, 8 * MCLKS_68K_NOW(md));
}

static void *
z80_vdp_write(uint32_t port, void *priv, uint8_t value)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    port &= 0xff;
    if (port & 0xe0) {
        md_freeze(md, "Z80 write to", 0x7f00 | port);
        return z80;
    }
    if (port < 4) {
        vdp_run_context(md->vdp, z80->cycles);
        vdp_data_port_write(md->vdp, value << 8 | value);
    } else if (port < 8) {
        vdp_run_context_full(md->vdp, z80->cycles);
        vdp_control_port_write(md->vdp, value << 8 | value, z80->cycles);
    } else if (port < 0x10)
        md_freeze(md, "Z80 write to HV counter", 0x7f00 | port);
    else if (port < 0x18) {
        md_sync_sound(md, z80->cycles);
        psg_write(md->psg, value);
    } else
        vdp_test_port_write(md->vdp, value << 8 | value);

    return z80;
}

static uint8_t
z80_vdp_read(uint32_t port, void *priv)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;
    uint16_t     ret = 0xffff;

    port &= 0xff;
    if (port & 0xe0) {
        md_freeze(md, "Z80 read from", 0x7f00 | port);
        return 0xff;
    }
    md_z80_arbitrate(md);

    if (port < 0x10) {
        uint32_t before;

        vdp_run_context(md->vdp, z80->cycles);
        before = z80->cycles;
        if (port < 4) {
            ret = vdp_data_port_read(md->vdp, &z80->cycles, MCLKS_PER_Z80);
            md_vdp_dead(md);
        } else if (port < 8)
            ret = vdp_control_port_read(md->vdp);
        else
            ret = vdp_hv_counter_read(md->vdp);
        md_z80_holds_68k(md, z80->cycles - before);
    }

    return (port & 1) ? ret : (ret >> 8);
}

static void
md_ym_write(megadrive_t *md, uint32_t addr, uint8_t value)
{
    if (addr & 1)
        ym_data_write(md->ym, value);
    else if (addr & 2)
        ym_address_write_part2(md->ym, value);
    else
        ym_address_write_part1(md->ym, value);
}

static void *
z80_ym_write(uint32_t addr, void *priv, uint8_t value)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    md_sync_sound(md, z80->cycles);
    md_ym_write(md, addr, value);

    return z80;
}

static uint8_t
z80_ym_read(uint32_t addr, void *priv)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    md_sync_sound(md, z80->cycles);

    return ym_read_status(md->ym, z80->cycles, addr);
}

static uint8_t md_cart_readb(uint32_t addr, void *priv);

static uint8_t
z80_bank_read(uint32_t addr, void *priv)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    if (md->bus_busy)
        z80->cycles = md->m68k->cycles;

    addr = ((uint32_t) md->z80_bank_reg << 15) | (addr & 0x7fff);
    if ((addr >= 0xc00000) && (addr < 0xe00000)) {
        md_z80_arbitrate(md);
        return z80_vdp_read(addr & 0xff, z80);
    }
    md_z80_arbitrate(md);

    if (md_host_at(md, addr) && ((addr < 0x800000) || (addr >= 0xb00000)))
        return md_host_read(md, addr, 0);
    if (addr < 0x400000)
        return md_cart_readb(addr, md->m68k);
    /* The version register can be read this way; the rest is not known. */
    if ((addr & 0xfffffe) == 0xa10000)
        return VERSION_REG;

    md_log("Mega Drive: Z80 read from 68000 address %06X\n", addr);
    return 0xff;
}

static void *
z80_bank_write(uint32_t addr, void *priv, uint8_t value)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    if (md->bus_busy)
        z80->cycles = md->m68k->cycles;
    md_z80_arbitrate(md);

    addr = ((uint32_t) md->z80_bank_reg << 15) | (addr & 0x7fff);
    if (addr >= 0xe00000) {
        uint16_t *word = &md->work_ram[(addr & 0xffff) >> 1];

        *word = (addr & 1) ? ((*word & 0xff00) | value) : ((*word & 0x00ff) | (value << 8));
    } else if (addr >= 0xc00000)
        z80_vdp_write(addr & 0xff, z80, value);
    else if (md_host_at(md, addr) && ((addr < 0x800000) || (addr >= 0xb00000)))
        md_host_write(md, addr, value, 0);
    else
        md_log("Mega Drive: Z80 write of %02X to 68000 address %06X\n", value, addr);

    return z80;
}

static void *
z80_bank_reg_write(uint32_t addr, void *priv, uint8_t value)
{
    z80_context *z80 = priv;
    megadrive_t *md  = z80->system;

    (void) addr;
    md->z80_bank_reg = ((md->z80_bank_reg >> 1) | (value << 8)) & 0x1ff;

    return z80;
}

/* Z80 address space and I/O, A00000h-A11FFFh *********************************/

static void
md_io_writeb_common(megadrive_t *md, uint32_t addr, uint8_t value)
{
    m68k_context *m68k   = md->m68k;
    uint32_t      cycles = m68k->cycles;
    uint32_t      area;

    if (addr < 0x10000) {
        cycles = (m68k->cycles += MCLKS_68K_NOW(md));
        if (z80_get_busack(md->z80, cycles)) {
            addr &= 0x7fff;
            if (addr < 0x4000)
                md->zram[addr] = value;
            else if (addr < 0x6000) {
                md_sync_sound(md, cycles);
                md_ym_write(md, addr, value);
            } else if (addr < 0x6100)
                md->z80_bank_reg = ((md->z80_bank_reg >> 1) | (value << 8)) & 0x1ff;
            else if (addr >= 0x7f00)
                md_freeze(md, "write to", 0xa00000 | addr);
        }
        return;
    }

    if (addr < 0x10100) {
        uint32_t reg = (addr >> 1) & 0xff;

        switch (reg) {
            case 0x1 ... 0x3:
                io_data_write(&md->io.ports[reg - 1], value, cycles);
                break;
            case 0x4 ... 0x6:
                io_control_write(&md->io.ports[reg - 4], value, cycles);
                break;
            case 0x7:
            case 0xa:
            case 0xd:
                io_tx_write(&md->io.ports[(reg - 7) / 3], value, cycles);
                break;
            case 0x9:
            case 0xc:
            case 0xf:
                io_sctrl_write(&md->io.ports[(reg - 9) / 3], value, cycles);
                break;
            default:
                break;
        }
        return;
    }

    area = addr & 0xfff00;
    if (area == 0x11100) {
        if (value & 1)
            z80_assert_busreq(md->z80, cycles);
        else
            z80_clear_busreq(md->z80, cycles);
    } else if (area == 0x11200) {
        md_sync_z80(md, cycles);
        if (value & 1)
            z80_clear_reset(md->z80, cycles);
        else {
            z80_assert_reset(md->z80, cycles);
            ym_reset(md->ym);
        }
    } else if ((area != 0x11300) && (area != 0x11000))
        md_freeze(md, "write to", 0xa00000 | addr);
}

static void *
md_io_writeb(uint32_t addr, void *priv, uint8_t value)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;

    md_refresh_free_access(md);
    md_io_writeb_common(md, addr, value);
    md_refresh_no_wait(md);

    return m68k;
}

static void *
md_io_writew(uint32_t addr, void *priv, uint16_t value)
{
    if ((addr < 0x10000) || ((addr & 0x1fff) >= 0x100))
        value >>= 8;

    return md_io_writeb(addr, priv, value);
}

static uint8_t
md_io_readb(uint32_t addr, void *priv)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;
    uint8_t       ret  = 0xff;

    md_refresh_free_access(md);

    if (addr < 0x10000) {
        m68k->cycles += MCLKS_68K_NOW(md);
        if (z80_get_busack(md->z80, m68k->cycles)) {
            uint32_t local = addr & 0x7fff;

            if (local < 0x4000)
                ret = md->zram[local];
            else if (local < 0x6000) {
                md_sync_sound(md, m68k->cycles);
                ret = ym_read_status(md->ym, m68k->cycles, local);
            } else if (local >= 0x7f00)
                md_freeze(md, "read from", 0xa00000 | addr);
        } else
            ret = (addr & 1) ? m68k->prefetch : (m68k->prefetch >> 8);
    } else if (addr < 0x10100) {
        uint32_t reg = (addr >> 1) & 0xff;

        switch (reg) {
            case 0x0:
                ret = VERSION_REG;
                break;
            case 0x1 ... 0x3:
                ret = io_data_read(&md->io.ports[reg - 1], m68k->cycles);
                break;
            case 0x4 ... 0x6:
                ret = md->io.ports[reg - 4].control;
                break;
            case 0x7:
            case 0xa:
            case 0xd:
                ret = md->io.ports[(reg - 7) / 3].serial_out;
                break;
            case 0x8:
            case 0xb:
            case 0xe:
                ret = io_rx_read(&md->io.ports[(reg - 8) / 3], m68k->cycles);
                break;
            case 0x9:
            case 0xc:
            case 0xf:
                ret = io_sctrl_read(&md->io.ports[(reg - 9) / 3], m68k->cycles);
                break;
            default:
                ret = m68k->prefetch >> 8;
                break;
        }
    } else {
        uint32_t area = addr & 0xfff00;

        if ((area < 0x11000) || (area > 0x11300))
            md_freeze(md, "read from", 0xa00000 | addr);
        else if (addr & 1)
            ret = m68k->prefetch;
        else {
            ret = m68k->prefetch >> 8;
            if (area == 0x11100)
                ret = (ret & 0xfe) | !z80_get_busack(md->z80, m68k->cycles);
            else if (area == 0x11200)
                ret = (ret & 0xfe) | !md->z80->reset;
        }
    }

    md_refresh_no_wait(md);

    return ret;
}

static uint16_t
md_io_readw(uint32_t addr, void *priv)
{
    uint8_t ret = md_io_readb(addr, priv);

    if ((addr < 0x10000) || ((addr & 0x1fff) < 0x100))
        return ret | (ret << 8);

    return (ret << 8) | (((m68k_context *) priv)->prefetch & 0xff);
}

/* The cartridge **************************************************************/

static int
md_sram_at(const megadrive_t *md, uint32_t addr)
{
    return (md->sram != NULL) && (addr >= md->sram_start) && (addr <= md->sram_end) && (!md->sram_switched || (md->sram_ctl & 1));
}

static void
md_cart_map(megadrive_t *md)
{
    for (uint32_t i = 0; i < CART_PAGES; i++) {
        uint32_t base = i * CART_PAGE;
        int      sram = (md->sram != NULL) && (base <= md->sram_end) && ((base + CART_PAGE) > md->sram_start) && (!md->sram_switched || (md->sram_ctl & 1));

        /* A page without a pointer goes through the functions below. */
        md->m68k->mem_pointers[i] = ((md->rom == NULL) || sram || md->cart_hidden) ? NULL : &md->rom[((md->bank[i] & md->rom_mask) * CART_PAGE) >> 1];
    }
}

static uint16_t
md_cart_readw(uint32_t addr, void *priv)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;
    uint16_t      ret  = 0xffff; /* the firmware takes that for an empty slot */

    addr &= 0x3ffffe;
    if (md_host_at(md, addr))
        return md_host_read(md, addr, 1);
    if (md_sram_at(md, addr)) {
        uint32_t offset = addr - md->sram_start;

        switch (md->sram_lanes) {
            case 1:
                ret = 0xff00 | md->sram[offset >> 1];
                break;
            case 2:
                ret = (md->sram[offset >> 1] << 8) | 0xff;
                break;
            default:
                ret = (md->sram[offset] << 8) | md->sram[offset + 1];
                break;
        }
    } else if (md->rom != NULL)
        ret = md->rom[(((md->bank[addr >> 19] & md->rom_mask) * CART_PAGE) | (addr & (CART_PAGE - 1))) >> 1];

    return ret;
}

static uint8_t
md_cart_readb(uint32_t addr, void *priv)
{
    megadrive_t *md = ((m68k_context *) priv)->system;
    uint16_t     ret;

    if (md_host_at(md, addr & 0x3fffff))
        return md_host_read(md, addr & 0x3fffff, 0);

    ret = md_cart_readw(addr, priv);

    return (addr & 1) ? ret : (ret >> 8);
}

static void *
md_cart_writeb(uint32_t addr, void *priv, uint8_t value)
{
    megadrive_t *md = ((m68k_context *) priv)->system;

    addr &= 0x3fffff;
    if (md_host_at(md, addr)) {
        md_host_write(md, addr, value, 0);
        return priv;
    }
    /* Bit 1 of A130F1h write-protects it, where there is such a register. */
    if (md_sram_at(md, addr) && !(md->sram_switched && (md->sram_ctl & 2)) && (md->sram_lanes & ((addr & 1) ? 1 : 2))) {
        uint32_t offset = addr - md->sram_start;

        md->sram[(md->sram_lanes == 3) ? offset : (offset >> 1)] = value;
        md->sram_dirty                                           = 1;
    }

    return priv;
}

static void *
md_cart_writew(uint32_t addr, void *priv, uint16_t value)
{
    megadrive_t *md = ((m68k_context *) priv)->system;

    if (md_host_at(md, addr & 0x3ffffe)) {
        md_host_write(md, addr & 0x3ffffe, value, 1);
        return priv;
    }
    md_cart_writeb(addr & ~1, priv, value >> 8);

    return md_cart_writeb(addr | 1, priv, value);
}

/* A13000h-A130FFh: Sega's mapper */
static void
md_time_write(megadrive_t *md, uint32_t addr, uint8_t value)
{
    uint32_t reg = (addr & 0xff) >> 1;

    if ((reg < 0x78) || (md->rom == NULL))
        return;

    if (reg == 0x78)
        md->sram_ctl = value;
    else if (md->rom_mask >= CART_PAGES)
        md->bank[reg - 0x78] = value;
    md_cart_map(md);
}

/* Everywhere else ************************************************************/

static void
md_unused_refresh(megadrive_t *md)
{
    m68k_context *m68k = md->m68k;

    md->refresh_counter += m68k->cycles - 4 * MCLKS_68K_NOW(md) - md->last_sync_cycle;
    m68k->cycles += REFRESH_DELAY * (md->refresh_counter / REFRESH_INTERVAL);
    md->refresh_counter = (md->refresh_counter + 4 * MCLKS_68K_NOW(md)) % REFRESH_INTERVAL;
    md->last_sync_cycle = m68k->cycles;
}

/* The parts of the cartridge and expansion connectors with a select line of
   their own end the bus cycle by themselves. */
static int
md_selected(uint32_t addr)
{
    return (addr < 0x800000) || ((addr & 0xffff00) == 0xa12000) || ((addr & 0xffff00) == 0xa13000);
}

static uint16_t
md_unused_readw(uint32_t addr, void *priv)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;

    if (addr >= 0x800000)
        md_unused_refresh(md);
    if (md_host_at(md, addr))
        return md_host_read(md, addr & 0xfffffe, 1);
    if (addr < 0x800000)
        return 0xffff;
    if (md_selected(addr))
        return m68k->prefetch;

    md_freeze(md, "read from", addr);
    return 0xffff;
}

static uint8_t
md_unused_readb(uint32_t addr, void *priv)
{
    megadrive_t *md = ((m68k_context *) priv)->system;
    uint16_t     ret;

    /* A byte alone: the PC's ports must not see the one beside it. */
    if (md_host_at(md, addr)) {
        if (addr >= 0x800000)
            md_unused_refresh(md);
        return md_host_read(md, addr, 0);
    }

    ret = md_unused_readw(addr & 0xfffffe, priv);

    return (addr & 1) ? ret : (ret >> 8);
}

/* A14000h takes "SEGA" to unlock the PC's way in; it is no lock for the Mega
   Drive itself, unlike the one of later models.  Every write is one of a word;
   a byte is on both halves of the bus. */
static void
md_lock_write(megadrive_t *md, uint32_t addr, uint16_t value)
{
    md_unused_refresh(md);
    md->lock[(addr >> 1) & 1] = value;
    if (md->host != NULL)
        md->host->unlock((md->lock[0] == 0x5345) && (md->lock[1] == 0x4741), md->priv);
}

static void
md_unused_write(uint32_t addr, void *priv, uint8_t value)
{
    m68k_context *m68k = priv;
    megadrive_t  *md   = m68k->system;

    if (addr >= 0x800000)
        md_unused_refresh(md);
    if (md_host_at(md, addr))
        md_host_write(md, addr, value, 0);
    else if ((addr & 0xffff00) == 0xa13000)
        md_time_write(md, addr, value);
    else if (!md_selected(addr))
        md_freeze(md, "write to", addr);
}

static void *
md_unused_writew(uint32_t addr, void *priv, uint16_t value)
{
    megadrive_t *md = ((m68k_context *) priv)->system;

    if ((addr & 0xfffffc) == 0xa14000)
        md_lock_write(md, addr, value);
    else if (md_host_at(md, addr)) {
        if (addr >= 0x800000)
            md_unused_refresh(md);
        md_host_write(md, addr & 0xfffffe, value, 1);
    } else
        md_unused_write(addr, priv, value);

    return priv;
}

static void *
md_unused_writeb(uint32_t addr, void *priv, uint8_t value)
{
    if ((addr & 0xfffffc) == 0xa14000)
        md_lock_write(((m68k_context *) priv)->system, addr, value | (value << 8));
    /* The mapper's registers are on the odd bytes. */
    else if ((addr & 1) || ((addr & 0xffff00) != 0xa13000))
        md_unused_write(addr, priv, value);

    return priv;
}

#define CART_CHUNK(n)                                                                        \
    { .start = (n) *CART_PAGE, .end = ((n) + 1) * CART_PAGE, .mask = CART_PAGE - 1,          \
      .ptr_index = (n), .flags = MMAP_READ | MMAP_CODE | MMAP_PTR_IDX | MMAP_FUNC_NULL,      \
      .read_16 = md_cart_readw_##n, .write_16 = md_cart_writew_##n,                          \
      .read_8 = md_cart_readb_##n, .write_8 = md_cart_writeb_##n }

/* The functions get the masked address, so each page needs its own. */
#define CART_FUNCS(n)                                                                                                                                 \
    static uint16_t md_cart_readw_##n(uint32_t addr, void *priv) { return md_cart_readw(addr | ((n) *CART_PAGE), priv); }                             \
    static uint8_t  md_cart_readb_##n(uint32_t addr, void *priv) { return md_cart_readb(addr | ((n) *CART_PAGE), priv); }                             \
    static void    *md_cart_writew_##n(uint32_t addr, void *priv, uint16_t value) { return md_cart_writew(addr | ((n) *CART_PAGE), priv, value); }   \
    static void    *md_cart_writeb_##n(uint32_t addr, void *priv, uint8_t value) { return md_cart_writeb(addr | ((n) *CART_PAGE), priv, value); }

CART_FUNCS(0)
CART_FUNCS(1)
CART_FUNCS(2)
CART_FUNCS(3)
CART_FUNCS(4)
CART_FUNCS(5)
CART_FUNCS(6)
CART_FUNCS(7)

static const memmap_chunk md_m68k_map[] = {
    CART_CHUNK(0),
    CART_CHUNK(1),
    CART_CHUNK(2),
    CART_CHUNK(3),
    CART_CHUNK(4),
    CART_CHUNK(5),
    CART_CHUNK(6),
    CART_CHUNK(7),
    { .start = 0xe00000, .end = 0x1000000, .mask = 0xffff, .flags = MMAP_READ | MMAP_WRITE | MMAP_CODE },
    { .start = 0xc00000, .end = 0xe00000, .mask = 0x1fffff,
      .read_16 = md_vdp_readw, .write_16 = md_vdp_writew, .read_8 = md_vdp_readb, .write_8 = md_vdp_writeb },
    { .start = 0xa00000, .end = 0xa12000, .mask = 0x1ffff,
      .read_16 = md_io_readw, .write_16 = md_io_writew, .read_8 = md_io_readb, .write_8 = md_io_writeb },
    { .start = 0x000000, .end = 0x1000000, .mask = 0xffffff,
      .read_16 = md_unused_readw, .write_16 = md_unused_writew, .read_8 = md_unused_readb, .write_8 = md_unused_writeb }
};
#define M68K_CHUNKS   (sizeof(md_m68k_map) / sizeof(md_m68k_map[0]))
#define M68K_WORK_RAM 8

static const memmap_chunk md_z80_map[] = {
    { .start = 0x0000, .end = 0x4000, .mask = 0x3fff, .flags = MMAP_READ | MMAP_WRITE | MMAP_CODE },
    { .start = 0x8000, .end = 0x10000, .mask = 0x7fff, .read_8 = z80_bank_read, .write_8 = z80_bank_write },
    { .start = 0x4000, .end = 0x6000, .mask = 0x0003, .read_8 = z80_ym_read, .write_8 = z80_ym_write },
    { .start = 0x6000, .end = 0x6100, .mask = 0xffff, .write_8 = z80_bank_reg_write },
    { .start = 0x7f00, .end = 0x8000, .mask = 0x00ff, .read_8 = z80_vdp_read, .write_8 = z80_vdp_write }
};
#define Z80_CHUNKS (sizeof(md_z80_map) / sizeof(md_z80_map[0]))

static memmap_chunk m68k_map[M68K_CHUNKS];
static memmap_chunk z80_map[Z80_CHUNKS];

/* Control ********************************************************************/

void
megadrive_reset(megadrive_t *md)
{
    md_current = md;

    md->frozen                = 0;
    md->header.enter_debugger = 0;
    md->z80_bank_reg          = 0;
    md->sram_ctl              = 0;
    md->held                  = md->host != NULL;
    md->cart_hidden           = md->held;
    md->yield                 = 0;
    megadrive_dual(md, 0, 0);
    md->lock[0] = md->lock[1] = 0;
    for (int i = 0; i < CART_PAGES; i++)
        md->bank[i] = i;
    md_cart_map(md);

    z80_assert_reset(md->z80, md->m68k->cycles);
    z80_clear_busreq(md->z80, md->m68k->cycles);
    ym_reset(md->ym);
    for (int i = 0; i < 3; i++) {
        io_control_write(&md->io.ports[i], 0, md->m68k->cycles);
        io_data_write(&md->io.ports[i], 0, md->m68k->cycles);
    }

    md->m68k->stopped       = 0;
    md->m68k->trace_pending = 0;
    md->m68k->int_pending   = INT_PENDING_NONE;
    if ((md->rom != NULL) && !md->held)
        m68k_reset(md->m68k);
}

void
megadrive_host(megadrive_t *md, const megadrive_host_t *host)
{
    md->host = host;
    megadrive_reset(md);
}

void
megadrive_cart_visible(megadrive_t *md, int on)
{
    md->cart_hidden = !on;
    md_cart_map(md);
}

void
megadrive_hold(megadrive_t *md, int on)
{
    m68k_context *m68k = md->m68k;

    if (md->held == !!on)
        return;

    md->held = !!on;
    if (on) {
        /* From one of its own instructions: that is the last one.  The time
           goes to the end of the run, which stops it, and is put back there. */
        if (md->running) {
            md->held_cycle = m68k->cycles;
            if (m68k->cycles < md->exec_target)
                m68k->cycles = md->exec_target;
        }
        return;
    }

    md_current              = md;
    md->frozen              = 0;
    m68k->stopped           = 0;
    m68k->trace_pending     = 0;
    m68k->int_pending       = INT_PENDING_NONE;
    m68k_reset(m68k);
    /* An empty slot reads FFFFFFFFh: an address error, and another one. */
    if (m68k->pc & 1)
        md_freeze(md, "start at", m68k->pc);
}

void
megadrive_dual(megadrive_t *md, int on, uint32_t clock)
{
    if (md->dual == !!on)
        return;

    md->dual                        = !!on;
    md->dual_mclks                  = on ? ((double) MD_CLOCK / clock) : 0.0;
    md->dual_error                  = 0.0;
    md->m68k_opts.gen.clock_divider = on ? (uint32_t) md->dual_mclks : MCLKS_PER_68K;

    /* From one of the 68000's instructions, while it was ahead of the PC: it
       goes on once the PC is there too. */
    if (on && md->running && !md->held && !md->yield) {
        md->yield      = 1;
        md->held_cycle = md->m68k->cycles;
        if (md->m68k->cycles < md->exec_target)
            md->m68k->cycles = md->exec_target;
        md->yield_at = md->m68k->cycles;
    }
}

/* Its real clock is no whole part of the master clock: take the divisor below
   or above it, whichever makes up for the time so far. */
static void
md_dual_clock(megadrive_t *md, uint32_t start)
{
    const uint32_t low = (uint32_t) md->dual_mclks;

    md->dual_error += (double) (md->m68k->cycles - start) * (1.0 - (md->dual_mclks / MCLKS_68K_NOW(md)));
    md->m68k_opts.gen.clock_divider = (md->dual_error > 0.0) ? low : (low + 1);
}

/* Something stuck there is the PC's trouble alone. */
static int
md_bus_end(megadrive_t *md, uint8_t frozen, uint32_t *wait)
{
    const int answered = !md->frozen;

    md->frozen = frozen;
    *wait      = (md->m68k->cycles > md->run_until) ? (md->m68k->cycles - md->run_until) : 0;

    return answered;
}

int
megadrive_bus_read(megadrive_t *md, uint32_t addr, int word, uint16_t *val, uint32_t *wait)
{
    m68k_context *m68k   = md->m68k;
    const uint8_t frozen = md->frozen;

    md_current = md;
    md->frozen = 0;
    if (md->held)
        md_refresh_no_wait(md);
    m68k->cycles += 4 * MCLKS_68K_NOW(md);
    if (word)
        *val = read_word(addr, (void **) m68k->mem_pointers, &m68k->opts->gen, m68k);
    else
        *val = read_byte(addr, (void **) m68k->mem_pointers, &m68k->opts->gen, m68k);

    return md_bus_end(md, frozen, wait);
}

int
megadrive_bus_write(megadrive_t *md, uint32_t addr, int word, uint16_t val, uint32_t *wait)
{
    m68k_context *m68k   = md->m68k;
    const uint8_t frozen = md->frozen;

    md_current = md;
    md->frozen = 0;
    if (md->held)
        md_refresh_no_wait(md);
    m68k->cycles += 4 * MCLKS_68K_NOW(md);
    if (word)
        write_word(addr, val, (void **) m68k->mem_pointers, &m68k->opts->gen, m68k);
    else
        write_byte(addr, val, (void **) m68k->mem_pointers, &m68k->opts->gen, m68k);

    return md_bus_end(md, frozen, wait);
}

uint32_t
megadrive_run(megadrive_t *md, uint32_t cycles)
{
    m68k_context *m68k = md->m68k;
    uint32_t      left = 0;

    md_current = md;
    md->run_until += cycles;
    md->in_run = 1;

    /* It stops when it can by itself, at most a line late (or a DMA transfer),
       and owes that to the next call: how often this is called then makes no
       difference to what happens inside. */
    while (m68k->cycles < md->run_until) {
        if (md->frozen || md->held || ((md->rom == NULL) && (md->host == NULL))) {
            /* The 68000 is stuck in a bus cycle or in reset, the rest is not. */
            uint32_t left = md->run_until - m68k->cycles;

            m68k->cycles += (left > MCLKS_LINE) ? MCLKS_LINE : left;
            md_sync(m68k, 0);
        } else {
            uint32_t start;

            md_sync(m68k, 0);
            start           = m68k->cycles;
            md->exec_target = m68k->target_cycle;
            md->running     = 1;
            m68k_execute(m68k, md->exec_target);
            md->running = 0;
            if (md->held)
                m68k->cycles = md->held_cycle;
            else if (md->yield)
                m68k->cycles -= md->yield_at - md->held_cycle;
            if (md->last_sync_cycle > m68k->cycles)
                md->last_sync_cycle = m68k->cycles;
            if (md->yield) {
                md->yield = 0;
                if (!md->held && (m68k->cycles < md->run_until)) {
                    left          = md->run_until - m68k->cycles;
                    md->run_until = m68k->cycles;
                }
            } else if (md->dual)
                md_dual_clock(md, start);
        }
    }
    md->in_run = 0;

    return left;
}

int32_t
megadrive_ahead(const megadrive_t *md)
{
    return (int32_t) (md->m68k->cycles - md->run_until);
}

static uint32_t
md_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

int
megadrive_cart(megadrive_t *md, const uint8_t *data, uint32_t size)
{
    free(md->rom);
    free(md->sram);
    md->rom           = NULL;
    md->sram          = NULL;
    md->sram_size     = 0;
    md->sram_dirty    = 0;
    md->sram_switched = 0;

    if ((data != NULL) && (size >= 0x200) && (size <= MD_CART_MAX)) {
        uint32_t chip  = 0x200;
        uint32_t total = CART_PAGE;

        while (chip < size)
            chip <<= 1;
        while (total < size)
            total <<= 1;
        md->rom      = malloc(total);
        md->rom_mask = (total / CART_PAGE) - 1;
        if (md->rom == NULL)
            return 0;

        /* A chip smaller than its space repeats. */
        for (uint32_t i = 0; i < total; i += 2) {
            uint32_t offset = i & (chip - 1);
            uint8_t  high   = (offset < size) ? data[offset] : 0xff;
            uint8_t  low    = ((offset + 1) < size) ? data[offset + 1] : 0xff;

            md->rom[i >> 1] = (high << 8) | low;
        }

        /* "RA" in the header: RAM in the cartridge, and where.  E8h in the
           type is a serial EEPROM, which is not emulated. */
        if ((data[0x1b0] == 'R') && (data[0x1b1] == 'A') && !(data[0x1b2] & 0x07) && (data[0x1b3] != 0x40)) {
            uint32_t start = md_be32(&data[0x1b4]) & 0xfffffe;
            uint32_t end   = md_be32(&data[0x1b8]) | 1;

            if ((start >= 0x200000) && (end > start) && (end < 0x400000)) {
                md->sram_lanes    = ((data[0x1b2] & 0x18) == 0x18) ? 1 : (((data[0x1b2] & 0x18) == 0x10) ? 2 : 3);
                md->sram_start    = start;
                md->sram_end      = end;
                md->sram_size     = (end - start + 1) / ((md->sram_lanes == 3) ? 1 : 2);
                md->sram_switched = start < size;
                md->sram          = malloc(md->sram_size);
                if (md->sram != NULL)
                    memset(md->sram, 0xff, md->sram_size);
                else
                    md->sram_size = 0;
            }
        }
    }

    megadrive_reset(md);

    return (data == NULL) || (md->rom != NULL);
}

uint32_t
megadrive_save_ram(megadrive_t *md, uint8_t **data, int *dirty)
{
    *data          = md->sram;
    *dirty         = md->sram_dirty;
    md->sram_dirty = 0;

    return md->sram_size;
}

void
megadrive_pad_type(megadrive_t *md, int pad, int type)
{
    static const uint8_t types[] = { IO_NONE, IO_GAMEPAD3, IO_GAMEPAD6 };

    io_set_gamepad(&md->io.ports[pad & 1], types[type], (pad & 1) + 1);
    md->pad_state[pad & 1] = 0;
}

void
megadrive_pad(megadrive_t *md, int pad, uint16_t buttons)
{
    static const uint8_t codes[] = {
        DPAD_UP, DPAD_DOWN, DPAD_LEFT, DPAD_RIGHT, BUTTON_A, BUTTON_B,
        BUTTON_C, BUTTON_START, BUTTON_X, BUTTON_Y, BUTTON_Z, BUTTON_MODE
    };
    io_port *port    = &md->io.ports[pad & 1];
    uint16_t changed = md->pad_state[pad & 1] ^ buttons;

    if (port->device_type == IO_NONE)
        return;

    for (int i = 0; i < 12; i++) {
        if (!(changed & (1 << i)))
            continue;
        if (buttons & (1 << i))
            io_port_gamepad_down(port, codes[i]);
        else
            io_port_gamepad_up(port, codes[i]);
    }
    md->pad_state[pad & 1] = buttons;
}

int
megadrive_frozen(const megadrive_t *md)
{
    return md->frozen;
}

uint8_t
megadrive_peek(megadrive_t *md, uint32_t addr)
{
    uint16_t word;

    addr &= 0xffffff;
    if (addr >= 0xe00000)
        word = md->work_ram[(addr & 0xffff) >> 1];
    else if (addr < 0x400000)
        return md_cart_readb(addr, md->m68k);
    else
        return 0xff;

    return (addr & 1) ? word : (word >> 8);
}

uint32_t
megadrive_pc(const megadrive_t *md)
{
    /* It is always a word ahead. */
    return (md->m68k->pc - 2) & 0xffffff;
}

uint32_t
megadrive_frames(const megadrive_t *md)
{
    return md->vdp->frame;
}

megadrive_t *
megadrive_init(int sample_rate, megadrive_frame_fn frame, void *priv)
{
    megadrive_t *md = calloc(1, sizeof(megadrive_t));

    if (md == NULL)
        return NULL;

    md_current                    = md;
    md->header.get_open_bus_value = md_open_bus;
    md->sample_rate               = sample_rate;
    md->frame                     = NULL;
    md->priv                      = priv;

    md->vdp         = init_vdp_context(0, 0, VDP_GENESIS);
    md->vdp->system = &md->header;
    md->frame_end   = vdp_cycles_to_frame_end(md->vdp);

    /* The YM3438 has no gap around zero in its converters, unlike the YM2612.
       It answers status reads at one of its four addresses only, but the
       Teradrive's board adds logic for the others. */
    md->ym = malloc(sizeof(ym2612_context));
    ym_init(md->ym, MD_CLOCK, MCLKS_PER_YM, YM_OPT_3834);
    ym_enable_zero_offset(md->ym, 0);
    md->psg = malloc(sizeof(psg_context));
    psg_init(md->psg, MD_CLOCK, MCLKS_PER_PSG);

    memcpy(z80_map, md_z80_map, sizeof(z80_map));
    z80_map[0].buffer = md->zram;
    md->z80_opts      = malloc(sizeof(z80_options));
    init_z80_opts(md->z80_opts, z80_map, Z80_CHUNKS, NULL, 0, MCLKS_PER_Z80, 0xffff);
    md->z80         = init_z80_context(md->z80_opts);
    md->z80->system = md;
    z80_assert_reset(md->z80, 0);

    memcpy(m68k_map, md_m68k_map, sizeof(m68k_map));
    m68k_map[M68K_WORK_RAM].buffer = md->work_ram;
    init_m68k_opts(&md->m68k_opts, m68k_map, M68K_CHUNKS, MCLKS_PER_68K, md_sync, md_int_ack);
    /* TAS cannot write to the work RAM. */
    md->m68k_opts.gen.flags |= M68K_OPT_BROKEN_READ_MODIFY;
    md->m68k         = init_68k_context(&md->m68k_opts, NULL);
    md->m68k->system = md;

    for (int i = 0; i < 3; i++)
        io_set_gamepad(&md->io.ports[i], IO_NONE, 0);

    md->frame = frame;
    megadrive_reset(md);

    return md;
}

void
megadrive_close(megadrive_t *md)
{
    if (md == NULL)
        return;

    md_current = md;
    vdp_free(md->vdp);
    ym_free(md->ym);
    psg_free(md->psg);
    z80_options_free(md->z80_opts);
    free(md->z80);
    free(md->m68k);
    free(md->rom);
    free(md->sram);
    free(md);
    md_current = NULL;
}
