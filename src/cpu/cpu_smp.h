/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A second processor, run in turns with the first on the one
 *          emulation thread (cpu_smp.c).
 */
#ifndef EMU_CPU_SMP_H
#define EMU_CPU_SMP_H

#include <stdint.h>

#define CPU_SMP_MAX 2

/* What a processor is doing between two of its turns. */
enum {
    CPU_SMP_RUNNING   = 0, /* runs its turn */
    CPU_SMP_WAIT_SIPI = 1, /* out of RESET or INIT, waiting for a STARTUP */
};

/* The processors configured ([Machine] cpu_count), 1 when the machine has
   one socket or the CPU cannot share a bus. */
extern int cpu_smp_count;
/* The configured count as the settings asked for it, before the checks. */
extern int cpu_smp_requested;
/* The processor whose state is in the globals now: 0 is the BSP. It is 0
   whenever the CPU loop is not running, so everything outside it (the
   debugger, automation, save states) sees the BSP. */
/* Set while an AP runs its turn: time does not move (the BSP's turn moved
   it), so the TSC and the timers stay where the BSP left them. */

extern int  cpu_smp_threads; /* each AP on a host thread of its own (BEIGE_SMP_THREADS) */
/* How two processors run ([Machine] cpu_smp_mode, Settings > Machine >
   Processor threads): in turns on one host thread, on host threads in turns,
   or at the same time -- with a barrier every period, or the AP allowed 4 or
   8 periods behind and ahead (cpu_smp_lag, cpu_smp_ahead). */
enum {
    CPU_SMP_MODE_TURNS      = 0,
    CPU_SMP_MODE_LOCKSTEP   = 1,
    CPU_SMP_MODE_BARRIER    = 2,
    CPU_SMP_MODE_CONCURRENT_4 = 3,
    CPU_SMP_MODE_CONCURRENT_8 = 4,
    CPU_SMP_MODE_MAX        = 4
};
extern int  cpu_smp_mode;
extern int  cpu_smp_lag;   /* periods an AP may lag behind (BEIGE_SMP_LAG overrides) */
extern int  cpu_smp_ahead; /* periods an AP may run ahead (BEIGE_SMP_AHEAD overrides) */
extern void cpu_smp_threads_drain(void); /* 386_dynarec.c */
extern void cpu_smp_thread_enter(int n);
extern void cpu_smp_thread_leave(void);
extern int  cpu_smp_any_smm(void);
extern void cpu_smp_park(int n); /* 386_dynarec.c */
extern int  cpu_smp_active(void);
extern int  cpu_smp_running(void); /* cpu_smp_current, for files without cpu.h */
extern void cpu_smp_config(void);
extern void cpu_smp_switch(int n);
extern int  cpu_smp_state(int n);
extern int  cpu_smp_halted(int n);
extern void cpu_smp_smi_to(int n);
extern void cpu_smp_nmi_to(int n, int apic);
extern void cpu_smp_smi_board(void);
extern void cpu_smp_smm_entered(uint32_t base);
extern void cpu_smp_board_reset(int hard);
extern void cpu_smp_init_signal(int n);
extern int  cpu_smp_startup(int n, uint8_t vector);
extern int  cpu_smp_reset_from_ap(int hard);
extern int  cpu_smp_take_pending_reset(void);
extern void cpu_smp_close(void);
extern void cpu_smp_turn_done(int n, int halted, int took_int);

#endif /*EMU_CPU_SMP_H*/
