/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The recompiler's SSE instructions (the Pentium III's, x86-64
 *          hosts only): the XMM registers are 128-bit IR registers
 *          (IREG_XMM0-7, IREG_SIZE_DQ) held in host XMM registers. Each
 *          instruction here does what its interpreter handler in
 *          x86_ops_sse.h does, check for check, in the same order:
 *          SSE_ENTER's (#UD, #NM), the segment's, the 16-byte alignment's
 *          #GP(0), then the limit's. Anything not here is still called as
 *          the interpreter has it.
 */
#include <stdint.h>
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

#if defined __amd64__ || defined _M_X64

/*The interpreter's SSE_ENTER (x86_ops_sse.h): no SSE, CR0.EM or CR4.OSFXSR
  clear is #UD; CR0.TS is #NM. 1 when it raised one.*/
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
    if (!codegen_sse_entered) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        uop_CALL_FUNC_RESULT(ir, IREG_temp0, codegen_sse_enter);
        codegen_exit_on_one(ir, IREG_temp0);
    }
    codegen_sse_entered = 1;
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

/*SSE_GET128 into dest_reg (a 128-bit IR register) for a memory operand*/
static void
sse_load128(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc, int align, int dest_reg)
{
    x86seg *target_seg;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, op_pc, op_32, 0);
    codegen_check_seg_read(block, ir, target_seg);
    if (align)
        sse_check_align16(ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 15);
    uop_MEM_LOAD_REG(ir, dest_reg, ireg_seg_base(target_seg), IREG_eaaddr);
}

/*MOVUPS xmm, xmm/m128 (0F 10) and MOVAPS (0F 28): sse_mov_load*/
static uint32_t
rop_sse_mov_load(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int align)
{
    int dest_reg = (fetchdat >> 3) & 7;

    if (!cpu_has_feature(CPU_FEATURE_SSE))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        int src_reg = fetchdat & 7;

        if (src_reg != dest_reg)
            uop_MOV(ir, IREG_XMM(dest_reg), IREG_XMM(src_reg));
    } else
        sse_load128(block, ir, fetchdat, op_32, &op_pc, align, IREG_XMM(dest_reg));

    return op_pc + 1;
}

/*MOVUPS xmm/m128, xmm (0F 11) and MOVAPS (0F 29): sse_mov_store*/
static uint32_t
rop_sse_mov_store(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int align)
{
    int src_reg = (fetchdat >> 3) & 7;

    if (!cpu_has_feature(CPU_FEATURE_SSE))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        if (src_reg != dest_reg)
            uop_MOV(ir, IREG_XMM(dest_reg), IREG_XMM(src_reg));
    } else {
        x86seg *target_seg;

        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        if (align)
            sse_check_align16(ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 15);
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_XMM(src_reg));
    }

    return op_pc + 1;
}

uint32_t
ropMOVUPS_x_xm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_mov_load(block, ir, fetchdat, op_32, op_pc, 0);
}
uint32_t
ropMOVAPS_x_xm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_mov_load(block, ir, fetchdat, op_32, op_pc, 1);
}
uint32_t
ropMOVUPS_xm_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_mov_store(block, ir, fetchdat, op_32, op_pc, 0);
}
uint32_t
ropMOVAPS_xm_x(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_mov_store(block, ir, fetchdat, op_32, op_pc, 1);
}

/*XORPS xmm, xmm/m128 (0F 57): sse_logic's kind 3*/
uint32_t
ropXORPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;

    if (!cpu_has_feature(CPU_FEATURE_SSE))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_XMM(fetchdat & 7);
    else {
        sse_load128(block, ir, fetchdat, op_32, &op_pc, 1, IREG_temp0_DQ);
        src = IREG_temp0_DQ;
    }
    uop_XOR(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src);

    return op_pc + 1;
}

#endif
