/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Verite V1000 core's tests: the Rust core's (verite/lle/tests.rs and the
   unit tests of risc.rs, pixel.rs and loader.rs), on its C translation. */
#define VERITE_CORE_TESTS
#include "../../src/video/verite/verite_core.c"

#include <stdio.h>

void
pclog(const char *fmt, ...)
{
}

static int failures;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

#define CHECK_EQ(a, b)                                                 \
    do {                                                               \
        unsigned long long va_ = (unsigned long long) (a), vb_ = (unsigned long long) (b); \
        if (va_ != vb_) {                                              \
            fprintf(stderr, "%s:%d: %s == %s failed (%llX != %llX)\n", __FILE__, __LINE__, #a, #b, va_, vb_); \
            failures++;                                                \
        }                                                              \
    } while (0)

/* ---- Instruction words ---- */
static uint32_t
a_int(uint8_t op, uint8_t d, uint8_t s2, uint8_t s1)
{
    return ((uint32_t) op << 24) | ((uint32_t) d << 16) | ((uint32_t) s2 << 8) | s1;
}

static uint32_t
a_imm16(uint8_t op, uint8_t d, uint16_t imm)
{
    return ((uint32_t) op << 24) | ((uint32_t) d << 16) | imm;
}

static uint32_t
a_branch(uint8_t op, uint8_t s1, int16_t words)
{
    return ((uint32_t) op << 24) | ((uint32_t) (uint16_t) words << 8) | s1;
}

static uint32_t
a_jump(uint8_t op, uint32_t field)
{
    return ((uint32_t) op << 24) | (field & 0xFFFFFF);
}

#define HALT 0x6D000000u

/* ---- A board that remembers what the chip wrote to its registers ---- */
typedef struct {
    struct {
        uint8_t  io;
        uint32_t value;
        uint8_t  len;
    } writes[64];
    int      nwrites;
    uint32_t ram[0x100];
} test_board_t;

static uint32_t
tb_read(void *opaque, uint8_t reg, uint8_t len)
{
    return 0;
}

static void
tb_write(void *opaque, uint8_t reg, uint32_t value, uint8_t len)
{
    test_board_t *tb = opaque;
    if (tb->nwrites < 64) {
        tb->writes[tb->nwrites].io    = reg;
        tb->writes[tb->nwrites].value = value;
        tb->writes[tb->nwrites].len   = len;
        tb->nwrites++;
    }
}

static uint32_t
tb_dma_read(void *opaque, uint32_t phys)
{
    test_board_t *tb = opaque;
    return (phys / 4 < 0x100) ? tb->ram[phys / 4] : 0;
}

static const verite_board tb_callbacks = { tb_read, tb_write, tb_dma_read };

/* A chip running `program` from `at`, in 1 MB of memory. */
typedef struct {
    verite_core *core;
    vram_t       m;
    test_board_t tb;
    board_t      board;
} machine_t;

static void
machine(machine_t *mc, const uint32_t *program, int n, uint32_t at)
{
    memset(&mc->tb, 0, sizeof(mc->tb));
    mc->m.size = 1 << 20;
    mc->m.p    = calloc(1, mc->m.size);
    for (int k = 0; k < n; k++)
        mem_write32(&mc->m, at + 4 * (uint32_t) k, program[k]);
    mc->core                = verite_core_new();
    mc->core->regs[IO_DEBUG] = 0;
    mc->core->pc            = at;
    mc->core->npc           = risc_next(at);
    mc->board.cb            = &tb_callbacks;
    mc->board.opaque        = &mc->tb;
}

static void
machine_free(machine_t *mc)
{
    verite_core_free(mc->core);
    free(mc->m.p);
}

static uint64_t
run(machine_t *mc)
{
    return core_run(mc->core, &mc->m, &mc->board, 10000);
}

#define COUNT(a) ((int) (sizeof(a) / sizeof((a)[0])))

static void
alu_operations_and_delay_slots(void)
{
    const uint32_t program[] = {
        a_imm16(0x76, 128, 0x1234), /* li     %128, #1234h */
        a_imm16(0x77, 129, 0x8000), /* lui    %129, #8000h */
        a_int(0x10, 130, 128, 129), /* add    %130, %128, %129 */
        a_int(0x46, 131, 129, 4),   /* asr    %131, %129, #4 */
        a_int(0x47, 132, 129, 4),   /* sr     %132, %129, #4 */
        a_branch(0x61, 128, 3),     /* bnez   %128, +3 */
        a_int(0x00, 133, 0, 7),     /* add    %133, zero, #7 (delay slot) */
        a_int(0x00, 134, 0, 1),     /* skipped */
        a_int(0x00, 135, 0, 2),     /* skipped */
        a_int(0x13, 136, 128, 133), /* subf   %136, %128, %133 */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0x1000);
    run(&mc);
    CHECK(mc.core->halted);
    CHECK_EQ(mc.core->reg[130], 0x80001234);
    CHECK_EQ(mc.core->reg[131], 0xF8000000);
    CHECK_EQ(mc.core->reg[132], 0x08000000);
    CHECK_EQ(mc.core->reg[133], 7);
    CHECK_EQ(mc.core->reg[134], 0);
    CHECK_EQ(mc.core->reg[135], 0);
    CHECK_EQ(mc.core->reg[136], (uint32_t) (7u - 0x1234u));
    CHECK(mc.core->intr & INTR_HALT);
    machine_free(&mc);
}

/* The multiplies drop the bits they shift out, and so the 2D microcode's line
   slopes are a little low: over 507 pixels, 2 lines down is 258/65536 a pixel
   (258.52 exactly) and the line steps down at the 128th pixel, not the 127th. */
static void
the_multiplies_truncate(void)
{
    const uint32_t program[] = {
        a_imm16(0x77, 128, 2),      /* lui     %128, #2 */
        a_imm16(0x77, 129, 0xFFFE), /* lui     %129, #-2 */
        a_imm16(0x77, 130, 0),      /* lui     %130, #0 */
        a_int(0x05, 130, 130, 0x81),
        a_int(0x45, 130, 130, 8),   /* sl      %130, %130, #8 */
        a_int(0x05, 130, 130, 0x43), /* 8143h: 2^24 / 507 */
        a_int(0x1B, 131, 128, 130), /* mulsr24 %131, %128, %130 */
        a_int(0x1B, 132, 129, 130), /* mulsr24 %132, %129, %130 */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    run(&mc);
    CHECK_EQ(mc.core->reg[130], (1u << 24) / 507);
    CHECK_EQ(mc.core->reg[131], 258);
    CHECK_EQ(mc.core->reg[132], (uint32_t) -259);
    CHECK_EQ((0x8000 + 127 * mc.core->reg[131]) >> 16, 0);
    CHECK_EQ((0x8000 + 128 * mc.core->reg[131]) >> 16, 1);
    machine_free(&mc);
}

static void
vector_operations_work_on_register_pairs(void)
{
    const uint32_t program[] = {
        a_imm16(0x76, 128, 10),
        a_imm16(0x76, 129, 20),
        a_imm16(0x76, 130, 1),
        a_imm16(0x76, 131, 2),
        a_int(0x20, 132, 128, 130), /* addv   %132, %128, %130 */
        a_int(0x30, 134, 128, 131), /* addvs  %134, %128, %131 */
        a_int(0xC0, 136, 0, 3),     /* getxy  %136, msb */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    run(&mc);
    CHECK_EQ(mc.core->reg[132], 11);
    CHECK_EQ(mc.core->reg[133], 22);
    CHECK_EQ(mc.core->reg[134], 12);
    CHECK_EQ(mc.core->reg[135], 22);
    CHECK_EQ(mc.core->reg[136], 0x80000000);
    CHECK_EQ(mc.core->reg[137], 0);
    machine_free(&mc);
}

static void
links_point_past_the_delay_slot(void)
{
    const uint32_t program[] = {
        a_int(0x6B, 128, 0, 0),   /* 0: getpc %128 */
        a_jump(0x6E, 0x10 >> 2),  /* 4: jmpl 10h */
        0,                        /* 8: nop */
        HALT,                     /* C */
        a_int(0x6F, 129, 0, 254), /* 10: jmprl %129, (ra) */
        0,                        /* 14: nop */
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    run(&mc);
    CHECK_EQ(mc.core->reg[128], 8);
    CHECK_EQ(mc.core->reg[254], 0xC);
    CHECK_EQ(mc.core->reg[129], 0x18);
    CHECK(mc.core->halted);
    CHECK_EQ(mc.core->pc, 0xC);
    machine_free(&mc);
}

static void
memory_is_big_endian_to_the_risc(void)
{
    const uint32_t program[] = {
        a_imm16(0x77, 128, 0x1122),
        a_int(0x4B, 128, 128, 0x33), /* addsl8 %128, %128, #33h */
        a_int(0x00, 128, 128, 0x44), /* add    %128, %128, #44h */
        a_imm16(0x76, 129, 0x800),
        0x7A008081, /* sw     0(%129), %128 */
        0x70820181, /* lb     %130, 1(%129) */
        0x71830181, /* lh     %131, 1(%129)  (+2) */
        0x78010081, /* sb     1(%129), zero */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    run(&mc);
    CHECK_EQ(mc.core->reg[128], 0x11223344);
    CHECK_EQ(mc.core->reg[130], 0x22);
    CHECK_EQ(mc.core->reg[131], 0x3344);
    /* The host sees the word as it was stored, its second byte cleared. */
    CHECK_EQ(mc.m.p[0x800], 0x44);
    CHECK_EQ(mc.m.p[0x801], 0x33);
    CHECK_EQ(mc.m.p[0x802], 0x00);
    CHECK_EQ(mc.m.p[0x803], 0x11);
    machine_free(&mc);
}

static void
the_fifo_stalls_the_risc_until_the_host_writes(void)
{
    const uint32_t program[] = {
        a_int(0x10, 128, 0, 33), /* add %128, zero, fifo */
        a_int(0x00, 33, 128, 1), /* add fifo, %128, #1 */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    CHECK_EQ(run(&mc), 0);
    CHECK(mc.core->stalled);
    CHECK_EQ(io_read(mc.core, IO_STATUS, 1, &mc.m) & 0x10, 0x10);
    io_write(mc.core, IO_FIFO, 41, 4, &mc.m, &mc.board);
    run(&mc);
    CHECK(mc.core->halted);
    CHECK_EQ(io_read(mc.core, IO_FIFO_OUT_VALID, 1, &mc.m), 1);
    CHECK_EQ(io_read(mc.core, IO_FIFO, 4, &mc.m), 42);
    CHECK_EQ(io_read(mc.core, IO_FIFO_OUT_VALID, 1, &mc.m), 0);
    machine_free(&mc);
}

/* v1krisc.c's writeRF, risc_writemem, readRF and v1k_start through the debug
   registers. */
static void
force(machine_t *mc, uint32_t ir)
{
    io_write(mc->core, IO_STATE_INDEX, 0x80, 1, &mc->m, &mc->board);
    io_write(mc->core, IO_STATE_DATA, ir, 4, &mc->m, &mc->board);
    io_write(mc->core, IO_DEBUG, DEBUG_HOLD | DEBUG_STEP, 1, &mc->m, &mc->board);
    CHECK_EQ(io_read(mc->core, IO_DEBUG, 1, &mc->m), DEBUG_HOLD);
}

static void
the_host_forces_instructions_through_the_debug_registers(void)
{
    machine_t mc;
    machine(&mc, NULL, 0, 0);
    io_write(mc.core, IO_DEBUG, DEBUG_SOFT_RESET | DEBUG_HOLD, 1, &mc.m, &mc.board);
    io_write(mc.core, IO_DEBUG, DEBUG_HOLD, 1, &mc.m, &mc.board);
    CHECK_EQ(mc.core->pc, RESET_PC);
    force(&mc, 0x76FE0800); /* li ra, #800h */
    force(&mc, 0x77FF1234); /* lui fp, #1234h */
    force(&mc, 0x4BFFFF56);
    force(&mc, 0x00FFFF78);
    force(&mc, 0x7A00FFFE); /* sw 0(ra), fp */
    CHECK_EQ(mem_read32(&mc.m, 0x800), 0x12345678);
    /* readRF: "add zero, zero, fp" in decode, then S1. */
    io_write(mc.core, IO_STATE_DATA, 0x100000FF, 4, &mc.m, &mc.board);
    io_write(mc.core, IO_STATE_INDEX, 0x82, 1, &mc.m, &mc.board);
    CHECK_EQ(io_read(mc.core, IO_STATE_DATA, 4, &mc.m), 0x12345678);
    /* v1k_start: a jump and the nop in its delay slot. */
    force(&mc, a_jump(0x6C, 0x800 >> 2));
    force(&mc, 0);
    io_write(mc.core, IO_STATE_INDEX, 0x81, 1, &mc.m, &mc.board);
    CHECK_EQ(io_read(mc.core, IO_STATE_DATA, 4, &mc.m), 0x800);
    machine_free(&mc);
}

static void
the_seed_gives_reciprocals(void)
{
    /* seedsr D, S2, #n gives about 2^(30 + n) / S2: the seed ROM's word for
       a power of two is 7FEA0000h (a V2200's, RUN0017), not 80000000h. */
    const uint32_t program[] = {
        a_imm16(0x76, 129, 4),
        a_int(0x42, 128, 129, 0),
        a_int(0x42, 130, 129, 2),
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    run(&mc);
    CHECK_EQ(mc.core->scale, 3);
    CHECK_EQ(mc.core->reg[128], 0x7FEA0000u >> 3);
    CHECK_EQ(mc.core->reg[130], 0x7FEA0000u >> 1);
    machine_free(&mc);
}

static void
dma_feeds_the_fifo_from_a_command_list(void)
{
    const uint32_t program[] = {
        a_int(0x10, 128, 0, 33),
        a_int(0x10, 129, 0, 33),
        a_int(0x10, 130, 0, 33),
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    /* The list at 100h: a block of three words at 200h, swapped by bytes. */
    mc.tb.ram[0x40] = 0x200;
    mc.tb.ram[0x41] = 12 | 1;
    mc.tb.ram[0x80] = 0x11223344;
    mc.tb.ram[0x81] = 2;
    mc.tb.ram[0x82] = 3;
    io_write(mc.core, IO_MODE, MODE_DMA, 1, &mc.m, &mc.board);
    io_write(mc.core, IO_DMA_CMD_PTR, 0x100, 4, &mc.m, &mc.board);
    run(&mc);
    CHECK(mc.core->halted);
    CHECK_EQ(mc.core->reg[128], 0x44332211);
    CHECK_EQ(mc.core->reg[129], 0x02000000);
    CHECK_EQ(mc.core->reg[130], 0x03000000);
    CHECK(!mc.core->dma.busy);
    CHECK(mc.core->intr & INTR_DMA);
    machine_free(&mc);
}

/* Pixel engine set up for a 16-bit 565 destination 1024 bytes a line. */
static void
sixteen_bit(verite_core *c)
{
    c->pe.dst_fmt  = 4;
    c->pe.stride   = 0x0300; /* DstStride0 = 3: 1024 bytes */
    c->pe.dst_base = 0x10000;
}

static void
a_parallel_draw_fills_a_span(void)
{
    const uint32_t program[] = {
        /* stepv xy with XShadow 3, Y 2 (16.16) and Cnt 5. */
        a_imm16(0x77, 128, 3),
        a_imm16(0x77, 129, 2),
        a_int(0xD8, 140, 128, 0),
        a_imm16(0x77, 130, 5),
        a_int(0xD7, 142, 130, 0),
        a_int(0xE1, 144, 146, 148), /* rdrawp */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    sixteen_bit(mc.core);
    mc.core->pe.fg       = 0xF800F800;
    mc.core->pe.dst_mode = 0xC;
    run(&mc);
#define PIXEL(x) mem_read16(&mc.m, 0x10000 + 2 * 1024 + 2 * (x))
    CHECK_EQ(PIXEL(2), 0);
    CHECK_EQ(PIXEL(3), 0xF800);
    CHECK_EQ(PIXEL(7), 0xF800);
    CHECK_EQ(PIXEL(8), 0);
#undef PIXEL
    CHECK_EQ(mc.core->pe.cnt, 0);
    CHECK(mc.core->drew);
    machine_free(&mc);
}

static void
a_step_with_an_odd_s1_steps_the_odd_parameter(void)
{
    const uint32_t program[] = {
        a_imm16(0x77, 128, 5),    /* lui    %128, #5 */
        a_int(0xD2, 0, 0, 1),     /* step   v, %0, %0, %1: V = 0 */
        a_int(0xD2, 140, 128, 2), /* step   r, %140, %128, %2: R = 5 */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0);
    mc.core->pe.v = 0x1230000;
    run(&mc);
    CHECK_EQ((uint32_t) mc.core->pe.v, 0);
    CHECK_EQ((uint32_t) mc.core->pe.r, 0x50000);
    machine_free(&mc);
}

static void
a_parallel_blit_copies_and_xors(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    sixteen_bit(mc.core);
    mc.core->pe.stride   = 0x0303;
    mc.core->pe.src_base = 0x20000;
    mc.core->pe.src_mode = 1 << 4;
    for (uint32_t x = 0; x < 4; x++) {
        mem_write16(&mc.m, 0x20000 + 2 * x, 0x100 + x);
        mem_write16(&mc.m, 0x10000 + 2 * x, 0x00FF);
    }
    mc.core->pe.dst_mode = 6; /* XOR */
    mc.core->pe.cnt      = 4;
    pe_set(&mc.core->pe, P_U, 0);
    draw_parallel(mc.core, 0xE1, 200, 202, 204, &mc.m);
    for (uint32_t x = 0; x < 4; x++)
        CHECK_EQ(mem_read16(&mc.m, 0x10000 + 2 * x), (0x100 + x) ^ 0xFF);
    machine_free(&mc);
}

static void
a_parameterized_draw_iterates_its_parameters(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    sixteen_bit(mc.core);
    mc.core->pe.dst_mode = 0xC;
    mc.core->pe.dst_fmt  = 0xC; /* 8888, 4 bytes */
    mc.core->pe.stride   = 0x0400;
    mc.core->pe.drawctl  = 6; /* pair1: X, R; pair2 (0): G, B */
    /* X 0, red 10 rising by 20; green and blue 0. */
    mc.core->reg[160] = 0;
    mc.core->reg[161] = 10 << 16;
    mc.core->reg[176] = 1 << 16;
    mc.core->reg[177] = 20 << 16;
    mc.core->pe.cnt   = 3;
    mc.core->pe.a     = 255 << 16;
    draw_param(mc.core, 0xF3, 192, 160, 176, &mc.m);
    CHECK_EQ(mem_read32(&mc.m, 0x10000), 0xFF0A0000);
    CHECK_EQ(mem_read32(&mc.m, 0x10004), 0xFF1E0000);
    CHECK_EQ(mem_read32(&mc.m, 0x10008), 0xFF320000);
    CHECK_EQ(mc.core->pe.cnt, 0);
    /* A single draw adds the deltas into D. */
    mc.core->pe.cnt = 1;
    draw_param(mc.core, 0xF0, 192, 160, 176, &mc.m);
    CHECK_EQ(mc.core->reg[192], 1u << 16);
    CHECK_EQ(mc.core->reg[193], 30u << 16);
    machine_free(&mc);
}

static void
five_pair_draws_use_all_ten_values_and_align_register_groups(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    sixteen_bit(mc.core);
    mc.core->pe.dst_mode = 0xC;
    mc.core->pe.dst_fmt  = 0xC;
    /* X/R, Z/A, no parameters in pairs 3/4, then G/B in pair 5. */
    mc.core->pe.drawctl = 6 | (1 << 4) | (5 << 9) | (5 << 13);
    mc.core->reg[160]   = 0;
    mc.core->reg[161]   = 20 << 16;
    mc.core->reg[162]   = 0;
    mc.core->reg[163]   = 255 << 16;
    mc.core->reg[168]   = 40 << 16;
    mc.core->reg[169]   = 60 << 16;
    for (uint32_t k = 0; k < 10; k++)
        mc.core->reg[176 + k] = (k + 1) << 16;
    mc.core->pe.cnt = 1;
    /* Each field is deliberately unaligned: ten values require a group aligned
       to sixteen registers, including the destination. */
    draw_param(mc.core, 0xFC, 199, 167, 183, &mc.m);
    CHECK_EQ(mem_read32(&mc.m, 0x10000), 0xFF14283C);
    CHECK_EQ(mc.core->reg[192], 1u << 16);
    CHECK_EQ(mc.core->reg[193], 22u << 16);
    CHECK_EQ(mc.core->reg[200], 49u << 16);
    CHECK_EQ(mc.core->reg[201], 70u << 16);
    CHECK_EQ(mc.core->pe.cnt, 0);
    machine_free(&mc);
}

static void
a_parameterized_draw_from_the_fifo_pops_the_values_before_the_deltas(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    sixteen_bit(mc.core);
    mc.core->pe.dst_mode = 0xC;
    mc.core->pe.dst_fmt  = 0xC;
    mc.core->pe.drawctl  = 6; /* pair1: X, R */
    /* S2 and S1 both at the FIFO's group: SWFIFO, then FIFO. */
    fifo_push(&mc.core->in_fifo, bswap32(1u << 16));
    fifo_push(&mc.core->in_fifo, 10u << 16);
    fifo_push(&mc.core->in_fifo, bswap32(2u << 16));
    fifo_push(&mc.core->in_fifo, 20u << 16);
    mc.core->pe.cnt = 1;
    draw_param(mc.core, 0xF0, 192, 32, 32, &mc.m);
    CHECK_EQ(mc.core->reg[192], 3u << 16);
    CHECK_EQ(mc.core->reg[193], 30u << 16);
    CHECK_EQ(mc.core->in_fifo.len, 0);
    machine_free(&mc);
}

static void
textures_are_sampled_through_the_masks(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    sixteen_bit(mc.core);
    mc.core->pe.src_base = 0x30000;
    mc.core->pe.src_mode = 4 | (1 << 4);       /* 565, replace */
    mc.core->pe.stride   = 0x0301 | (1 << 4);  /* source lines of 256 + 16 bytes: unused at V 0 */
    mc.core->pe.src_mask = 0x00030003;
    for (uint32_t x = 0; x < 4; x++)
        mem_write16(&mc.m, 0x30000 + 2 * x, 0x1000 * (x + 1));
    mc.core->pe.dst_mode = 0xC;
    /* U = 5 wraps to 1. */
    pe_set(&mc.core->pe, P_U, 5 << 16);
    pe_set(&mc.core->pe, P_V, 0);
    pe_set(&mc.core->pe, P_X, 0);
    pe_set(&mc.core->pe, P_Y, 0);
    mc.core->pe.cnt     = 1;
    mc.core->pe.drawctl = 0;
    mc.core->reg[160]   = 0;
    draw_param(mc.core, 0xF0, 192, 160, 176, &mc.m);
    CHECK_EQ(mem_read16(&mc.m, 0x10000), 0x2000);
    machine_free(&mc);
}

static void
the_rom_loader_stores_sections_and_starts_the_microcode(void)
{
    uint8_t       *rom = rom_image();
    uint32_t       stub[6];
    const uint32_t words[] = { 0x2000, 2, 0x11111111, HALT, 0x3000, 1, 7, 0, 0 };
    machine_t      mc;

    for (int k = 0; k < 6; k++)
        stub[k] = ((uint32_t) rom[0x10000 + 4 * k] << 24) | ((uint32_t) rom[0x10000 + 4 * k + 1] << 16)
            | ((uint32_t) rom[0x10000 + 4 * k + 2] << 8) | rom[0x10000 + 4 * k + 3];
    free(rom);
    machine(&mc, stub, 6, 0x3FF800);
    run(&mc);
    CHECK(mc.core->loader.active);
    for (int k = 0; k < COUNT(words); k++)
        io_write(mc.core, IO_FIFO, words[k], 4, &mc.m, &mc.board);
    run(&mc);
    CHECK(!mc.core->loader.active);
    CHECK_EQ(mem_read32(&mc.m, 0x2000), 0x11111111);
    CHECK_EQ(mem_read32(&mc.m, 0x3000), 7);
    /* It started at the first section, and halted at its second word. */
    CHECK(mc.core->halted);
    CHECK_EQ(mc.core->pc, 0x2004);
    machine_free(&mc);
}

static void
the_palette_loader_writes_the_ramdac(void)
{
    uint32_t       program[17];
    const uint32_t words[] = { (5u << 16) | 2, 0x00112233, 0x00445566 };
    const uint32_t rgb[]   = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    machine_t      mc;
    int            n = 0;

    memcpy(program, palette_loader, sizeof(palette_loader));
    program[15] = program[16] = HALT;
    machine(&mc, program, 17, 0);
    mc.core->reg[254] = 4 * 15;
    for (int k = 0; k < COUNT(words); k++)
        io_write(mc.core, IO_FIFO, words[k], 4, &mc.m, &mc.board);
    run(&mc);
    CHECK(mc.core->halted);
    CHECK(mc.tb.nwrites > 0);
    CHECK_EQ(mc.tb.writes[0].io, 0xB0);
    CHECK_EQ(mc.tb.writes[0].value, 5);
    CHECK_EQ(mc.tb.writes[0].len, 1);
    for (int k = 0; k < mc.tb.nwrites; k++) {
        if (mc.tb.writes[k].io == 0xB1) {
            CHECK(n < 6);
            if (n < 6)
                CHECK_EQ(mc.tb.writes[k].value, rgb[n]);
            n++;
        }
    }
    CHECK_EQ(n, 6);
    machine_free(&mc);
}

/* ---- risc.rs's unit tests ---- */

static uint32_t
f32_bits(float f)
{
    uint32_t b;
    memcpy(&b, &f, 4);
    return b;
}

static void
risc_units(void)
{
    /* Absolute jumps reach the ROM with their top bit. */
    CHECK_EQ(risc_absolute(0x200), 0x800);
    CHECK_EQ(risc_absolute(0xFFFFFC), 0xFFFFFFF0);
    CHECK_EQ(risc_next(0x00FFFFFC), 0);
    CHECK_EQ(risc_next(0xFFFFFFFC), 0xFF000000);
    /* f2i rounds down and saturates. */
    CHECK_EQ(f2i(f32_bits(1.75f), 0), 1);
    CHECK_EQ(f2i(f32_bits(-1.25f), 0), (uint32_t) -2);
    CHECK_EQ(f2i(f32_bits(1.5f), 16), 0x18000);
    CHECK_EQ(f2i(f32_bits(1e20f), 0), 0x7FFFFFFF);
    /* Multiplies shift the signed product. */
    CHECK_EQ(alu(0x1A, 0x00020000, 0x00030000), 0x00060000);
    CHECK_EQ(alu(0x18, (uint32_t) -3, 5), (uint32_t) -15);
    CHECK_EQ(alu(0x1C, 0x80000000, 0x80000000), 0x40000000);
}

/* ---- pixel.rs's unit tests ---- */

static void
pixel_units(void)
{
    const int32_t white[4] = { 255, 255, 255, 255 };
    int32_t       c[4];

    /* ROPs are truth tables. */
    CHECK_EQ(rop(0xC, 0xF0, 0xAA) & 0xFF, 0xF0);
    CHECK_EQ(rop(0x6, 0xF0, 0xAA) & 0xFF, 0x5A);
    CHECK_EQ(rop(0x8, 0xF0, 0xAA) & 0xFF, 0xA0);
    CHECK_EQ(rop(0xA, 0xF0, 0xAA) & 0xFF, 0xAA);
    CHECK(!rop_reads(0xC) && !rop_reads(0x3) && rop_reads(0x6) && rop_reads(0xA));
    /* Pixels round trip through their formats. */
    CHECK_EQ(encode(4, white, 0, false), 0xFFFF);
    decode(4, 0xFFFF, false, false, c);
    CHECK(c[0] == 255 && c[1] == 255 && c[2] == 255 && c[3] == 255);
    decode(4, 0xFFFF, false, true, c);
    CHECK(c[0] == 248 && c[1] == 252 && c[2] == 248 && c[3] == 255);
    {
        const int32_t red[4] = { 255, 0, 0, 255 };
        const int32_t rgba[4] = { 1, 2, 3, 4 };
        CHECK_EQ(encode(6, red, 0, false), 0xFC00);
        CHECK_EQ(encode(0xC, rgba, 0, true), 0x04030201);
    }
    decode(1, 0xE3, false, false, c);
    CHECK(c[0] == 255 && c[1] == 0 && c[2] == 255 && c[3] == 255);
    /* Dither adds its share before the bits go: Color5 = min(Color8 + (d >> 1), 255) >> 3. */
    {
        const int32_t six[4] = { 6, 0, 0, 255 };
        CHECK_EQ(encode(4, six, 15, false) >> 11, 1);
        CHECK_EQ(encode(4, six, 0, false) >> 11, 0);
    }
}

/* ---- loader.rs's unit tests ---- */

static void
loader_units(void)
{
    loader_t l;
    uint32_t words[4] = { 0x12345678, 0, 0, 0x000000FF };
    uint32_t w4[4];
    uint32_t *code, *plain, *sent;
    uint8_t   key[128];
    bool      same = true;

    /* Plain sections are stored as sent. */
    memset(&l, 0, sizeof(l));
    memcpy(w4, words, sizeof(w4));
    loader_unkey(&l, w4, 4);
    CHECK(!memcmp(w4, words, sizeof(w4)));
    code = malloc(1024 * 4);
    plain = malloc(1024 * 4);
    for (int i = 0; i < 1024; i++)
        code[i] = plain[i] = (i % 3 == 0) ? 0x10A10021 : 0;
    memset(&l, 0, sizeof(l));
    loader_unkey(&l, code, 1024);
    CHECK(!memcmp(code, plain, 1024 * 4));
    free(code);
    free(plain);

    /* Keyed sections lose their key: mostly zero words, keyed byte by byte as
       the modules keep them. */
    plain = malloc(512 * 4);
    sent  = malloc(512 * 4);
    for (int i = 0; i < 512; i++)
        plain[i] = (i % 7 == 0) ? 0x6C000200 : 0;
    for (int i = 0; i < 128; i++)
        key[i] = (uint8_t) ((i * 37 + 11) | 1);
    for (int i = 0; i < 512; i++) {
        uint8_t b[4] = { (uint8_t) (plain[i] >> 24), (uint8_t) (plain[i] >> 16), (uint8_t) (plain[i] >> 8), (uint8_t) plain[i] };
        for (int k = 0; k < 4; k++)
            b[k] ^= key[(4 * i + k) % 128];
        sent[i] = b[0] | ((uint32_t) b[1] << 8) | ((uint32_t) b[2] << 16) | ((uint32_t) b[3] << 24);
    }
    memset(&l, 0, sizeof(l));
    memcpy(w4, sent, sizeof(w4));
    loader_unkey(&l, sent, 512);
    for (int i = 0; i < 512; i++)
        same &= (sent[i] == plain[i]);
    CHECK(same);
    /* A short section after it, with the same key. */
    loader_unkey(&l, w4, 4);
    CHECK(!memcmp(w4, plain, sizeof(w4)));
    free(plain);
    free(sent);
}

/* SrcMode's clamp fields as the microcode writes them: 62 sets or clears both
   clamp bits, 63 V's alone. The Windows 98 Direct3D microcode leaves a tiling
   texture unclamped after 62 = FFFF8000h, 63 = FFFF0000h, 62 = 0 (Turok);
   Speedy3D clamps both with 62 = 8000h, 63 = 10000h (VQuake). */
static void
the_clamp_fields_follow_the_microcode(void)
{
    const uint32_t program[] = { HALT };
    machine_t      mc;
    machine(&mc, program, 1, 0);
    mc.core->pe.src_mode = 0xB4;
    spr(mc.core, 62, 0xFFFF8000, &mc.m);
    spr(mc.core, 63, 0xFFFF0000, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0x180B4u);
    spr(mc.core, 62, 0, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0xB4u);
    spr(mc.core, 62, 0x8000, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0x80B4u);
    spr(mc.core, 63, 0x10000, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0x180B4u);
    spr(mc.core, 63, 0, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0x80B4u);
    spr(mc.core, 61, 0x4000, &mc.m);
    CHECK_EQ(mc.core->pe.src_mode, 0xC0B4u);
    machine_free(&mc);
}

/* The pixel engine draws a pixel a clock and the RISC waits for it: an rdraw
   takes 2 + 2 x pairs + 1 a pixel clocks (2026-11-23). */
static void
draws_take_a_clock_a_pixel(void)
{
    const uint32_t program[] = {
        a_int(0xF3, 192, 160, 176), /* rdraw2 */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0x1000);
    sixteen_bit(mc.core);
    mc.core->pe.dst_mode = 0xC;
    mc.core->pe.drawctl  = 6;
    mc.core->reg[160]    = 0;
    mc.core->reg[161]    = 10 << 16;
    mc.core->reg[176]    = 1 << 16;
    mc.core->reg[177]    = 0;
    mc.core->pe.cnt      = 100;
    CHECK_EQ(run(&mc), 106 + 1);
    CHECK(mc.core->halted);
    CHECK_EQ(mem_read16(&mc.m, 0x10000 + 2 * 99), mem_read16(&mc.m, 0x10000));
    machine_free(&mc);
}

/* The RISC goes on while the Triangle Engine draws, and waits for it only
   when it writes a shadowed register (2026-11-23). */
static void
the_risc_waits_for_the_triangle_engine_only_at_a_shadowed_register(void)
{
    const uint32_t program[] = {
        a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1),
        a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1), a_int(0x00, 128, 0, 1),
        a_int(0x00, 200, 0, 1), a_int(0x00, 201, 0, 1), /* ten clocks, the last two not shadowed */
        a_imm16(0x76, 130, 7), /* li %130: shadowed, waits */
        HALT,
    };
    machine_t mc;
    machine(&mc, program, COUNT(program), 0x1000);
    mc.core->v2x00      = true;
    mc.core->pe.drawctl = 0xB;
    mc.core->te_busy    = 50;
    /* The first eight write %128 too: shadowed. So wait at the first. */
    CHECK_EQ(run(&mc), 12 + 50);
    machine_free(&mc);
    machine(&mc, program + 8, COUNT(program) - 8, 0x1000);
    mc.core->v2x00      = true;
    mc.core->pe.drawctl = 0xB;
    mc.core->te_busy    = 50;
    /* Two clocks pass, then the shadowed write waits out the other 48. */
    CHECK_EQ(run(&mc), 4 + 48);
    machine_free(&mc);
}

/* A V2x00's RISC runs at SClk, from SClkPLL; the V1000 at
   25 MHz (2026-11-23). */
static void
the_v2x00_risc_runs_at_sclk(void)
{
    verite_core *c   = verite_core_new();
    uint32_t     pll = 70 | (3 << 9) | (2 << 13) | (5 << 17); /* reset: 66.8 MHz */
    CHECK_EQ(core_mhz(c), 25);
    c->v2x00 = true;
    for (int i = 0; i < 4; i++)
        c->regs[0x68 + i] = (uint8_t) (pll >> (8 * i));
    CHECK_EQ(core_mhz(c), 67);
    pll = 88 | (3 << 9) | (2 << 13) | (5 << 17); /* 84 MHz */
    for (int i = 0; i < 4; i++)
        c->regs[0x68 + i] = (uint8_t) (pll >> (8 * i));
    CHECK_EQ(core_mhz(c), 84);
    verite_core_free(c);
}

/* Beige: the CT6240's flash (upstream PR 9693): 128 KB at FFF00000h, mirrored
   over the ROM's area in place of the synthesized ROM; the RISC fetches and
   loads its big-endian words, the reset vector reaching its 1FFF0h. */
static void
the_ct6240_flash_is_the_risc_rom(void)
{
    uint8_t  *flash = malloc(ROM_SIZE);
    const uint32_t code[] = { a_imm16(0x76, 128, 0x1234), HALT };
    machine_t mc;

    memset(flash, 0xFF, ROM_SIZE);
    flash[0] = 0x55;
    flash[1] = 0xAA;
    for (int k = 0; k < 2; k++)
        for (int b = 0; b < 4; b++)
            flash[0x10000 + 4 * k + b] = (uint8_t) (code[k] >> (24 - 8 * b));
    flash[0x1FFF0] = 0x68;
    machine(&mc, NULL, 0, 0);
    /* Not 128 KB: the synthesized ROM stays. */
    verite_core_set_flash(mc.core, flash, ROM_SIZE / 2);
    CHECK_EQ(rom_word(mc.core, 0xFFF10000u), loader_stub[0]);
    verite_core_set_flash(mc.core, flash, ROM_SIZE);
    CHECK_EQ(rom_word(mc.core, 0xFFF00000u) >> 16, 0x55AA);
    CHECK_EQ(rom_word(mc.core, 0xFFF10000u), code[0]);
    CHECK_EQ(load32(mc.core, 0xFFF10004u, &mc.m, &mc.board), HALT);
    CHECK_EQ(rom_word(mc.core, 0xFFFFFFF0u) >> 24, 0x68);
    CHECK_EQ(mc.core->pc, RESET_PC);
    /* Code there runs. */
    mc.core->regs[IO_DEBUG] = 0;
    mc.core->pc             = 0xFFF10000u;
    mc.core->npc            = risc_next(0xFFF10000u);
    run(&mc);
    CHECK(mc.core->halted);
    CHECK_EQ(mc.core->reg[128], 0x1234);
    machine_free(&mc);
    /* A V2x00 keeps its BIOS as its ROM. */
    {
        verite_core *c = verite_core_new();
        uint8_t      bios[64];
        memset(bios, 0x11, sizeof(bios));
        verite_core_set_v2x00(c, bios, sizeof(bios));
        verite_core_set_flash(c, flash, ROM_SIZE);
        CHECK_EQ(c->rom_len, 64);
        verite_core_free(c);
    }
    free(flash);
}

/* The host's write to a full FIFO waits until the RISC takes a word, however long it is busy (a 256x256 blit
   at 16 bpp is 32768 clocks): no word may be lost. */
static void
a_write_to_a_full_fifo_waits_for_the_risc(void)
{
    enum { BUSY = 40000, WORDS = 40 };
    uint32_t *program = calloc(BUSY + WORDS + 1, 4);
    machine_t mc;

    for (int k = 0; k < WORDS; k++)
        program[BUSY + k] = a_int(0x10, (uint8_t) (128 + k), 33, 0);
    program[BUSY + WORDS] = HALT;
    machine(&mc, program, BUSY + WORDS + 1, 0x1000);
    for (uint32_t k = 0; k < WORDS; k++)
        io_write(mc.core, IO_FIFO, 0x100 + k, 4, &mc.m, &mc.board);
    CHECK_EQ(mc.core->intr & INTR_FIFO_ERROR, 0);
    for (int k = 0; k < 8; k++)
        run(&mc);
    CHECK(mc.core->halted);
    for (uint32_t k = 0; k < WORDS; k++)
        CHECK_EQ(mc.core->reg[128 + k], 0x100 + k);
    machine_free(&mc);
    /* A RISC that is held never takes one: the word is lost, with the error bit. */
    machine(&mc, program, BUSY + WORDS + 1, 0x1000);
    mc.core->regs[IO_DEBUG] = DEBUG_HOLD;
    for (uint32_t k = 0; k < IN_FIFO + 1; k++)
        io_write(mc.core, IO_FIFO, k, 4, &mc.m, &mc.board);
    CHECK_EQ(mc.core->in_fifo.len, IN_FIFO);
    CHECK(mc.core->intr & INTR_FIFO_ERROR);
    machine_free(&mc);
    free(program);
}

int
main(void)
{
    alu_operations_and_delay_slots();
    the_multiplies_truncate();
    vector_operations_work_on_register_pairs();
    links_point_past_the_delay_slot();
    memory_is_big_endian_to_the_risc();
    the_fifo_stalls_the_risc_until_the_host_writes();
    a_write_to_a_full_fifo_waits_for_the_risc();
    the_host_forces_instructions_through_the_debug_registers();
    the_seed_gives_reciprocals();
    dma_feeds_the_fifo_from_a_command_list();
    a_parallel_draw_fills_a_span();
    a_parallel_blit_copies_and_xors();
    a_step_with_an_odd_s1_steps_the_odd_parameter();
    a_parameterized_draw_iterates_its_parameters();
    five_pair_draws_use_all_ten_values_and_align_register_groups();
    a_parameterized_draw_from_the_fifo_pops_the_values_before_the_deltas();
    textures_are_sampled_through_the_masks();
    the_clamp_fields_follow_the_microcode();
    the_rom_loader_stores_sections_and_starts_the_microcode();
    the_ct6240_flash_is_the_risc_rom();
    the_palette_loader_writes_the_ramdac();
    risc_units();
    pixel_units();
    loader_units();
    draws_take_a_clock_a_pixel();
    the_v2x00_risc_runs_at_sclk();
    the_risc_waits_for_the_triangle_engine_only_at_a_shadowed_register();
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("Verite core: all tests passed\n");
    return 0;
}
