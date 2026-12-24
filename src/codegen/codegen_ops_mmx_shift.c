#include <stdint.h>
#include <stdlib.h>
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
#include "codegen_ops_mmx_shift.h"
#include "codegen_ops_helpers.h"

uint32_t
ropPSxxW_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x20 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLW*/
            uop_PSRLW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x20: /*PSRAW*/
            uop_PSRAW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLW*/
            uop_PSLLW_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}
uint32_t
ropPSxxD_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x20 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLD*/
            uop_PSRLD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x20: /*PSRAD*/
            uop_PSRAD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLD*/
            uop_PSLLD_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}
uint32_t
ropPSxxQ_imm(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    int reg   = fetchdat & 7;
    int op    = fetchdat & 0x38;
    if ((fetchdat & 0xc0) != 0xc0 || (op != 0x10 && op != 0x30))
        return 0;

    int shift = fastreadb(cs + op_pc + 1);
    if (cpu_state.abrt)
        return 0;

    if ((fetchdat & 0xc0) != 0xc0) /*a memory form is #UD*/
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    switch (op) {
        case 0x10: /*PSRLQ*/
            uop_PSRLQ_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        case 0x30: /*PSLLQ*/
            uop_PSLLQ_IMM(ir, IREG_MM(reg), IREG_MM(reg), shift);
            break;
        default:
            return 0;
    }

    codegen_mark_code_present(block, cs + op_pc + 1, 1);
    codegen_mmx_written(ir, reg);

    return op_pc + 2;
}

int codegen_mmxshift_jit = 1;

#if defined __amd64__ || defined _M_X64
/*PSRLW/D/Q (0F D1-D3), PSRAW/D (E1-E2), PSLLW/D/Q (F1-F3) mm, mm/m64: the
  interpreter's order (x86_ops_mmx_shift.h: MMX_ENTER, the EA, then
  MMX_GETSHIFT's segment check, limit and 64-bit read), and the host's 66 0F
  form of the same opcode on the low quadword. The host takes the whole
  64-bit count as the interpreter does: one above the element's width
  (any above 255 included) clears it, or fills it with its sign for PSRA.*/
static uint32_t
ropPSxx_mm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_MM(fetchdat & 7);
    else {
        x86seg *target_seg;

        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 7);
        uop_MEM_LOAD_REG(ir, IREG_temp0_Q, ireg_seg_base(target_seg), IREG_eaaddr);
        src = IREG_temp0_Q;
    }
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, SSE_INT_IMM(opcode, 0x66, SSE_INT_BIN, 0));

    return op_pc + 1;
}
#endif

void
codegen_mmx_shift_tables_init(void)
{
#if defined __amd64__ || defined _M_X64
    static const uint8_t ops[] = { 0xd1, 0xd2, 0xd3, 0xe1, 0xe2, 0xf1, 0xf2, 0xf3 };

    if (getenv("BEIGE_MMXSHIFT_JIT") != NULL)
        codegen_mmxshift_jit = (atoi(getenv("BEIGE_MMXSHIFT_JIT")) != 0);
    if (!codegen_mmxshift_jit)
        return;
    /*Not the no-MMX table (a softfloat FPU keeps MMX interpreted); a CPU
      without MMX, or whose table lacks one, is left to its handler by
      codegen.c's checks*/
    for (unsigned i = 0; i < sizeof(ops); i++) {
        recomp_opcodes_0f[ops[i]]         = ropPSxx_mm;
        recomp_opcodes_0f[ops[i] | 0x100] = ropPSxx_mm;
    }
#endif
}
