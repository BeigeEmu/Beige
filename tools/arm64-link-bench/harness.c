/* Test bench for the arm64 block link routine (tools/arm64-link-bench/run.sh):
   built for arm64 with clang, loaded and run in unicorn by run_harness.py. */
#include "codegen_backend_arm64_imm.c"
#include "codegen_backend_arm64_ops.c"
#include "codegen_backend_arm64.c"

/* The allocator: 1 KB chunks of an arena, one after another. */
static uint8_t arena[1 << 20] __attribute__((aligned(4096)));
static int     arena_used;

struct mem_block_t *
codegen_allocator_allocate(struct mem_block_t *parent, int code_block)
{
    (void) parent;
    (void) code_block;
    return (struct mem_block_t *) (uintptr_t) 1;
}

uint8_t *
codeblock_allocator_get_ptr(struct mem_block_t *b)
{
    uint8_t *p = &arena[arena_used];

    (void) b;
    arena_used += 1024;
    return p;
}

void
codegen_allocator_written(const uint8_t *p, uint32_t n)
{
    (void) p;
    (void) n;
}

#ifndef BENCH_WITH_UOPS
/* codegen_backend_arm64_uops.c, which only the memory bench builds */
void
codegen_mem_cold_reset(void)
{
}
#endif

const char *h_fatal;

void
fatal(const char *fmt, ...)
{
    h_fatal = fmt;
    __builtin_trap();
}

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}

void *
memset(void *d, int c, size_t n)
{
    volatile uint8_t *p = d;

    while (n--)
        *p++ = (uint8_t) c;
    return d;
}

void *
memcpy(void *d, const void *s, size_t n)
{
    volatile uint8_t *p = d;
    const uint8_t    *q = s;

    while (n--)
        *p++ = *q++;
    return d;
}

/* What the routine branches to: a hit (the slot's entry) or a miss */
uint8_t           *h_rout;     /* the routine for several processors */
uint8_t           *h_rout_one; /* for one */
uint8_t           *h_hit;
uint8_t           *h_miss;
static codeblock_t h_dummy;

void
h_build(void)
{
    block_write_data = codeblock_allocator_get_ptr(NULL);
    block_pos        = 0;
    h_hit            = block_write_data;
    h_miss           = block_write_data + 4;
    ((uint32_t *) block_write_data)[0] = 0x14000000; /* B . */
    ((uint32_t *) block_write_data)[1] = 0x14000000;
    block_pos               = 8;
    codegen_link_miss_rout  = h_miss;
    build_link_routine(&h_dummy, 1);
    build_link_routine(&h_dummy, 0);
    h_rout_one = codegen_link_rout_one;
    h_rout     = codegen_link_rout_smp;
}

static int                 h_st;
static codeblock_t         h_target;
static codegen_link_slot_t h_slot;
static uint8_t            *h_exec = (uint8_t *) 1;
static uint32_t            h_hash = 77;
static uint64_t            h_dirty;

/* A slot and a state every check passes on: processor ap (0 the BSP), TSC
   t, its timer target, cycles 1000 run down to 990. irr: cpu_lapic_irr_live
   with the APIC path on and interrupts enabled (-1: interrupts off). */
/* st: the cpu_states[] entry X29 points at -- 0 in turns, 1 for an AP on a
   thread of its own (cpu_states[0] is then filled with A5h, and h_result()
   says whether the routine touched it); mutating: codegen_mutating;
   moved: how far the block itself moved the TSC (update_tsc()), of its 10
   cycles. */
codegen_link_slot_t *
h_setup(int ap, uint64_t t, uint64_t target, int irr, int st, int mutating, int moved)
{
    memset(&cpu_states[0], 0, sizeof(cpu_state_t));
    memset(&cpu_states[1], 0, sizeof(cpu_state_t));
    memset(&h_slot, 0, sizeof(h_slot));
    memset(&h_target, 0, sizeof(h_target));
    memset(&pic, 0, sizeof(pic));
    tsc          = 5000;
    timer_target = 6000;
    cpu_lapic_irr_live = 0;
    cpu_lapic_extint_live[0] = 0;
    ioapic_irq_path_active   = 0;
    nmi_mask     = 0;

    cpu_state.pc            = 0x1234;
    cpu_state.seg_cs.base   = 0x10000;
    cpu_state.seg_cs.seg    = 0x1000;
    cpu_state.seg_cs.access = 0x93;
    cpu_state.CR0.l         = 0x11;
    cpu_state.flags         = 2;
    cycles                  = 990;
    cpu_state._cycles_old   = 1000;
    if (ap) {
        cpu_state.pc_tscp          = &cpu_states[1].pc_tsc_own;
        cpu_state.pc_timer_targetp = &cpu_states[1].pc_timer_target_own;
        cpu_state._irr_link_mask   = 1u << ap;
    } else {
        cpu_state.pc_tscp          = &tsc;
        cpu_state.pc_timer_targetp = &timer_target;
        cpu_state._irr_link_mask   = 1;
    }
    *cpu_state.pc_tscp          = t;
    *cpu_state.pc_timer_targetp = target;
    cpu_state._tsc_old          = t - moved;
    if (irr >= 0) {
        cpu_state.flags |= I_FLAG;
        ioapic_irq_path_active = 1;
        cpu_lapic_irr_live     = (uint32_t) irr;
    }
    cpu_cur_status   = 0x40;
    get_phys_virt    = 0x11000;
    get_phys_phys    = 0x55000;
    cpu_fetch_device = 7;
    cpu_events.halted = 1;

    h_target.link_gen  = 9;
    h_target.used      = 0;
    h_target.runs_left = 8;

    h_slot.exit_pc   = 0x1234;
    h_slot.exit_cs   = 0x10000;
    h_slot.entry     = h_hit;
    h_slot.block     = &h_target;
    h_slot.gen       = 9;
    h_slot.status    = 0x40;
    h_slot.cr0_bits  = 0;
    h_slot.phys_page = 0x55000;
    h_slot.mem_exec  = &h_exec;
    h_slot.hash      = &h_hash;
    h_slot.block_nr  = 77;
    h_slot.page_mask  = 1;
    h_slot.dirty_mask = &h_dirty;
    codegen_mutating  = mutating;
    if (st) {
        memcpy(&cpu_states[st], &cpu_states[0], sizeof(cpu_state_t));
        memset(&cpu_states[0], 0xa5, sizeof(cpu_state_t));
        *cpu_states[st].pc_tscp          = t;
        *cpu_states[st].pc_timer_targetp = target;
    }
    h_st = st;
    return &h_slot;
}

/* After a run: what the routine stored */
struct {
    uint64_t tsc, timer_target, own_tsc, tsc_old;
    uint32_t cycles_old, o_cs, o_cpl, o_fetch, o_halted, o_used, o_runs_left, o_slot0;
} h_out;

void
h_result(void)
{
    h_out.own_tsc = cpu_states[1].pc_tsc_own;
    h_out.o_slot0 = 0;
    if (h_st) {
        const uint8_t *p = (const uint8_t *) &cpu_states[0];

        for (size_t i = 0; i < sizeof(cpu_state_t); i++)
            h_out.o_slot0 |= (p[i] != 0xa5);
        memcpy(&cpu_states[0], &cpu_states[h_st], sizeof(cpu_state_t));
    }
    h_out.tsc          = tsc;
    h_out.timer_target = timer_target;
    h_out.tsc_old      = cpu_state._tsc_old;
    h_out.cycles_old   = (uint32_t) cpu_state._cycles_old;
    h_out.o_cs        = (uint32_t) oldcs;
    h_out.o_cpl       = (uint32_t) oldcpl;
    h_out.o_fetch = (uint32_t) cpu_fetch_device;
    h_out.o_halted       = (uint32_t) cpu_events.halted;
    h_out.o_used         = h_target.used;
    h_out.o_runs_left    = h_target.runs_left;
}

void    *h_cpu_states = cpu_states;
uint64_t h_state_size = sizeof(cpu_state_t);

/* A block's prologue, as codegen_block_start_recompile() makes it, followed
   by B . (h_pro_end): h_pro the block's start, h_pro_entry where a linked jump
   comes in (CODEGEN_LINK_ENTRY_OFFSET). From the start X29 comes from X0; from
   the link entry X29 must stay as it is -- X0 is then the exit's slot. */
static codeblock_t h_pro_block;
uint8_t           *h_pro;
uint8_t           *h_pro_entry;
uint8_t           *h_pro_end;

void
h_prologue(void)
{
    block_write_data = codeblock_allocator_get_ptr(NULL) + 0x8000;
    h_pro            = block_write_data;
    codegen_backend_prologue(&h_pro_block);
    h_pro_entry                                         = h_pro + BLOCK_START + CODEGEN_LINK_ENTRY_OFFSET;
    h_pro_end                                           = &block_write_data[block_pos];
    *(uint32_t *) &block_write_data[block_pos]          = 0x14000000; /* B . */
    block_pos += 4;
}
