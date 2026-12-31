#include <stdint.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/plat_unused.h>

#include "x86.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "x86_flags.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_backend.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"
#include "codegen_ops_shift.h"

/*
 * Emit flags_rebuild_zpna with compile-time skip optimization.
 * When codegen_flags_changed is set, the previous flags_op is known at
 * compile time.  For ROL/ROR/UNKNOWN, ZPNA is already materialized in
 * cpu_state.flags so the call can be elided entirely — zero extra uops.
 */
static inline void
emit_flags_rebuild_zpna(ir_data_t *ir)
{
    if (codegen_flags_changed) {
        switch (cpu_state.flags_op) {
            case FLAGS_ROL8:  case FLAGS_ROL16: case FLAGS_ROL32:
            case FLAGS_ROR8:  case FLAGS_ROR16: case FLAGS_ROR32:
            case FLAGS_UNKNOWN:
                /*Left out for this op: an unrolled copy after another
                  flags op would still leave it out*/
                codegen_flags_known_use(ir, 0);
                return;
            default:
                break;
        }
    }
    /*For the op this pass runs after, known or not*/
    call_flags_rebuild(ir, jit_flags_rebuild_zpna_op[cpu_state.flags_op]);
}

/*
 * A rotate on memory stores before its flags are set, so a faulting store
 * must find every flag of the previous instruction in cpu_state.flags:
 * a full rebuild, elided only when nothing is pending.
 */
static inline void
emit_flags_rebuild_mem(ir_data_t *ir)
{
    if (codegen_flags_changed && (cpu_state.flags_op == FLAGS_UNKNOWN)) {
        codegen_flags_known_use(ir, 0);
        return;
    }
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);
}

static uint32_t
shift_common_8(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL_IMM(ir, IREG_8(dest_reg), IREG_8(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR_IMM(ir, IREG_8(dest_reg), IREG_8(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SHL_IMM(ir, IREG_8(dest_reg), IREG_8(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SHR_IMM(ir, IREG_8(dest_reg), IREG_8(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SAR_IMM(ir, IREG_8(dest_reg), IREG_8(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL_IMM(ir, IREG_temp0_B, IREG_temp0_B, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_B);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR_IMM(ir, IREG_temp0_B, IREG_temp0_B, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_B);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL_IMM(ir, IREG_temp1_B, IREG_temp0_B, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            case 0x28: /*SHR*/
                uop_SHR_IMM(ir, IREG_temp1_B, IREG_temp0_B, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            case 0x38: /*SAR*/
                uop_SAR_IMM(ir, IREG_temp1_B, IREG_temp0_B, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}

static uint32_t
shift_common_16(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL_IMM(ir, IREG_16(dest_reg), IREG_16(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR_IMM(ir, IREG_16(dest_reg), IREG_16(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SHL_IMM(ir, IREG_16(dest_reg), IREG_16(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SHR_IMM(ir, IREG_16(dest_reg), IREG_16(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SAR_IMM(ir, IREG_16(dest_reg), IREG_16(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL_IMM(ir, IREG_temp0_W, IREG_temp0_W, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR_IMM(ir, IREG_temp0_W, IREG_temp0_W, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL_IMM(ir, IREG_temp1_W, IREG_temp0_W, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            case 0x28: /*SHR*/
                uop_SHR_IMM(ir, IREG_temp1_W, IREG_temp0_W, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            case 0x38: /*SAR*/
                uop_SAR_IMM(ir, IREG_temp1_W, IREG_temp0_W, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}
static uint32_t
shift_common_32(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL_IMM(ir, IREG_32(dest_reg), IREG_32(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR_IMM(ir, IREG_32(dest_reg), IREG_32(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHL_IMM(ir, IREG_32(dest_reg), IREG_32(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHR_IMM(ir, IREG_32(dest_reg), IREG_32(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SAR_IMM(ir, IREG_32(dest_reg), IREG_32(dest_reg), count);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL_IMM(ir, IREG_temp0, IREG_temp0, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR_IMM(ir, IREG_temp0, IREG_temp0, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL_IMM(ir, IREG_temp1, IREG_temp0, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x28: /*SHR*/
                uop_SHR_IMM(ir, IREG_temp1, IREG_temp0, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x38: /*SAR*/
                uop_SAR_IMM(ir, IREG_temp1, IREG_temp0, count);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op2, count);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}

static uint32_t
shift_common_variable_32(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count_reg)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL(ir, IREG_32(dest_reg), IREG_32(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR(ir, IREG_32(dest_reg), IREG_32(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHL(ir, IREG_32(dest_reg), IREG_32(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHR(ir, IREG_32(dest_reg), IREG_32(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SAR(ir, IREG_32(dest_reg), IREG_32(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL(ir, IREG_temp0, IREG_temp0, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR(ir, IREG_temp0, IREG_temp0, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL(ir, IREG_temp1, IREG_temp0, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x28: /*SHR*/
                uop_SHR(ir, IREG_temp1, IREG_temp0, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x38: /*SAR*/
                uop_SAR(ir, IREG_temp1, IREG_temp0, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}

/*RCL and RCR by 1 (D0/D1 /2 /3) where rcx_common() below is off
  (BEIGE_RCX_JIT=0, and hosts other than x86-64), the multi-word shift idiom.
  As the interpreter: the flags are rebuilt, then CF takes the bit shifted out and
  OF is CF XOR the result's top bit (RCL) or the result's top two bits XORed
  (RCR); the other flags keep their values. Worked zero-extended in 32-bit
  temporaries.*/
static uint32_t
rcx1_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int size)
{
    x86seg *target_seg = NULL;
    int     is_rcr     = fetchdat & 0x08;
    int     tmp_sz     = (size == 8) ? IREG_temp0_B : ((size == 16) ? IREG_temp0_W : IREG_temp0);
    int     dest       = fetchdat & 7;
    int     reg_sz     = (size == 8) ? IREG_8(dest) : ((size == 16) ? IREG_16(dest) : IREG_32(dest));

    codegen_mark_code_present(block, cs + op_pc, 1);
    if (!codegen_flags_rebuild_known(ir, 0))
        uop_CALL_FUNC(ir, jit_flags_rebuild);
    if ((fetchdat & 0xc0) == 0xc0) {
        if (size == 32)
            uop_MOV(ir, IREG_temp0, reg_sz);
        else
            uop_MOVZX(ir, IREG_temp0, reg_sz);
    } else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size / 8) - 1);
        if (size == 32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, (size == 8) ? IREG_temp3_B : IREG_temp3_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, (size == 8) ? IREG_temp3_B : IREG_temp3_W);
        }
    }

    /*The handler's CLOCK_CYCLES_ALWAYS(count) on a 486 or later*/
    if (is486)
        codegen_accumulate(ir, ACCREG_cycles, -1);

    uop_MOVZX(ir, IREG_temp1, IREG_flags);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, C_FLAG); /*the old CF, 0 or 1*/
    if (is_rcr) {
        uop_AND_IMM(ir, IREG_temp2, IREG_temp0, 1); /*the new CF*/
        uop_SHR_IMM(ir, IREG_temp0, IREG_temp0, 1);
        uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, size - 1);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp0, 1); /*OF: the top two bits differ*/
        uop_XOR(ir, IREG_temp3, IREG_temp3, IREG_temp0);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp3, size - 2);
    } else {
        uop_SHR_IMM(ir, IREG_temp2, IREG_temp0, size - 1); /*the new CF*/
        uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
        uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, 1);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp0, size - 1); /*OF: CF XOR the top bit*/
        uop_XOR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    }
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 1);

    if (target_seg)
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, tmp_sz);
    else
        uop_MOV(ir, reg_sz, tmp_sz);

    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 11); /*V_FLAG*/
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~(C_FLAG | V_FLAG));
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp2_W);

    return op_pc + 1;
}

/*RCL and RCR by 1, by an immediate and by CL (D0-D3, C0-C1 /2 /3), as the
  interpreter (x86_ops_shift.h) does them on every CPU type:
  - the count is masked to 5 bits; a zero count changes nothing, flags
    included, but the operand is still read (it can fault);
  - otherwise the flags are rebuilt, the operand and CF rotate as one
    9/17/33-bit value by the count (the interpreter's loop: mod 9 and 17 for
    bytes and words), CF takes the bit rotated into it and OF is set for every
    count, 9/17 and their multiples included: CF XOR the result's top bit
    (RCL), the result's top two bits XORed (RCR); the other flags keep their
    rebuilt values;
  - a 486 or later charges the handler's CLOCK_CYCLES_ALWAYS(count), the
    5-bit count before any mod.
  Worked on the operand zero-extended in temp0. Bytes and words: V = CF:value
  (at most 17 bits) rotated by k with (V << k) | (V >> (size + 1 - k)), any
  bits above size + 1 dropped, k = 0 included. Dwords (k = 1..31) never shift
  a 32-bit register by 32: value >> (33 - k) is (value >> (32 - k)) >> 1, and
  value << (33 - k) is (value << (32 - k)) << 1.*/
enum {
    RCX_IMM, /*the count compiled in (an immediate, or the 1 of D0/D1)*/
    RCX_VAR  /*the count in temp2 at run time (CL, or an immediate read from RAM)*/
};

/*Room for this instruction's register versions (at most 12 of temp0, 12 of
  temp1, 10 of temp2, 14 of temp3, 4 of the flags, 1 of the cycles), the flags
  rebuild (codegen_flags_rebuild_known(): at most 20 of temp1, 4 of temp3, 8 of
  the flags) and an EA, without passing REG_VERSION_MAX, which only ends the
  block after the current instruction*/
static int
rcx_room(void)
{
    return (reg_last_version[IREG_GET_REG(IREG_temp0)] + 12 <= REG_VERSION_MAX) && (reg_last_version[IREG_GET_REG(IREG_temp1)] + 34 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_GET_REG(IREG_temp2)] + 10 <= REG_VERSION_MAX) && (reg_last_version[IREG_GET_REG(IREG_temp3)] + 18 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_GET_REG(IREG_flags)] + 14 <= REG_VERSION_MAX) && (reg_last_version[IREG_GET_REG(IREG_cycles)] + 2 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_GET_REG(IREG_eaaddr)] + 8 <= REG_VERSION_MAX) && (reg_last_version[IREG_GET_REG(IREG_oldpc)] + 2 <= REG_VERSION_MAX) &&
           (reg_last_version[IREG_GET_REG(IREG_flags_op)] + 2 <= REG_VERSION_MAX);
}

/*Bytes and words, the count k (0..size) compiled in*/
static void
rcx_rotate_imm_bw(ir_data_t *ir, int is_rcr, int size, int k)
{
    uop_MOVZX(ir, IREG_temp1, IREG_flags);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, C_FLAG);
    uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, size);
    uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1); /*V*/
    if (k) {
        if (is_rcr) {
            uop_SHR_IMM(ir, IREG_temp1, IREG_temp0, k);
            uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, size + 1 - k);
        } else {
            uop_SHL_IMM(ir, IREG_temp1, IREG_temp0, k);
            uop_SHR_IMM(ir, IREG_temp0, IREG_temp0, size + 1 - k);
        }
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
    }
    uop_SHR_IMM(ir, IREG_temp2, IREG_temp0, size); /*the new CF*/
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, (size == 8) ? 0xff : 0xffff);
}

/*Dwords, the count k (1..31) compiled in*/
static void
rcx_rotate_imm_l(ir_data_t *ir, int is_rcr, int k)
{
    uop_MOVZX(ir, IREG_temp3, IREG_flags);
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, C_FLAG); /*the old CF*/
    if (is_rcr) {
        uop_SHL_IMM(ir, IREG_temp1, IREG_temp0, 32 - k); /*bit 31 the new CF*/
        uop_SHR_IMM(ir, IREG_temp0, IREG_temp0, k);
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 32 - k);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
        uop_SHR_IMM(ir, IREG_temp2, IREG_temp1, 31);
        uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 1);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
    } else {
        uop_SHR_IMM(ir, IREG_temp1, IREG_temp0, 32 - k); /*bit 0 the new CF*/
        uop_SHL_IMM(ir, IREG_temp0, IREG_temp0, k);
        if (k > 1)
            uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, k - 1);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, 1);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
        uop_AND_IMM(ir, IREG_temp2, IREG_temp1, 1);
    }
}

/*The count (1..31) in temp2*/
static void
rcx_rotate_var(ir_data_t *ir, int is_rcr, int size)
{
    if (size == 32) {
        uop_MOV_IMM(ir, IREG_temp3, 32);
        uop_SUB(ir, IREG_temp3, IREG_temp3, IREG_temp2); /*32 - k, 1..31*/
        if (is_rcr) {
            uop_SHL(ir, IREG_temp1, IREG_temp0, IREG_temp3); /*bit 31 the new CF*/
            uop_SHR(ir, IREG_temp0, IREG_temp0, IREG_temp2);
            uop_MOVZX(ir, IREG_temp2, IREG_flags);
            uop_AND_IMM(ir, IREG_temp2, IREG_temp2, C_FLAG);
            uop_SHL(ir, IREG_temp2, IREG_temp2, IREG_temp3);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp2);
            uop_SHR_IMM(ir, IREG_temp2, IREG_temp1, 31);
            uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, 1);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        } else {
            uop_SHR(ir, IREG_temp1, IREG_temp0, IREG_temp3); /*bit 0 the new CF*/
            uop_SHL(ir, IREG_temp0, IREG_temp0, IREG_temp2);
            uop_MOVZX(ir, IREG_temp3, IREG_flags);
            uop_AND_IMM(ir, IREG_temp3, IREG_temp3, C_FLAG);
            uop_SHL(ir, IREG_temp3, IREG_temp3, IREG_temp2); /*CF << k, then >> 1*/
            uop_SHR_IMM(ir, IREG_temp3, IREG_temp3, 1);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
            uop_SHR_IMM(ir, IREG_temp3, IREG_temp1, 1);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
            uop_AND_IMM(ir, IREG_temp2, IREG_temp1, 1);
        }
        return;
    }

    /*k = count mod (size + 1): q = count / 9 as (count * 57) >> 9, exact for
      0..31; q = count / 17 as (count + 15) >> 5, exact for 1..31*/
    if (size == 8) {
        uop_SHL_IMM(ir, IREG_temp1, IREG_temp2, 6);
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp2, 3);
        uop_SUB(ir, IREG_temp1, IREG_temp1, IREG_temp3);
        uop_ADD(ir, IREG_temp1, IREG_temp1, IREG_temp2);
        uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, 9);
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp1, 3);
    } else {
        uop_ADD_IMM(ir, IREG_temp1, IREG_temp2, 15);
        uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, 5);
        uop_SHL_IMM(ir, IREG_temp3, IREG_temp1, 4);
    }
    uop_ADD(ir, IREG_temp3, IREG_temp3, IREG_temp1);
    uop_SUB(ir, IREG_temp2, IREG_temp2, IREG_temp3); /*k, 0..size*/

    uop_MOVZX(ir, IREG_temp1, IREG_flags);
    uop_AND_IMM(ir, IREG_temp1, IREG_temp1, C_FLAG);
    uop_SHL_IMM(ir, IREG_temp1, IREG_temp1, size);
    uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1); /*V*/
    uop_MOV_IMM(ir, IREG_temp3, size + 1);
    uop_SUB(ir, IREG_temp3, IREG_temp3, IREG_temp2); /*size + 1 - k*/
    if (is_rcr) {
        uop_SHR(ir, IREG_temp1, IREG_temp0, IREG_temp2);
        uop_SHL(ir, IREG_temp0, IREG_temp0, IREG_temp3);
    } else {
        uop_SHL(ir, IREG_temp1, IREG_temp0, IREG_temp2);
        uop_SHR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
    }
    uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
    uop_SHR_IMM(ir, IREG_temp2, IREG_temp0, size); /*the new CF*/
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 1);
    uop_AND_IMM(ir, IREG_temp0, IREG_temp0, (size == 8) ? 0xff : 0xffff);
}

/*The result in temp0, the new CF in temp2: OF, the store, then CF and OF
  into the flags (a faulting store leaves them as rebuilt, as the handler
  returns before it sets them)*/
static void
rcx_finish(ir_data_t *ir, int is_rcr, int size, x86seg *target_seg, int dest)
{
    int tmp_sz = (size == 8) ? IREG_temp0_B : ((size == 16) ? IREG_temp0_W : IREG_temp0);
    int reg_sz = (size == 8) ? IREG_8(dest) : ((size == 16) ? IREG_16(dest) : IREG_32(dest));

    if (is_rcr) {
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp0, 1); /*OF: the top two bits differ*/
        uop_XOR(ir, IREG_temp3, IREG_temp3, IREG_temp0);
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp3, size - 2);
    } else {
        uop_SHR_IMM(ir, IREG_temp3, IREG_temp0, size - 1); /*OF: CF XOR the top bit*/
        uop_XOR(ir, IREG_temp3, IREG_temp3, IREG_temp2);
    }
    uop_AND_IMM(ir, IREG_temp3, IREG_temp3, 1);

    if (target_seg)
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, tmp_sz);
    else
        uop_MOV(ir, reg_sz, tmp_sz);

    uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 11); /*V_FLAG*/
    uop_OR(ir, IREG_temp2, IREG_temp2, IREG_temp3);
    uop_AND_IMM(ir, IREG_flags, IREG_flags, ~(C_FLAG | V_FLAG));
    uop_OR(ir, IREG_flags, IREG_flags, IREG_temp2_W);
}

/*has_imm: C0/C1 (an imm8 count after the ModR/M and displacement); else the
  count is 1 (D0/D1, mode RCX_IMM) or CL (D2/D3, mode RCX_VAR)*/
static uint32_t
rcx_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int size, int mode, int has_imm)
{
    x86seg *target_seg = NULL;
    int     is_rcr     = fetchdat & 0x08;
    int     dest       = fetchdat & 7;
    int     count      = 1;
    int     jump_uop;

    if (!rcx_room())
        return 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if (mode == RCX_VAR)
        uop_AND_IMM(ir, IREG_temp2, REG_ECX, 0x1f);

    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        if (has_imm)
            codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, (size / 8) - 1);
    }

    if (has_imm) {
        if (block->flags & CODEBLOCK_NO_IMMEDIATES) {
            LOAD_IMMEDIATE_FROM_RAM_8(block, ir, IREG_temp2, cs + op_pc + 1);
            uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x1f);
            mode = RCX_VAR;
        } else {
            count = fastreadb(cs + op_pc + 1) & 0x1f;
            codegen_mark_code_present(block, cs + op_pc + 1, 1);
        }
    }

    /*The flags rebuilt before the operand is read, as rcx1_common: the same
      flags whatever the count, a fault included. Left out for a count of 0
      compiled in, which changes nothing*/
    if ((mode == RCX_VAR) || count) {
        if (!codegen_flags_rebuild_known(ir, 0))
            uop_CALL_FUNC(ir, jit_flags_rebuild);
    }

    if (target_seg) {
        if (size == 32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, (size == 8) ? IREG_temp3_B : IREG_temp3_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, (size == 8) ? IREG_temp3_B : IREG_temp3_W);
        }
    } else if ((mode == RCX_VAR) || count) {
        if (size == 32)
            uop_MOV(ir, IREG_temp0, IREG_32(dest));
        else
            uop_MOVZX(ir, IREG_temp0, (size == 8) ? IREG_8(dest) : IREG_16(dest));
    }

    if (mode == RCX_IMM) {
        if (count) {
            /*The handler's CLOCK_CYCLES_ALWAYS(count) on a 486 or later,
              after the read that can fault, as there*/
            if (is486)
                codegen_accumulate(ir, ACCREG_cycles, -count);
            if (size == 32)
                rcx_rotate_imm_l(ir, is_rcr, count);
            else
                rcx_rotate_imm_bw(ir, is_rcr, size, count % (size + 1));
            rcx_finish(ir, is_rcr, size, target_seg, dest);
        }
    } else {
        jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
        if (is486)
            uop_SUB(ir, IREG_cycles, IREG_cycles, IREG_temp2);
        rcx_rotate_var(ir, is_rcr, size);
        rcx_finish(ir, is_rcr, size, target_seg, dest);
        uop_NOP_BARRIER(ir);
        uop_set_jump_dest(ir, jump_uop);
        /*What follows can't assume either state of the flags*/
        codegen_flags_changed = 0;
    }

    return op_pc + (has_imm ? 2 : 1);
}

static uint32_t shift_common_variable_8(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count_reg);
static uint32_t shift_common_variable_16(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count_reg);
static uint32_t shxd_imm_ram(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int is32, int is_shrd);

/*A shift by an immediate read from RAM as the block runs
  (CODEBLOCK_NO_IMMEDIATES), the operand already in temp0 for a memory
  destination. A count of 0 at run time skips the shift and leaves the
  flags.*/
static uint32_t
shift_imm_ram(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int size)
{
    uint32_t new_pc;
    int      jump_uop;

    LOAD_IMMEDIATE_FROM_RAM_8(block, ir, IREG_temp2, cs + op_pc + 1);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x1f);
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);

    if (size == 8)
        new_pc = shift_common_variable_8(ir, fetchdat, op_pc, target_seg, IREG_temp2);
    else if (size == 16)
        new_pc = shift_common_variable_16(ir, fetchdat, op_pc, target_seg, IREG_temp2);
    else
        new_pc = shift_common_variable_32(ir, fetchdat, op_pc, target_seg, IREG_temp2);
#ifndef RELEASE_BUILD
    /*Only RCL and RCR have no variable form, and every caller turns them away*/
    if (!new_pc)
        fatal("shift_imm_ram: no variable shift for %02x\n", fetchdat & 0x38);
#endif
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    /*What follows can't assume either state of the flags*/
    codegen_flags_changed = 0;
    return new_pc + 1;
}

uint32_t
ropC0(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    uint8_t imm;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 8, RCX_IMM, 1) : 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 0);
        uop_MEM_LOAD_REG(ir, IREG_temp0_B, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shift_imm_ram(block, ir, fetchdat, op_pc, target_seg, 8);
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (imm)
        return shift_common_8(ir, fetchdat, op_pc, target_seg, imm) + 1;
    /*A count of 0 shifts nothing: the next instruction is past the count*/
    return op_pc + 2;
}
uint32_t
ropC1_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    uint8_t imm;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 16, RCX_IMM, 1) : 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shift_imm_ram(block, ir, fetchdat, op_pc, target_seg, 16);
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (imm)
        return shift_common_16(ir, fetchdat, op_pc, target_seg, imm) + 1;
    /*A count of 0 shifts nothing: the next instruction is past the count*/
    return op_pc + 2;
}
uint32_t
ropC1_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    uint8_t imm;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 32, RCX_IMM, 1) : 0;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shift_imm_ram(block, ir, fetchdat, op_pc, target_seg, 32);
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (imm)
        return shift_common_32(ir, fetchdat, op_pc, target_seg, imm) + 1;
    /*A count of 0 shifts nothing: the next instruction is past the count*/
    return op_pc + 2;
}

uint32_t
ropD0(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 8, RCX_IMM, 0) : rcx1_common(block, ir, fetchdat, op_32, op_pc, 8);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 0);
        uop_MEM_LOAD_REG(ir, IREG_temp0_B, ireg_seg_base(target_seg), IREG_eaaddr);
    }

    return shift_common_8(ir, fetchdat, op_pc, target_seg, 1);
}
uint32_t
ropD1_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 16, RCX_IMM, 0) : rcx1_common(block, ir, fetchdat, op_32, op_pc, 16);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
    }

    return shift_common_16(ir, fetchdat, op_pc, target_seg, 1);
}
uint32_t
ropD1_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 32, RCX_IMM, 0) : rcx1_common(block, ir, fetchdat, op_32, op_pc, 32);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
    }

    return shift_common_32(ir, fetchdat, op_pc, target_seg, 1);
}

static uint32_t
shift_common_variable_8(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count_reg)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL(ir, IREG_8(dest_reg), IREG_8(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR(ir, IREG_8(dest_reg), IREG_8(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SHL(ir, IREG_8(dest_reg), IREG_8(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SHR(ir, IREG_8(dest_reg), IREG_8(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_8(dest_reg));
                uop_SAR(ir, IREG_8(dest_reg), IREG_8(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_8(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL(ir, IREG_temp0_B, IREG_temp0_B, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_B);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR(ir, IREG_temp0_B, IREG_temp0_B, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_B);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_B);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL(ir, IREG_temp1_B, IREG_temp0_B, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            case 0x28: /*SHR*/
                uop_SHR(ir, IREG_temp1_B, IREG_temp0_B, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            case 0x38: /*SAR*/
                uop_SAR(ir, IREG_temp1_B, IREG_temp0_B, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_B);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_B);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR8);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_B);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}

/*The shifts by CL take the count as the block runs, as shift_imm_ram does: a
  count of 0 skips the shift to a join behind a barrier, so the operand, the
  flags and the deferred flags state stay as they are, and what follows can't
  assume either flags state. The operand is read before the test, as the
  interpreter reads it before it tests the count. Leaving the block instead
  costs a dispatch through the loop on every zero count, and a site that
  shifts by 0 most of the time is common*/
uint32_t
ropD2(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     jump_uop;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 8, RCX_VAR, 0) : 0;

    uop_AND_IMM(ir, IREG_temp2, REG_ECX, 0x1f);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 0);
        uop_MEM_LOAD_REG(ir, IREG_temp0_B, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);

    op_pc = shift_common_variable_8(ir, fetchdat, op_pc, target_seg, IREG_temp2);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    codegen_flags_changed = 0;
    return op_pc;
}
static uint32_t
shift_common_variable_16(ir_data_t *ir, uint32_t fetchdat, uint32_t op_pc, x86seg *target_seg, int count_reg)
{
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL(ir, IREG_16(dest_reg), IREG_16(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR(ir, IREG_16(dest_reg), IREG_16(dest_reg), count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SHL(ir, IREG_16(dest_reg), IREG_16(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SHR(ir, IREG_16(dest_reg), IREG_16(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
                uop_SAR(ir, IREG_16(dest_reg), IREG_16(dest_reg), count_reg);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL(ir, IREG_temp0_W, IREG_temp0_W, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR(ir, IREG_temp0_W, IREG_temp0_W, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL(ir, IREG_temp1_W, IREG_temp0_W, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            case 0x28: /*SHR*/
                uop_SHR(ir, IREG_temp1_W, IREG_temp0_W, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            case 0x38: /*SAR*/
                uop_SAR(ir, IREG_temp1_W, IREG_temp0_W, count_reg);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1_W);
                uop_MOVZX(ir, IREG_flags_op1, IREG_temp0_W);
                uop_MOV(ir, IREG_flags_op2, count_reg);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR16);
                uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
                break;

            default:
                return 0;
        }
    }

    codegen_flags_changed = 1;
    return op_pc + 1;
}
uint32_t
ropD3_w(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     jump_uop;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 16, RCX_VAR, 0) : 0;

    uop_AND_IMM(ir, IREG_temp2, REG_ECX, 0x1f);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);

    op_pc = shift_common_variable_16(ir, fetchdat, op_pc, target_seg, IREG_temp2);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    codegen_flags_changed = 0;
    return op_pc;
}
uint32_t
ropD3_l(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int jump_uop;

    if ((fetchdat & 0x30) == 0x10) /*RCL/RCR*/
        return codegen_rcx_jit ? rcx_common(block, ir, fetchdat, op_32, op_pc, 32, RCX_VAR, 0) : 0;

    uop_AND_IMM(ir, IREG_temp2, REG_ECX, 0x1f);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_zpna(ir);
                uop_ROL(ir, IREG_32(dest_reg), IREG_32(dest_reg), IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_zpna(ir);
                uop_ROR(ir, IREG_32(dest_reg), IREG_32(dest_reg), IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHL(ir, IREG_32(dest_reg), IREG_32(dest_reg), IREG_temp2);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x28: /*SHR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SHR(ir, IREG_32(dest_reg), IREG_32(dest_reg), IREG_temp2);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            case 0x38: /*SAR*/
                uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
                uop_SAR(ir, IREG_32(dest_reg), IREG_32(dest_reg), IREG_temp2);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
                break;

            default:
                return 0;
        }
    } else {
        x86seg *target_seg;

        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);

        switch (fetchdat & 0x38) {
            case 0x00: /*ROL*/
                emit_flags_rebuild_mem(ir);
                uop_ROL(ir, IREG_temp0, IREG_temp0, IREG_temp2);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x08: /*ROR*/
                emit_flags_rebuild_mem(ir);
                uop_ROR(ir, IREG_temp0, IREG_temp0, IREG_temp2);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_ROR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp0);
                break;

            case 0x20:
            case 0x30: /*SHL*/
                uop_SHL(ir, IREG_temp1, IREG_temp0, IREG_temp2);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x28: /*SHR*/
                uop_SHR(ir, IREG_temp1, IREG_temp0, IREG_temp2);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            case 0x38: /*SAR*/
                uop_SAR(ir, IREG_temp1, IREG_temp0, IREG_temp2);
                uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp1);
                uop_MOV(ir, IREG_flags_op1, IREG_temp0);
                uop_MOV(ir, IREG_flags_op2, IREG_temp2);
                uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SAR32);
                uop_MOV(ir, IREG_flags_res, IREG_temp1);
                break;

            default:
                return 0;
        }
    }

    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    codegen_flags_changed = 0;
    return op_pc + 1;
}

uint32_t
ropSHLD_16_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg    = (fetchdat >> 3) & 7;
    uint8_t imm;

    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shxd_imm_ram(block, ir, fetchdat, op_32, op_pc, 0, 0);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        /*Checked and read whatever the count, as the interpreter does: a
          count of 0 still faults on the destination*/
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp2_W, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (!imm)
        return op_pc + 2;

    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        uop_MOVZX(ir, IREG_flags_op1, IREG_16(dest_reg));
        if (imm == 16) {
            uop_MOV(ir, IREG_16(dest_reg), IREG_16(src_reg));
        } else if (imm >= 16) {
            uop_SHL_IMM(ir, IREG_16(dest_reg), IREG_16(src_reg), (imm - 16));
        } else {
            uop_SHL_IMM(ir, IREG_temp0_W, IREG_16(dest_reg), imm);
            uop_SHR_IMM(ir, IREG_temp1_W, IREG_16(src_reg), 16 - imm);
            uop_OR(ir, IREG_16(dest_reg), IREG_temp0_W, IREG_temp1_W);
        }
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
        uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
    } else {
        if (imm == 16) {
            uop_MOV(ir, IREG_temp0_W, IREG_16(src_reg));
        } else if (imm >= 16) {
            uop_SHL_IMM(ir, IREG_temp0_W, IREG_16(src_reg), (imm - 16));
        } else {
            uop_SHL_IMM(ir, IREG_temp0_W, IREG_temp2_W, imm);
            uop_SHR_IMM(ir, IREG_temp1_W, IREG_16(src_reg), 16 - imm);
            uop_OR(ir, IREG_temp0_W, IREG_temp0_W, IREG_temp1_W);
        }
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);

        uop_MOVZX(ir, IREG_flags_op1, IREG_temp2_W);
        uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL16);
    }

    return op_pc + 2;
}
uint32_t
ropSHLD_32_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg    = (fetchdat >> 3) & 7;
    uint8_t imm;

    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shxd_imm_ram(block, ir, fetchdat, op_32, op_pc, 1, 0);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        /*Checked and read whatever the count, as the interpreter does: a
          count of 0 still faults on the destination*/
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp2, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (!imm)
        return op_pc + 2;

    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
        if (imm == 32) {
            uop_MOV(ir, IREG_32(dest_reg), IREG_32(src_reg));
        } else {
            uop_SHL_IMM(ir, IREG_temp0, IREG_32(dest_reg), imm);
            uop_SHR_IMM(ir, IREG_temp1, IREG_32(src_reg), 32 - imm);
            uop_OR(ir, IREG_32(dest_reg), IREG_temp0, IREG_temp1);
        }
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
        uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
    } else {
        if (imm == 32) {
            uop_MOV(ir, IREG_temp0, IREG_32(src_reg));
        } else {
            uop_SHL_IMM(ir, IREG_temp0, IREG_temp2, imm);
            uop_SHR_IMM(ir, IREG_temp1, IREG_32(src_reg), 32 - imm);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        }
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);

        uop_MOV(ir, IREG_flags_op1, IREG_temp2);
        uop_MOV(ir, IREG_flags_res, IREG_temp0);
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHL32);
    }

    return op_pc + 2;
}
uint32_t
ropSHRD_16_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg    = (fetchdat >> 3) & 7;
    int     orig       = IREG_16(fetchdat & 7);
    uint8_t imm;

    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shxd_imm_ram(block, ir, fetchdat, op_32, op_pc, 0, 1);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        /*Checked and read whatever the count, as the interpreter does: a
          count of 0 still faults on the destination*/
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp2_W, ireg_seg_base(target_seg), IREG_eaaddr);
        orig = IREG_temp2_W;
    }
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (!imm)
        return op_pc + 2;

    /* Shifting src:src rotates the word. Keep src and the reduced count for CF. */
    int flags_op   = (cpu_s->cpu_type == CPU_Cx5x86) ? FLAGS_CX5_SHRD16 : FLAGS_SHRD16;
    int repeat_src = (flags_op == FLAGS_CX5_SHRD16) && (imm > 16);
    if (repeat_src) {
        orig = IREG_16(src_reg);
        imm -= 16;
    }

    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        uop_MOVZX(ir, IREG_flags_op1, orig);
        if (imm == 16) {
            uop_MOV(ir, IREG_16(dest_reg), IREG_16(src_reg));
        } else if (repeat_src) {
            uop_ROR_IMM(ir, IREG_16(dest_reg), orig, imm);
        } else if (imm >= 16) {
            uop_SHR_IMM(ir, IREG_16(dest_reg), IREG_16(src_reg), (imm - 16));
        } else {
            uop_SHR_IMM(ir, IREG_temp0_W, orig, imm);
            uop_SHL_IMM(ir, IREG_temp1_W, IREG_16(src_reg), 16 - imm);
            uop_OR(ir, IREG_16(dest_reg), IREG_temp0_W, IREG_temp1_W);
        }
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, flags_op);
        uop_MOVZX(ir, IREG_flags_res, IREG_16(dest_reg));
    } else {
        if (imm == 16) {
            uop_MOV(ir, IREG_temp0_W, IREG_16(src_reg));
        } else if (repeat_src) {
            uop_ROR_IMM(ir, IREG_temp0_W, orig, imm);
        } else if (imm >= 16) {
            uop_SHR_IMM(ir, IREG_temp0_W, IREG_16(src_reg), (imm - 16));
        } else {
            uop_SHR_IMM(ir, IREG_temp0_W, orig, imm);
            uop_SHL_IMM(ir, IREG_temp1_W, IREG_16(src_reg), 16 - imm);
            uop_OR(ir, IREG_temp0_W, IREG_temp0_W, IREG_temp1_W);
        }
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0_W);

        uop_MOVZX(ir, IREG_flags_op1, orig);
        uop_MOVZX(ir, IREG_flags_res, IREG_temp0_W);
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, flags_op);
    }

    return op_pc + 2;
}
uint32_t
ropSHRD_32_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    x86seg *target_seg = NULL;
    int     src_reg    = (fetchdat >> 3) & 7;
    uint8_t imm;

    if (block->flags & CODEBLOCK_NO_IMMEDIATES)
        return shxd_imm_ram(block, ir, fetchdat, op_32, op_pc, 1, 1);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) != 0xc0) {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        /*Checked and read whatever the count, as the interpreter does: a
          count of 0 still faults on the destination*/
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 3);
        uop_MEM_LOAD_REG(ir, IREG_temp2, ireg_seg_base(target_seg), IREG_eaaddr);
    }
    imm = fastreadb(cs + op_pc + 1) & 0x1f;
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    if (!imm)
        return op_pc + 2;

    if ((fetchdat & 0xc0) == 0xc0) {
        int dest_reg = fetchdat & 7;

        uop_MOV(ir, IREG_flags_op1, IREG_32(dest_reg));
        if (imm == 32) {
            uop_MOV(ir, IREG_32(dest_reg), IREG_32(src_reg));
        } else {
            uop_SHR_IMM(ir, IREG_temp0, IREG_32(dest_reg), imm);
            uop_SHL_IMM(ir, IREG_temp1, IREG_32(src_reg), 32 - imm);
            uop_OR(ir, IREG_32(dest_reg), IREG_temp0, IREG_temp1);
        }
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHRD32);
        uop_MOV(ir, IREG_flags_res, IREG_32(dest_reg));
    } else {
        if (imm == 32) {
            uop_MOV(ir, IREG_temp0, IREG_32(src_reg));
        } else {
            uop_SHR_IMM(ir, IREG_temp0, IREG_temp2, imm);
            uop_SHL_IMM(ir, IREG_temp1, IREG_32(src_reg), 32 - imm);
            uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp1);
        }
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, IREG_temp0);

        uop_MOV(ir, IREG_flags_op1, IREG_temp2);
        uop_MOV(ir, IREG_flags_res, IREG_temp0);
        uop_MOV_IMM(ir, IREG_flags_op2, imm);
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_SHRD32);
    }

    return op_pc + 2;
}

/*SHLD and SHRD by CL. Worked in 32-bit temporaries, as the interpreter
  computes them: a word SHLD is ((dest << 16 | src) << count) >> 16, which is
  its result for every count from 1 to 31, and a word SHRD (src << 16 | dest)
  >> count. A zero count changes nothing, flags included: as for the other
  shifts by CL, the block is compiled only when CL isn't 0, and exits to the
  interpreter if it is at run time.*/
/*The work of SHLD and SHRD: the destination's value in temp0 and a count
  of 1 to 31 in temp2. Leaves the result in the register or memory, and
  the flags' operands.*/
static void
shxd_variable_common(ir_data_t *ir, uint32_t fetchdat, x86seg *target_seg, int is32, int is_shrd)
{
    int src_reg    = (fetchdat >> 3) & 7;
    int cx5_shrd16 = !is32 && is_shrd && (cpu_s->cpu_type == CPU_Cx5x86);

    /* Shift src into src:dest and keep the low word. The combined
       operand also supplies CF for counts above 16. */
    if (cx5_shrd16) {
        uop_SHL_IMM(ir, IREG_temp3, IREG_32(src_reg), 16);
        uop_OR(ir, IREG_temp0, IREG_temp0, IREG_temp3);
    }
    if (is32 || cx5_shrd16) {
        uop_MOV_IMM(ir, IREG_temp3, 32);
        uop_SUB(ir, IREG_temp3, IREG_temp3, IREG_temp2);
        if (is_shrd) {
            uop_SHR(ir, IREG_temp1, IREG_temp0, IREG_temp2);
            uop_SHL(ir, IREG_temp3, IREG_32(src_reg), IREG_temp3);
        } else {
            uop_SHL(ir, IREG_temp1, IREG_temp0, IREG_temp2);
            uop_SHR(ir, IREG_temp3, IREG_32(src_reg), IREG_temp3);
        }
        uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
    } else {
        uop_MOVZX(ir, IREG_temp3, IREG_16(src_reg));
        if (is_shrd) {
            uop_SHL_IMM(ir, IREG_temp3, IREG_temp3, 16);
            uop_OR(ir, IREG_temp1, IREG_temp0, IREG_temp3);
            uop_SHR(ir, IREG_temp1, IREG_temp1, IREG_temp2);
        } else {
            uop_SHL_IMM(ir, IREG_temp1, IREG_temp0, 16);
            uop_OR(ir, IREG_temp1, IREG_temp1, IREG_temp3);
            uop_SHL(ir, IREG_temp1, IREG_temp1, IREG_temp2);
            uop_SHR_IMM(ir, IREG_temp1, IREG_temp1, 16);
        }
    }

    if (!target_seg) {
        if (is32)
            uop_MOV(ir, IREG_32(fetchdat & 7), IREG_temp1);
        else
            uop_MOV(ir, IREG_16(fetchdat & 7), IREG_temp1_W);
    } else
        uop_MEM_STORE_REG(ir, ireg_seg_base(target_seg), IREG_eaaddr, is32 ? IREG_temp1 : IREG_temp1_W);

    uop_MOV(ir, IREG_flags_op1, IREG_temp0);
    uop_MOV(ir, IREG_flags_op2, IREG_temp2);
    if (is32)
        uop_MOV(ir, IREG_flags_res, IREG_temp1);
    else
        uop_MOVZX(ir, IREG_flags_res, IREG_temp1_W);
    if (cx5_shrd16)
        uop_MOV_IMM(ir, IREG_flags_op, FLAGS_CX5_SHRD16);
    else if (is_shrd)
        uop_MOV_IMM(ir, IREG_flags_op, is32 ? FLAGS_SHRD32 : FLAGS_SHRD16);
    else
        uop_MOV_IMM(ir, IREG_flags_op, is32 ? FLAGS_SHL32 : FLAGS_SHL16);
}

static uint32_t
shxd_cl_common(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int is32, int is_shrd)
{
    x86seg *target_seg = NULL;
    int     jump_uop;

    uop_AND_IMM(ir, IREG_temp2, IREG_ECX, 0x1f);

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if (is32)
            uop_MOV(ir, IREG_temp0, IREG_32(fetchdat & 7));
        else
            uop_MOVZX(ir, IREG_temp0, IREG_16(fetchdat & 7));
    } else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, is32 ? 3 : 1);
        if (is32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, IREG_temp3_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, IREG_temp3_W);
        }
    }

    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
    shxd_variable_common(ir, fetchdat, target_seg, is32, is_shrd);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    codegen_flags_changed = 0;

    return op_pc + 1;
}

/*SHLD and SHRD by an immediate read from RAM as the block runs
  (CODEBLOCK_NO_IMMEDIATES), for code that patches its own counts. The
  destination is checked and read whatever the count, as for a count
  compiled in; a count of 0 then skips the rest, flags included.*/
static uint32_t
shxd_imm_ram(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int is32, int is_shrd)
{
    x86seg *target_seg = NULL;
    int     jump_uop;

    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0) {
        if (is32)
            uop_MOV(ir, IREG_temp0, IREG_32(fetchdat & 7));
        else
            uop_MOVZX(ir, IREG_temp0, IREG_16(fetchdat & 7));
    } else {
        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_write(block, ir, target_seg);
        codegen_fetch_walk_mark(block, cs + op_pc + 1, 1);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, is32 ? 3 : 1);
        if (is32)
            uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(target_seg), IREG_eaaddr);
        else {
            uop_MEM_LOAD_REG(ir, IREG_temp3_W, ireg_seg_base(target_seg), IREG_eaaddr);
            uop_MOVZX(ir, IREG_temp0, IREG_temp3_W);
        }
    }

    LOAD_IMMEDIATE_FROM_RAM_8(block, ir, IREG_temp2, cs + op_pc + 1);
    uop_AND_IMM(ir, IREG_temp2, IREG_temp2, 0x1f);
    jump_uop = uop_CMP_IMM_JZ_DEST(ir, IREG_temp2, 0);
    shxd_variable_common(ir, fetchdat, target_seg, is32, is_shrd);
    uop_NOP_BARRIER(ir);
    uop_set_jump_dest(ir, jump_uop);
    /*A count of 0 at run time leaves the flags: what follows can't assume
      either state*/
    codegen_flags_changed = 0;

    return op_pc + 2;
}

uint32_t
ropSHLD_16_CL(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return shxd_cl_common(block, ir, fetchdat, op_32, op_pc, 0, 0);
}
uint32_t
ropSHLD_32_CL(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return shxd_cl_common(block, ir, fetchdat, op_32, op_pc, 1, 0);
}
uint32_t
ropSHRD_16_CL(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return shxd_cl_common(block, ir, fetchdat, op_32, op_pc, 0, 1);
}
uint32_t
ropSHRD_32_CL(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return shxd_cl_common(block, ir, fetchdat, op_32, op_pc, 1, 1);
}
