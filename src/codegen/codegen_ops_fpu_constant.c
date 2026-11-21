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
#include "x87_sf.h"
#include "x87.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_fpu_constant.h"
#include "codegen_ops_helpers.h"

uint32_t
ropFLD1(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_PUSH);
    uop_MOV_IMM(ir, IREG_temp0, 1);
    uop_MOV_DOUBLE_INT(ir, IREG_ST(-1), IREG_temp0);
    uop_MOV_IMM(ir, IREG_tag(-1), TAG_VALID);
    fpu_PUSH(block, ir);

    return op_pc;
}
uint32_t
ropFLDZ(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_PUSH);
    uop_MOV_IMM(ir, IREG_temp0, 0);
    uop_MOV_DOUBLE_INT(ir, IREG_ST(-1), IREG_temp0);
    uop_MOV_IMM(ir, IREG_tag(-1), TAG_VALID);
    fpu_PUSH(block, ir);

    return op_pc;
}

/* Beige (Phase 2e): FLDL2T, FLDL2E, FLDPI, FLDLG2 and FLDLN2 push the
   doubles the legacy interpreter pushes (opFLDL2T... in x87_ops_misc.h;
   FLDLN2's by its bit pattern, x87_push_u64), tagged valid, whatever RC
   says, as it does. A push onto an occupied ST(7) goes to the interpreter
   (the stack guard). The double is loaded from memory, which only the
   x86-64 and arm64 backends do for a double register (UOP_MOV_REG_PTR);
   compiled on x86-64 only. */
static const union {
    double   d;
    uint64_t q;
} fld_constants[5] = {
    { .d = 3.3219280948873623 },    /*FLDL2T*/
    { .d = 1.4426950408889634 },    /*FLDL2E*/
    { .d = 3.141592653589793 },     /*FLDPI*/
    { .d = 0.3010299956639812 },    /*FLDLG2*/
    { .q = 0x3fe62e42fefa39f0ULL }, /*FLDLN2*/
};

uint32_t
ropFLD_CONST(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
#if defined __amd64__ || defined _M_X64
    const int idx = (fetchdat & 0xff) - 0xe9; /*D9 E9-ED*/

    (void) opcode;
    if ((idx < 0) || (idx > 4))
        return 0;
    uop_FP_ENTER(ir);
    codegen_fpu_guard_stack(ir, fetchdat, op_32, op_pc - 1, NULL, FPU_GUARD_PUSH);
    uop_MOV_REG_PTR(ir, IREG_temp0_D, (void *) &fld_constants[idx].d);
    uop_MOV(ir, IREG_ST(-1), IREG_temp0_D);
    uop_MOV_IMM(ir, IREG_tag(-1), TAG_VALID);
    fpu_PUSH(block, ir);

    return op_pc;
#else
    (void) block;
    (void) ir;
    (void) opcode;
    (void) fetchdat;
    (void) op_32;
    (void) op_pc;
    return 0;
#endif
}
