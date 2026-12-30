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

/*flatten: every function called from the wrapper is inlined into it*/
#define JIT_WRAPPER_OP __attribute__((noinline, used, flatten))

/*flags_rebuild() with one test of the flags op. Each case has the
  rebuild's body with the flag functions called from it, which flatten
  inlines where the op is a constant: each keeps only that op's expression
  and nothing is called. FLAGS_UNKNOWN has nothing to rebuild; any other
  value takes the rebuild as it is*/
#define JIT_FLAGS_REBUILD_CASE(op)                                           \
    case op:                                                                 \
        if (cpu_state.flags_op == op) {                                      \
            uint16_t tempf = 0;                                              \
            if (CF_SET())                                                    \
                tempf |= C_FLAG;                                             \
            if (PF_SET())                                                    \
                tempf |= P_FLAG;                                             \
            if (AF_SET())                                                    \
                tempf |= A_FLAG;                                             \
            if (ZF_SET())                                                    \
                tempf |= Z_FLAG;                                             \
            if (NF_SET())                                                    \
                tempf |= N_FLAG;                                             \
            if (VF_SET())                                                    \
                tempf |= V_FLAG;                                             \
            cpu_state.flags    = (cpu_state.flags & ~0x8d5) | tempf;         \
            cpu_state.flags_op = FLAGS_UNKNOWN;                              \
        }                                                                    \
        break;

JIT_WRAPPER_OP void
jit_flags_rebuild(void)
{
    switch (cpu_state.flags_op) {
        case FLAGS_UNKNOWN:
            break;
        JIT_FLAGS_REBUILD_CASE(FLAGS_ZN8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ZN16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ZN32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADD8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADD16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADD32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SUB8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SUB16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SUB32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHL8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHL16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHL32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHR8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHR16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHR32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SAR8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SAR16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SAR32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROL8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROL16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROL32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROR8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROR16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ROR32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_INC8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_INC16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_INC32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_DEC8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_DEC16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_DEC32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADC8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADC16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_ADC32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SBC8)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SBC16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SBC32)
        JIT_FLAGS_REBUILD_CASE(FLAGS_CX5_SHRD16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHRD16)
        JIT_FLAGS_REBUILD_CASE(FLAGS_SHRD32)
        default:
            flags_rebuild();
            break;
    }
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

/* Beige: upstream 239a1e9d4 put these in codegen_ops_helpers.c. Only in the
   ordinary build: the CPU_FX copy may hold no data (the table), and compiled
   code calling these reaches cpu_state through the running thread, right on
   every thread (cpu_fx_call_target() passes unknown targets through). */
#ifndef CPU_FX
/*A rebuild for the flags op the block was compiled after: for that op, the
  rebuild's body with the flag functions called from here, where flatten
  inlines them and the test of cpu_state.flags_op leaves only that op's
  case of each; for any other op, the plain wrapper. Each is the rebuild
  itself for every op it runs after (JIT_WRAPPER_OP: above)*/

/*flags_rebuild_zpna() for an op other than FLAGS_UNKNOWN*/
#define JIT_FLAGS_REBUILD_ZPNA_OP(op)                                        \
    static JIT_WRAPPER_OP void                                               \
    jit_flags_rebuild_zpna_##op(void)                                        \
    {                                                                        \
        if (cpu_state.flags_op == op) {                                      \
            uint16_t tempf = 0;                                              \
            if (PF_SET())                                                    \
                tempf |= P_FLAG;                                             \
            if (AF_SET())                                                    \
                tempf |= A_FLAG;                                             \
            if (ZF_SET())                                                    \
                tempf |= Z_FLAG;                                             \
            if (NF_SET())                                                    \
                tempf |= N_FLAG;                                             \
            cpu_state.flags    = (cpu_state.flags & ~0xd4) | tempf;          \
            cpu_state.flags_op = FLAGS_UNKNOWN;                              \
        } else                                                               \
            jit_flags_rebuild_zpna();                                        \
    }

JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ZN8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ZN16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ZN32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADD8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADD16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADD32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SUB8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SUB16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SUB32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHL8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHL16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHL32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHR8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHR16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHR32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SAR8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SAR16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SAR32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_INC8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_INC16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_INC32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_DEC8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_DEC16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_DEC32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADC8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADC16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_ADC32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SBC8)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SBC16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SBC32)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_CX5_SHRD16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHRD16)
JIT_FLAGS_REBUILD_ZPNA_OP(FLAGS_SHRD32)

/*ROL, ROR and FLAGS_UNKNOWN take the plain wrapper: flags_rebuild_zpna()
  does nothing after them*/
void (*const jit_flags_rebuild_zpna_op[FLAGS_SHRD32 + 1])(void) = {
    [FLAGS_UNKNOWN] = jit_flags_rebuild_zpna,
    [FLAGS_ZN8]     = jit_flags_rebuild_zpna_FLAGS_ZN8,
    [FLAGS_ZN16]    = jit_flags_rebuild_zpna_FLAGS_ZN16,
    [FLAGS_ZN32]    = jit_flags_rebuild_zpna_FLAGS_ZN32,
    [FLAGS_ADD8]    = jit_flags_rebuild_zpna_FLAGS_ADD8,
    [FLAGS_ADD16]   = jit_flags_rebuild_zpna_FLAGS_ADD16,
    [FLAGS_ADD32]   = jit_flags_rebuild_zpna_FLAGS_ADD32,
    [FLAGS_SUB8]    = jit_flags_rebuild_zpna_FLAGS_SUB8,
    [FLAGS_SUB16]   = jit_flags_rebuild_zpna_FLAGS_SUB16,
    [FLAGS_SUB32]   = jit_flags_rebuild_zpna_FLAGS_SUB32,
    [FLAGS_SHL8]    = jit_flags_rebuild_zpna_FLAGS_SHL8,
    [FLAGS_SHL16]   = jit_flags_rebuild_zpna_FLAGS_SHL16,
    [FLAGS_SHL32]   = jit_flags_rebuild_zpna_FLAGS_SHL32,
    [FLAGS_SHR8]    = jit_flags_rebuild_zpna_FLAGS_SHR8,
    [FLAGS_SHR16]   = jit_flags_rebuild_zpna_FLAGS_SHR16,
    [FLAGS_SHR32]   = jit_flags_rebuild_zpna_FLAGS_SHR32,
    [FLAGS_SAR8]    = jit_flags_rebuild_zpna_FLAGS_SAR8,
    [FLAGS_SAR16]   = jit_flags_rebuild_zpna_FLAGS_SAR16,
    [FLAGS_SAR32]   = jit_flags_rebuild_zpna_FLAGS_SAR32,
    [FLAGS_ROL8]    = jit_flags_rebuild_zpna,
    [FLAGS_ROL16]   = jit_flags_rebuild_zpna,
    [FLAGS_ROL32]   = jit_flags_rebuild_zpna,
    [FLAGS_ROR8]    = jit_flags_rebuild_zpna,
    [FLAGS_ROR16]   = jit_flags_rebuild_zpna,
    [FLAGS_ROR32]   = jit_flags_rebuild_zpna,
    [FLAGS_INC8]    = jit_flags_rebuild_zpna_FLAGS_INC8,
    [FLAGS_INC16]   = jit_flags_rebuild_zpna_FLAGS_INC16,
    [FLAGS_INC32]   = jit_flags_rebuild_zpna_FLAGS_INC32,
    [FLAGS_DEC8]    = jit_flags_rebuild_zpna_FLAGS_DEC8,
    [FLAGS_DEC16]   = jit_flags_rebuild_zpna_FLAGS_DEC16,
    [FLAGS_DEC32]   = jit_flags_rebuild_zpna_FLAGS_DEC32,
    [FLAGS_ADC8]    = jit_flags_rebuild_zpna_FLAGS_ADC8,
    [FLAGS_ADC16]   = jit_flags_rebuild_zpna_FLAGS_ADC16,
    [FLAGS_ADC32]   = jit_flags_rebuild_zpna_FLAGS_ADC32,
    [FLAGS_SBC8]    = jit_flags_rebuild_zpna_FLAGS_SBC8,
    [FLAGS_SBC16]   = jit_flags_rebuild_zpna_FLAGS_SBC16,
    [FLAGS_SBC32]   = jit_flags_rebuild_zpna_FLAGS_SBC32,
    [FLAGS_CX5_SHRD16] = jit_flags_rebuild_zpna_FLAGS_CX5_SHRD16,
    [FLAGS_SHRD16]  = jit_flags_rebuild_zpna_FLAGS_SHRD16,
    [FLAGS_SHRD32]  = jit_flags_rebuild_zpna_FLAGS_SHRD32
};

/*flags_rebuild_c() for an op other than FLAGS_UNKNOWN, as the zpna ones*/
#define JIT_FLAGS_REBUILD_C_OP(op)                     \
    static JIT_WRAPPER_OP void                         \
    jit_flags_rebuild_c_##op(void)                     \
    {                                                  \
        if (cpu_state.flags_op == op) {                \
            if (CF_SET())                              \
                cpu_state.flags |= C_FLAG;             \
            else                                       \
                cpu_state.flags &= ~C_FLAG;            \
        } else                                         \
            jit_flags_rebuild_c();                     \
    }

/*After INC, DEC and FLAGS_UNKNOWN flags_rebuild_c() leaves flags as they
  are: CF_SET() is the C bit in flags itself*/
#define JIT_FLAGS_REBUILD_C_KEPT(op)                   \
    static JIT_WRAPPER_OP void                         \
    jit_flags_rebuild_c_##op(void)                     \
    {                                                  \
        if (cpu_state.flags_op != op)                  \
            jit_flags_rebuild_c();                     \
    }

JIT_FLAGS_REBUILD_C_KEPT(FLAGS_UNKNOWN)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ZN8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ZN16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ZN32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADD8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADD16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADD32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SUB8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SUB16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SUB32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHL8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHL16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHL32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHR8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHR16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHR32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SAR8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SAR16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SAR32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROL8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROL16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROL32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROR8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROR16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ROR32)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_INC8)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_INC16)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_INC32)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_DEC8)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_DEC16)
JIT_FLAGS_REBUILD_C_KEPT(FLAGS_DEC32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADC8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADC16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_ADC32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SBC8)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SBC16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SBC32)
JIT_FLAGS_REBUILD_C_OP(FLAGS_CX5_SHRD16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHRD16)
JIT_FLAGS_REBUILD_C_OP(FLAGS_SHRD32)

void (*const jit_flags_rebuild_c_op[FLAGS_SHRD32 + 1])(void) = {
    [FLAGS_UNKNOWN] = jit_flags_rebuild_c_FLAGS_UNKNOWN,
    [FLAGS_ZN8]     = jit_flags_rebuild_c_FLAGS_ZN8,
    [FLAGS_ZN16]    = jit_flags_rebuild_c_FLAGS_ZN16,
    [FLAGS_ZN32]    = jit_flags_rebuild_c_FLAGS_ZN32,
    [FLAGS_ADD8]    = jit_flags_rebuild_c_FLAGS_ADD8,
    [FLAGS_ADD16]   = jit_flags_rebuild_c_FLAGS_ADD16,
    [FLAGS_ADD32]   = jit_flags_rebuild_c_FLAGS_ADD32,
    [FLAGS_SUB8]    = jit_flags_rebuild_c_FLAGS_SUB8,
    [FLAGS_SUB16]   = jit_flags_rebuild_c_FLAGS_SUB16,
    [FLAGS_SUB32]   = jit_flags_rebuild_c_FLAGS_SUB32,
    [FLAGS_SHL8]    = jit_flags_rebuild_c_FLAGS_SHL8,
    [FLAGS_SHL16]   = jit_flags_rebuild_c_FLAGS_SHL16,
    [FLAGS_SHL32]   = jit_flags_rebuild_c_FLAGS_SHL32,
    [FLAGS_SHR8]    = jit_flags_rebuild_c_FLAGS_SHR8,
    [FLAGS_SHR16]   = jit_flags_rebuild_c_FLAGS_SHR16,
    [FLAGS_SHR32]   = jit_flags_rebuild_c_FLAGS_SHR32,
    [FLAGS_SAR8]    = jit_flags_rebuild_c_FLAGS_SAR8,
    [FLAGS_SAR16]   = jit_flags_rebuild_c_FLAGS_SAR16,
    [FLAGS_SAR32]   = jit_flags_rebuild_c_FLAGS_SAR32,
    [FLAGS_ROL8]    = jit_flags_rebuild_c_FLAGS_ROL8,
    [FLAGS_ROL16]   = jit_flags_rebuild_c_FLAGS_ROL16,
    [FLAGS_ROL32]   = jit_flags_rebuild_c_FLAGS_ROL32,
    [FLAGS_ROR8]    = jit_flags_rebuild_c_FLAGS_ROR8,
    [FLAGS_ROR16]   = jit_flags_rebuild_c_FLAGS_ROR16,
    [FLAGS_ROR32]   = jit_flags_rebuild_c_FLAGS_ROR32,
    [FLAGS_INC8]    = jit_flags_rebuild_c_FLAGS_INC8,
    [FLAGS_INC16]   = jit_flags_rebuild_c_FLAGS_INC16,
    [FLAGS_INC32]   = jit_flags_rebuild_c_FLAGS_INC32,
    [FLAGS_DEC8]    = jit_flags_rebuild_c_FLAGS_DEC8,
    [FLAGS_DEC16]   = jit_flags_rebuild_c_FLAGS_DEC16,
    [FLAGS_DEC32]   = jit_flags_rebuild_c_FLAGS_DEC32,
    [FLAGS_ADC8]    = jit_flags_rebuild_c_FLAGS_ADC8,
    [FLAGS_ADC16]   = jit_flags_rebuild_c_FLAGS_ADC16,
    [FLAGS_ADC32]   = jit_flags_rebuild_c_FLAGS_ADC32,
    [FLAGS_SBC8]    = jit_flags_rebuild_c_FLAGS_SBC8,
    [FLAGS_SBC16]   = jit_flags_rebuild_c_FLAGS_SBC16,
    [FLAGS_SBC32]   = jit_flags_rebuild_c_FLAGS_SBC32,
    [FLAGS_CX5_SHRD16] = jit_flags_rebuild_c_FLAGS_CX5_SHRD16,
    [FLAGS_SHRD16]  = jit_flags_rebuild_c_FLAGS_SHRD16,
    [FLAGS_SHRD32]  = jit_flags_rebuild_c_FLAGS_SHRD32
};
#endif /* !CPU_FX */
