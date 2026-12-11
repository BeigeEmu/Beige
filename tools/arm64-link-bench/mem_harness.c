/* Test bench for the arm64 load and store routines (tools/arm64-link-bench/
   run-mem.sh): the plain build and the build in x86's order (mem_tso.h), both
   run in unicorn by run_mem.py on the fast paths -- a lookup table's hit, and
   a store to a tracked RAM page. Reuses the link bench's harness (its
   allocator, stubs and loader). */
#include "harness.c"

/* At code generation the backend maps call targets for the CPU_FX copy
   (cpu_fx.c): here they stay as they are. */
void *
cpu_fx_call_target(void *p)
{
    return p;
}

/* Branch reach for the backend's B.cond templates: everything here sits in
   one arena, well within +/- 1 MB */
bool
codegen_allocator_can_branch_imm19(const uint8_t *src, const void *dst)
{
    const intptr_t d = (intptr_t) dst - (intptr_t) src;

    return d >= -(1 << 20) && d < (1 << 20) && !(d & 3);
}

bool
codegen_allocator_contains_host_ptr(const void *p)
{
    return (const uint8_t *) p >= arena && (const uint8_t *) p < arena + sizeof(arena);
}

bool
codegen_allocator_can_branch_imm26(const uint8_t *src, const void *dst)
{
    const intptr_t d = (intptr_t) dst - (intptr_t) src;

    return d >= -(1 << 27) && d < (1 << 27) && !(d & 3);
}

bool
codegen_allocator_can_branch_imm14(const uint8_t *src, const void *dst)
{
    const intptr_t d = (intptr_t) dst - (intptr_t) src;

    return d >= -(1 << 15) && d < (1 << 15) && !(d & 3);
}

void *
codegen_allocator_veneer(const void *src, const void *dst)
{
    (void) src;
    (void) dst;
    return NULL;
}

/* As codegen_backend_arm64_uops.c has it (the slow paths read the abort flag) */
void
codegen_direct_read_8(codeblock_t *block, int host_reg, void *p)
{
    host_arm64_LDRB_IMM_W(block, host_reg, REG_CPUSTATE, (uintptr_t) p - (uintptr_t) &cpu_state);
}

/* The routines, [ordered][n]: loads byte, word, long, word_ea, long_ea,
   quad, single, double; then stores byte, word, long, quad, single, double */
void    *h_mem_rout[2][14];
void    *h_mem_rep[2]; /* REP MOVSB a32, plain and ordered */
uint8_t *h_mem_end[2]; /* where each build ended */

static uintptr_t h_rl[16];
static uintptr_t h_wl[16];
static page_t   *h_pl[16];
static page_t    h_page_t;
static uint64_t  h_bdm[64];
static uint64_t  h_bcpm[64];
uint8_t          h_ram[2][4096] __attribute__((aligned(4096)));

void
h_mem_build(void)
{
    block_write_data = codeblock_allocator_get_ptr(NULL);
    block_pos        = 0;
    for (int ordered = 0; ordered < 2; ordered++) {
        build_loadstore_routines(&h_dummy, ordered);
        h_mem_rout[ordered][0]  = codegen_mem_load_byte;
        h_mem_rout[ordered][1]  = codegen_mem_load_word;
        h_mem_rout[ordered][2]  = codegen_mem_load_long;
        h_mem_rout[ordered][3]  = codegen_mem_load_word_ea;
        h_mem_rout[ordered][4]  = codegen_mem_load_long_ea;
        h_mem_rout[ordered][5]  = codegen_mem_load_quad;
        h_mem_rout[ordered][6]  = codegen_mem_load_single;
        h_mem_rout[ordered][7]  = codegen_mem_load_double;
        h_mem_rout[ordered][8]  = codegen_mem_store_byte;
        h_mem_rout[ordered][9]  = codegen_mem_store_word;
        h_mem_rout[ordered][10] = codegen_mem_store_long;
        h_mem_rout[ordered][11] = codegen_mem_store_quad;
        h_mem_rout[ordered][12] = codegen_mem_store_single;
        h_mem_rout[ordered][13] = codegen_mem_store_double;
        h_mem_rep[ordered]      = &block_write_data[block_pos];
        build_rep_routine(&h_dummy, 0, 0, 1, codegen_rep_run[0][0][1], ordered);
        h_mem_end[ordered] = &block_write_data[block_pos];
        codegen_alloc(&h_dummy, BLOCK_MAX - 4); /* the next build in a chunk of its own */
    }
}

/* Guest page 5 is h_ram[0] for reads and writes through the tables; page 6
   has no write entry and is the tracked RAM page h_ram[1] (page_lookup). */
void
h_mem_setup(void)
{
    memset(&cpu_states[0], 0, sizeof(cpu_state_t));
    for (int i = 0; i < 16; i++) {
        h_rl[i] = (uintptr_t) -1;
        h_wl[i] = (uintptr_t) -1;
        h_pl[i] = NULL;
    }
    for (int i = 0; i < 4096; i++) {
        h_ram[0][i] = (uint8_t) (i * 7 + 1);
        h_ram[1][i] = (uint8_t) (i * 5 + 3);
    }
    h_rl[5] = (uintptr_t) h_ram[0] - 0x5000;
    h_wl[5] = (uintptr_t) h_ram[0] - 0x5000;
    h_rl[6] = (uintptr_t) h_ram[1] - 0x6000;
    memset(&h_page_t, 0, sizeof(h_page_t));
    memset(h_bdm, 0, sizeof(h_bdm));
    memset(h_bcpm, 0, sizeof(h_bcpm));
    h_page_t.write_b                = mem_write_ramb_page;
    h_page_t.write_w                = mem_write_ramw_page;
    h_page_t.write_l                = mem_write_raml_page;
    h_page_t.mem                    = h_ram[1];
    h_page_t.evict_prev             = 0; /* already on the evict list */
    h_page_t.byte_dirty_mask        = h_bdm;
    h_page_t.byte_code_present_mask = h_bcpm;
    h_pl[6]                         = &h_page_t;
    readlookup2                     = h_rl;
    writelookup2                    = h_wl;
    page_lookup                     = h_pl;
    codegen_in_recompile            = 0;
    cpu_dr_armed                    = 0;
}

void    *h_ram_p      = h_ram;
uint64_t h_dirty_mask_p(void) { return h_page_t.dirty_mask; }
uint64_t h_bdm_word(int i) { return h_bdm[i]; }
