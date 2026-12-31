/* Test bench for the arm64 load and store routines (tools/arm64-link-bench/
   run-mem.sh): the plain build and the build in x86's order (mem_tso.h), both
   run in unicorn by run_mem.py on the fast paths -- a lookup table's hit, and
   a store to a tracked RAM page. Reuses the link bench's harness (its
   allocator, stubs and loader). */
#define BENCH_WITH_UOPS
#include "harness.c"
#include "codegen_backend_arm64_uops.c"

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

/* The late routines (codegen_build_late_routine()), as codegen_ir.c keeps
   them: [ordered][routine][kind] */
void *h_late[2][LATE_ROUTINES][LATE_NR];

void
codegen_late_routines_init(codeblock_t *block, int set, void *const routines[LATE_ROUTINES])
{
    for (int c = 0; c < LATE_ROUTINES; c++) {
        for (int k = 0; k < LATE_NR; k++)
            h_late[set][c][k] = codegen_build_late_routine(block, routines[c], k, ((c % 6) == 1) ? 2 : 4);
    }
}

void *
codegen_mem_late_rout(void *routine, const uop_t *uop)
{
    (void) routine;
    (void) uop;
    return NULL;
}

int h_faults[2]; /* #GP, #SS */

void
x86gpf(char *s, uint16_t error)
{
    (void) s;
    (void) error;
    h_faults[0]++;
    cpu_state.abrt = 1;
}

void
x86ss(char *s, uint16_t error)
{
    (void) s;
    (void) error;
    h_faults[1]++;
    cpu_state.abrt = 1;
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

/* The VGA window (vga_window, cpu.h): kind 0 packed, 1 IBM's chain 4, 2 one
   plane. h_ram[] is its memory, h_marks[] its marks (changed or marks). */
uint64_t h_marks[64];
void    *h_pages[256]; /* page_lookup and writelookup2 for A0000 */

void
h_vga_setup(int kind, int wide, uint32_t base)
{
    static uintptr_t none[256];

    for (int i = 0; i < 256; i++) {
        none[i]    = (uintptr_t) -1;
        h_pages[i] = NULL;
    }
    writelookup2         = none;
    page_lookup          = (page_t **) h_pages;
    memset(h_marks, 0, sizeof(h_marks));
    memset(h_ram, 0, sizeof(h_ram));
    vga_window.vram      = &h_ram[0][0];
    vga_window.changed   = (uint8_t *) h_marks;
    vga_window.marks     = wide ? h_marks : NULL;
    vga_window.mark      = 0x1122334455667788ULL;
    vga_window.shift     = wide ? 8 : 12;
    vga_window.frames    = 0x5a;
    vga_window.base      = base;
    vga_window.spread    = (kind == 0) ? 0 : ((kind == 1) ? ~3u : ~0u);
    vga_window.turn      = (kind == 1) ? 0x0c : 0;
    vga_window.len       = 0x10000;
    vga_window.charge[0] = 3;
    vga_window.charge[1] = 5;
    vga_window.charge[2] = 9;
    cycles               = 1000;
}

uint32_t
h_cycles(void)
{
    return (uint32_t) cycles;
}

void
h_limits(uint32_t ds_low, uint32_t ss_low)
{
    cpu_state.seg_ds.limit_low = ds_low;
    cpu_state.seg_ss.limit_low = ss_low;
    h_faults[0] = h_faults[1] = 0;
}

void    *h_ram_p      = h_ram;
uint64_t h_dirty_mask_p(void) { return h_page_t.dirty_mask; }
uint64_t h_bdm_word(int i) { return h_bdm[i]; }

/* The accesses a block makes in place (codegen_mem_load(), codegen_mem_store()
   in codegen_backend_arm64_uops.c) with their paths after the block. The C
   functions they fall back to are stand-ins that say they ran. */
uint32_t h_slow_addr;
uint32_t h_slow_size; /* | 100h for a store */
uint64_t h_slow_data;

static uint64_t
h_slow_read(uint32_t addr, int size)
{
    h_slow_addr = addr;
    h_slow_size = size;
    return 0x8877665544332211ULL;
}

static void
h_slow_write(uint32_t addr, int size, uint64_t val)
{
    h_slow_addr = addr;
    h_slow_size = size | 0x100;
    h_slow_data = val;
}

uint8_t  readmembl(uint32_t addr) { return (uint8_t) h_slow_read(addr, 1); }
uint16_t readmemwl(uint32_t addr) { return (uint16_t) h_slow_read(addr, 2); }
uint32_t readmemll(uint32_t addr) { return (uint32_t) h_slow_read(addr, 4); }
uint64_t readmemql(uint32_t addr) { return h_slow_read(addr, 8); }
void     writemembl(uint32_t addr, uint8_t val) { h_slow_write(addr, 1, val); }
void     writememwl(uint32_t addr, uint16_t val) { h_slow_write(addr, 2, val); }
void     writememll(uint32_t addr, uint32_t val) { h_slow_write(addr, 4, val); }
void     writememql(uint32_t addr, uint64_t val) { h_slow_write(addr, 8, val); }

uint8_t *h_inl;      /* the code: W0 = address, X19 or D8 the register */
uint8_t *h_inl_fast; /* where the paths after the block begin */
uint8_t *h_inl_end;
uint8_t *h_inl_abort; /* codegen_exit_rout: B . */

void
h_inl_build(int ordered, int store, int kind, int imm)
{
    static uop_t uop;
    const int    fp = (kind >= MEM_INL_Q);
    int          reg = fp ? REG_V8 : REG_W19;
    void        *rout;

    switch (kind) {
        case MEM_INL_B:
        case MEM_INL_BH:
            rout = h_mem_rout[ordered][store ? 8 : 0];
            break;
        case MEM_INL_W:
            rout = h_mem_rout[ordered][store ? 9 : 1];
            break;
        case MEM_INL_L:
            rout = h_mem_rout[ordered][store ? 10 : 2];
            break;
        case MEM_INL_Q:
            rout = h_mem_rout[ordered][store ? 11 : 5];
            break;
        case MEM_INL_SINGLE:
            rout = h_mem_rout[ordered][store ? 12 : 6];
            break;
        default:
            rout = h_mem_rout[ordered][store ? 13 : 7];
            break;
    }
    codegen_mem_ordered = ordered;
    block_write_data    = codeblock_allocator_get_ptr(NULL);
    block_pos           = 0;
    h_inl_abort         = block_write_data;
    codegen_exit_rout   = h_inl_abort;
    codegen_addlong(&h_dummy, 0x14000000);
    h_inl = &block_write_data[block_pos];
    codegen_mem_cold_reset();
    host_arm64_STP_PREIDX_X(&h_dummy, REG_X29, REG_X30, REG_XSP, -16);
    if (store)
        codegen_mem_store(&h_dummy, &uop, kind, imm ? -1 : reg, (uint32_t) imm, rout);
    else
        codegen_mem_load(&h_dummy, &uop, kind, reg, rout);
    host_arm64_LDP_POSTIDX_X(&h_dummy, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(&h_dummy, REG_X30);
    h_inl_fast = &block_write_data[block_pos];
    codegen_mem_cold_emit(&h_dummy);
    h_inl_end = &block_write_data[block_pos];
}

void
h_set_abrt(int v)
{
    cpu_state.abrt = v;
}

/* The uops of compiled softfloat x87 code (codegen_ops_fpu_sf.c) on fpu_state,
   built with processor 0 running: op 0 LOAD_PTR_IDX, 1 STORE_PTR_IDX,
   2 STORE_PTR_REG, 3 SWAP_PTR_IDX16. The index is in W20 (and W21), the value
   in W19 or D8. The pointer is st_space[0], or with global one outside
   cpu_state */
uint64_t h_ptr_global[16];

void
h_ptr_build(int op, int size, int global)
{
    static uop_t uop;
    void        *p     = global ? (void *) h_ptr_global : (void *) &fpu_state.st_space[0];
    const int    value = (size == 8) ? (REG_V8 | IREG_SIZE_Q) : (REG_W19 | IREG_SIZE_L);

    block_write_data = codeblock_allocator_get_ptr(NULL);
    block_pos        = 0;
    codegen_addlong(&h_dummy, 0x14000000);
    h_inl = &block_write_data[block_pos];
    memset(&uop, 0, sizeof(uop));
    uop.p        = p;
    uop.imm_data = size;
    switch (op) {
        case 0:
            uop.dest_reg_a_real = value;
            uop.src_reg_a_real  = REG_W20 | IREG_SIZE_L;
            codegen_LOAD_PTR_IDX(&h_dummy, &uop);
            break;
        case 1:
            uop.src_reg_a_real = REG_W20 | IREG_SIZE_L;
            uop.src_reg_b_real = value;
            codegen_STORE_PTR_IDX(&h_dummy, &uop);
            break;
        case 2:
            uop.src_reg_a_real = value;
            codegen_STORE_PTR_REG(&h_dummy, &uop);
            break;
        default:
            uop.src_reg_a_real = REG_W20 | IREG_SIZE_L;
            uop.src_reg_b_real = REG_W21 | IREG_SIZE_L;
            codegen_SWAP_PTR_IDX16(&h_dummy, &uop);
            break;
    }
    host_arm64_RET(&h_dummy, REG_X30);
}

uint64_t
h_ptr_fpu(int cpu)
{
    return (uint64_t) (uintptr_t) &cpu_states[cpu].pc_fpu.st_space[0];
}

uint64_t
h_ptr_state(int cpu)
{
    return (uint64_t) (uintptr_t) &cpu_states[cpu];
}

/* The x87 uops under RC other than nearest (uop_t.fp_rc): op 0 FADD, 1 FSUB,
   2 FMUL, 3 FSQRT, 4 none, then FROUND_S with pc24, D8 and D9 in and D10 out
   (which the caller reads from D8); op 5 is the single store's address in W0
   and value in D8 */
void
h_x87_rc_build(int op, int pc24, int rc_jit)
{
    static uop_t uops[4];
    const int    d8 = REG_V8 | IREG_SIZE_D;
    const int    d9 = REG_V9 | IREG_SIZE_D;
    int          n  = 0;

    memset(uops, 0, sizeof(uops));
    for (int c = 0; c < 4; c++) {
        uops[c].type            = UOP_INVALID;
        uops[c].fp_rc           = rc_jit;
        uops[c].dest_reg_a_real = d8;
        uops[c].src_reg_a_real  = d8;
        uops[c].src_reg_b_real  = d9;
    }
    if (op < 4)
        uops[n++].type = (op == 0) ? UOP_FADD : ((op == 1) ? UOP_FSUB : ((op == 2) ? UOP_FMUL : UOP_FSQRT));
    if (pc24)
        uops[n++].type = UOP_FROUND_S;

    codegen_mem_ordered = 0;
    block_write_data    = codeblock_allocator_get_ptr(NULL);
    block_pos           = 0;
    h_inl_abort         = block_write_data;
    codegen_exit_rout   = h_inl_abort;
    codegen_addlong(&h_dummy, 0x14000000);
    h_inl = &block_write_data[block_pos];
    codegen_mem_cold_reset();
    host_arm64_STP_PREIDX_X(&h_dummy, REG_X29, REG_X30, REG_XSP, -16);
    if (op == 5) {
        uops[0].type           = UOP_MEM_STORE_SINGLE;
        uops[0].src_reg_a_real = REG_W19 | IREG_SIZE_L;
        uops[0].src_reg_b_real = REG_W20 | IREG_SIZE_L;
        uops[0].src_reg_c_real = d8;
        codegen_mem_store_single = h_mem_rout[0][12];
        codegen_MEM_STORE_SINGLE(&h_dummy, &uops[0]);
    } else
        for (int c = 0; c < n; c++)
            uop_handlers[uops[c].type & UOP_MASK](&h_dummy, &uops[c]);
    host_arm64_LDP_POSTIDX_X(&h_dummy, REG_X29, REG_X30, REG_XSP, 16);
    host_arm64_RET(&h_dummy, REG_X30);
    h_inl_fast = &block_write_data[block_pos];
    codegen_mem_cold_emit(&h_dummy);
    h_inl_end = &block_write_data[block_pos];
}

/* What codegen_set_rounding_mode() stores (codegen_backend_arm64.c) */
void
h_set_rc(int rc)
{
    cpu_state.new_fp_control = rc << 3;
    cpu_state.old_fp_control = 0;
}
