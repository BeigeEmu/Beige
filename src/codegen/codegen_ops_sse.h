/*Beige: the recompiler's SSE instructions (codegen_ops_sse.c), x86-64 hosts only*/
#ifndef _CODEGEN_OPS_SSE_H_
#define _CODEGEN_OPS_SSE_H_

#if defined __amd64__ || defined _M_X64
int codegen_sse_enter(void);

uint32_t ropMOVUPS_x_xm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVAPS_x_xm(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVUPS_xm_x(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVAPS_xm_x(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropANDPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropANDNPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropORPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropXORPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropSSE_MATH(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropMOVMSKPS(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropSSE_MMX_OP(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropPSHUFW(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropPINSRW(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);
uint32_t ropPMOVMSKB(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32, uint32_t op_pc);

#    define ROP_SSE_MOVUPS_LOAD  ropMOVUPS_x_xm
#    define ROP_SSE_MOVUPS_STORE ropMOVUPS_xm_x
#    define ROP_SSE_MOVAPS_LOAD  ropMOVAPS_x_xm
#    define ROP_SSE_MOVAPS_STORE ropMOVAPS_xm_x
#    define ROP_SSE_XORPS        ropXORPS
#    define ROP_SSE_ANDPS        ropANDPS
#    define ROP_SSE_ANDNPS       ropANDNPS
#    define ROP_SSE_ORPS         ropORPS
#    define ROP_SSE_MATH         ropSSE_MATH
#    define ROP_SSE_MOVMSKPS     ropMOVMSKPS
#    define ROP_SSE_MMX_OP       ropSSE_MMX_OP
#    define ROP_SSE_PSHUFW       ropPSHUFW
#    define ROP_SSE_PINSRW       ropPINSRW
#    define ROP_SSE_PMOVMSKB     ropPMOVMSKB
#else
#    define ROP_SSE_MOVUPS_LOAD  NULL
#    define ROP_SSE_MOVUPS_STORE NULL
#    define ROP_SSE_MOVAPS_LOAD  NULL
#    define ROP_SSE_MOVAPS_STORE NULL
#    define ROP_SSE_XORPS        NULL
#    define ROP_SSE_ANDPS        NULL
#    define ROP_SSE_ANDNPS       NULL
#    define ROP_SSE_ORPS         NULL
#    define ROP_SSE_MATH         NULL
#    define ROP_SSE_MOVMSKPS     NULL
#    define ROP_SSE_MMX_OP       NULL
#    define ROP_SSE_PSHUFW       NULL
#    define ROP_SSE_PINSRW       NULL
#    define ROP_SSE_PMOVMSKB     NULL
#endif

#endif
