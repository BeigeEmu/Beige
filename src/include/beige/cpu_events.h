/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The flags the CPU loop tests between two blocks.
 */
#ifndef EMU_CPU_EVENTS_H
#define EMU_CPU_EVENTS_H

#include <stdint.h>

/* The flags the CPU loop tests between two blocks, in one place so that a
   block-to-block transfer reads them as two words. Each keeps its old name
   through a macro, so a writer anywhere lands here without change. The
   loop reads: x86_was_reset (resetx86), cpu_flush_pending (a CR0 paging
   toggle), cpu_init (a reset asked for), new_ne (a new numeric exception)
   and cpu_dr_armed (an enabled breakpoint in DR7, kept by cpu_dr7_update(),
   which must follow every write to DR7). cpu_halted says the processor
   stopped in HLT, its PC on the HLT (opHLT): an interrupt taken from there
   returns past it; the loop clears it before every block. The two spare
   words keep the layout the arm64 link routine loads as two pairs; they
   stay 0. */
typedef struct cpu_events_t {
    int32_t was_reset;
    int32_t flush_pending;
    int32_t init;
    int32_t ne;
    int32_t spare[2];
    int32_t dr_armed;
    int32_t halted;
} cpu_events_t;

/* cpu_events itself is a member of cpu_state (cpu.h): one per processor. */

#define x86_was_reset         cpu_events.was_reset
#define cpu_flush_pending     cpu_events.flush_pending
#define cpu_init              cpu_events.init
#define new_ne                cpu_events.ne
#define cpu_dr_armed          cpu_events.dr_armed
#define cpu_halted            cpu_events.halted

/* The machine's settings the loop reads with them: cpu_force_interpreter
   (the Action menu, debug_cmd) and cpu_override_dynarec (a board that
   needs the interpreter for a while). They are the machine's, not a
   processor's, and the UI thread writes them, so they are kept apart from
   the per-processor flags (Info\MTTCG plan, phase 1); one 64-bit word, for
   the arm64 link routine's load. */
typedef struct cpu_settings_t {
    int32_t force_interpreter;
    int32_t override_dynarec;
} cpu_settings_t;

extern cpu_settings_t cpu_settings __attribute__((aligned(8)));

#define cpu_force_interpreter cpu_settings.force_interpreter
#define cpu_override_dynarec  cpu_settings.override_dynarec

/* cpu_override_dynarec holds a bit per writer, so that one clearing its own
   does not end another's: the board's (the PS/2 cache disable, the PIIX4
   SMBus transfer) and the 486's first fetch after RESET while its line is
   read past the A20 gate (mem_a20_reset_line), and the fetches of a line the
   processor had prefetched before its code was remapped (mem_prefetch_hold). */
#define CPU_OVERRIDE_BOARD      1
#define CPU_OVERRIDE_RESET_LINE 2
#define CPU_OVERRIDE_PREFETCH   4

#endif /*EMU_CPU_EVENTS_H*/
