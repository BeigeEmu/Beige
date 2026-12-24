/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The recompiler's SSE and SSE2 instructions (the Pentium III's and
 *          the Pentium 4's, x86-64 hosts only): the XMM registers are 128-bit
 *          IR registers (IREG_XMM0-7, IREG_SIZE_DQ) held in host XMM
 *          registers. Each instruction here does what its interpreter
 *          handler in x86_ops_sse.h / x86_ops_sse2.h does, check for check,
 *          in the same order: SSE_ENTER's (#UD, #NM; MMX_ENTER's for the
 *          ones on MMX registers), the segment's, the 16-byte alignment's
 *          #GP(0), then the limit's. The operation itself is the host's
 *          instruction: UOP_SSE_MATH for the arithmetic under MXCSR,
 *          UOP_SSE_INT for the exact ones. Anything not here is still called
 *          as the interpreter has it. The prefixed forms (F3 0F, F2 0F, 66 0F)
 *          have tables of their own, filled by codegen_sse_tables_init().
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/plat_unused.h>

#include "x86.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_sse.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"

RecompOpFn recomp_opcodes_0f_f3[512];
RecompOpFn recomp_opcodes_0f_f2[512];
RecompOpFn recomp_opcodes_0f_66[512];

#if defined __amd64__ || defined _M_X64

/*BEIGE_SSE_JIT, a bit mask of what is compiled (default 7, everything): 1
  the moves, logic, shuffles and 128-bit integers, 2 the arithmetic under
  MXCSR, 4 the instructions on MMX registers. For measuring and for finding
  a fault; read at codegen_init()*/
int codegen_sse_jit = 7;

#    define FEAT_SSE  1
#    define FEAT_SSE2 2

static int
sse_feat(int feat)
{
    return cpu_has_feature((feat == FEAT_SSE2) ? CPU_FEATURE_SSE2 : CPU_FEATURE_SSE);
}

/*The interpreter's SSE_ENTER / SSE2_ENTER (x86_ops_sse.h, x86_ops_sse2.h):
  CR0.EM or CR4.OSFXSR clear is #UD; CR0.TS is #NM (the feature itself was
  checked when the instruction was compiled). 1 when it raised one.*/
int
codegen_sse_enter(void)
{
    if (!cpu_has_feature(CPU_FEATURE_SSE) || (cr0 & 0x4) || !(cr4 & CR4_OSFXSR)) {
        cpu_state.pc = cpu_state.oldpc;
        x86illegal();
        return 1;
    }
    if (cr0 & 0x8) {
        x86_int(7);
        return 1;
    }
    return 0;
}

/*Once per block: a later SSE instruction of the block runs only after an
  earlier one passed it, and everything that can change CR0 or CR4 within a
  block (MOV CR0, LMSW, CLTS and any other interpreted 0F instruction) makes
  the next one check again (codegen_sse_entered = 0)*/
static void
sse_enter(ir_data_t *ir)
{
    if (!codegen_sse_entered)
        uop_gen_imm2(UOP_SSE_ENTER, ir, cpu_state.oldpc, codegen_exit_cycles(EXIT_FAULT_HELD));
    codegen_sse_entered = 1;
}

/*The bytes the ModR/M's address takes after it (SIB and displacement), to
  find an immediate that follows them before anything is emitted*/
static int
sse_ea_len(uint32_t fetchdat, uint32_t op_32)
{
    const int mod = (fetchdat >> 6) & 3;
    const int rm  = fetchdat & 7;

    if (mod == 3)
        return 0;
    if (!(op_32 & 0x200)) {
        if (mod == 1)
            return 1;
        if ((mod == 2) || (rm == 6))
            return 2;
        return 0;
    }
    if (rm == 4) {
        const int base = (fetchdat >> 8) & 7;

        if (mod == 1)
            return 2;
        if ((mod == 2) || (base == 5))
            return 5;
        return 1;
    }
    if (mod == 1)
        return 1;
    if ((mod == 2) || (rm == 5))
        return 4;
    return 0;
}

/*The instruction's imm8 after the ModR/M (op_pc) and its address; -1 when it
  can't be read now*/
static int
sse_read_imm8(uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const uint8_t v = fastreadb(cs + op_pc + 1 + sse_ea_len(fetchdat, op_32));

    return cpu_state.abrt ? -1 : v;
}

/*An instruction with an imm8 ends past it: its byte is part of the block*/
static uint32_t
sse_end_imm8(codeblock_t *block, uint32_t op_pc)
{
    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    return op_pc + 2;
}

/*SSE_ALIGN16: a 128-bit operand off a 16-byte boundary is #GP(0), also in
  the stack segment, before the limit check*/
static void
sse_check_align16(ir_data_t *ir, x86seg *target_seg)
{
    uop_ADD(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, 15);
    uop_MOV_IMM(ir, IREG_temp1, 0);
    uop_CMP_JNBE(ir, IREG_temp0, IREG_temp1, codegen_gpf_rout);
}

/*The memory operand's address and its checks: read (SEG_CHECK_READ) or
  write (SEG_CHECK_WRITE), the alignment of a 128-bit one, then the limit
  for size bytes*/
static x86seg *
sse_mem(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc, int write, int align, int size)
{
    x86seg *target_seg;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, op_pc, op_32, 0);
    if (write)
        codegen_check_seg_write(block, ir, target_seg);
    else
        codegen_check_seg_read(block, ir, target_seg);
    if (align)
        sse_check_align16(ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, size - 1);
    return target_seg;
}

/*SSE_GET128: an XMM register, or 128 bits of memory into IREG_temp0_DQ*/
static int
sse_src128(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc, int align)
{
    x86seg *seg;

    if ((fetchdat & 0xc0) == 0xc0)
        return IREG_XMM(fetchdat & 7);
    seg = sse_mem(block, ir, fetchdat, op_32, op_pc, 0, align, 16);
    uop_MEM_LOAD_REG(ir, IREG_temp0_DQ, ireg_seg_base(seg), IREG_eaaddr);
    return IREG_temp0_DQ;
}

/*SSE2_GET64X: an XMM register (its low quadword is what is used), or 64
  bits of memory into IREG_temp0_Q (a host XMM register's low quadword)*/
static int
sse_src64(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc)
{
    x86seg *seg;

    if ((fetchdat & 0xc0) == 0xc0)
        return IREG_XMM(fetchdat & 7);
    seg = sse_mem(block, ir, fetchdat, op_32, op_pc, 0, 0, 8);
    uop_MEM_LOAD_REG(ir, IREG_temp0_Q, ireg_seg_base(seg), IREG_eaaddr);
    return IREG_temp0_Q;
}

/*SSE_GET32: an XMM register (its low doubleword), or 32 bits of memory
  zero-extended into IREG_temp0_DQ*/
static int
sse_src32(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc)
{
    x86seg *seg;

    if ((fetchdat & 0xc0) == 0xc0)
        return IREG_XMM(fetchdat & 7);
    seg = sse_mem(block, ir, fetchdat, op_32, op_pc, 0, 0, 4);
    uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(seg), IREG_eaaddr);
    uop_SSE_INT(ir, IREG_temp0_DQ, IREG_temp0, IREG_temp0, SSE_INT_IMM(0x6e, 0x66, SSE_INT_UN, 0));
    return IREG_temp0_DQ;
}

/*MMX_GETSRC: an MMX register, or an m64 (no alignment) into IREG_temp0_Q*/
static int
sse_mmx_src(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc)
{
    x86seg *seg;

    if ((fetchdat & 0xc0) == 0xc0)
        return IREG_MM(fetchdat & 7);
    seg = sse_mem(block, ir, fetchdat, op_32, op_pc, 0, 0, 8);
    uop_MEM_LOAD_REG(ir, IREG_temp0_Q, ireg_seg_base(seg), IREG_eaaddr);
    return IREG_temp0_Q;
}

/* ---------------------------------------------------------------- moves */

/*MOVUPS/MOVAPS/MOVUPD/MOVAPD/MOVDQU/MOVDQA xmm, xmm/m128 (0F 10 28, 66 0F
  10 28 6F, F3 0F 6F): sse_mov_load*/
static uint32_t
rop_mov_load(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int feat, int align)
{
    int dest_reg = (fetchdat >> 3) & 7;

    if (!sse_feat(feat) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if ((fetchdat & 7) != dest_reg)
            uop_MOV(ir, IREG_XMM(dest_reg), IREG_XMM(fetchdat & 7));
    } else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 0, align, 16);

        uop_MEM_LOAD_REG(ir, IREG_XMM(dest_reg), ireg_seg_base(seg), IREG_eaaddr);
    }

    return op_pc + 1;
}

/*MOVUPS/MOVAPS/MOVNTPS and their 66/F3 kin xmm/m128, xmm (0F 11 29 2B, 66 0F
  11 29 2B 7F E7, F3 0F 7F): sse_mov_store; the non-temporal ones memory
  only (the register form's #UD is the handler's)*/
static uint32_t
rop_mov_store(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int feat, int align, int mem_only)
{
    int src_reg = (fetchdat >> 3) & 7;

    if (!sse_feat(feat) || !(codegen_sse_jit & 1) || (mem_only && ((fetchdat & 0xc0) == 0xc0)))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if ((fetchdat & 7) != src_reg)
            uop_MOV(ir, IREG_XMM(fetchdat & 7), IREG_XMM(src_reg));
    } else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, align, 16);

        uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_XMM(src_reg));
    }

    return op_pc + 1;
}

#    define ROP_MOV(name, kind, feat, align, mem_only)                                                                       \
        static uint32_t name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32,     \
                             uint32_t op_pc)                                                                                     \
        {                                                                                                                       \
            return (kind) ? rop_mov_store(block, ir, fetchdat, op_32, op_pc, feat, align, mem_only)                             \
                          : rop_mov_load(block, ir, fetchdat, op_32, op_pc, feat, align);                                       \
        }
ROP_MOV(ropMOVUPS_load, 0, FEAT_SSE, 0, 0)
ROP_MOV(ropMOVAPS_load, 0, FEAT_SSE, 1, 0)
ROP_MOV(ropMOVUPS_store, 1, FEAT_SSE, 0, 0)
ROP_MOV(ropMOVAPS_store, 1, FEAT_SSE, 1, 0)
ROP_MOV(ropMOVNTPS, 1, FEAT_SSE, 1, 1)
ROP_MOV(ropMOVUPD_load, 0, FEAT_SSE2, 0, 0)
ROP_MOV(ropMOVAPD_load, 0, FEAT_SSE2, 1, 0)
ROP_MOV(ropMOVUPD_store, 1, FEAT_SSE2, 0, 0)
ROP_MOV(ropMOVAPD_store, 1, FEAT_SSE2, 1, 0)
ROP_MOV(ropMOVNTPD, 1, FEAT_SSE2, 1, 1)

/*MOVSS (F3 0F 10, 11) and MOVSD (F2 0F 10, 11): between registers the low
  element moves (MOVSS/MOVSD xmm, xmm merge it); from memory the rest is
  cleared; to memory the low element is stored*/
static uint32_t
rop_movs(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int dbl, int store)
{
    const int prefix = dbl ? 0xf2 : 0xf3;
    int       reg    = (fetchdat >> 3) & 7;

    if (!sse_feat(dbl ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        const int rm = fetchdat & 7;

        if (store)
            uop_SSE_INT(ir, IREG_XMM(rm), IREG_XMM(rm), IREG_XMM(reg), SSE_INT_IMM(0x10, prefix, SSE_INT_BIN, 0));
        else
            uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), IREG_XMM(rm), SSE_INT_IMM(0x10, prefix, SSE_INT_BIN, 0));
    } else if (store) {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, dbl ? 8 : 4);

        if (dbl) {
            uop_SSE_INT(ir, IREG_temp0_Q, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
            uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0_Q);
        } else {
            uop_SSE_INT(ir, IREG_temp0, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0x66, SSE_INT_MOVD, 0));
            uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0);
        }
    } else {
        int src = dbl ? sse_src64(block, ir, fetchdat, op_32, &op_pc) : sse_src32(block, ir, fetchdat, op_32, &op_pc);

        /*MOVQ xmm, xmm (F3 0F 7E) clears the high quadword; the 32-bit load
          came in zero-extended already*/
        if (dbl)
            uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
        else
            uop_MOV(ir, IREG_XMM(reg), src);
    }

    return op_pc + 1;
}

static uint32_t
ropMOVSS_load(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_movs(block, ir, fetchdat, op_32, op_pc, 0, 0);
}
static uint32_t
ropMOVSS_store(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_movs(block, ir, fetchdat, op_32, op_pc, 0, 1);
}
static uint32_t
ropMOVSD_load(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_movs(block, ir, fetchdat, op_32, op_pc, 1, 0);
}
static uint32_t
ropMOVSD_store(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_movs(block, ir, fetchdat, op_32, op_pc, 1, 1);
}

/*MOVQ xmm, xmm/m64 (F3 0F 7E): the high quadword cleared either way*/
static uint32_t
ropMOVQ_x_xm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int reg = (fetchdat >> 3) & 7;
    int src;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_src64(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));

    return op_pc + 1;
}

/*MOVQ xmm/m64, xmm (66 0F D6): a register destination's high quadword is
  cleared*/
static uint32_t
ropMOVQ_xm_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int reg = (fetchdat >> 3) & 7;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        uop_SSE_INT(ir, IREG_XMM(fetchdat & 7), IREG_XMM(fetchdat & 7), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
    else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 8);

        uop_SSE_INT(ir, IREG_temp0_Q, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
        uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0_Q);
    }

    return op_pc + 1;
}

/*MOVD xmm, r/m32 (66 0F 6E): zero-extended to 128 bits*/
static uint32_t
ropMOVD_x_rm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int reg = (fetchdat >> 3) & 7;
    int src;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_32(fetchdat & 7);
    else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 0, 0, 4);

        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(seg), IREG_eaaddr);
        src = IREG_temp0;
    }
    uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_INT_IMM(0x6e, 0x66, SSE_INT_UN, 0));

    return op_pc + 1;
}

/*MOVD r/m32, xmm (66 0F 7E)*/
static uint32_t
ropMOVD_rm_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int reg = (fetchdat >> 3) & 7;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        uop_SSE_INT(ir, IREG_32(fetchdat & 7), IREG_32(fetchdat & 7), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0x66, SSE_INT_MOVD, 0));
    else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 4);

        uop_SSE_INT(ir, IREG_temp0, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0x66, SSE_INT_MOVD, 0));
        uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0);
    }

    return op_pc + 1;
}

/*0F 12 MOVLPS xmm, m64 / MOVHLPS xmm, xmm and 0F 16 MOVHPS xmm, m64 /
  MOVLHPS xmm, xmm; 66 0F 12 MOVLPD and 66 0F 16 MOVHPD, memory only. The
  register forms are the host's MOVHLPS/MOVLHPS; a load is MOVSD xmm, xmm
  (the low quadword) or MOVLHPS (the high one) from the loaded quadword*/
static uint32_t
rop_movlh_load(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int high, int dbl)
{
    int reg = (fetchdat >> 3) & 7;

    if (!sse_feat(dbl ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & 1) || (dbl && ((fetchdat & 0xc0) == 0xc0)))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), IREG_XMM(fetchdat & 7), SSE_INT_IMM(high ? 0x16 : 0x12, 0, SSE_INT_BIN, 0));
    else {
        int src = sse_src64(block, ir, fetchdat, op_32, &op_pc);

        if (high)
            uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_INT_IMM(0x16, 0, SSE_INT_BIN, 0));
        else
            uop_SSE_INT(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_INT_IMM(0x10, 0xf2, SSE_INT_BIN, 0));
    }

    return op_pc + 1;
}

/*0F 13 MOVLPS / 0F 17 MOVHPS m64, xmm and their 66 MOVLPD/MOVHPD: memory
  only. The high quadword comes down through PSHUFD EEh*/
static uint32_t
rop_movlh_store(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int high, int dbl)
{
    int     reg = (fetchdat >> 3) & 7;
    x86seg *seg;

    if (!sse_feat(dbl ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & 1) || ((fetchdat & 0xc0) == 0xc0))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 8);
    if (high)
        uop_SSE_INT(ir, IREG_temp0_Q, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x70, 0x66, SSE_INT_UN, 0xee) | SSE_INT_IB);
    else
        uop_SSE_INT(ir, IREG_temp0_Q, IREG_XMM(reg), IREG_XMM(reg), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
    uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0_Q);

    return op_pc + 1;
}

#    define ROP_MOVLH(name, store, high, dbl)                                                                              \
        static uint32_t name(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32,   \
                             uint32_t op_pc)                                                                                   \
        {                                                                                                                     \
            return (store) ? rop_movlh_store(block, ir, fetchdat, op_32, op_pc, high, dbl)                                    \
                           : rop_movlh_load(block, ir, fetchdat, op_32, op_pc, high, dbl);                                    \
        }
ROP_MOVLH(ropMOVLPS_load, 0, 0, 0)
ROP_MOVLH(ropMOVHPS_load, 0, 1, 0)
ROP_MOVLH(ropMOVLPS_store, 1, 0, 0)
ROP_MOVLH(ropMOVHPS_store, 1, 1, 0)
ROP_MOVLH(ropMOVLPD_load, 0, 0, 1)
ROP_MOVLH(ropMOVHPD_load, 0, 1, 1)
ROP_MOVLH(ropMOVLPD_store, 1, 0, 1)
ROP_MOVLH(ropMOVHPD_store, 1, 1, 1)

/* ---------------------------------------------------------------- exact operations on XMM registers */

/*xmm, xmm/m128 [, imm8] with the host's instruction of the same encoding:
  the logic (ANDPS..XORPS, their PD and P kin), UNPCKL/H PS/PD, SHUFPS/PD and
  SSE2's 128-bit integers, shifts by xmm/m128 included (the memory operand
  aligned)*/
static uint32_t
rop_bin(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int prefix, int feat, int ib)
{
    int      dest_reg = (fetchdat >> 3) & 7;
    int      src;
    int      v = 0;
    uint32_t imm;

    if (!sse_feat(feat) || !(codegen_sse_jit & 1))
        return 0;
    if (ib) {
        v = sse_read_imm8(fetchdat, op_32, op_pc);
        if (v < 0)
            return 0;
    }

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_src128(block, ir, fetchdat, op_32, &op_pc, 1);
    imm = SSE_INT_IMM(opcode, prefix, SSE_INT_BIN, v) | (ib ? SSE_INT_IB : 0);
    uop_SSE_INT(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src, imm);

    return ib ? sse_end_imm8(block, op_pc) : (op_pc + 1);
}

static uint32_t
ropSSE_BIN(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_bin(block, ir, opcode, fetchdat, op_32, op_pc, 0, FEAT_SSE, opcode == 0xc6);
}
static uint32_t
ropSSE2_BIN(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_bin(block, ir, opcode, fetchdat, op_32, op_pc, 0x66, FEAT_SSE2, opcode == 0xc6);
}

/*PSHUFD (66 0F 70), PSHUFHW (F3 0F 70), PSHUFLW (F2 0F 70) xmm, xmm/m128,
  imm8: the destination written whole*/
static uint32_t
rop_pshuf(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int prefix)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;
    int v;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1))
        return 0;
    v = sse_read_imm8(fetchdat, op_32, op_pc);
    if (v < 0)
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_src128(block, ir, fetchdat, op_32, &op_pc, 1);
    uop_SSE_INT(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src, SSE_INT_IMM(0x70, prefix, SSE_INT_UN, v) | SSE_INT_IB);

    return sse_end_imm8(block, op_pc);
}
static uint32_t
ropPSHUFD(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pshuf(block, ir, fetchdat, op_32, op_pc, 0x66);
}
static uint32_t
ropPSHUFHW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pshuf(block, ir, fetchdat, op_32, op_pc, 0xf3);
}
static uint32_t
ropPSHUFLW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pshuf(block, ir, fetchdat, op_32, op_pc, 0xf2);
}

/*66 0F 71/72/73 /r ib: a register operand only; 71 and 72 take /2 (SRL), /4
  (SRA), /6 (SLL), 73 /2 PSRLQ, /3 PSRLDQ, /6 PSLLQ, /7 PSLLDQ. The rest, and
  any memory form, is the handler's #UD (before its SSE2_ENTER)*/
static uint32_t
ropPSxx_x_imm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    static const uint8_t valid[3] = { 0x54, 0x54, 0xcc }; /*bits /0-/7*/
    const int            sub      = (fetchdat >> 3) & 7;
    const int            rm       = fetchdat & 7;
    int                  v;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1) || ((fetchdat & 0xc0) != 0xc0) || !(valid[opcode - 0x71] & (1 << sub)))
        return 0;
    v = sse_read_imm8(fetchdat, op_32, op_pc);
    if (v < 0)
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, IREG_XMM(rm), IREG_XMM(rm), IREG_XMM(rm), SSE_INT_IMM(opcode, 0x66, SSE_INT_SHIMM, v) | SSE_INT_IB | SSE_INT_SUB(sub));

    return sse_end_imm8(block, op_pc);
}

/*MOVMSKPS (0F 50), MOVMSKPD (66 0F 50), PMOVMSKB (66 0F D7) r32, xmm: a
  register only (the memory form's #UD is the handler's, after its entry)*/
static uint32_t
rop_movmsk(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_pc, int prefix, int feat)
{
    if (!sse_feat(feat) || !(codegen_sse_jit & 1) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, IREG_32((fetchdat >> 3) & 7), IREG_32((fetchdat >> 3) & 7), IREG_XMM(fetchdat & 7), SSE_INT_IMM(opcode, prefix, SSE_INT_TOGPR, 0));

    return op_pc + 1;
}
static uint32_t
ropMOVMSKPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return rop_movmsk(block, ir, opcode, fetchdat, op_pc, 0, FEAT_SSE);
}
static uint32_t
ropMOVMSK_66(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return rop_movmsk(block, ir, opcode, fetchdat, op_pc, 0x66, FEAT_SSE2);
}

/*PINSRW xmm, r32/m16, imm8 (66 0F C4) and mm (0F C4); PEXTRW r32, xmm/mm,
  imm8 (66 0F C5 / 0F C5, a register only). The MMX ones take MMX's rules
  and a word index of imm & 3*/
static uint32_t
rop_pinsrw(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int xmm)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;
    int v;

    if (!sse_feat(xmm ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & (xmm ? 1 : 4)))
        return 0;
    v = sse_read_imm8(fetchdat, op_32, op_pc);
    if (v < 0)
        return 0;

    if (xmm)
        sse_enter(ir);
    else
        uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_32(fetchdat & 7);
    else {
        x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 0, 0, 2);

        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(seg), IREG_eaaddr);
        uop_MOVZX(ir, IREG_temp0, IREG_temp0_W);
        src = IREG_temp0;
    }
    if (xmm)
        uop_SSE_INT(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src, SSE_INT_IMM(0xc4, 0x66, SSE_INT_INS, v & 7) | SSE_INT_IB);
    else
        uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, SSE_INT_IMM(0xc4, 0x66, SSE_INT_INS, v & 3) | SSE_INT_IB);

    return sse_end_imm8(block, op_pc);
}
static uint32_t
ropPINSRW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pinsrw(block, ir, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropPINSRW_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pinsrw(block, ir, fetchdat, op_32, op_pc, 1);
}

static uint32_t
rop_pextrw(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int xmm)
{
    const int dest = IREG_32((fetchdat >> 3) & 7);
    int       v;

    if (!sse_feat(xmm ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & (xmm ? 1 : 4)) || ((fetchdat & 0xc0) != 0xc0))
        return 0;
    v = sse_read_imm8(fetchdat, op_32, op_pc);
    if (v < 0)
        return 0;

    if (xmm)
        sse_enter(ir);
    else
        uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, dest, dest, xmm ? IREG_XMM(fetchdat & 7) : IREG_MM(fetchdat & 7),
                SSE_INT_IMM(0xc5, 0x66, SSE_INT_TOGPR, v & (xmm ? 7 : 3)) | SSE_INT_IB);

    return sse_end_imm8(block, op_pc);
}
static uint32_t
ropPEXTRW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pextrw(block, ir, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropPEXTRW_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_pextrw(block, ir, fetchdat, op_32, op_pc, 1);
}

/* ---------------------------------------------------------------- on MMX registers */

/*SSE's MMX-register instructions (MMX's rules: SSE_MMX_ENTER is SSE present,
  then MMX_ENTER, which uop_MMX_ENTER is): PMINUB (0F DA), PMAXUB (DE),
  PAVGB (E0), PAVGW (E3), PMULHUW (E4), PMINSW (EA), PMAXSW (EE), PSADBW
  (F6); and SSE2's PADDQ (D4), PSUBQ (FB), PMULUDQ (F4) mm. Each the host's
  66 0F form on the low 64 bits (the high ones are ignored)*/
static uint32_t
ropSSE_MMX_OP(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int feat     = ((opcode == 0xd4) || (opcode == 0xfb) || (opcode == 0xf4)) ? FEAT_SSE2 : FEAT_SSE;
    int       dest_reg = (fetchdat >> 3) & 7;
    int       src;

    if (!sse_feat(feat) || !(codegen_sse_jit & 4))
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_mmx_src(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, SSE_INT_IMM(opcode, 0x66, SSE_INT_BIN, 0));

    return op_pc + 1;
}

/*PSHUFW mm, mm/m64, imm8 (0F 70): the host's PSHUFLW on the low four words*/
static uint32_t
ropPSHUFW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;
    int v;

    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 4))
        return 0;
    v = sse_read_imm8(fetchdat, op_32, op_pc);
    if (v < 0)
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_mmx_src(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, SSE_INT_IMM(0x70, 0xf2, SSE_INT_UN, v) | SSE_INT_IB);

    return sse_end_imm8(block, op_pc);
}

/*PMOVMSKB r32, mm (0F D7): a register only; the low eight bytes' signs*/
static uint32_t
ropPMOVMSKB(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 4) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, IREG_32((fetchdat >> 3) & 7), IREG_32((fetchdat >> 3) & 7), IREG_MM(fetchdat & 7),
                SSE_INT_IMM(0xd7, 0x66, SSE_INT_TOGPR, 0) | SSE_INT_MASK8);

    return op_pc + 1;
}

/* ---------------------------------------------------------------- arithmetic under MXCSR */

/*Packed and scalar, single and double: SQRT (51), ADD (58), MUL (59), SUB
  (5C), MIN (5D), DIV (5E), MAX (5F), CMP (C2, the predicate in its imm8):
  the interpreter's sse_arith/sse_cmp/sse2_arith/sse2_cmp with the host's
  instruction (UOP_SSE_MATH). The packed memory operand is m128 aligned, the
  scalar one m32 or m64. Built only while every MXCSR exception is masked;
  otherwise, and for RCPxS/RSQRTxS (Beige's approximations are not the
  host's), the handler*/
static uint32_t
rop_math(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int prefix)
{
    const int feat     = ((prefix == 0x66) || (prefix == 0xf2)) ? FEAT_SSE2 : FEAT_SSE;
    int       dest_reg = (fetchdat >> 3) & 7;
    int       src;
    uint32_t  imm = opcode | (prefix << 16);

    if (!sse_feat(feat) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80))
        return 0;
    if (opcode == 0xc2) {
        const int v = sse_read_imm8(fetchdat, op_32, op_pc);

        if (v < 0)
            return 0;
        imm |= (v & 7) << 8;
    }

    sse_enter(ir);
    codegen_sse_math_class(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if (prefix == 0xf3)
        src = sse_src32(block, ir, fetchdat, op_32, &op_pc);
    else if (prefix == 0xf2)
        src = sse_src64(block, ir, fetchdat, op_32, &op_pc);
    else
        src = sse_src128(block, ir, fetchdat, op_32, &op_pc, 1);
    uop_SSE_MATH(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src, imm);

    return (opcode == 0xc2) ? sse_end_imm8(block, op_pc) : (op_pc + 1);
}

static uint32_t
ropMATH_PS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_math(block, ir, opcode, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropMATH_PD(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_math(block, ir, opcode, fetchdat, op_32, op_pc, 0x66);
}
static uint32_t
ropMATH_SS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_math(block, ir, opcode, fetchdat, op_32, op_pc, 0xf3);
}
static uint32_t
ropMATH_SD(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_math(block, ir, opcode, fetchdat, op_32, op_pc, 0xf2);
}

/* ---------------------------------------------------------------- conversions and COMIS */

/*The conversions, under MXCSR as the arithmetic (rop_math's rules): xmm to
  xmm with the host's instruction of the same encoding (the scalar ones keep
  the rest of the destination); r/m32 to xmm (CVTSI2SS/SD); xmm/m32 or m64 to
  r32 (CVT(T)SS2SI, CVT(T)SD2SI). src: 128 aligned, 64, 32 or a GPR source*/
#    define CVT_SRC128 0
#    define CVT_SRC64  1
#    define CVT_SRC32  2
#    define CVT_SRCGPR 3

static uint32_t
rop_cvt(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int prefix, int feat, int srckind, int togpr)
{
    const int reg = (fetchdat >> 3) & 7;
    int       src;

    if (!sse_feat(feat) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80))
        return 0;

    sse_enter(ir);
    codegen_sse_math_class(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (srckind) {
        case CVT_SRC128:
            src = sse_src128(block, ir, fetchdat, op_32, &op_pc, 1);
            break;
        case CVT_SRC64:
            src = sse_src64(block, ir, fetchdat, op_32, &op_pc);
            break;
        case CVT_SRC32:
            src = sse_src32(block, ir, fetchdat, op_32, &op_pc);
            break;
        default:
            if ((fetchdat & 0xc0) == 0xc0)
                src = IREG_32(fetchdat & 7);
            else {
                x86seg *seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 0, 0, 4);

                uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(seg), IREG_eaaddr);
                src = IREG_temp0;
            }
            break;
    }
    if (togpr)
        uop_SSE_MATH(ir, IREG_32(reg), src, src, SSE_MATH_IMM(opcode, prefix, SSE_MATH_TOGPR));
    else
        uop_SSE_MATH(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_MATH_IMM(opcode, prefix, SSE_MATH_BIN));

    return op_pc + 1;
}

#    define ROP_CVT(name, prefix, feat, srckind, togpr)                                                                    \
        static uint32_t name(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32,           \
                             uint32_t op_pc)                                                                                   \
        {                                                                                                                     \
            return rop_cvt(block, ir, opcode, fetchdat, op_32, op_pc, prefix, feat, srckind, togpr);                          \
        }
ROP_CVT(ropCVTSI2SS, 0xf3, FEAT_SSE, CVT_SRCGPR, 0)
ROP_CVT(ropCVTSS2SI, 0xf3, FEAT_SSE, CVT_SRC32, 1)
ROP_CVT(ropCVTSI2SD, 0xf2, FEAT_SSE2, CVT_SRCGPR, 0)
ROP_CVT(ropCVTSD2SI, 0xf2, FEAT_SSE2, CVT_SRC64, 1)
ROP_CVT(ropCVTPS2PD, 0, FEAT_SSE2, CVT_SRC64, 0)       /*0F 5A*/
ROP_CVT(ropCVTDQ2PS, 0, FEAT_SSE2, CVT_SRC128, 0)      /*0F 5B*/
ROP_CVT(ropCVTSS2SD, 0xf3, FEAT_SSE2, CVT_SRC32, 0)    /*F3 0F 5A*/
ROP_CVT(ropCVTTPS2DQ, 0xf3, FEAT_SSE2, CVT_SRC128, 0)  /*F3 0F 5B*/
ROP_CVT(ropCVTDQ2PD, 0xf3, FEAT_SSE2, CVT_SRC64, 0)    /*F3 0F E6*/
ROP_CVT(ropCVTSD2SS, 0xf2, FEAT_SSE2, CVT_SRC64, 0)    /*F2 0F 5A*/
ROP_CVT(ropCVTPD2DQ, 0xf2, FEAT_SSE2, CVT_SRC128, 0)   /*F2 0F E6*/
ROP_CVT(ropCVT_66_128, 0x66, FEAT_SSE2, CVT_SRC128, 0) /*66 0F 5A CVTPD2PS, 5B CVTPS2DQ, E6 CVTTPD2DQ*/

/*The ones on MMX registers: CVTPI2PS (0F 2A) and CVTPI2PD (66 0F 2A) xmm,
  mm/m64; CVT(T)PS2PI (0F 2D/2C) mm, xmm/m64 and CVT(T)PD2PI (66 0F 2D/2C) mm,
  xmm/m128 (aligned). Their handlers take a pending x87 exception before the
  operand and make the MMX transition after it: CVTPI2Px from a register
  only, CVT(T)Px2PI always (after the conversion, which raises nothing here:
  every exception is masked). With a register operand uop_MMX_ENTER does both
  at once, which is the same; with memory the pending check comes first, the
  read next and the transition (CVT(T)Px2PI) last, so a read that faults
  leaves the FPU as the handler leaves it. A softfloat FPU's are interpreted,
  as every SSE form on MMX registers is there (codegen_sse_mmx_ops): its MMX
  registers are the x87's own, whose sign and exponent a write sets too*/
static void
sse_mmx_pending(ir_data_t *ir)
{
    if (codegen_mmx_entered) /*checked when the block entered MMX*/
        return;
    codegen_fp_pending_check(ir);
}

static uint32_t
rop_cvt_mmx(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int dbl)
{
    const int reg = (fetchdat >> 3) & 7;
    const int rm  = fetchdat & 7;
    const int mem = (fetchdat & 0xc0) != 0xc0;
    int       src;

    if (fpu_softfloat || !sse_feat(dbl ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80))
        return 0;

    sse_enter(ir);
    codegen_sse_math_class(ir);
    if (!mem)
        uop_MMX_ENTER(ir);
    else
        sse_mmx_pending(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if (opcode == 0x2a) {
        src = mem ? sse_src64(block, ir, fetchdat, op_32, &op_pc) : IREG_MM(rm);
        if (dbl) /*CVTPI2PD: the two integers widened, exact (CVTDQ2PD)*/
            uop_SSE_MATH(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_MATH_IMM(0xe6, 0xf3, SSE_MATH_BIN));
        else
            uop_SSE_MATH(ir, IREG_XMM(reg), IREG_XMM(reg), src, SSE_MATH_IMM(0x5b, 0, SSE_MATH_PI2PS));
        return op_pc + 1;
    }
    src = dbl ? sse_src128(block, ir, fetchdat, op_32, &op_pc, 1) : sse_src64(block, ir, fetchdat, op_32, &op_pc);
    if (mem)
        uop_MMX_ENTER(ir); /*its pending check again: nothing can have set one since*/
    if (dbl) /*CVT(T)PD2PI: CVTPD2DQ (F2 E6) / CVTTPD2DQ (66 E6), the result in the low quadword*/
        uop_SSE_MATH(ir, IREG_MM(reg), IREG_MM(reg), src, SSE_MATH_IMM(0xe6, (opcode == 0x2c) ? 0x66 : 0xf2, SSE_MATH_BIN));
    else /*CVT(T)PS2PI: CVTPS2DQ (66 5B) / CVTTPS2DQ (F3 5B) of the low quadword*/
        uop_SSE_MATH(ir, IREG_MM(reg), IREG_MM(reg), src, SSE_MATH_IMM(0x5b, (opcode == 0x2c) ? 0xf3 : 0x66, SSE_MATH_PS2PI));

    return op_pc + 1;
}
static uint32_t
ropCVT_MMX_PS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_cvt_mmx(block, ir, opcode, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropCVT_MMX_PD(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_cvt_mmx(block, ir, opcode, fetchdat, op_32, op_pc, 1);
}

/*COMISS/UCOMISS (0F 2F/2E, xmm/m32) and COMISD/UCOMISD (66 0F 2F/2E, xmm/m64):
  sse_comis -- unordered ZF PF CF, less CF, equal ZF; OF SF AF cleared; the
  MXCSR flags as the arithmetic's. The host's own compare gives the three*/
static uint32_t
rop_comis(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int dbl)
{
    const int reg = (fetchdat >> 3) & 7;
    int       src;

    if (!sse_feat(dbl ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80))
        return 0;

    sse_enter(ir);
    codegen_sse_math_class(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = dbl ? sse_src64(block, ir, fetchdat, op_32, &op_pc) : sse_src32(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_MATH(ir, IREG_temp1, IREG_XMM(reg), src, SSE_MATH_IMM(opcode, dbl ? 0x66 : 0, SSE_MATH_COMIS));
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~(Z_FLAG | P_FLAG | C_FLAG | V_FLAG | N_FLAG | A_FLAG));
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp1_W);

    return op_pc + 1;
}
static uint32_t
ropCOMISS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_comis(block, ir, opcode, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropCOMISD(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_comis(block, ir, opcode, fetchdat, op_32, op_pc, 1);
}

/* ---------------------------------------------------------------- the approximations */

/*Whether the host has DAZ (MXCSR_MASK bit 6), which the approximations' host
  sequence needs; read once with FXSAVE*/
static int codegen_host_daz = -1;

static int
host_has_daz(void)
{
    if (codegen_host_daz < 0) {
        uint8_t  img[512] __attribute__((aligned(16)));
        uint32_t mask;

        memset(img, 0, sizeof(img));
        __asm__ volatile("fxsave %0" : "=m"(img));
        memcpy(&mask, img + 28, 4);
        if (!mask)
            mask = 0xffbf; /*an MXCSR_MASK of 0 means the default, no DAZ*/
        codegen_host_daz = !!(mask & 0x40);
    }
    return codegen_host_daz;
}

/*RCPPS/RSQRTPS (0F 53/52, m128 aligned) and RCPSS/RSQRTSS (F3 0F 53/52, m32):
  Beige's approximations (sse_rcp, sse_rsqrt), bit for bit, on the host
  (UOP_SSE_MATH's RCP/RSQRT); no MXCSR flags. Built under rop_math's rules*/
static uint32_t
rop_approx(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int scalar)
{
    const int dest_reg = (fetchdat >> 3) & 7;
    int       src;

    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80) || !host_has_daz())
        return 0;

    sse_enter(ir);
    codegen_sse_math_class(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = scalar ? sse_src32(block, ir, fetchdat, op_32, &op_pc) : sse_src128(block, ir, fetchdat, op_32, &op_pc, 1);
    uop_SSE_MATH(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src,
                 SSE_MATH_IMM(opcode, scalar ? 0xf3 : 0, (opcode == 0x52) ? SSE_MATH_RSQRT : SSE_MATH_RCP));

    return op_pc + 1;
}
static uint32_t
ropAPPROX_PS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_approx(block, ir, opcode, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropAPPROX_SS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_approx(block, ir, opcode, fetchdat, op_32, op_pc, 1);
}

/* ---------------------------------------------------------------- non-temporal and masked stores */

/*MOVNTQ m64, mm (0F E7): memory only, MMX's rules*/
static uint32_t
ropMOVNTQ(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *seg;

    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 4) || ((fetchdat & 0xc0) == 0xc0))
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 8);
    uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_MM((fetchdat >> 3) & 7));

    return op_pc + 1;
}

/*MOVNTI m32, r32 (0F C3): memory only; SSE2 present, none of SSE's state
  checks (sse2_MOVNTI)*/
static uint32_t
ropMOVNTI(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *seg;

    if (!sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 1) || ((fetchdat & 0xc0) == 0xc0))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 4);
    uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_32((fetchdat >> 3) & 7));

    return op_pc + 1;
}

/*MASKMOVQ mm1, mm2 (0F F7) and MASKMOVDQU xmm1, xmm2 (66 0F F7): the bytes
  of the first whose byte in the second has its top bit set go to
  DS:(E)DI (a segment prefix applies), as sse_MASKMOVQ / sse2_MASKMOVDQU do
  it (the checks over the bytes from the first stored to the last, then a
  byte at a time). The registers are in cpu_state (the call is a barrier).
  arg: reg | rm << 3 | a32 << 6 | xmm << 7 | segment index << 8; 1 when it
  faulted*/
/*The segment by its index (ES CS SS DS FS GS), in the running processor's state*/
static x86seg *
sse_seg(int i)
{
    switch (i) {
        case 0:
            return &cpu_state.seg_es;
        case 1:
            return &cpu_state.seg_cs;
        case 2:
            return &cpu_state.seg_ss;
        case 4:
            return &cpu_state.seg_fs;
        case 5:
            return &cpu_state.seg_gs;
        default:
            return &cpu_state.seg_ds;
    }
}

static int
codegen_sse_maskmov(uint32_t arg)
{
    const int reg  = arg & 7;
    const int rm   = (arg >> 3) & 7;
    const int a32  = (arg >> 6) & 1;
    const int xmm  = (arg >> 7) & 1;
    const int n    = xmm ? 16 : 8;
    x86seg   *seg;
    uint8_t   data[16];
    uint8_t   mask[16];
    uint32_t  addr = a32 ? EDI : DI;
    int       lo   = -1;
    int       hi   = -1;

    seg = sse_seg((arg >> 8) & 7);
    cpu_state.ea_seg = seg;
    if (xmm) {
        memcpy(data, cpu_sse.xmm[reg].b, 16);
        memcpy(mask, cpu_sse.xmm[rm].b, 16);
    } else {
        memcpy(data, &cpu_state.MM[reg].q, 8);
        memcpy(mask, &cpu_state.MM[rm].q, 8);
    }
    for (int i = 0; i < n; i++) {
        if (mask[i] & 0x80) {
            if (lo < 0)
                lo = i;
            hi = i;
        }
    }
    if (lo >= 0) {
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE_COMMON(cpu_state.ea_seg, addr + lo, addr + hi);
        for (int i = lo; i <= hi; i++) {
            if (mask[i] & 0x80) {
                writememb(cpu_state.ea_seg->base, (a32 ? (addr + i) : ((addr + i) & 0xffff)), data[i]);
                if (cpu_state.abrt)
                    return 1;
            }
        }
    }
    return 0;
}

static int
sse_seg_index(const x86seg *seg)
{
    for (int i = 0; i < 6; i++) {
        if (seg == sse_seg(i))
            return i;
    }
    return 3;
}

static uint32_t
rop_maskmov(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int xmm)
{
    uint32_t arg;

    if (!sse_feat(xmm ? FEAT_SSE2 : FEAT_SSE) || !(codegen_sse_jit & (xmm ? 1 : 4)) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    if (xmm)
        sse_enter(ir);
    else
        uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    arg = ((fetchdat >> 3) & 7) | ((fetchdat & 7) << 3) | ((op_32 & 0x200) ? 0x40 : 0) | (xmm ? 0x80 : 0) | (sse_seg_index(op_ea_seg) << 8);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_LOAD_FUNC_ARG_IMM(ir, 0, arg);
    uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_sse_maskmov);
    codegen_exit_on_one(ir, IREG_temp0);

    return op_pc + 1;
}
static uint32_t
ropMASKMOVQ(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_maskmov(block, ir, fetchdat, op_32, op_pc, 0);
}
static uint32_t
ropMASKMOVDQU(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_maskmov(block, ir, fetchdat, op_32, op_pc, 1);
}

/*MOVQ2DQ xmm, mm (F3 0F D6) and MOVDQ2Q mm, xmm (F2 0F D6): registers only;
  SSE2's entry, a pending x87 exception, then the MMX transition (sse2_MOVQ2DQ)*/
static uint32_t
rop_movq2dq(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, int to_xmm)
{
    const int reg = (fetchdat >> 3) & 7;
    const int rm  = fetchdat & 7;

    if (fpu_softfloat || !sse_feat(FEAT_SSE2) || !(codegen_sse_jit & 4) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    sse_enter(ir);
    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if (to_xmm)
        uop_SSE_INT(ir, IREG_XMM(reg), IREG_MM(rm), IREG_MM(rm), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));
    else
        uop_SSE_INT(ir, IREG_MM(reg), IREG_XMM(rm), IREG_XMM(rm), SSE_INT_IMM(0x7e, 0xf3, SSE_INT_UN, 0));

    return op_pc + 1;
}
static uint32_t
ropMOVQ2DQ(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return rop_movq2dq(block, ir, fetchdat, op_pc, 1);
}
static uint32_t
ropMOVDQ2Q(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    return rop_movq2dq(block, ir, fetchdat, op_pc, 0);
}

/* ---------------------------------------------------------------- 0F AE and PREFETCH */

/*LDMXCSR: a reserved bit set is #GP(0) (MXCSR_RESERVED, x86_ops_sse.h: 31-16
  and 6); 1 when it raised it*/
static int
codegen_sse_ldmxcsr(uint32_t v)
{
    if (v & 0xffff0040) {
        x86gpf(NULL, 0);
        return 1;
    }
    cpu_sse.mxcsr = v;
    return 0;
}

static uint32_t
codegen_sse_get_mxcsr(void)
{
    return cpu_sse.mxcsr;
}

/*CLFLUSH m8 (0F AE /7, the Pentium 4): sse2_0fae's -- a byte load's checks,
  an execute-only segment allowed, and the page walk that sets A; 1 when it
  faulted. cpu_state.ea_seg and eaaddr are set by the block*/
static int
codegen_sse_clflush(void)
{
    x86seg *seg = cpu_state.ea_seg;

    SEG_CHECK_READ(seg);
    if ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && ((seg->access & 10) == 8)) {
        if ((cpu_state.eaaddr < seg->limit_low) || (cpu_state.eaaddr > seg->limit_high)) {
            SEG_LIMIT_FAULT(seg);
            return 1;
        }
    } else {
        CHECK_READ(seg, cpu_state.eaaddr, cpu_state.eaaddr);
    }
    if (cr0 & 0x80000000) {
        mmutranslatereal(seg->base + cpu_state.eaaddr, 0);
        if (cpu_state.abrt)
            return 1;
    }
    return 0;
}

extern int dynarec_fxsave_fxrstor(uint32_t arg); /*386_dynarec_ops.c*/

/*0F AE: FXSAVE and FXRSTOR (/0, /1 memory: the address computed here, the
  handler's body -- x87, MMX and SSE state together -- through
  dynarec_fxsave_fxrstor; FXRSTOR ends the block, as its handler does);
  SFENCE (/7 register; no checks at all on the Pentium III), LFENCE and
  MFENCE (/5, /6 registers, the Pentium 4) are nothing to do; LDMXCSR (/2) and
  STMXCSR (/3) m32 after SSE_ENTER; CLFLUSH (/7 memory, the Pentium 4). The
  rest is the handler's #UD*/
static uint32_t
rop0FAE(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int sub = (fetchdat >> 3) & 7;
    const int p4  = cpu_has_feature(CPU_FEATURE_SSE2);
    x86seg   *seg;

    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 1))
        return 0;

    if ((fetchdat & 0xc0) == 0xc0) {
        if ((sub == 7) || (p4 && ((sub == 5) || (sub == 6)))) {
            codegen_mark_code_present(block, cs + op_pc, 1);
            return op_pc + 1;
        }
        return 0;
    }

    switch (sub) {
        case 0:
        case 1:
            codegen_mark_code_present(block, cs + op_pc, 1);
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
            seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
            uop_MOV_PTR(ir, IREG_ea_seg, (void *) seg);
            uop_LOAD_FUNC_ARG_IMM(ir, 0, (fetchdat & 0xff) | (op_32 << 8));
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, dynarec_fxsave_fxrstor);
            codegen_exit_on_one(ir, IREG_temp0);
            /*As after an interpreted 0F instruction (codegen.c): nothing the
              block took as entered or known holds*/
            codegen_fpu_entered     = 0;
            codegen_mmx_entered     = 0;
            codegen_sse_entered     = 0;
            codegen_fpu_class_dirty = 1;
            codegen_sse_class_dirty = 1;
            codegen_fpu_tag_valid   = 0;
            codegen_fpu_tag_empty   = 0;
            codegen_fpu_sf_reset();
            if (sub == 1) /*TOP, the tags and MMX mode loaded*/
                CPU_BLOCK_END();
            return op_pc + 1;

        case 2: /*LDMXCSR: the block's next SSE arithmetic checks MXCSR again*/
            sse_enter(ir);
            codegen_mark_code_present(block, cs + op_pc, 1);
            seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 0, 0, 4);
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(seg), IREG_eaaddr);
            uop_LOAD_FUNC_ARG_REG(ir, 0, IREG_temp0);
            uop_CALL_FUNC_RESULT(ir, IREG_temp1, codegen_sse_ldmxcsr);
            codegen_exit_on_one(ir, IREG_temp1);
            codegen_sse_class_dirty = 1;
            return op_pc + 1;

        case 3: /*STMXCSR: the call (a barrier) puts the run's flags in first*/
            sse_enter(ir);
            codegen_mark_code_present(block, cs + op_pc, 1);
            seg = sse_mem(block, ir, fetchdat, op_32, &op_pc, 1, 0, 4);
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_sse_get_mxcsr);
            uop_MEM_STORE_REG(ir, ireg_seg_base(seg), IREG_eaaddr, IREG_temp0);
            return op_pc + 1;

        case 7: /*CLFLUSH*/
            if (!p4)
                return 0;
            codegen_mark_code_present(block, cs + op_pc, 1);
            uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
            seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
            uop_MOV_PTR(ir, IREG_ea_seg, (void *) seg);
            uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_sse_clflush);
            codegen_exit_on_one(ir, IREG_temp0);
            return op_pc + 1;

        default:
            return 0;
    }
}

/*0F 18, PREFETCHh (a hint NOP of the P6 on, opHINT_NOP): its address is
  decoded, nothing accessed*/
static uint32_t
ropPREFETCHh(codeblock_t *block, UNUSED(ir_data_t *ir), UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int len = 1 + sse_ea_len(fetchdat, op_32);

    if (!sse_feat(FEAT_SSE) || !(codegen_sse_jit & 1))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, len);
    return op_pc + len;
}

/*Beige (Phase 1e): 0F 19-1F, the hint NOPs (NOPL; opHINT_NOP on the P6 on):
  the address decoded, nothing accessed, a register form too. Only where the
  processor's own table has them*/
static uint32_t
ropHINT_NOP(codeblock_t *block, UNUSED(ir_data_t *ir), uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    const int len = 1 + sse_ea_len(fetchdat, op_32);

    if (!codegen_0f_op_valid(opcode, op_32))
        return 0;

    codegen_mark_code_present(block, cs + op_pc, len);
    return op_pc + len;
}

/* ---------------------------------------------------------------- tables */

static void
set(RecompOpFn *table, int opcode, RecompOpFn fn)
{
    /*Both operand sizes: none of these instructions has another form for it*/
    if (!table[opcode])
        table[opcode] = fn;
    if (!table[opcode | 0x100])
        table[opcode | 0x100] = fn;
}

/*The 0F opcodes whose compiled form is one of SSE's on MMX registers: with
  the softfloat FPU they stay interpreted, where MMX's own are compiled
  (codegen_mmx_sf_form)*/
uint8_t codegen_sse_mmx_ops[256];

static void
set_0f(int opcode, RecompOpFn fn, int mmx)
{
    if (mmx)
        codegen_sse_mmx_ops[opcode] = 1;
    set(recomp_opcodes_0f, opcode, fn);
    if (!mmx) /*the no-MMX table (a softfloat FPU) keeps MMX registers interpreted*/
        set(recomp_opcodes_0f_no_mmx, opcode, fn);
}

void
codegen_sse_tables_init(void)
{
    static const uint8_t math[]  = { 0x51, 0x58, 0x59, 0x5c, 0x5d, 0x5e, 0x5f, 0xc2 };
    static const uint8_t bin66[] = {
        0x14, 0x15, 0x54, 0x55, 0x56, 0x57, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d,
        0x74, 0x75, 0x76, 0xc6, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf, 0xe0, 0xe1,
        0xe2, 0xe3, 0xe4, 0xe5, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf8,
        0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe
    };
    static const uint8_t mmx_ops[] = { 0xda, 0xde, 0xe0, 0xe3, 0xe4, 0xea, 0xee, 0xf6, 0xd4, 0xfb, 0xf4 };

    /*0F: the Pentium III's, and the Pentium 4's MMX-register additions*/
    set_0f(0x10, ropMOVUPS_load, 0);
    set_0f(0x11, ropMOVUPS_store, 0);
    set_0f(0x12, ropMOVLPS_load, 0);
    set_0f(0x13, ropMOVLPS_store, 0);
    set_0f(0x14, ropSSE_BIN, 0);
    set_0f(0x15, ropSSE_BIN, 0);
    set_0f(0x16, ropMOVHPS_load, 0);
    set_0f(0x17, ropMOVHPS_store, 0);
    set_0f(0x28, ropMOVAPS_load, 0);
    set_0f(0x29, ropMOVAPS_store, 0);
    set_0f(0x2b, ropMOVNTPS, 0);
    set_0f(0x50, ropMOVMSKPS, 0);
    for (int i = 0x54; i <= 0x57; i++)
        set_0f(i, ropSSE_BIN, 0);
    set_0f(0xc6, ropSSE_BIN, 0);
    for (unsigned i = 0; i < sizeof(math); i++)
        set_0f(math[i], ropMATH_PS, 0);
    set_0f(0x70, ropPSHUFW, 1);
    set_0f(0xc4, ropPINSRW, 1);
    set_0f(0xc5, ropPEXTRW, 1);
    set_0f(0xd7, ropPMOVMSKB, 1);
    for (unsigned i = 0; i < sizeof(mmx_ops); i++)
        set_0f(mmx_ops[i], ropSSE_MMX_OP, 1);

    /*F3 0F: the scalar singles, and SSE2's MOVQ/MOVDQU/PSHUFHW*/
    set(recomp_opcodes_0f_f3, 0x10, ropMOVSS_load);
    set(recomp_opcodes_0f_f3, 0x11, ropMOVSS_store);
    for (unsigned i = 0; i < sizeof(math); i++)
        set(recomp_opcodes_0f_f3, math[i], ropMATH_SS);
    set(recomp_opcodes_0f_f3, 0x6f, ropMOVUPD_load);
    set(recomp_opcodes_0f_f3, 0x7f, ropMOVUPD_store);
    set(recomp_opcodes_0f_f3, 0x70, ropPSHUFHW);
    set(recomp_opcodes_0f_f3, 0x7e, ropMOVQ_x_xm);

    /*F2 0F: the scalar doubles and PSHUFLW*/
    set(recomp_opcodes_0f_f2, 0x10, ropMOVSD_load);
    set(recomp_opcodes_0f_f2, 0x11, ropMOVSD_store);
    for (unsigned i = 0; i < sizeof(math); i++)
        set(recomp_opcodes_0f_f2, math[i], ropMATH_SD);
    set(recomp_opcodes_0f_f2, 0x70, ropPSHUFLW);

    /*66 0F: the packed doubles and the 128-bit integers*/
    set(recomp_opcodes_0f_66, 0x10, ropMOVUPD_load);
    set(recomp_opcodes_0f_66, 0x11, ropMOVUPD_store);
    set(recomp_opcodes_0f_66, 0x12, ropMOVLPD_load);
    set(recomp_opcodes_0f_66, 0x13, ropMOVLPD_store);
    set(recomp_opcodes_0f_66, 0x16, ropMOVHPD_load);
    set(recomp_opcodes_0f_66, 0x17, ropMOVHPD_store);
    set(recomp_opcodes_0f_66, 0x28, ropMOVAPD_load);
    set(recomp_opcodes_0f_66, 0x29, ropMOVAPD_store);
    set(recomp_opcodes_0f_66, 0x2b, ropMOVNTPD);
    set(recomp_opcodes_0f_66, 0x50, ropMOVMSK_66);
    for (unsigned i = 0; i < sizeof(math); i++)
        set(recomp_opcodes_0f_66, math[i], ropMATH_PD);
    for (unsigned i = 0; i < sizeof(bin66); i++)
        set(recomp_opcodes_0f_66, bin66[i], ropSSE2_BIN);
    set(recomp_opcodes_0f_66, 0x6e, ropMOVD_x_rm);
    set(recomp_opcodes_0f_66, 0x6f, ropMOVAPD_load);
    set(recomp_opcodes_0f_66, 0x70, ropPSHUFD);
    set(recomp_opcodes_0f_66, 0x71, ropPSxx_x_imm);
    set(recomp_opcodes_0f_66, 0x72, ropPSxx_x_imm);
    set(recomp_opcodes_0f_66, 0x73, ropPSxx_x_imm);
    set(recomp_opcodes_0f_66, 0x7e, ropMOVD_rm_x);
    set(recomp_opcodes_0f_66, 0x7f, ropMOVAPD_store);
    set(recomp_opcodes_0f_66, 0xc4, ropPINSRW_x);
    set(recomp_opcodes_0f_66, 0xc5, ropPEXTRW_x);
    set(recomp_opcodes_0f_66, 0xd6, ropMOVQ_xm_x);
    set(recomp_opcodes_0f_66, 0xd7, ropMOVMSK_66);
    set(recomp_opcodes_0f_66, 0xe7, ropMOVNTPD);

    /*The conversions and COMIS*/
    set_0f(0x2a, ropCVT_MMX_PS, 1);
    set_0f(0x2c, ropCVT_MMX_PS, 1);
    set_0f(0x2d, ropCVT_MMX_PS, 1);
    set_0f(0x2e, ropCOMISS, 0);
    set_0f(0x2f, ropCOMISS, 0);
    set_0f(0x5a, ropCVTPS2PD, 0);
    set_0f(0x5b, ropCVTDQ2PS, 0);
    set(recomp_opcodes_0f_f3, 0x2a, ropCVTSI2SS);
    set(recomp_opcodes_0f_f3, 0x2c, ropCVTSS2SI);
    set(recomp_opcodes_0f_f3, 0x2d, ropCVTSS2SI);
    set(recomp_opcodes_0f_f3, 0x5a, ropCVTSS2SD);
    set(recomp_opcodes_0f_f3, 0x5b, ropCVTTPS2DQ);
    set(recomp_opcodes_0f_f3, 0xe6, ropCVTDQ2PD);
    set(recomp_opcodes_0f_f2, 0x2a, ropCVTSI2SD);
    set(recomp_opcodes_0f_f2, 0x2c, ropCVTSD2SI);
    set(recomp_opcodes_0f_f2, 0x2d, ropCVTSD2SI);
    set(recomp_opcodes_0f_f2, 0x5a, ropCVTSD2SS);
    set(recomp_opcodes_0f_f2, 0xe6, ropCVTPD2DQ);
    set(recomp_opcodes_0f_66, 0x2a, ropCVT_MMX_PD);
    set(recomp_opcodes_0f_66, 0x2c, ropCVT_MMX_PD);
    set(recomp_opcodes_0f_66, 0x2d, ropCVT_MMX_PD);
    set(recomp_opcodes_0f_66, 0x2e, ropCOMISD);
    set(recomp_opcodes_0f_66, 0x2f, ropCOMISD);
    set(recomp_opcodes_0f_66, 0x5a, ropCVT_66_128);
    set(recomp_opcodes_0f_66, 0x5b, ropCVT_66_128);
    set(recomp_opcodes_0f_66, 0xe6, ropCVT_66_128);

    /*The approximations, the masked and non-temporal stores, the MMX
      transfers, 0F AE and PREFETCH*/
    set_0f(0x52, ropAPPROX_PS, 0);
    set_0f(0x53, ropAPPROX_PS, 0);
    set(recomp_opcodes_0f_f3, 0x52, ropAPPROX_SS);
    set(recomp_opcodes_0f_f3, 0x53, ropAPPROX_SS);
    set_0f(0xe7, ropMOVNTQ, 1);
    set_0f(0xc3, ropMOVNTI, 0);
    set_0f(0xf7, ropMASKMOVQ, 1);
    set(recomp_opcodes_0f_66, 0xf7, ropMASKMOVDQU);
    set(recomp_opcodes_0f_f3, 0xd6, ropMOVQ2DQ);
    set(recomp_opcodes_0f_f2, 0xd6, ropMOVDQ2Q);
    set_0f(0xae, rop0FAE, 0);
    set_0f(0x18, ropPREFETCHh, 0);
    for (int op = 0x19; op <= 0x1f; op++)
        set_0f(op, ropHINT_NOP, 0);
}

#else
uint8_t codegen_sse_mmx_ops[256];

void
codegen_sse_tables_init(void)
{
}
#endif
