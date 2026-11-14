/*Beige: the recompiler's SSE and SSE2 instructions (codegen_ops_sse.c), x86-64
  hosts only; elsewhere the tables stay empty and every one is the handler's*/
#ifndef _CODEGEN_OPS_SSE_H_
#define _CODEGEN_OPS_SSE_H_

#include "codegen_ops.h"

/*The prefixed forms' tables, indexed as recomp_opcodes_0f ((opcode | op_32)
  & 0x1ff): F3 0F, F2 0F and 66 0F, used where codegen.c switches to the
  interpreter's x86_dynarec_opcodes_0f_f3/_f2/_66*/
extern RecompOpFn recomp_opcodes_0f_f3[512];
extern RecompOpFn recomp_opcodes_0f_f2[512];
extern RecompOpFn recomp_opcodes_0f_66[512];

/*Fills them, and the SSE entries of recomp_opcodes_0f and _no_mmx*/
void codegen_sse_tables_init(void);

#if defined __amd64__ || defined _M_X64
int codegen_sse_enter(void);
#endif

#endif
