/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What codegen_ir.c reaches outside itself, for codegen_ir_jump_test.cpp: a
   register allocator that does nothing, and a backend that writes no code but
   records where each jump was sent. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/mem.h>
#include <beige/plat_unused.h>

#include "codegen.h"
#include "codegen_allocator.h"
#include "codegen_backend.h"
#include "codegen_ir.h"
#include "codegen_accumulate.h"
#include "codegen_reg.h"
#include "x86.h"
#include "x86_flags.h"
#include "x86seg_common.h"
#include "x86seg.h"
#include "codegen_ops_helpers.h"
#include "codegen_ops_jit_wrappers.h"
#include "codegen_ir_jump_stubs.h"

cpu_state_t   cpu_states[1];
uint8_t      *block_write_data;
int           block_pos;
void         *codegen_exit_rout;
void         *codegen_gpf_rout;
void         *codegen_ss_rout;
int           codegen_fp_rc;
uint8_t       codegen_fpu_tag_valid;
uint8_t       codegen_fpu_tag_empty;
int           codegen_reg_in_place;
int           codegen_jit_stats;
uint64_t      codegen_jstat[JSTAT_NR];
uint8_t       reg_last_version[IREG_COUNT];
uint64_t      reg_touched[(IREG_COUNT + 63) / 64];
uint64_t      dirty_ir_regs[2];
uint64_t      ireg_permanent_mask[2];
reg_version_t reg_version[IREG_COUNT][256];
uint16_t      reg_dead_list;
ir_reg_t      invalid_ir_reg = { IREG_INVALID, 0 };
int           max_version_refcount;

void fatal(UNUSED(const char *fmt), ...) { abort(); }

/* The instruction side: no loop, no flag reads, no cycles. */
uint8_t *codeblock_allocator_get_ptr(UNUSED(struct mem_block_t *block)) { return NULL; }
void     codegen_accumulate_begin(void) { }
void     codegen_accumulate_copy(UNUSED(ir_data_t *ir), UNUSED(int pos)) { }
int      codegen_accumulate_unroll(UNUSED(ir_data_t *ir), UNUSED(int first), UNUSED(int start), UNUSED(int branch)) { return 0; }
void     codegen_set_loop_start(UNUSED(ir_data_t *ir), UNUSED(int first_instruction)) { }
int      codegen_get_loop_timing(UNUSED(int first_instruction)) { return 0; }
void     codegen_exit_end_charge_clear(void) { }
int      codegen_exit_cycles(UNUSED(int held)) { return 0; }
void     codegen_record_exit(UNUSED(int pos), UNUSED(int held)) { }
int      codegen_flags_inline_sites(const codegen_flags_inline_t **sites) { *sites = NULL; return 0; }
int      codegen_flags_read_sites(const codegen_flags_read_t **sites) { *sites = NULL; return 0; }
int      codegen_flags_is_rebuild_c(UNUSED(const void *p)) { return 0; }
int      codegen_flags_is_rebuild_zpna(UNUSED(const void *p)) { return 0; }
void     jit_flags_rebuild(void) { }
void     jit_flags_rebuild_v(void) { }
int      jit_CF_SET(void) { return 0; }
int      jit_NF_SET(void) { return 0; }
int      jit_PF_SET(void) { return 0; }
int      jit_VF_SET(void) { return 0; }
int      jit_ZF_SET(void) { return 0; }

/* The limit tests left to the slow path: none here */
void  mem_lookup_hi_start(void) { }
void *codegen_build_late_routine(UNUSED(codeblock_t *block), UNUSED(void *routine), UNUSED(int kind), UNUSED(int size)) { return NULL; }

/* The register allocator: the uops under test use no registers. */
int           reg_is_native_size(UNUSED(ir_reg_t ir_reg)) { return 1; }
int           ireg_is_byte_accessed(UNUSED(int ireg)) { return 0; }
void          codegen_reg_mark_as_required(void) { }
void          codegen_reg_process_dead_list(UNUSED(ir_data_t *ir)) { }
void          codegen_reg_flush(UNUSED(ir_data_t *ir), UNUSED(codeblock_t *block)) { }
void          codegen_reg_flush_invalidate(UNUSED(ir_data_t *ir), UNUSED(codeblock_t *block)) { }
void          codegen_reg_drop_cycles(void) { }
void          codegen_reg_alloc_register(UNUSED(ir_reg_t d), UNUSED(ir_reg_t a), UNUSED(ir_reg_t b), UNUSED(ir_reg_t c)) { }
ir_host_reg_t codegen_reg_alloc_read_reg(UNUSED(codeblock_t *block), UNUSED(ir_reg_t ir_reg), UNUSED(int *host_reg_idx)) { return 0; }
ir_host_reg_t codegen_reg_alloc_write_reg(UNUSED(codeblock_t *block), UNUSED(ir_reg_t ir_reg)) { return 0; }
int           codegen_reg_is_loaded(UNUSED(ir_reg_t ir_reg)) { return 0; }
void          codegen_reg_write_imm(UNUSED(codeblock_t *block), UNUSED(ir_reg_t ir_reg), UNUSED(uint32_t imm_data)) { }
void          codegen_reg_rename(UNUSED(codeblock_t *block), UNUSED(ir_reg_t src), UNUSED(ir_reg_t dst)) { }
void          codegen_reg_loaded_from_home(UNUSED(ir_reg_t dest), UNUSED(const void *p), UNUSED(int bytes)) { }
#ifdef CODEGEN_BACKEND_HAS_LAZY_WRITEBACK
int                  codegen_lazy_fp;
int                  codegen_lazy_fp_on;
int                  codegen_lazy_check_on;
codegen_lazy_list_t *codegen_lazy_site;
void codegen_reg_defer_imm(UNUSED(codeblock_t *block), UNUSED(ir_reg_t ir_reg), UNUSED(uint32_t imm_data)) { }
void codegen_reg_alias_store_all(UNUSED(codeblock_t *block)) { }
int  codegen_reg_alias(UNUSED(codeblock_t *block), UNUSED(ir_reg_t dst), UNUSED(ir_reg_t src)) { return 0; }
void codegen_reg_flush_lazy(UNUSED(ir_data_t *ir), UNUSED(codeblock_t *block)) { }
#endif
#ifdef CODEGEN_BACKEND_HAS_COLD_REGION
void codegen_reg_cold_snapshot(void) { }
void codegen_reg_cold_restore(void) { }
int  codegen_reg_cold_can_rejoin(void) { return 1; }
void codegen_reg_cold_rejoin(UNUSED(codeblock_t *block)) { }
void codegen_reg_cold_drop(UNUSED(codeblock_t *block), UNUSED(int ireg)) { }
#endif
#ifdef CODEGEN_BACKEND_HAS_SSE_MXCSR
void codegen_mxcsr_before(UNUSED(codeblock_t *block), UNUSED(uop_t *uop)) { }
void codegen_mxcsr_leave(UNUSED(codeblock_t *block)) { }
void codegen_mxcsr_cold_branch(UNUSED(codeblock_t *block), UNUSED(int plain)) { }
void codegen_mxcsr_cold_end(UNUSED(codeblock_t *block), UNUSED(int rejoin)) { }
#endif

/* The backend: a uop's "code" is one place in jump_site[], in order. A jump
   leaves its place in uop->p, as the real ones leave the branch to fill in,
   and codegen_set_jump_dest() notes how much code there was when it was
   filled in, which is where the jump goes. */
static jump_site_t jump_sites[JUMP_SITES_MAX];
static int         code_len;

static int
emit_uop(UNUSED(codeblock_t *block), uop_t *uop)
{
    if (code_len >= JUMP_SITES_MAX)
        abort();
    if (uop->type & UOP_TYPE_JUMP)
        uop->p = &jump_sites[code_len];
    code_len++;
    return 0;
}

const uOpFn uop_handlers[UOP_MAX] = { [0 ... UOP_MAX - 1] = emit_uop };

void codegen_backend_prologue(UNUSED(codeblock_t *block)) { }
void codegen_backend_epilogue(UNUSED(codeblock_t *block)) { }

void
codegen_set_jump_dest(UNUSED(codeblock_t *block), void *p)
{
    jump_site_t *site = (jump_site_t *) p;

    site->dest = code_len;
    site->times_set++;
}

/* The test's side: block of nr uops, uop c a jump to dest[c] (-1: a plain
   uop), compiled; sites[c] says where each one went. */
void
jump_test_compile(const int *dest, int nr, jump_site_t *sites)
{
    static codeblock_t block;
    ir_data_t         *ir;

    if (nr < 1 || nr > JUMP_SITES_MAX)
        abort();
    memset(jump_sites, 0, sizeof(jump_sites));
    code_len = 0;
    for (int c = 0; c < JUMP_SITES_MAX; c++)
        jump_sites[c].dest = -1;

    ir = codegen_ir_init();
    for (int c = 0; c < nr; c++) {
        if (dest[c] >= 0)
            ir->uops[uop_JMP_DEST(ir)].jump_dest_uop = dest[c];
        else
            uop_NOP_BARRIER(ir);
    }
    codegen_ir_compile(ir, &block);

    memcpy(sites, jump_sites, nr * sizeof(jump_site_t));
}
