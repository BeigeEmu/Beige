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

/*BEIGE_SSE_JIT, a bit mask of what is compiled (default 7, everything): 1
  the moves and logic, 2 the arithmetic under MXCSR, 4 the instructions on
  MMX registers. For measuring and for finding a fault; read at
  codegen_init()*/
int codegen_sse_jit = 7;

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

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 1))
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

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 1))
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

/*ANDPS (0F 54), ANDNPS (55), ORPS (56), XORPS (57): sse_logic, exact*/
static uint32_t
rop_sse_logic(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc, int kind)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 1))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_XMM(fetchdat & 7);
    else {
        sse_load128(block, ir, fetchdat, op_32, &op_pc, 1, IREG_temp0_DQ);
        src = IREG_temp0_DQ;
    }
    switch (kind) {
        case 0:
            uop_AND(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src);
            break;
        case 1:
            uop_ANDN(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src);
            break;
        case 2:
            uop_OR(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src);
            break;
        default:
            uop_XOR(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src);
            break;
    }

    return op_pc + 1;
}

uint32_t
ropANDPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_logic(block, ir, fetchdat, op_32, op_pc, 0);
}
uint32_t
ropANDNPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_logic(block, ir, fetchdat, op_32, op_pc, 1);
}
uint32_t
ropORPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_logic(block, ir, fetchdat, op_32, op_pc, 2);
}
uint32_t
ropXORPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_logic(block, ir, fetchdat, op_32, op_pc, 3);
}

/*Packed single arithmetic: SQRTPS (0F 51), ADDPS (58), MULPS (59), SUBPS
  (5C), MINPS (5D), DIVPS (5E), MAXPS (5F), CMPPS (C2, register form): the
  interpreter's sse_arith/sse_cmp with the host's instruction (UOP_SSE_MATH).
  Built only while every MXCSR exception is masked; otherwise, and for
  RCPPS/RSQRTPS (Beige's approximations are not the host's), the handler*/
static uint32_t
rop_sse_math(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int      dest_reg = (fetchdat >> 3) & 7;
    int      src;
    uint32_t imm = opcode;

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 2) || ((cpu_sse.mxcsr & 0x1f80) != 0x1f80))
        return 0;
    if (opcode == 0xc2) {
        const int ib = sse_read_imm8(fetchdat, op_32, op_pc);

        if (ib < 0)
            return 0;
        imm |= (ib & 7) << 8;
    }

    sse_enter(ir);
    codegen_sse_math_class(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_XMM(fetchdat & 7);
    else {
        sse_load128(block, ir, fetchdat, op_32, &op_pc, 1, IREG_temp0_DQ);
        src = IREG_temp0_DQ;
    }
    uop_SSE_MATH(ir, IREG_XMM(dest_reg), IREG_XMM(dest_reg), src, imm);
    if (opcode == 0xc2) {
        codegen_mark_code_present(block, cs + op_pc + 1, 1);
        return op_pc + 2;
    }

    return op_pc + 1;
}

/*MOVMSKPS r32, xmm (0F 50): a register only (the memory form's #UD is the
  handler's, after SSE_ENTER)*/
uint32_t
ropMOVMSKPS(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 1) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    sse_enter(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, IREG_32((fetchdat >> 3) & 7), IREG_XMM(fetchdat & 7), IREG_XMM(fetchdat & 7), 0x50);

    return op_pc + 1;
}

/*SSE's new MMX instructions (MMX's rules: SSE_MMX_ENTER is SSE present, then
  MMX_ENTER, which uop_MMX_ENTER is). The source is an MMX register or an
  m64 (no alignment), as MMX_GETSRC*/
static int
sse_mmx_src(codeblock_t *block, ir_data_t *ir, uint32_t fetchdat, uint32_t op_32, uint32_t *op_pc)
{
    x86seg *target_seg;

    if ((fetchdat & 0xc0) == 0xc0)
        return IREG_MM(fetchdat & 7);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, op_pc, op_32, 0);
    codegen_check_seg_read(block, ir, target_seg);
    CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 7);
    uop_MEM_LOAD_REG(ir, IREG_temp0_Q, ireg_seg_base(target_seg), IREG_eaaddr);
    return IREG_temp0_Q;
}

/*PMINUB (0F DA), PMAXUB (DE), PAVGB (E0), PAVGW (E3), PMULHUW (E4), PMINSW
  (EA), PMAXSW (EE), PSADBW (F6): sse_mmx_op*/
uint32_t
ropSSE_MMX_OP(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 4))
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_mmx_src(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, opcode);

    return op_pc + 1;
}

/*PSHUFW mm, mm/m64, imm8 (0F 70)*/
uint32_t
ropPSHUFW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;
    int ib;

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 4))
        return 0;
    ib = sse_read_imm8(fetchdat, op_32, op_pc);
    if (ib < 0)
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    src = sse_mmx_src(block, ir, fetchdat, op_32, &op_pc);
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, 0x70 | (ib << 8));
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    return op_pc + 2;
}

/*PINSRW mm, r32/m16, imm8 (0F C4)*/
uint32_t
ropPINSRW(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    int dest_reg = (fetchdat >> 3) & 7;
    int src;
    int ib;

    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 4))
        return 0;
    ib = sse_read_imm8(fetchdat, op_32, op_pc);
    if (ib < 0)
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    if ((fetchdat & 0xc0) == 0xc0)
        src = IREG_32(fetchdat & 7);
    else {
        x86seg *target_seg;

        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);
        codegen_check_seg_read(block, ir, target_seg);
        CHECK_SEG_LIMITS(block, ir, target_seg, IREG_eaaddr, 1);
        uop_MEM_LOAD_REG(ir, IREG_temp0_W, ireg_seg_base(target_seg), IREG_eaaddr);
        uop_MOVZX(ir, IREG_temp0, IREG_temp0_W);
        src = IREG_temp0;
    }
    uop_SSE_INT(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), src, 0xc4 | (ib << 8));
    codegen_mark_code_present(block, cs + op_pc + 1, 1);

    return op_pc + 2;
}

/*PMOVMSKB r32, mm (0F D7): a register only*/
uint32_t
ropPMOVMSKB(codeblock_t *block, ir_data_t *ir, UNUSED(uint8_t opcode), uint32_t fetchdat, UNUSED(uint32_t op_32), uint32_t op_pc)
{
    if (!cpu_has_feature(CPU_FEATURE_SSE) || !(codegen_sse_jit & 4) || ((fetchdat & 0xc0) != 0xc0))
        return 0;

    uop_MMX_ENTER(ir);
    codegen_mark_code_present(block, cs + op_pc, 1);
    uop_SSE_INT(ir, IREG_32((fetchdat >> 3) & 7), IREG_MM(fetchdat & 7), IREG_MM(fetchdat & 7), 0xd7);

    return op_pc + 1;
}

uint32_t
ropSSE_MATH(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc)
{
    return rop_sse_math(block, ir, opcode, fetchdat, op_32, op_pc);
}

#endif
