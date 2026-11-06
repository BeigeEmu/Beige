/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The CPU core's second copy, with cpu_state at a fixed address
 *          (MTTCG phase 4b, cpu_fx.c).
 */
#ifndef CPU_FX_H
#define CPU_FX_H

#include <stdint.h>

/* The emulation thread runs the CPU_FX copy (exec386_dynarec()). */
extern int cpu_fx_on;
/* Compiled code calls the CPU_FX copy: no processor runs on a thread of its
   own (codegen's calls go through cpu_fx_call_target()). */
extern int cpu_fx_blocks;

extern void  exec386_dynarec_fx(int32_t cycs);
extern void  cpu_fx_sync(void);
extern void *cpu_fx_call_target(void *p);
extern int   cpu_fx_blocks_wanted(void);

#endif /* CPU_FX_H */
