#include <stdint.h>
#include <stdlib.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/plat_unused.h>

#include "x86.h"
#include "x86_ops.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_io.h"

#if defined __amd64__ || defined _M_X64
extern OpFn dynarec_io_call_for(OpFn handler); /*386_dynarec_ops.c*/

/*BEIGE_IO_JIT=0 hands IN and OUT over to the interpreter as before (read
  once, at the first one compiled)*/
static int
codegen_io_jit(void)
{
    static int on = -1;

    if (on < 0)
        on = (getenv("BEIGE_IO_JIT") == NULL) || (atoi(getenv("BEIGE_IO_JIT")) != 0);
    return on;
}
#endif

/*Beige (dynarec Phase 2b): IN and OUT, E4-E7 (port in the immediate) and
  EC-EF (port in DX), 8, 16 and 32 bits. Not compiled: the interpreter's own
  handler is called as an ordered call through dynarec_io_call_for()'s
  wrapper, instead of the hand-over's full barrier, so the block keeps its
  cached registers across it. The call is UOP_CALL_REP_STRING's: a C routine
  with an immediate argument (fetchdat), an order barrier that leaves the
  block on a nonzero answer (no new uop, no backend change). Everything the hand-over stores for the
  handler is stored the same way: oldpc, pc (the immediate's address for
  E4-E7, which the handler's getbytef() steps past, as from a hand-over), the
  cycles so far (codegen_accumulate_flush, before the call: a PIT or ACPI
  timer read sees them) and every register, written back by the order
  barrier, so the handler's I/O permission check, #GP and exception frame see
  the state before the instruction. The call leaves the block on a nonzero
  answer, at the fault or past the instruction: see dynarec_io_call() for
  every case. After it EAX (an IN) and the cycle count (io_delay) are read
  back. The timing model charges the instruction, as for a hand-over, whose
  handler charges nothing either.
  Left to the hand-over: arm64 and the other backends; the 486 debug
  registers option (the after-op RF handling); a block that loads its
  immediates from memory (CODEBLOCK_NO_IMMEDIATES), for E4-E7; and a table
  that holds another handler for the opcode.*/
uint32_t
ropIN_OUT(codeblock_t *block, ir_data_t *ir, uint8_t opcode, UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
#if defined __amd64__ || defined _M_X64
    const int is_imm = !(opcode & 0x08);
    const int is_in  = !(opcode & 0x02);
    OpFn      call;

    if (cpu_debug_regs_486 || !codegen_io_jit())
        return 0;
    if (is_imm && (block->flags & CODEBLOCK_NO_IMMEDIATES))
        return 0;
    call = dynarec_io_call_for(x86_dynarec_opcodes[(opcode | op_32) & 0x3ff]);
    if (!call)
        return 0;

    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    codegen_accumulate_flush(ir);
    if (is_imm) {
        const uint8_t port = fastreadb(cs + op_pc);

        codegen_mark_code_present(block, cs + op_pc, 1);
        uop_CALL_REP_STRING(ir, call, port);
    } else
        uop_CALL_REP_STRING(ir, call, 0);
    if (is_in)
        uop_MOV_REG_PTR(ir, IREG_EAX, &EAX);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);
    codegen_fpu_sf_reset(); /*a write to F0h asserts IGNNE#*/
    /*As after a hand-over (codegen.c): the tags are not taken as known*/
    codegen_fpu_tag_valid = 0;
    codegen_fpu_tag_empty = 0;

    return op_pc + (is_imm ? 1 : 0);
#else
    (void) block;
    (void) ir;
    (void) opcode;
    (void) op_32;
    (void) op_pc;
    return 0;
#endif
}

#if defined __amd64__ || defined _M_X64
extern OpFn dynarec_rdtsc_call_for(OpFn handler); /*386_dynarec_ops.c*/

/*BEIGE_RDTSC_JIT=0 hands RDTSC over to the interpreter as before (read once,
  at the first one compiled)*/
static int
codegen_rdtsc_jit(void)
{
    static int on = -1;

    if (on < 0)
        on = (getenv("BEIGE_RDTSC_JIT") == NULL) || (atoi(getenv("BEIGE_RDTSC_JIT")) != 0);
    return on;
}
#endif

/*Beige (dynarec Phase 2f): RDTSC (0F 31). As IN and OUT above: the
  interpreter's own opRDTSC, called through dynarec_rdtsc_call_for()'s
  wrapper as an ordered call (UOP_CALL_REP_STRING) instead of the hand-over's
  full barrier. Everything the hand-over gives the handler is given the same
  way and in the same order: the cycles so far (codegen_accumulate_flush, the
  hand-over's own first step), pc past the instruction, oldpc at it, and
  every register, written back by the order barrier. So the handler's
  update_tsc() adds exactly the cycles a hand-over's would, the value read is
  the same, and a due timer runs at the same point; its #UD (no TSC: pc put
  back to oldpc by the handler) and its #GP (CR4.TSD at CPL > 0) see the state
  before the instruction. A nonzero answer leaves the block (the fault, a
  reset from the timer run, see dynarec_rdtsc_call()), and an SMI the timer
  run raised leaves through the SMI exit after the call, as after a
  hand-over. EDX:EAX and the cycle count are read back after it. The timing
  model charges the instruction, as for a hand-over (CLOCK_CYCLES is empty
  in the dynarec's handlers).
  Left to the hand-over: arm64 and the other backends, the 486 debug
  registers option (the hand-over's after-op RF handling), and a table that
  holds another handler for 0F 31.*/
uint32_t
ropRDTSC(UNUSED(codeblock_t *block), ir_data_t *ir, UNUSED(uint8_t opcode), UNUSED(uint32_t fetchdat), uint32_t op_32, uint32_t op_pc)
{
#if defined __amd64__ || defined _M_X64
    OpFn call;

    if (cpu_debug_regs_486 || !codegen_rdtsc_jit())
        return 0;
    call = dynarec_rdtsc_call_for(x86_dynarec_opcodes_0f[(0x31 | op_32) & 0x3ff]);
    if (!call)
        return 0;

    codegen_accumulate_flush(ir);
    uop_MOV_IMM(ir, IREG_pc, op_pc);
    uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);
    uop_CALL_REP_STRING(ir, call, 0);
    /*The MediaGX takes a pending SMI after an interpreter handler
      (codegen_smi_exits() in codegen.c)*/
    if (is_gxm)
        uop_SMI_EXIT(ir);
    uop_MOV_REG_PTR(ir, IREG_EAX, &EAX);
    uop_MOV_REG_PTR(ir, IREG_EDX, &EDX);
    uop_MOV_REG_PTR(ir, IREG_cycles, &cpu_state._cycles);
    /*As after a hand-over (codegen.c): the tags are not taken as known*/
    codegen_fpu_tag_valid = 0;
    codegen_fpu_tag_empty = 0;

    return op_pc;
#else
    (void) ir;
    (void) op_32;
    (void) op_pc;
    return 0;
#endif
}
