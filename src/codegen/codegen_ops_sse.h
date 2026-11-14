/*Beige: the recompiler's SSE instructions (codegen_ops_sse.c), x86-64 hosts only*/
#ifndef _CODEGEN_OPS_SSE_H_
#define _CODEGEN_OPS_SSE_H_

#if defined __amd64__ || defined _M_X64
int codegen_sse_enter(void);

uint32_t ropMOVUPS_x_xm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVAPS_x_xm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVUPS_xm_x(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVAPS_xm_x(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropXORPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);

#    define ROP_SSE_MOVUPS_LOAD  ropMOVUPS_x_xm
#    define ROP_SSE_MOVUPS_STORE ropMOVUPS_xm_x
#    define ROP_SSE_MOVAPS_LOAD  ropMOVAPS_x_xm
#    define ROP_SSE_MOVAPS_STORE ropMOVAPS_xm_x
#    define ROP_SSE_XORPS        ropXORPS
#else
#    define ROP_SSE_MOVUPS_LOAD  NULL
#    define ROP_SSE_MOVUPS_STORE NULL
#    define ROP_SSE_MOVAPS_LOAD  NULL
#    define ROP_SSE_MOVAPS_STORE NULL
#    define ROP_SSE_XORPS        NULL
#endif

#endif
