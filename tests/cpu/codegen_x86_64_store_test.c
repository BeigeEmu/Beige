/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Beige: the x86-64 recompiler's load and store routines, built into an
   arena and run on the host: a store to the VGA window (vga_window, cpu.h)
   against the places and marks its description gives, and the limit tests
   left to the slow path (codegen_build_late_routine()). The C functions they
   fall back to only say that they ran. On other hosts there is nothing to
   test (tools/arm64-link-bench has arm64's). */
#include <stdio.h>
#if (defined __amd64__ || defined _M_X64) && !defined(__APPLE__) && !defined(USE_GDBSTUB)

#include "../../src/codegen/codegen_backend_x86-64.c"

static uint8_t arena[1 << 18] __attribute__((aligned(4096)));
static int     arena_used;

cpu_state_t cpu_states[1];
uint8_t    *ram;
uint8_t    *codegen_code_start = arena;
uint8_t    *codegen_code_end   = arena + sizeof(arena);
int         timing_misaligned;
int         cpu_cyrix_alignment;
uint8_t     page_ff[4096];
uint8_t    *block_write_data;
int         block_pos;

void
fatal(const char *fmt, ...)
{
    printf("fatal: %s\n", fmt);
    exit(1);
}

struct mem_block_t *
codegen_allocator_allocate(struct mem_block_t *parent, int code_block)
{
    (void) parent;
    (void) code_block;
    return (struct mem_block_t *) (uintptr_t) 1;
}

uint8_t *
codeblock_allocator_get_ptr(struct mem_block_t *block)
{
    uint8_t *p = &arena[arena_used];

    (void) block;
    arena_used += 1024;
    if (arena_used > (int) sizeof(arena))
        fatal("arena");
    return p;
}

void *
cpu_fx_call_target(void *p)
{
    return p;
}

/* The late routines, as codegen_ir.c keeps them */
static void *late[LATE_ROUTINES][LATE_NR];

void
codegen_late_routines_init(codeblock_t *block, int set, void *const routines[LATE_ROUTINES])
{
    (void) set;
    for (int c = 0; c < LATE_ROUTINES; c++) {
        for (int k = 0; k < LATE_NR; k++)
            late[c][k] = codegen_build_late_routine(block, routines[c], k, ((c % 6) == 1) ? 2 : 4);
    }
}

static int      slow_size;
static uint32_t slow_addr;
static uint32_t slow_data;
static int      faults[2]; /* #GP, #SS */

static void
slow(uint32_t addr, uint32_t val, int size)
{
    slow_size = size;
    slow_addr = addr;
    slow_data = val;
}

uint8_t  readmembl(uint32_t addr) { slow(addr, 0, 1); return 0x11; }
uint16_t readmemwl(uint32_t addr) { slow(addr, 0, 2); return 0x2211; }
uint32_t readmemll(uint32_t addr) { slow(addr, 0, 4); return 0x44332211; }
uint64_t readmemql(uint32_t addr) { slow(addr, 0, 8); return 0; }
uint16_t readmemwl_eaw(uint32_t addr) { slow(addr, 0, 2); return 0; }
uint16_t readmemwl_eam(uint32_t addr) { slow(addr, 0, 2); return 0; }
uint32_t readmemll_eam(uint32_t addr) { slow(addr, 0, 4); return 0; }
uint64_t mmutranslatereal(uint32_t addr, int rw) { (void) rw; return addr; }
uint32_t readmemll_eal(uint32_t addr) { slow(addr, 0, 4); return 0; }
void     writemembl(uint32_t addr, uint8_t val) { slow(addr, val, 1); }
void     writememwl(uint32_t addr, uint16_t val) { slow(addr, val, 2); }
void     writememll(uint32_t addr, uint32_t val) { slow(addr, val, 4); }
void     writememql(uint32_t addr, uint64_t val) { slow(addr, (uint32_t) val, 8); }
void     mem_write_ramb_page(uint32_t addr, uint8_t val, page_t *page) { (void) addr; (void) val; (void) page; }
void     mem_write_ramw_page(uint32_t addr, uint16_t val, page_t *page) { (void) addr; (void) val; (void) page; }
void     mem_write_raml_page(uint32_t addr, uint32_t val, page_t *page) { (void) addr; (void) val; (void) page; }
void     page_add_to_evict_list(page_t *page) { (void) page; }
void     x86gpf(char *s, uint16_t error) { (void) s; (void) error; faults[0]++; cpu_state.abrt = 1; }
void     x86ss(char *s, uint16_t error) { (void) s; (void) error; faults[1]++; cpu_state.abrt = 1; }

/* Calls a routine as a compiled block does: the address in ESI, a store's
   data in ECX, the processor in RBP, 128 bytes in (x86_state_disp()).
   Returns ESI. */
static uint32_t
run(void *rout, uint32_t addr, uint32_t data)
{
    uint64_t a = addr;
    uint64_t d = data;
    void    *r = rout;

    __asm__ volatile("movq %%rsp, %%rbx\n\t"
                     "movq %%rbp, %%r13\n\t"
                     "subq $256, %%rsp\n\t"
                     "andq $-16, %%rsp\n\t"
                     "movq %%rdx, %%rbp\n\t"
                     "call *%%rax\n\t"
                     "movq %%r13, %%rbp\n\t"
                     "movq %%rbx, %%rsp\n\t"
                     : "+S"(a), "+c"(d), "+a"(r)
                     : "d"((uint8_t *) &cpu_states[0] + 128)
                     : "rbx", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "xmm0", "xmm1", "xmm2",
                       "xmm3", "xmm4", "xmm5", "memory", "cc");
    return (uint32_t) a;
}

static uint32_t
rnd(void)
{
    static uint32_t s = 0x1234567;

    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

#define VRAM (512 << 10)

static uintptr_t  empty[1 << 20];
static page_t    *no_page[1 << 20];
static uint8_t    vram[2][VRAM];
static uint8_t    changed[2][VRAM >> 12];
static uint64_t   marks[2][VRAM >> 8];
static int        failures;

static void
check(int ok, const char *what, uint32_t a, uint32_t b)
{
    if (!ok && (failures++ < 20))
        printf("FAIL %s (%x, %x)\n", what, a, b);
}

static void
test_window(void)
{
    void *const rout[3] = { codegen_mem_store_byte, codegen_mem_store_word, codegen_mem_store_long };

    for (int n = 0; n < 200000; n++) {
        const int      s     = rnd() % 3;
        const int      size  = 1 << s;
        const uint32_t val   = rnd();
        uint32_t       addr  = 0xa0000 + ((rnd() % 0x10000) & ~(size - 1));
        const int      kind  = rnd() % 3; /* packed, IBM's chain 4, one plane */
        const int      wide  = rnd() & 1;
        uint32_t       off;
        uint32_t       at;
        int            hit;

        vga_window.vram      = vram[0];
        vga_window.changed   = changed[0];
        vga_window.marks     = wide ? marks[0] : NULL;
        vga_window.mark      = ((uint64_t) rnd() << 32) | rnd();
        vga_window.shift     = wide ? 8 : 12;
        vga_window.frames    = rnd() & 0xff;
        vga_window.base      = ((rnd() & 3) << 16) | ((kind == 2) ? (rnd() & 3) : 0);
        vga_window.spread    = (kind == 0) ? 0 : ((kind == 1) ? ~3u : ~0u);
        vga_window.turn      = (kind == 1) ? 0x0c : 0;
        vga_window.len       = (rnd() % 8) ? 0x10000 : 0;
        vga_window.charge[0] = rnd() % 50;
        vga_window.charge[1] = rnd() % 50;
        vga_window.charge[2] = rnd() % 50;
        if (!(rnd() % 8))
            addr = 0x90000 + ((rnd() % 0x40000) & ~(size - 1));
        if ((size > 1) && !(rnd() % 16))
            addr |= 1;
        cycles       = 1000;
        slow_size    = 0;
        cpu_dr_armed = !(rnd() % 32);
        off          = addr - 0xa0000;
        hit          = (off < vga_window.len) && !(addr & (size - 1)) && !cpu_dr_armed;

        cpu_state.abrt = 0;
        check((run(rout[s], addr, val) & 0xff) == 0, "abort", addr, size);
        if (hit) {
            check(!slow_size, "went to C", addr, size);
            check(cycles == 1000 - vga_window.charge[s], "cycles", addr, cycles);
            for (int i = 0; i < size; i++) {
                const uint32_t o = off + i;

                at = o;
                if (kind == 1)
                    at = ((o & ~3u) << 2) + ((o >> 12) & 0x0c) + (o & 3);
                else if (kind == 2)
                    at = o << 2;
                at += vga_window.base;
                vram[1][at] = (uint8_t) (val >> (i << 3));
                if (wide)
                    marks[1][at >> 8] = vga_window.mark;
                else
                    changed[1][at >> 12] = (uint8_t) vga_window.frames;
            }
        } else {
            const uint32_t mask = (size == 4) ? 0xffffffff : ((1u << (size * 8)) - 1);

            check((slow_size == size) && (slow_addr == addr) && (slow_data == (val & mask)), "C path", slow_addr, slow_data);
            check(cycles == 1000, "cycles of the C path", addr, cycles);
        }
        if (!(n % 64) || (n > 199990))
            check(!memcmp(vram[0], vram[1], VRAM) && !memcmp(changed[0], changed[1], sizeof(changed[0])) &&
                      !memcmp(marks[0], marks[1], sizeof(marks[0])),
                  "memory or marks", n, kind);
    }
    cpu_dr_armed   = 0;
    vga_window.len = 0;
}

/* The routines before which a limit test is made */
static void
test_late(void)
{
    cpu_state.seg_ds.limit_low = 0x5000;
    cpu_state.seg_ss.limit_low = 0x7000;
    for (int c = 0; c < LATE_ROUTINES; c++) {
        static const int sizes[6] = { 1, 2, 4, 8, 4, 8 };
        const int        size     = sizes[c % 6];

        for (int k = 0; k < LATE_NR; k++) {
            const uint32_t low = (k == LATE_DS) ? 0x5000 : 0x7000;
            const uint32_t at[6] = { 0, low - 8, low - 1, low, 0x90000, 0xffffffff };

            for (int i = 0; i < 6; i++) {
                const int bad = (at[i] < low) || ((k == LATE_SS_TOP) && (at[i] > 0xfffffffcu));

                cpu_state.abrt = 0;
                slow_size      = 0;
                faults[0] = faults[1] = 0;
                run(late[c][k], at[i], 0x5a);
                check(faults[k != LATE_DS] == bad, "fault", c * 10 + k, at[i]);
                check(faults[k == LATE_DS] == 0, "other fault", c * 10 + k, at[i]);
                check(slow_size == (bad ? 0 : size), "access", c * 10 + k, at[i]);
                check(bad || (slow_addr == at[i]), "address", c * 10 + k, at[i]);
            }
        }
    }
}

int
main(void)
{
#if defined _WIN32
    DWORD old;

    if (!VirtualProtect(arena, sizeof(arena), PAGE_EXECUTE_READWRITE, &old))
        return 2;
#else
    if (mprotect(arena, sizeof(arena), PROT_READ | PROT_WRITE | PROT_EXEC))
        return 2;
#endif
    memset(empty, 0xff, sizeof(empty));
    readlookup2      = empty; /* reads are only of the first pages and past them all */
    writelookup2     = empty;
    page_lookup      = no_page;
    block_write_data = codeblock_allocator_get_ptr(NULL);
    block_pos        = 0;
    build_loadstore_routines(&(codeblock_t) { 0 });

    test_window();
    test_late();
    printf("%d failures\n", failures);
    return failures != 0;
}
#else
int
main(void)
{
    printf("not an x86-64 host: nothing to test\n");
    return 0;
}
#endif
