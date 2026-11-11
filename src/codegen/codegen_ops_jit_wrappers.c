/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The noinline wrappers the recompiled code calls for the flags
 *          (codegen_ops_jit_wrappers.h). Built twice: also in the CPU
 *          core's fixed-address copy (cpu_fx.c).
 */
#include <stdint.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include "x86.h"
#include "x86_flags.h"

#define JIT_WRAPPER __attribute__((noinline, used))

/* --- flags_rebuild family (void → void) --- */

JIT_WRAPPER void
jit_flags_rebuild(void)
{
    flags_rebuild();
}

/*flags_rebuild() for SAHF, which then replaces bits 0-7 of flags before
  anything can read them: only OF has to come from the flags op (upstream
  0dec9c834)*/
JIT_WRAPPER void
jit_flags_rebuild_v(void)
{
    if (cpu_state.flags_op != FLAGS_UNKNOWN) {
        cpu_state.flags    = (cpu_state.flags & ~V_FLAG) | (VF_SET() ? V_FLAG : 0);
        cpu_state.flags_op = FLAGS_UNKNOWN;
    }
}

JIT_WRAPPER void
jit_flags_rebuild_c(void)
{
    flags_rebuild_c();
}

JIT_WRAPPER void
jit_flags_rebuild_zpna(void)
{
    flags_rebuild_zpna();
}

/* --- individual flag test functions (void → int) --- */

JIT_WRAPPER int
jit_CF_SET(void)
{
    return CF_SET();
}

JIT_WRAPPER int
jit_NF_SET(void)
{
    return NF_SET();
}

JIT_WRAPPER int
jit_PF_SET(void)
{
    return PF_SET();
}

JIT_WRAPPER int
jit_VF_SET(void)
{
    return VF_SET();
}

JIT_WRAPPER int
jit_ZF_SET(void)
{
    return ZF_SET();
}
