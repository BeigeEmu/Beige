/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Beige    Rendition Verite V1000: the chip's RISC processor and pixel engine,
 *          emulated at a low level.
 *
 *          The RISC runs the microcode a program loads into the card's memory,
 *          instruction by instruction, and the pixel engine draws what the
 *          microcode tells it to. Whatever microcode the guest brings runs:
 *          Rendition's Speedy3D builds, the Windows drivers' 2D and 3D
 *          microcode, and the microcode of Creative's CGL modules.
 *
 *          The V2x00's V1000 compatibility mode is the V1000's instruction
 *          set. xf86-video-rendition shows how hosts drive the RISC.
 *
 *          The card's memory is the VESA frame buffer's, `vram`, in 32-bit
 *          little-endian words: the RISC is big-endian, so its byte at address
 *          A is vram[A ^ 3] and its half-word at A the little-endian one at
 *          A ^ 2, while a host access with MemEndian 0 ("no swap", for words)
 *          lands on the same word unchanged. The VRAM's size is a power of two.
 *
 *          A C translation of the Rust core in rust-dos (src/verite/lle), as
 *          Cacodemon345 ported it to 86Box (verite/core.rs, verite/lle/).
 *
 *          Copyright 2026 Cacodemon345 (the Rust core and its 86Box port)
 *          Copyright 2026 Marcos Alves (the C translation)
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <beige/beige.h>

#include "core.h"

#ifdef ENABLE_VERITE_CORE_LOG
int verite_core_do_log = ENABLE_VERITE_CORE_LOG;
#endif

/* ---- The chip's own I/O registers, offsets from BAR1 ---- */
#define IO_FIFO           0x00
#define IO_FIFO_IN_FREE   0x40
#define IO_FIFO_OUT_VALID 0x41
#define IO_COMM           0x42
#define IO_MEM_ENDIAN     0x43
#define IO_INTR           0x44
#define IO_INTR_EN        0x46
#define IO_DEBUG          0x48
#define IO_LOW_WATER_MARK 0x49
#define IO_STATUS         0x4A
#define IO_DMA_CMD_PTR    0x50
#define IO_DMA_ADDRESS    0x54
#define IO_DMA_LENGTH     0x58
#define IO_MEM_BASE       0x5E
#define IO_STATE_INDEX    0x60
#define IO_STATE_DATA     0x64
#define IO_MODE           0x72
#define IO_BANK_SELECT    0x74

/* The bits of Intr and IntrEn. */
#define INTR_VERT       0x0001
#define INTR_FIFO_LOW   0x0002
#define INTR_RISC       0x0004
#define INTR_HALT       0x0008
#define INTR_FIFO_ERROR 0x0010
#define INTR_DMA        0x0040
#define INTR_IDLE       0x0400
#define INTR_VIN_EVEN   0x0100
#define INTR_VIN_ODD    0x0200

/* The bits of Debug. */
#define DEBUG_SOFT_RESET 0x01
#define DEBUG_HOLD       0x02
#define DEBUG_STEP       0x04

/* The bits of Mode. */
#define MODE_VESA 0x01
#define MODE_VGA  0x02
#define MODE_DMA  0x08

/* The input FIFO's and the output FIFO's entries. */
#define IN_FIFO  32
#define OUT_FIFO 8
/* The rings that hold them: the output FIFO can grow past OUT_FIFO when Flag's
   bit 30 lets the RISC write it regardless (the Rust core's queue grew without
   bound then; this one drops the oldest word past FIFO_RING). */
#define FIFO_RING 256

/* Where the RISC starts after a reset: in the ROM. */
#define RESET_PC 0xFFFFFFF0u

/* Instructions the RISC may run ahead of the emulated clock, so that it takes a
   word the host writes at once when it waits for one, and owed at most after
   the host left it alone a while. */
#define AHEAD 2000
/* The board register reads that end a run (polls). */
#define POLLS     64
#define MOST_OWED 200000
/* How long a host's write to a full FIFO waits for the RISC, in runs of 20000
   clocks: enough for a draw over a 1600x1200 screen at 32 bpp. */
#define FULL_WAIT 200

/* ---- The ROM ---- */

/* The ROM's size (128 KB), mirrored over the top 16 MB of the RISC's
   address space but for the control registers. */
#define ROM_SIZE 0x20000
/* The store that starts the loader: an address among the pixel engine's state
   registers that none of them uses. */
#define LOADER_PORT 0xFFE00FF8u
/* Where the loader stub is in the ROM. */
#define STUB_AT 0x10000

/* The ROM's loader stub: point RA at the loader port, store to it, and spin
   should the RISC ever get past it. */
static const uint32_t loader_stub[6] = {
    0x77FEFFE0, /* lui    ra, #FFE0h */
    0x4BFEFE0F, /* addsl8 ra, ra, #0Fh */
    0x00FEFEF8, /* add    ra, ra, #F8h */
    0x7A0000FE, /* sw     0(ra), zero */
    0x68FFFFFF, /* rjmp   . */
    0x00000000, /* nop */
};

/* The reset vector's code: spin until the host takes over. */
static const uint32_t reset_code[2] = { 0x68FFFFFF, 0 };

/* The palette loader the Rendition BIOS's AX=1582h leaves at local address 0:
   Speedy3D's microcode calls it through a pointer at F360h (0 in cleared
   memory) with JMPL, and it takes a FIFO word of the first index << 16 | the
   count, then the count's words of 00RRGGBB, which it writes to the RAMDAC's
   palette, and returns through RA. */
#ifdef VERITE_CORE_TESTS
static const uint32_t palette_loader[15] = {
    0x77A0FFE0, /* lui    %160, #FFE0h */
    0x4BA0A005, /* addsl8 %160, %160, #05h */
    0x00A0A080, /* add    %160, %160, #80h      ; FFE00580h, the write index */
    0x10A10021, /* add    %161, zero, fifo */
    0x47A2A110, /* sr     %162, %161, #16 */
    0x7800A2A0, /* sb     0(%160), %162 */
    0x14A1A109, /* and    %161, %161, h1msk     ; the count */
    0x600005A1, /* bez    %161, done */
    0x00000000, /* nop */
    0x10A30021, /* loop: add %163, zero, fifo */
    0x01A1A101, /* sub    %161, %161, #1 */
    0x61FFFDA1, /* bnez   %161, loop */
    0x7A02A3A0, /* sw     2(%160), %163         ; FFE00588h, the data */
    0x6F0000FE, /* done: jmprl zero, (ra) */
    0x00000000, /* nop */
};
#endif

/* ---- The RISC's view of the control registers ---- */

/* The constant registers %0-%31 (table 2.2b). */
static const uint32_t constants[32] = {
    0, 0, 0x8000, 0x80000000, 0xFF000000, 0x00FF0000, 0x0000FF00, 0x000000FF,
    0xFFFF0000, 0x0000FFFF, 0xFF00FF00, 0x00FF00FF, 0, 0xFFFFFFFF, 0, 0x00010000,
    0xFFFFFFFF, 0x00010000, 0x007FFFFF, 0x02000000, 0x00800000, 0x00020000, 0xB000, 0xB800,
    0xC000, 0xC800, 0xD000, 0xD800, 0xE000, 0xE800, 0xF000, 0xF800
};

/* The special registers' numbers. */
#define R_SWFIFO   32
#define R_FIFO     33
#define R_SEED     34
#define R_SEG      35
#define R_SCALE    36
#define R_FLAG     37
#define R_CLIP     38
#define R_TIMER    39
#define R_NPSWFIFO 40
#define R_DRAWCTL  40
#define R_NPFIFO   41
#define R_WINCLIP  46
#define R_RISCINTR 47
#define R_RA       254

/* Where the control registers are for the RISC: the board's (I/O 80h-FFh,
   8 bytes apart) and the pixel engine's state (table 10). */
#define CONTROL     0xFFE00000u
#define BOARD_REGS  0xFFE00400u
#define PE_STATE    0xFFE00800u
#define CONTROL_END 0xFFE01000u

/* ---- The pixel engine ---- */

/* A parameter of the engine's iterators, as steps and draws name them. */
typedef enum {
    P_NONE, /* a register-file entry the draw updates but the engine ignores */
    P_XSHADOW,
    P_X,
    P_Y,
    P_Z,
    P_U,
    P_V,
    P_Q,
    P_R,
    P_G,
    P_B,
    P_A,
    P_F,
    P_I, /* intensity: red, green and blue alike */
    P_CNT
} param_t;

typedef struct {
    uint8_t e, o;
} pair_t;

/* DrawCtl's first pair (table 2.9c) and whether X comes from XShadow. */
static const struct {
    uint8_t e, o, shadow;
} pair1[16] = {
    { P_X, P_NONE, 0 }, { P_Q, P_NONE, 1 }, { P_X, P_Y, 0 }, { P_Q, P_Y, 1 },
    { P_X, P_U, 0 }, { P_Q, P_U, 1 }, { P_X, P_R, 0 }, { P_Q, P_R, 1 },
    { P_X, P_A, 0 }, { P_Q, P_A, 1 }, { P_Z, P_X, 0 }, { P_NONE, P_NONE, 1 },
    { P_X, P_F, 0 }, { P_Q, P_F, 1 }, { P_Y, P_U, 1 }, { P_Q, P_U, 1 }
};

/* The third and fourth pairs, and the second's values 0-7. */
static const pair_t pair3[16] = {
    { P_G, P_B }, { P_Z, P_A }, { P_Z, P_NONE }, { P_NONE, P_F },
    { P_Z, P_F }, { P_NONE, P_NONE }, { P_R, P_F }, { P_R, P_A },
    { P_R, P_NONE }, { P_Z, P_R }, { P_NONE, P_A }, { P_F, P_A },
    { P_I, P_NONE }, { P_Z, P_I }, { P_I, P_A }, { P_I, P_F }
};

/* The second pair's values 8-31. */
static const pair_t pair2[24] = {
    { P_X, P_V }, { P_Y, P_V }, { P_R, P_V }, { P_NONE, P_V },
    { P_I, P_V }, { P_Z, P_V }, { P_A, P_V }, { P_Z, P_U },
    { P_G, P_B }, { P_Z, P_A }, { P_Z, P_NONE }, { P_NONE, P_F },
    { P_Z, P_F }, { P_F, P_V }, { P_R, P_F }, { P_R, P_A },
    { P_R, P_NONE }, { P_Z, P_R }, { P_NONE, P_A }, { P_F, P_A },
    { P_I, P_NONE }, { P_Z, P_I }, { P_I, P_A }, { P_I, P_F }
};

/* The 4x4 dither matrix (table 4.8), by line and column. */
static const uint32_t dither_matrix[4][4] = {
    { 0, 12, 3, 15 }, { 7, 11, 4, 8 }, { 13, 1, 14, 2 }, { 10, 6, 9, 5 }
};

/* DstMode's bits (table 4.4). */
#define DST_ZBUF_WRITE    (1u << 16)
#define DST_YUV2RGB       (1u << 18)
#define DST_BLEND         (1u << 19)
#define DST_DITHER        (1u << 20)
#define DST_FOG           (1u << 21)
#define DST_NO_PAD        (1u << 22)
#define DST_READ_DISABLE  (1u << 23)
#define DST_BGR           (1u << 24)
#define DST_TRANSP_REJECT (1u << 25)

/* SrcMode's bits (table 4.1). */
#define SRC_FILTER           (1u << 7)
#define SRC_NO_PAD           (1u << 9)
#define SRC_SWAP_UV          (1u << 10)
#define SRC_CHROMA           (1u << 11)
#define SRC_Z_SCISSOR        (1u << 12)
#define SRC_BGR              (1u << 13)
#define SRC_CHROMA_BLACK_YUV (1u << 14)
#define SRC_U_CLAMP          (1u << 15)
#define SRC_V_CLAMP          (1u << 16)

typedef struct {
    uint32_t src_base, src_mode, src_mask, stride;
    uint32_t dst_base, dst_mode, dst_fmt, pmask;
    uint32_t pattern, pat_mode, pat_offset;
    uint32_t scissor_x, scissor_y, z_base, dither_offset;
    uint32_t fg, bg, fog_color, dst_color, chroma_color, yuv_contrast, chroma_mask;
    uint32_t alpha_thres, spec_color;
    uint32_t tex4pal[8];
    bool     pick_valid, pick_hit;
    /* The iterators, as steps and draws last set them: X, Y, U, V and the
       colours 16.16, Z 21.11, Q 0.24; Cnt the 16-bit count. */
    int32_t  x_shadow;
    bool     x_dir;
    int32_t  x, y, z;
    bool     z_ovf;
    int32_t  u, v;
    bool     u_dir, v_dir;
    /* SrcMask's U and V masks as U and V entered the engine. */
    uint32_t u_mask, v_mask;
    uint32_t q;
    int32_t  r, g, b, a, f;
    uint32_t cnt;
    uint32_t drawctl;
    /* The V2x00's specular colour, added to a triangle engine primitive's
       pixels while SrcMode's SpecularEn is set: 0-255 each, red, green, blue. */
    bool     spec_on;
    int32_t  spec[3];
} pixel_engine_t;

/* ---- The core ---- */

/* The PCI bus master: the command list and the block it reads. */
typedef struct {
    bool     busy;
    /* The command (address, length pair) being carried out. */
    uint32_t ptr;
    /* Where the block's next word is, the bytes left of it, and how its words'
       bytes are swapped. */
    uint32_t addr, left;
    uint8_t  swap;
} dma_t;

/* Where the loader is in the stream. */
enum { EXPECT_ADDRESS, EXPECT_LENGTH, EXPECT_WORDS };

typedef struct {
    bool      active;
    int       expect;
    uint32_t  address, left;
    /* Where the microcode starts: the first section's address. */
    bool      has_start;
    uint32_t  start;
    /* The section's words so far. */
    uint32_t *words;
    size_t    nwords, words_cap;
    /* The key the stream's microcode is XORed with, once found. */
    bool      has_key;
    uint8_t   key[128];
} loader_t;

typedef struct {
    uint32_t w[FIFO_RING];
    int      head, len;
} fifo_t;

/* A V2x00 Fill Engine instruction that takes its data from the input FIFO
   (mbltf, mbltfo, cbltf), carried out as the words come. */
typedef struct {
    bool     active;
    uint8_t  op;
    uint32_t addr, left, bytes, wmask, color, bg, fmt, key;
    /* Source bits or pixels still to skip, and the word being used up. */
    uint32_t skip;
    uint32_t word;
    int      word_left;
} fill_t;

struct verite_core {
    /* The register file; 0-63 are constants and special registers, read and
       written through special_*(). */
    uint32_t reg[256];
    /* The instruction about to be decoded and the one after it: a jump sets
       npc, so that the delay slot at pc runs first. */
    uint32_t pc, npc;
    uint32_t flag, seg, seed, scale, seed_index, clip, timer, riscintr;
    bool     halted;
    /* Waiting for the input FIFO to have a word, or the output FIFO room. */
    bool     stalled;
    pixel_engine_t pe;

    fifo_t   in_fifo, out_fifo;
    /* A FIFO word written a byte or a word at a time. */
    uint32_t partial, partial_mask;
    /* The plain registers' bytes, 10h-7Fh, as last written. */
    uint8_t  regs[0x80];
    uint16_t intr;
    /* An instruction the host forced into the decode stage. */
    bool     has_forced;
    uint32_t forced;
    dma_t    dma;
    /* The microcode loader of the board ROM's image. */
    loader_t loader;
    /* The board's ROM as the RISC sees it, mirrored over FF000000h on. */
    uint8_t *rom;
    size_t   rom_len;

    /* How fast the RISC runs (instructions in an emulated microsecond), when it
       last ran up to, and the instructions it is owed (negative when it ran
       ahead). */
    uint32_t mhz;
    uint64_t last_ns;
    /* The engines' timing: clocks the RISC stalls in the
       instruction being run (a draw it waits for, or the Triangle Engine it
       must wait out), the Triangle Engine's clocks still to run, and those of
       the triangle just launched. */
    uint64_t stall, te_busy, te_launch;
    /* The RISC clock last logged, and how many changes were logged. */
    uint32_t mhz_logged, mhz_logs;
    /* Whether the engines' clocks count (BEIGE_VERITE_TIMING=0: draws take
       one clock, as before 2026-11-23). */
    bool     timing;
    int64_t  credit;

    /* Whether it wrote the card's memory since the board last looked. */
    bool     drew;
    /* Instructions run, for the debugger's status. */
    uint64_t instructions;
    /* The board's registers read in this run: a RISC that polls the CRTC for
       the beam waits for time to pass, which it doesn't in a run, so the run
       ends after many. */
    uint32_t polls;
    /* Opcodes seen that the chip doesn't have, logged once each. */
    bool     undefined_seen[256];
    /* tri primitive types drawn so far (bit n for type n), logged once each. */
    uint32_t tri_types_seen;
    /* A V2100 or V2200 rather than a V1000: the board's BIOS is
       the RISC's ROM, and the triangle and fill engines are there. */
    bool     v2x00;
    /* The Triangle Engine's copies of %128-%175, written while DrawCtl[3:0] is
       Bh, and the Fill Engine's FIFO-fed instruction. */
    uint32_t shadow[48];
    fill_t   fill;
    /* Instructions to trace into the log (BEIGE_VERITE_RISC_TRACE, "count" or
       "skip:count"), and control register accesses (BEIGE_VERITE_CTL_LOG). */
    uint64_t trace_left, ctl_left, trace_skip;
};

/* What the board around the chip gives it: verite_board's callbacks and their
   opaque pointer. */
typedef struct {
    const verite_board *cb;
    void               *opaque;
} board_t;

static inline uint32_t
board_ext_read(board_t *b, uint8_t io, uint8_t len)
{
    return b->cb->read(b->opaque, io, len);
}

static inline void
board_ext_write(board_t *b, uint8_t io, uint32_t value, uint8_t len)
{
    b->cb->write(b->opaque, io, value, len);
}

static inline uint32_t
board_dma_read(board_t *b, uint32_t phys)
{
    return b->cb->dma_read(b->opaque, phys);
}

/* The card's memory, `mem` of `size` bytes (a power of two). */
typedef struct {
    uint8_t *p;
    size_t   size;
} vram_t;

/* ---- Small helpers ---- */

static inline void te_wait(verite_core *c);

static inline uint32_t
bswap32(uint32_t w)
{
    return (w >> 24) | ((w >> 8) & 0xFF00) | ((w << 8) & 0xFF0000) | (w << 24);
}

static inline uint32_t
rotr32(uint32_t v, uint32_t n)
{
    n &= 31;
    return n ? ((v >> n) | (v << (32 - n))) : v;
}

static inline uint32_t
clz32(uint32_t x)
{
    return x ? (uint32_t) __builtin_clz(x) : 32;
}

static inline int32_t
clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

/* A word's bytes swapped as the FIFO apertures and the DMA swap them. */
static uint32_t
verite_swap(uint32_t word, uint8_t mode)
{
    switch (mode) {
        case 0:
            return word;
        case 1:
            return bswap32(word);
        case 2:
            return ((word & 0xFF00FF00) >> 8) | ((word & 0x00FF00FF) << 8);
        default:
            return (word << 16) | (word >> 16);
    }
}

/* Bytes a line for a Stride field: the sum of its shifts. */
static uint32_t
draw_stride(uint32_t code)
{
    static const uint32_t high[8] = { 0, 16, 32, 64, 128, 1024, 2048, 4096 };
    static const uint32_t low[8]  = { 0, 256, 512, 1024, 4, 768, 576, 1152 };

    return high[(code >> 4) & 7] + low[code & 7];
}

static inline uint32_t
line_bytes(uint32_t code)
{
    return draw_stride(code & 0x7F);
}

/* ---- The RISC's view of the card's memory ---- */

static inline size_t
mem_at(const vram_t *m, uint32_t a)
{
    return (size_t) a & (m->size - 1);
}

static inline uint32_t
mem_read8(const vram_t *m, uint32_t a)
{
    return m->p[mem_at(m, a) ^ 3];
}

static inline uint32_t
mem_read16(const vram_t *m, uint32_t a)
{
    size_t i = (mem_at(m, a) & ~(size_t) 1) ^ 2;
    return m->p[i] | ((uint32_t) m->p[i + 1] << 8);
}

static inline uint32_t
mem_read32(const vram_t *m, uint32_t a)
{
    size_t i = mem_at(m, a) & ~(size_t) 3;
    return m->p[i] | ((uint32_t) m->p[i + 1] << 8) | ((uint32_t) m->p[i + 2] << 16) | ((uint32_t) m->p[i + 3] << 24);
}

static inline void
mem_write8(vram_t *m, uint32_t a, uint32_t v)
{
    m->p[mem_at(m, a) ^ 3] = (uint8_t) v;
}

static inline void
mem_write16(vram_t *m, uint32_t a, uint32_t v)
{
    size_t i = (mem_at(m, a) & ~(size_t) 1) ^ 2;
    m->p[i]     = (uint8_t) v;
    m->p[i + 1] = (uint8_t) (v >> 8);
}

static inline void
mem_write32(vram_t *m, uint32_t a, uint32_t v)
{
    size_t i = mem_at(m, a) & ~(size_t) 3;
    m->p[i]     = (uint8_t) v;
    m->p[i + 1] = (uint8_t) (v >> 8);
    m->p[i + 2] = (uint8_t) (v >> 16);
    m->p[i + 3] = (uint8_t) (v >> 24);
}

static uint32_t
mem_read(const vram_t *m, uint32_t a, uint32_t bytes)
{
    switch (bytes) {
        case 1:
            return mem_read8(m, a);
        case 2:
            return mem_read16(m, a);
        default:
            return mem_read32(m, a);
    }
}

static void
mem_write(vram_t *m, uint32_t a, uint32_t bytes, uint32_t v)
{
    switch (bytes) {
        case 1:
            mem_write8(m, a, v);
            break;
        case 2:
            mem_write16(m, a, v);
            break;
        default:
            mem_write32(m, a, v);
            break;
    }
}

/* ---- FIFOs ---- */

static inline void
fifo_clear(fifo_t *f)
{
    f->head = f->len = 0;
}

static inline void
fifo_push(fifo_t *f, uint32_t w)
{
    if (f->len == FIFO_RING) {
        f->head = (f->head + 1) % FIFO_RING;
        f->len--;
    }
    f->w[(f->head + f->len) % FIFO_RING] = w;
    f->len++;
}

static inline bool
fifo_pop(fifo_t *f, uint32_t *w)
{
    if (!f->len)
        return false;
    *w      = f->w[f->head];
    f->head = (f->head + 1) % FIFO_RING;
    f->len--;
    return true;
}

static inline uint32_t
fifo_front(const fifo_t *f)
{
    return f->len ? f->w[f->head] : 0;
}

/* ---- Diagnostics ---- */

/* A line for the log: always while a trace runs, otherwise with the core's log
   enabled (ENABLE_VERITE_CORE_LOG). */
static void
note(verite_core *c, const char *fmt, ...)
{
    char    line[512];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (c->trace_left || c->ctl_left) {
        pclog("%s\n", line);
        return;
    }
#ifdef ENABLE_VERITE_CORE_LOG
    if (verite_core_do_log)
        pclog("%s\n", line);
#endif
}

/* A count from the environment variable `name`, for the traces: "count", or
   "skip:count" for the count after the first `skip`. */
static void
env_count(const char *name, uint64_t *skip, uint64_t *count)
{
    const char *value = getenv(name);
    const char *colon;

    *skip = *count = 0;
    if (!value)
        return;
    colon = strchr(value, ':');
    if (colon) {
        *skip  = strtoull(value, NULL, 10);
        *count = strtoull(colon + 1, NULL, 10);
    } else
        *count = strtoull(value, NULL, 10);
}

/* ======================================================================== */
/* The pixel engine                                                         */
/* ======================================================================== */

static void
pe_default(pixel_engine_t *pe)
{
    memset(pe, 0, sizeof(*pe));
    pe->src_mask     = 0x07FF07FF;
    pe->dst_mode     = 0xC;
    pe->dst_fmt      = 4;
    pe->pmask        = 0xFFFFFFFF;
    pe->scissor_x    = 0x800;
    pe->scissor_y    = 0x800;
    pe->fg           = 0xFF000000;
    pe->yuv_contrast = 41;
    pe->u_mask       = 0x7FF;
    pe->v_mask       = 0x7FF;
    pe->q            = 1u << 24;
    pe->a            = 255 << 16;
    pe->f            = 255 << 16;
}

/* A colour channel of 16.16 as 0-255, saturated as it enters the engine. */
static inline int32_t
sat(int32_t v)
{
    return clamp_i32(v >> 16, 0, 255);
}

/* The bytes of a pixel of format `fmt` (table 4.1/4.5); 0 for 4 bits. */
static uint32_t
fmt_bytes(uint32_t fmt)
{
    if ((fmt >= 1) && (fmt <= 3))
        return 1;
    if ((fmt >= 8) && (fmt <= 0xA))
        return 0;
    if ((fmt == 0xC) || (fmt == 0xD))
        return 4;
    return 2;
}

/* The ALU mode `code` (table 4.4) on source and destination: a truth table,
   bit (S << 1 | D) of the code for each bit. */
static uint32_t
rop(uint32_t code, uint32_t s, uint32_t d)
{
#define ROP_BIT(n) ((((code) >> (n)) & 1) ? 0xFFFFFFFFu : 0u)
    return (~s & ~d & ROP_BIT(0)) | (~s & d & ROP_BIT(1)) | (s & ~d & ROP_BIT(2)) | (s & d & ROP_BIT(3));
#undef ROP_BIT
}

/* Whether the ALU mode's result depends on the destination. */
static inline bool
rop_reads(uint32_t code)
{
    return (((code >> 1) ^ code) & 5) != 0;
}

/* A raw pixel replicated across a word, as the chroma key compares texels. */
static inline uint32_t
replicated(uint32_t raw, uint32_t bytes)
{
    switch (bytes) {
        case 1:
            return raw * 0x01010101u;
        case 2:
            return raw * 0x00010001u;
        default:
            return raw;
    }
}

/* A channel of `n` bits widened to 8: exactly, or with zeros below. */
static int32_t
widen(uint32_t v, uint32_t n, bool no_pad)
{
    uint32_t max = (1u << n) - 1;

    v &= max;
    return (int32_t) (no_pad ? (v << (8 - n)) : ((v * 255 + max / 2) / max));
}

/* A pixel of format `fmt` as red, green, blue and alpha. */
static void
decode(uint32_t fmt, uint32_t raw, bool bgr, bool no_pad, int32_t c[4])
{
    switch (fmt) {
        case 1:
            /* BGR moves red to the low bits; red keeps three bits and blue
               two (BBGGGRRR; RELDIAG5 PET104A/109C/112 per 86Box PR 9296). */
            if (bgr) {
                c[0] = widen(raw, 3, no_pad);
                c[1] = widen(raw >> 3, 3, no_pad);
                c[2] = widen(raw >> 6, 2, no_pad);
                c[3] = 255;
                return;
            }
            c[0] = widen(raw >> 5, 3, no_pad);
            c[1] = widen(raw >> 2, 3, no_pad);
            c[2] = widen(raw, 2, no_pad);
            c[3] = 255;
            break;
        case 2:
            c[0] = c[1] = c[2] = (int32_t) (raw & 0xFF);
            c[3]               = 255;
            break;
        case 3:
            c[0] = c[1] = c[2] = 255;
            c[3]               = (int32_t) (raw & 0xFF);
            break;
        case 5:
            c[0] = widen(raw >> 8, 4, no_pad);
            c[1] = widen(raw >> 4, 4, no_pad);
            c[2] = widen(raw, 4, no_pad);
            c[3] = widen(raw >> 12, 4, no_pad);
            break;
        case 6:
            c[0] = widen(raw >> 10, 5, no_pad);
            c[1] = widen(raw >> 5, 5, no_pad);
            c[2] = widen(raw, 5, no_pad);
            c[3] = (raw & 0x8000) ? 255 : 0;
            break;
        case 0xC:
            c[0] = (int32_t) ((raw >> 16) & 0xFF);
            c[1] = (int32_t) ((raw >> 8) & 0xFF);
            c[2] = (int32_t) (raw & 0xFF);
            c[3] = (int32_t) (raw >> 24);
            break;
        default:
            c[0] = widen(raw >> 11, 5, no_pad);
            c[1] = widen(raw >> 5, 6, no_pad);
            c[2] = widen(raw, 5, no_pad);
            c[3] = 255;
            break;
    }
    if (bgr) {
        int32_t t = c[0];
        c[0]      = c[2];
        c[2]      = t;
    }
}

/* One channel quantised to `n` bits with the dither value added first. */
static inline uint32_t
quant(int32_t v, uint32_t n, uint32_t dither)
{
    uint32_t x = (uint32_t) clamp_i32(v, 0, 255) + ((dither << 4) >> n);

    if (x > 255)
        x = 255;
    return x >> (8 - n);
}

/* Red, green, blue and alpha as a pixel of format `fmt`, with the dither value
   `dither` (0-15) added before each channel loses bits. */
static uint32_t
encode(uint32_t fmt, const int32_t in[4], uint32_t dither, bool bgr)
{
    int32_t r = in[0], g = in[1], b = in[2], a = in[3];

    if (bgr && (fmt == 1)) /* BBGGGRRR */
        return (quant(b, 2, dither) << 6) | (quant(g, 3, dither) << 3) | quant(r, 3, dither);
    if (bgr) {
        int32_t t = r;
        r         = b;
        b         = t;
    }
    switch (fmt) {
        case 1:
            return (quant(r, 3, dither) << 5) | (quant(g, 3, dither) << 2) | quant(b, 2, dither);
        case 2:
            return quant(r, 8, dither);
        case 3:
            return quant(a, 8, dither);
        case 5:
            return (quant(a, 4, dither) << 12) | (quant(r, 4, dither) << 8) | (quant(g, 4, dither) << 4) | quant(b, 4, dither);
        case 6:
            return (quant(a, 1, dither) << 15) | (quant(r, 5, dither) << 10) | (quant(g, 5, dither) << 5) | quant(b, 5, dither);
        case 0xC:
            return (quant(a, 8, dither) << 24) | (quant(r, 8, dither) << 16) | (quant(g, 8, dither) << 8) | quant(b, 8, dither);
        default:
            return (quant(r, 5, dither) << 11) | (quant(g, 6, dither) << 5) | quant(b, 5, dither);
    }
}

static void
argb(uint32_t colour, int32_t c[4])
{
    c[0] = (int32_t) ((colour >> 16) & 0xFF);
    c[1] = (int32_t) ((colour >> 8) & 0xFF);
    c[2] = (int32_t) (colour & 0xFF);
    c[3] = (int32_t) (colour >> 24);
}

static inline uint32_t
fg_field(uint32_t fg, int32_t v, uint32_t shift)
{
    return (fg & ~(0xFFu << shift)) | ((uint32_t) sat(v) << shift);
}

/* A parameter written to the engine. Colours update FGColor's field too; U and
   V take the SrcMask masks with them. */
static void
pe_set(pixel_engine_t *pe, int param, uint32_t value)
{
    int32_t v = (int32_t) value;

    switch (param) {
        case P_NONE:
            break;
        case P_XSHADOW:
            pe->x_shadow = v;
            break;
        case P_X:
            pe->x = v;
            break;
        case P_Y:
            pe->y = v;
            break;
        case P_Z:
            pe->z     = v;
            pe->z_ovf = ((value & 0xF8000000) != 0) && ((pe->src_mode & SRC_Z_SCISSOR) != 0);
            break;
        case P_U:
        case P_V: {
            bool swap = (pe->src_mode & SRC_SWAP_UV) != 0;
            if ((param == P_U) != swap) {
                pe->u      = v;
                pe->u_mask = pe->src_mask & 0x7FF;
            } else {
                pe->v      = v;
                pe->v_mask = (pe->src_mask >> 16) & 0x7FF;
            }
            break;
        }
        case P_Q:
            pe->q = value;
            break;
        case P_R:
            pe->r  = v;
            pe->fg = fg_field(pe->fg, v, 16);
            break;
        case P_G:
            pe->g  = v;
            pe->fg = fg_field(pe->fg, v, 8);
            break;
        case P_B:
            pe->b  = v;
            pe->fg = fg_field(pe->fg, v, 0);
            break;
        case P_A:
            pe->a  = v;
            pe->fg = fg_field(pe->fg, v, 24);
            break;
        case P_F:
            pe->f = v;
            break;
        case P_I:
            pe->r = pe->g = pe->b = v;
            pe->fg                = fg_field(fg_field(fg_field(pe->fg, v, 16), v, 8), v, 0);
            break;
        case P_CNT:
            pe->cnt = value >> 16;
            break;
        default:
            break;
    }
}

/* FGColor set whole: the colour iterators follow it. */
static void
pe_set_fg(pixel_engine_t *pe, uint32_t fg, bool alpha)
{
    pe->fg = alpha ? fg : ((pe->fg & 0xFF000000) | (fg & 0x00FFFFFF));
    pe->r  = (int32_t) (((pe->fg >> 16) & 0xFF) << 16);
    pe->g  = (int32_t) (((pe->fg >> 8) & 0xFF) << 16);
    pe->b  = (int32_t) ((pe->fg & 0xFF) << 16);
    pe->a  = (int32_t) ((pe->fg >> 24) << 16);
}

/* The engine's state at `index` (table 10), for StateData and the RISC's loads
   from FFE00800h on. */
static uint32_t
pe_state(const pixel_engine_t *pe, uint8_t index)
{
    switch (index) {
        case 0:
            return pe->src_base;
        case 1:
            return pe->src_mode;
        case 2:
            return pe->src_mask;
        case 3:
            return pe->stride;
        case 4:
            return pe->dst_base;
        case 5:
            return pe->dst_mode;
        case 6:
            return pe->dst_fmt;
        case 7:
            return pe->pmask;
        case 8:
            return pe->pattern;
        case 12:
            return pe->pat_mode;
        case 13:
            return pe->pat_offset;
        case 14:
            return pe->scissor_x;
        case 15:
            return pe->scissor_y;
        case 16:
            return pe->z_base;
        case 17:
            return pe->dither_offset;
        case 19:
            return pe->fg;
        case 20:
            return pe->bg;
        case 21:
            return pe->fog_color;
        case 22:
            return pe->dst_color;
        case 23:
            return pe->chroma_color;
        case 24:
            return pe->yuv_contrast;
        case 26:
            return pe->chroma_mask;
        case 28:
            return ((uint32_t) pe->pick_valid << 16) | ((uint32_t) pe->pick_hit << 17);
        case 29:
            return pe->alpha_thres;
        case 30:
            return pe->spec_color;
        case 32 ... 39:
            return pe->tex4pal[index - 32];
        case 112:
            return (uint32_t) pe->x;
        case 113:
            return (uint32_t) pe->y;
        case 114:
            return ((uint32_t) pe->z_ovf << 27) | ((uint32_t) pe->z & 0x07FFFFFF);
        case 117:
            return (uint32_t) sat(pe->f) << 16;
        case 119:
            return (uint32_t) pe->u & 0x07FFFF00;
        case 121:
            return (uint32_t) pe->v & 0x07FFFF00;
        case 123:
            return (uint32_t) pe->u_dir << 31;
        case 125:
            return (uint32_t) pe->v_dir << 31;
        case 131:
            return pe->drawctl;
        case 132:
            return ((uint32_t) pe->x_shadow & 0xFFFF0000) | (uint32_t) pe->x_dir;
        case 133:
            return pe->cnt << 16;
        default:
            return 0;
    }
}

/* Whether pixel x, y is inside the scissors and the 2048 square. */
static bool
pe_inside(const pixel_engine_t *pe, int32_t x, int32_t y)
{
    int32_t left   = (int32_t) ((pe->scissor_x >> 16) & 0xFFF);
    int32_t right  = (int32_t) (pe->scissor_x & 0xFFF);
    int32_t top    = (int32_t) ((pe->scissor_y >> 16) & 0xFFF);
    int32_t bottom = (int32_t) (pe->scissor_y & 0xFFF);

    return (x >= left) && (x < right) && (y >= top) && (y < bottom) && (x >= 0) && (x < 2048) && (y >= 0) && (y < 2048);
}

/* The pattern's bit for the next pixel: -1 while patterns are off, else 0 or 1;
   PatOffset moves on whether the pixel is drawn or not. */
static int
pe_pattern_bit(pixel_engine_t *pe)
{
    int bit;

    if (!(pe->pat_mode & 0x10000))
        return -1;
    bit            = (pe->pattern >> (31 - (pe->pat_offset & 31))) & 1;
    pe->pat_offset = ((pe->pat_offset & 31) != (pe->pat_mode & 31)) ? ((pe->pat_offset + 1) & 31) : 0;
    return bit;
}

static inline bool
pe_pattern_opaque(const pixel_engine_t *pe)
{
    return (pe->pat_mode & 0x20000) != 0;
}

static inline uint32_t
pe_dst_bytes(const pixel_engine_t *pe)
{
    uint32_t n = fmt_bytes(pe->dst_fmt & 0xF);
    return n ? n : 1;
}

static uint32_t
pe_dst_at(const pixel_engine_t *pe, int32_t x, int32_t y)
{
    uint32_t row = line_bytes(pe->stride >> 8) * (uint32_t) y;
    return pe->dst_base + row + (uint32_t) x * pe_dst_bytes(pe);
}

static inline uint32_t
pe_src_fmt(const pixel_engine_t *pe)
{
    uint32_t fmt = pe->src_mode & 0xF;
    return fmt ? fmt : (pe->dst_fmt & 0xF);
}

/* Whether a raw texel or source pixel is the chroma key. */
static inline bool
pe_keyed(const pixel_engine_t *pe, uint32_t raw, uint32_t bytes)
{
    return (pe->src_mode & SRC_CHROMA) && ((replicated(raw, bytes) & pe->chroma_mask) == (pe->chroma_color & pe->chroma_mask));
}

/* What a keyed texel becomes: transparent black, or YUV's black. */
static void
pe_key_colour(const pixel_engine_t *pe, int32_t c[4])
{
    if (pe->src_mode & SRC_CHROMA_BLACK_YUV) {
        c[0] = 128;
        c[1] = 16;
        c[2] = 128;
        c[3] = 0;
    } else
        c[0] = c[1] = c[2] = c[3] = 0;
}

/* The texel at whole texel coordinates, wrapped by the masks or clamped to
   them. */
static void
pe_texel(const pixel_engine_t *pe, int32_t tx_in, int32_t ty_in, const vram_t *m, int32_t c[4])
{
    int32_t  um = (int32_t) pe->u_mask, vm = (int32_t) pe->v_mask;
    uint32_t tx = (uint32_t) ((pe->src_mode & SRC_U_CLAMP) ? clamp_i32(tx_in, 0, um) : (tx_in & um));
    uint32_t ty = (uint32_t) ((pe->src_mode & SRC_V_CLAMP) ? clamp_i32(ty_in, 0, vm) : (ty_in & vm));
    uint32_t fmt    = pe_src_fmt(pe);
    uint32_t row    = pe->src_base + line_bytes(pe->stride) * ty;
    bool     bgr    = (pe->src_mode & SRC_BGR) != 0;
    bool     no_pad = (pe->src_mode & SRC_NO_PAD) != 0;

    if ((fmt >= 8) && (fmt <= 0xA)) {
        /* 4-bit indexes, the first texel in a byte's high nibble, into
           Tex4Pal's 16-bit colours, even indexes high. */
        uint32_t byte  = mem_read8(m, row + tx / 2);
        uint32_t index = (tx & 1) ? (byte & 15) : (byte >> 4);
        uint32_t entry = (pe->tex4pal[index / 2] >> ((index & 1) ? 0 : 16)) & 0xFFFF;
        decode(fmt - 4, entry, bgr, no_pad, c);
    } else if (fmt == 0xD) {
        /* Y0 Cr Y1 Cb: two pixels a word, red = Cr, green = Y, blue = Cb. */
        uint32_t w = mem_read32(m, row + tx / 2 * 4);
        uint32_t y, cr, cb;
        if (pe_keyed(pe, w, 4)) {
            pe_key_colour(pe, c);
            return;
        }
        y  = (tx & 1) ? ((w >> 8) & 0xFF) : (w >> 24);
        cr = (w >> 16) & 0xFF;
        cb = w & 0xFF;
        if (bgr) {
            uint32_t t = cr;
            cr         = cb;
            cb         = t;
        }
        c[0] = (int32_t) cr;
        c[1] = (int32_t) y;
        c[2] = (int32_t) cb;
        c[3] = 255;
    } else {
        uint32_t n   = fmt_bytes(fmt);
        uint32_t raw = mem_read(m, row + tx * n, n);
        if (pe_keyed(pe, raw, n)) {
            pe_key_colour(pe, c);
            return;
        }
        decode(fmt, raw, bgr, no_pad, c);
    }
}

/* The texture at u, v (16.16), point sampled or filtered from the four texels
   around it by U's and V's fractions. */
static void
pe_sample(const pixel_engine_t *pe, int32_t u, int32_t v, const vram_t *m, int32_t out[4])
{
    int32_t tx = u >> 16, ty = v >> 16;
    int32_t fu, fv;
    int32_t sum[4] = { 0, 0, 0, 0 };
    static const int dxy[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };

    if (!(pe->src_mode & SRC_FILTER)) {
        pe_texel(pe, tx, ty, m, out);
        return;
    }
    fu = (u >> 8) & 0xFF;
    fv = (v >> 8) & 0xFF;
    for (int t = 0; t < 4; t++) {
        int32_t weight = (dxy[t][0] ? fu : (256 - fu)) * (dxy[t][1] ? fv : (256 - fv));
        int32_t c[4];
        pe_texel(pe, tx + dxy[t][0], ty + dxy[t][1], m, c);
        for (int k = 0; k < 4; k++)
            sum[k] += c[k] * weight;
    }
    for (int k = 0; k < 4; k++)
        out[k] = (sum[k] + 32768) >> 16;
}

/* A blend factor (table 4.4) for channel `k`, from the source `s` and the
   destination `d`; `source` for BlendSrcFunc's numbering. */
static int32_t
blend_factor(uint32_t func, bool source, int k, const int32_t s[4], const int32_t d[4])
{
    int32_t saturate = (k == 3) ? 255 : ((s[3] < (255 - d[3])) ? s[3] : (255 - d[3]));

    if (((func == 0) && source) || ((func == 10) && !source))
        return d[k];
    if (((func == 1) && source) || ((func == 11) && !source))
        return 255 - d[k];
    if (((func == 0) && !source) || ((func == 10) && source))
        return s[k];
    if (((func == 1) && !source) || ((func == 11) && source))
        return 255 - s[k];
    switch (func) {
        case 2:
            return s[3];
        case 3:
            return 255 - s[3];
        case 4:
            return d[3];
        case 5:
            return 255 - d[3];
        case 6:
            return 0;
        case 8:
            return saturate;
        case 9:
            return 255 - saturate;
        default:
            return 255;
    }
}

static void
pe_blend(const pixel_engine_t *pe, int32_t c[4], const int32_t d[4])
{
    uint32_t sf = (pe->dst_mode >> 4) & 0xF, df = (pe->dst_mode >> 8) & 0xF;
    int32_t  s[4], out[4];

    memcpy(s, c, sizeof(s));
    for (int k = 0; k < 4; k++) {
        int32_t ts = (sf == 15) ? (s[k] - 128) : ((s[k] * blend_factor(sf, true, k, s, d) + 127) / 255);
        int32_t td = (df == 15) ? (d[k] - 128) : ((d[k] * blend_factor(df, false, k, s, d) + 127) / 255);
        out[k]     = clamp_i32(ts + td, 0, 255);
    }
    memcpy(c, out, sizeof(out));
}

/* Floor division by 255, as Rust's div_euclid for a positive divisor. */
static inline int32_t
div_floor_255(int32_t v)
{
    return (v >= 0) ? (v / 255) : -((-v + 254) / 255);
}

/* YCrCb (red = Cr, green = Y, blue = Cb) to RGB. */
static void
pe_yuv_to_rgb(const pixel_engine_t *pe, int32_t c[4], bool v1000)
{
    int32_t cr = c[0] - 128, y = c[1], cb = c[2] - 128;
    int32_t black = (int32_t) ((pe->fog_color >> 8) & 0xFF);
    int32_t sy    = (int32_t) (pe->yuv_contrast & 0xFF) + 256;

    /* The rounding bias is 128 on the V2x00 and 127 on the
       V1000 (RELDIAG5 BIK422 and PET123, 86Box PR 9296). */
    sy   = sy * (y - black) + (v1000 ? 127 : 128);
    c[0] = clamp_i32(div_floor_255(sy + 407 * cr), 0, 255);
    c[1] = clamp_i32(div_floor_255(sy - 207 * cr - 100 * cb), 0, 255);
    c[2] = clamp_i32(div_floor_255(sy + 515 * cb), 0, 255);
}

/* ======================================================================== */
/* The ROM and the microcode loader                                         */
/* ======================================================================== */

/* The ROM's loader: Creative's CGL modules for the 3D Blaster PCI start the
   RISC on a loader they copy from the board's ROM (2 KB at ROM offset 10000h,
   to local memory at 3FF800h), and send it their microcode through the FIFO:
   for each section its load address, its length in words and the words; a zero
   address and length end the stream, and the microcode starts at the first
   section's address. This ROM's loader is a stub that stores to a control
   address and waits; the store hands the FIFO to loader_pump(), which does the
   loading here.

   The 1.70 modules keep their microcode's words XORed with a repeating 128-byte
   key, which their board's loader removes. Microcode is mostly zero bytes, so
   the key is each position's most common byte in a long section; the stream's
   shorter sections use the key found before. Plain microcode has few positions
   where that byte isn't 0, and is stored as sent. */

/* A ROM image with the loader stub and the reset loop, the rest FFh. */
static uint8_t *
rom_image(void)
{
    uint8_t *rom = malloc(ROM_SIZE);

    memset(rom, 0xFF, ROM_SIZE);
    for (int k = 0; k < 6; k++) {
        rom[STUB_AT + 4 * k]     = (uint8_t) (loader_stub[k] >> 24);
        rom[STUB_AT + 4 * k + 1] = (uint8_t) (loader_stub[k] >> 16);
        rom[STUB_AT + 4 * k + 2] = (uint8_t) (loader_stub[k] >> 8);
        rom[STUB_AT + 4 * k + 3] = (uint8_t) loader_stub[k];
    }
    for (int k = 0; k < 2; k++) {
        rom[ROM_SIZE - 16 + 4 * k]     = (uint8_t) (reset_code[k] >> 24);
        rom[ROM_SIZE - 16 + 4 * k + 1] = (uint8_t) (reset_code[k] >> 16);
        rom[ROM_SIZE - 16 + 4 * k + 2] = (uint8_t) (reset_code[k] >> 8);
        rom[ROM_SIZE - 16 + 4 * k + 3] = (uint8_t) reset_code[k];
    }
    return rom;
}

/* The bytes a section needs for its key to show, and the key's bytes that
   aren't 0 for it to be one. */
#define KEY_SAMPLES 1024
#define KEY_NONZERO 96

/* The 128-byte key a section's bytes are XORed with: the most common byte at
   each position (the lowest among equals, so ties go to 0), which is 0 for
   plain microcode. */
static void
loader_key(const uint8_t *bytes, size_t n, uint8_t key[128])
{
    for (int k = 0; k < 128; k++) {
        uint32_t count[256] = { 0 };
        int      best       = 0;
        for (size_t i = (size_t) k; i < n; i += 128)
            count[bytes[i]]++;
        for (int b = 1; b < 256; b++) {
            if (count[b] > count[best])
                best = b;
        }
        key[k] = (uint8_t) best;
    }
}

/* A section's words as the RISC is to see them, in place: the FIFO's words as
   they came, or, keyed, their bytes in order XORed with the key and read as
   big-endian words. The stream's key, which a long enough section sets, is the
   loader's. */
static void
loader_unkey(loader_t *l, uint32_t *words, size_t n)
{
    size_t nbytes = n * 4;

    if (nbytes >= KEY_SAMPLES) {
        uint8_t *bytes = malloc(nbytes);
        uint8_t  key[128];
        int      nonzero = 0;
        for (size_t i = 0; i < n; i++) {
            bytes[4 * i]     = (uint8_t) words[i];
            bytes[4 * i + 1] = (uint8_t) (words[i] >> 8);
            bytes[4 * i + 2] = (uint8_t) (words[i] >> 16);
            bytes[4 * i + 3] = (uint8_t) (words[i] >> 24);
        }
        loader_key(bytes, nbytes, key);
        free(bytes);
        for (int k = 0; k < 128; k++)
            nonzero += (key[k] != 0);
        l->has_key = (nonzero >= KEY_NONZERO);
        if (l->has_key)
            memcpy(l->key, key, sizeof(key));
    }
    if (!l->has_key)
        return;
    for (size_t i = 0; i < n; i++) {
        uint8_t b[4] = { (uint8_t) words[i], (uint8_t) (words[i] >> 8), (uint8_t) (words[i] >> 16), (uint8_t) (words[i] >> 24) };
        for (int k = 0; k < 4; k++)
            b[k] ^= l->key[(4 * i + (size_t) k) % 128];
        words[i] = ((uint32_t) b[0] << 24) | ((uint32_t) b[1] << 16) | ((uint32_t) b[2] << 8) | b[3];
    }
}

static void
loader_reset(loader_t *l)
{
    free(l->words);
    memset(l, 0, sizeof(*l));
}

/* ======================================================================== */
/* The RISC                                                                 */
/*                                                                          */
/* Fetch, decode and execute, its special registers and its view of         */
/* memory. Each instruction runs whole before the                           */
/* next: loads and multiplies are interlocked on the chip, so their delays  */
/* don't show. The delay slot of branches and jumps does, as pc and npc     */
/* keep it. Where the chip's rule isn't known, the choice is what the       */
/* V1000 microcode in use needs: links are to the instruction after the     */
/* delay slot, and the seed is floor(2^62 / m) of the normalised operand m, */
/* which line setup refines with one Newton step.                           */
/* ======================================================================== */

/* The address after `a`: the RISC doesn't carry from local memory into the
   ROM's area, or from the top of the address space to 0. */
static inline uint32_t
risc_next(uint32_t a)
{
    return (a & 0xFF000000) | ((a + 4) & 0x00FFFFFF);
}

/* `a` moved by `words` words, as a relative branch moves. */
static inline uint32_t
risc_relative(uint32_t a, int32_t words)
{
    return (a & 0xFF000000) | ((a + (uint32_t) words * 4) & 0x00FFFFFF);
}

/* An absolute jump's target: the 24-bit word address, in the ROM when its top
   bit is set. */
static inline uint32_t
risc_absolute(uint32_t field)
{
    uint32_t a = (field & 0xFFFFFF) << 2;
    return (field & 0x800000) ? (a | 0xFC000000) : a;
}

/* A float scaled by 2^shift as an integer, rounded towards minus infinity and
   saturated (f2i). */
static uint32_t
f2i(uint32_t bits, uint32_t shift)
{
    float  f;
    double v;

    memcpy(&f, &bits, sizeof(f));
    v = (double) f * (double) (1ull << (shift & 31));
    if (isnan(v))
        return (bits & 0x80000000) ? 0x80000000 : 0x7FFFFFFF;
    v = floor(v);
    if (v < (double) INT32_MIN)
        v = (double) INT32_MIN;
    if (v > (double) INT32_MAX)
        v = (double) INT32_MAX;
    return (uint32_t) (int32_t) v;
}

/* The signed product of s2 and s1 shifted right by `shift` (arithmetically). */
static inline uint32_t
product(uint32_t s2, uint32_t s1, int shift)
{
    int64_t p = (int64_t) (int32_t) s2 * (int64_t) (int32_t) s1;
    return (uint32_t) (p >> shift);
}

/* An ALU operation of table 2.3a, by its low nibble. */
static uint32_t
alu(uint8_t op, uint32_t s2, uint32_t s1)
{
    switch (op & 0xF) {
        case 0x0:
            return s2 + s1;
        case 0x1:
            return s2 - s1;
        case 0x2:
            return s2 & ~s1;
        case 0x3:
            return s1 - s2;
        case 0x4:
            return s2 & s1;
        case 0x5:
            return s2 | s1;
        case 0x6:
            return ~(s2 | s1);
        case 0x7:
            return s2 ^ s1;
        case 0x8:
            return product(s2, s1, 0);
        case 0x9:
            return product(s2, s1, 8);
        case 0xA:
            return product(s2, s1, 16);
        case 0xB:
            return product(s2, s1, 24);
        case 0xC:
            return product(s2, s1, 32);
        case 0xD:
            return product(s2, s1, 31);
        default:
            return f2i(s2, s1);
    }
}

/* Whether s2 and s1 give a clip flag: S2 - S1 > 0, signed. */
static inline uint32_t
clip_flag(uint32_t s2, uint32_t s1)
{
    return (((int64_t) (int32_t) s2 - (int64_t) (int32_t) s1) > 0) ? 4 : 0;
}

/* ---- The host's view ---- */

static inline uint8_t
core_byte(const verite_core *c, uint8_t reg)
{
    return c->regs[reg & 0x7F];
}

static uint32_t
core_dword(const verite_core *c, uint8_t reg)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++)
        v |= (uint32_t) core_byte(c, (uint8_t) (reg + i)) << (8 * i);
    return v;
}

static inline uint8_t
core_debug(const verite_core *c)
{
    return core_byte(c, IO_DEBUG);
}

static inline uint8_t
core_mem_endian(const verite_core *c)
{
    return core_byte(c, IO_MEM_ENDIAN) & 3;
}

/* Whether the chip asks for its interrupt. */
static inline bool
core_irq(const verite_core *c)
{
    return (c->intr & (uint16_t) core_dword(c, IO_INTR_EN)) != 0;
}

/* Whether the RISC would carry out instructions if run. */
static bool
core_runnable(const verite_core *c)
{
    uint8_t debug = core_debug(c);

    return (!(debug & (DEBUG_SOFT_RESET | DEBUG_HOLD)) && !c->halted && !c->stalled && !c->loader.active)
        || (c->loader.active && c->in_fifo.len);
}

/* A reset: at power-on (`hard`) the host registers too, else as the Debug
   register's SoftReset leaves the chip: the RISC at the ROM's reset
   vector, the FIFOs empty, the pixel engine's state as at reset. */
static void
core_reset(verite_core *c, bool hard)
{
    c->pc           = RESET_PC;
    c->npc          = risc_next(RESET_PC);
    c->flag         = 0x8;
    c->seg          = 0;
    c->clip         = 0;
    c->riscintr     = 0;
    c->halted       = false;
    c->stalled      = false;
    pe_default(&c->pe);
    fifo_clear(&c->in_fifo);
    fifo_clear(&c->out_fifo);
    c->partial_mask = 0;
    c->has_forced   = false;
    memset(&c->dma, 0, sizeof(c->dma));
    memset(&c->fill, 0, sizeof(c->fill));
    memset(c->shadow, 0, sizeof(c->shadow));
    loader_reset(&c->loader);
    if (hard) {
        memset(c->regs, 0, sizeof(c->regs));
        c->regs[IO_DEBUG] = DEBUG_HOLD;
        c->regs[IO_MODE]  = MODE_VGA;
        c->regs[0x5C]     = 4;
        c->intr           = 0;
        memset(c->reg, 0, sizeof(c->reg));
    }
}

/* A word for the input FIFO, from the host or the DMA. */
static void
push_input(verite_core *c, uint32_t word)
{
    if (c->in_fifo.len >= IN_FIFO) {
        if (!(c->intr & INTR_FIFO_ERROR))
            note(c, "[VERITE] Input FIFO full: %08X lost (RISC at %08X, debug %02X, halted %d, dma %d)", word, c->pc,
                 core_debug(c), c->halted, c->dma.busy);
        c->intr |= INTR_FIFO_ERROR;
        return;
    }
    fifo_push(&c->in_fifo, word);
    c->stalled = false;
}

/* A word the RISC took from the input FIFO: the low water mark's interrupt as
   the free entries rise above it. */
static bool
pop_input(verite_core *c, uint32_t *word)
{
    if (!fifo_pop(&c->in_fifo, word))
        return false;
    if ((IN_FIFO - c->in_fifo.len) == (core_byte(c, IO_LOW_WATER_MARK) % 32 + 1))
        c->intr |= INTR_FIFO_LOW;
    return true;
}

static inline uint32_t
pop_input_or_0(verite_core *c)
{
    uint32_t w = 0;
    pop_input(c, &w);
    return w;
}

/* ---- Registers ---- */

/* The register an operand field names: %64-%127 reach %128-%255 through the
   Seg register's four bases. */
static inline int
resolve(const verite_core *c, uint8_t field)
{
    if ((field & 0xC0) == 0x40) {
        uint32_t base = (c->seg >> (((field >> 4) & 3) * 4)) & 7;
        return 128 | (int) (base << 4) | (field & 15);
    }
    return field;
}

/* The Flag register: what was written, the FIFOs' and the pixel
   engine's state, the host's status nibble and pick. */
static uint32_t
flag_value(const verite_core *c)
{
    uint32_t out_ready = c->out_fifo.len < OUT_FIFO;
    uint32_t sys       = core_byte(c, IO_COMM) & 0x0F;

    return c->flag | ((uint32_t) c->fill.active << 1) | (out_ready << 2) | (sys << 8) | ((uint32_t) c->pe.pick_valid << 16) | ((uint32_t) c->pe.pick_hit << 17)
        | ((uint32_t) (c->in_fifo.len != 0) << 31);
}

static uint32_t
special_value(const verite_core *c, int r)
{
    if (r < 32)
        return constants[r];
    switch (r) {
        case R_SEED:
            return c->seed;
        case R_SEG:
            /* Bits 3, 7, 11 and 15 read as 1; the seed ROM's index on top. */
            return (c->seed_index << 19) | (c->seg & 0xFFFF) | 0x8888;
        case R_SCALE:
            return c->scale;
        case R_FLAG:
            return flag_value(c);
        case R_CLIP:
            return c->clip & 0xFC;
        case R_TIMER:
            return c->timer;
        case R_WINCLIP:
            return c->clip & 0x3C;
        case R_RISCINTR: {
            bool pending = (c->riscintr & (c->riscintr >> 16) & 0x3F) != 0;
            return c->riscintr | ((uint32_t) pending << 31);
        }
        case 56:
            return 0xFFFFF000;
        case 57:
            return 0xFFFFF800;
        default:
            return 0;
    }
}

static uint32_t
special_read(verite_core *c, int r, bool pop)
{
    if (pop && (r == R_SWFIFO))
        return bswap32(pop_input_or_0(c));
    if (pop && (r == R_FIFO))
        return pop_input_or_0(c);
    if ((r == R_SWFIFO) || (r == R_NPSWFIFO))
        return bswap32(fifo_front(&c->in_fifo));
    if ((r == R_FIFO) || (r == R_NPFIFO))
        return fifo_front(&c->in_fifo);
    return special_value(c, r);
}

static void
special_write(verite_core *c, int r, uint32_t value)
{
    switch (r) {
        case R_FIFO:
            fifo_push(&c->out_fifo, value);
            break;
        case R_SEG:
            c->seg = value & 0xFFFF;
            break;
        case R_FLAG:
            /* SignalSys sets and holds the host's RISC interrupt; the status
               nibble shows in Comm. */
            if (value & 1)
                c->intr |= INTR_RISC;
            c->flag = (c->flag & 1) | (value & (1 | 0x8 | 0xF0 | 0x40000000));
            break;
        case R_TIMER:
            c->timer = value;
            break;
        case R_DRAWCTL:
            te_wait(c);
            c->pe.drawctl = value & 0xFFFF;
            break;
        case R_RISCINTR:
            /* Interrupts written as 1 are reset; the enables are kept. */
            c->riscintr = (c->riscintr & ~(value & 0x3F) & 0xFFFF) | (value & 0x3F0000);
            break;
        default:
            break;
    }
}

/* A source register's value; reading the FIFO pops it. */
static inline uint32_t
src(verite_core *c, uint8_t field)
{
    int r = resolve(c, field);
    return (r >= 64) ? c->reg[r] : special_read(c, r, true);
}

/* A register's value without side effects, for StateData. */
static uint32_t
peek(const verite_core *c, uint8_t field)
{
    int r = resolve(c, field);

    if (r >= 64)
        return c->reg[r];
    if ((r == R_SWFIFO) || (r == R_NPSWFIFO))
        return bswap32(fifo_front(&c->in_fifo));
    if ((r == R_FIFO) || (r == R_NPFIFO))
        return fifo_front(&c->in_fifo);
    return special_value(c, r);
}

/* A vector source pair: the even and odd registers from `field`'s even one. The
   FIFO as a pair pops one word, swapped in the even half and plain in the odd. */
static void
src_pair(verite_core *c, uint8_t field, uint32_t *even, uint32_t *odd)
{
    int r = resolve(c, field & ~1);

    if (r == R_SWFIFO) {
        uint32_t w = pop_input_or_0(c);
        *even      = bswap32(w);
        *odd       = w;
    } else if (r == R_NPSWFIFO) {
        uint32_t w = fifo_front(&c->in_fifo);
        *even      = bswap32(w);
        *odd       = w;
    } else {
        *even = src(c, field & ~1);
        *odd  = src(c, field | 1);
    }
}

/* DrawCtl[3:0] = Bh: V2000 mode, the Triangle Engine shadowing %128-%175. */
static inline bool
v2000_mode(const verite_core *c)
{
    return c->v2x00 && ((c->pe.drawctl & 15) == 0xB);
}

/* A shadowed register written: the Triangle Engine's copy, and
   the pixel engine's state for the parameters a triangle takes from it when it
   doesn't iterate them. With DrawCtl's mono bit, a red, green or blue (or its
   gradient, or specular's) goes to all three. */
static void
shadow_write(verite_core *c, int r, uint32_t value)
{
    static const uint8_t groups[6][3] = {
        { 132, 134, 135 }, { 136, 138, 139 }, { 148, 150, 151 },
        { 152, 154, 155 }, { 164, 166, 167 }, { 168, 170, 171 }
    };
    bool mono = (c->pe.drawctl & 0x4000) != 0;

    te_wait(c);
    c->shadow[r - 128] = value;
    if (mono) {
        for (int g = 0; g < 6; g++) {
            if ((r == groups[g][0]) || (r == groups[g][1]) || (r == groups[g][2])) {
                for (int k = 0; k < 3; k++)
                    c->shadow[groups[g][k] - 128] = value;
            }
        }
    }
    switch (r) {
        case 130:
            pe_set(&c->pe, P_Z, value);
            break;
        case 132:
            pe_set(&c->pe, mono ? P_I : P_R, value);
            break;
        case 133:
            pe_set(&c->pe, P_A, value);
            break;
        case 134:
            pe_set(&c->pe, mono ? P_I : P_G, value);
            break;
        case 135:
            pe_set(&c->pe, mono ? P_I : P_B, value);
            break;
        case 137:
            pe_set(&c->pe, P_F, value);
            break;
        case 140:
            pe_set(&c->pe, P_U, value);
            break;
        case 141:
            pe_set(&c->pe, P_V, value);
            break;
        default:
            break;
    }
}

static inline void
dst(verite_core *c, uint8_t field, uint32_t value)
{
    int r = resolve(c, field);
    if (r >= 64) {
        c->reg[r] = value;
        if ((r >= 128) && (r < 176) && v2000_mode(c))
            shadow_write(c, r, value);
    } else
        special_write(c, r, value);
}

static inline void
dst_pair(verite_core *c, uint8_t field, uint32_t even, uint32_t odd)
{
    dst(c, field & ~1, even);
    dst(c, field | 1, odd);
}

/* The seed ROM's word for the 12-bit fraction m (index 1000h + m): the
   estimate and correction tables of US 6,240,338 B1, built the way 86Box PR
   9296 found to match all 4,096 words of a V2200 rev 06 capture (RUN0017,
   doc/hardware/rendition/SEED_ROM_PATENT.md upstream): with
   r[m] = floor(2^26 / (4096 + m + 1)), the estimate for the top 8 bits is the
   least r over its 16 fractions, the correction for the top and bottom 4 bits
   the least r - estimate over the middle 4, and Seed = (estimate + correction)
   << 17. Upstream also found the V1000's TRALU results to match it. */
static uint32_t
seed_rom(uint32_t m)
{
    static uint16_t est[256];
    static uint8_t  corr[256];
    static int      built = 0;

    if (!built) {
        for (int a = 0; a < 256; a++) {
            uint32_t lo = 0xFFFFFFFF;

            for (int k = 0; k < 16; k++)
                lo = MIN(lo, (1u << 26) / (4096u + (uint32_t) (a * 16 + k) + 1u));
            est[a] = (uint16_t) lo;
        }
        for (int i = 0; i < 256; i++) {
            uint32_t lo = 0xFFFFFFFF;

            for (int mid = 0; mid < 16; mid++) {
                uint32_t f = ((uint32_t) (i >> 4) << 8) | ((uint32_t) mid << 4) | (uint32_t) (i & 15);

                lo = MIN(lo, (1u << 26) / (4096u + f + 1u) - est[(i & 0xF0) | mid]);
            }
            corr[i] = (uint8_t) lo;
        }
        built = 1;
    }
    m &= 0xFFF;
    return ((uint32_t) est[m >> 4] + corr[((m >> 4) & 0xF0) | (m & 15)]) << 17;
}

/* The seed ROM on x: Scale is the place of its top bit, plus 1;
   Seed the ROM word at the 13-bit index of x normalised to bit 31 (a
   reciprocal good to about 15 bits, not the exact one). Zero reads index
   1000h with Scale 0 on the V2x00 (RUN0017); the V1000 keeps the earlier
   all-ones seed and index 0 there (Seg reads index 0 on it, per upstream). */
static void
seed_op(verite_core *c, uint32_t x)
{
    c->scale = 32 - clz32(x);
    if (!x) {
        c->seed       = c->v2x00 ? seed_rom(0) : 0xFFFFFFFF;
        c->seed_index = c->v2x00 ? 0x1000 : 0;
        return;
    }
    c->seed_index = (x << clz32(x)) >> 19;
    c->seed       = seed_rom(c->seed_index);
}

/* ---- Memory ---- */

static uint32_t
rom_word(const verite_core *c, uint32_t a)
{
    size_t o;

    if (!c->rom_len)
        return 0xFFFFFFFF;
    o = (size_t) a & (c->rom_len - 1) & ~(size_t) 3;
    return ((uint32_t) c->rom[o] << 24) | ((uint32_t) c->rom[o + 1] << 16) | ((uint32_t) c->rom[o + 2] << 8) | c->rom[o + 3];
}

/* The instruction word at a. */
static inline uint32_t
fetch(const verite_core *c, uint32_t a, const vram_t *m)
{
    return (a < 0x01000000) ? mem_read32(m, a) : rom_word(c, a);
}

/* Whether a is a control register's address rather than the ROM's. */
static inline bool
is_control(uint32_t a)
{
    return (a >= CONTROL) && (a < CONTROL_END);
}

static void loader_begin(verite_core *c);

static uint32_t
control_value(verite_core *c, uint32_t a, uint8_t len, board_t *board)
{
    if ((a >= BOARD_REGS) && (a < PE_STATE)) {
        uint8_t io = (uint8_t) (0x80 + ((a - BOARD_REGS) >> 3));
        if ((io >= 0xB0) && (io < 0xC0))
            len = 1;
        c->polls++;
        return board_ext_read(board, io, len);
    }
    if (a >= PE_STATE)
        return pe_state(&c->pe, (uint8_t) ((a - PE_STATE) >> 3));
    return 0;
}

/* A control register read: the board's registers (bytes where they are the
   RAMDAC's) and the pixel engine's state. */
static uint32_t
control_read(verite_core *c, uint32_t a, uint8_t len, board_t *board)
{
    uint32_t value = control_value(c, a, len, board);

    if (c->ctl_left) {
        c->ctl_left--;
        note(c, "[VERITE] RISC at %08X reads %08X: %08X", c->pc, a, value);
    }
    return value;
}

static void
control_write(verite_core *c, uint32_t a, uint32_t value, uint32_t size, board_t *board)
{
    uint8_t io;

    if (c->ctl_left) {
        c->ctl_left--;
        note(c, "[VERITE] RISC at %08X writes %08X: %08X", c->pc, a, value);
    }
    if (((a & ~7u) == LOADER_PORT) && !c->v2x00) {
        loader_begin(c);
        return;
    }
    if (c->v2x00 && ((a & ~7u) == 0xFFE00700u)) {
        /* The V2x00's sub-vendor ID (FFE00700h), for configuration space's
           2Ch, which the BIOS's RISC code writes at reset, and FFE00704h's
           66 MHz bit (bit 0: configuration space's status says 66 MHz). The
           board takes them as its registers E0h and E4h. */
        board_ext_write(board, (a & 4) ? 0xE4 : 0xE0, value, 4);
        return;
    }
    if ((a < BOARD_REGS) || (a >= PE_STATE))
        return;
    io = (uint8_t) (0x80 + ((a - BOARD_REGS) >> 3));
    if (io <= 0x8F) {
        /* The microcode's stores to the CRTC's timing and control have no
           effect on the V1000: Creative's CGL microcode starts with them, and
           the display stays as the host set it up. */
    } else if ((io == 0xB1) && (size == 4)) {
        /* A word to the palette's data is a whole RGB triple. */
        board_ext_write(board, io, (value >> 16) & 0xFF, 1);
        board_ext_write(board, io, (value >> 8) & 0xFF, 1);
        board_ext_write(board, io, value & 0xFF, 1);
    } else if ((io >= 0xB0) && (io <= 0xBF))
        board_ext_write(board, io, value & 0xFF, 1);
    else
        board_ext_write(board, io, value, 4);
}

static uint32_t
load32(verite_core *c, uint32_t a, const vram_t *m, board_t *board)
{
    if (a < 0x01000000)
        return mem_read32(m, a);
    if (is_control(a))
        return control_read(c, a & ~3u, 4, board);
    if (a >= 0xFF000000)
        return rom_word(c, a);
    return 0;
}

static uint32_t
load16(verite_core *c, uint32_t a, const vram_t *m, board_t *board)
{
    if (a < 0x01000000)
        return mem_read16(m, a);
    return (load32(c, a & ~3u, m, board) >> (16 - (a & 2) * 8)) & 0xFFFF;
}

static uint32_t
load8(verite_core *c, uint32_t a, const vram_t *m, board_t *board)
{
    if (a < 0x01000000)
        return mem_read8(m, a);
    if (is_control(a) && ((a & ~7u) >= BOARD_REGS) && ((a & ~7u) < PE_STATE)) {
        /* The RAMDAC's registers are bytes. */
        return control_read(c, a & ~7u, 1, board) & 0xFF;
    }
    return (load32(c, a & ~3u, m, board) >> (24 - (a & 3) * 8)) & 0xFF;
}

static void
store(verite_core *c, uint32_t a, uint32_t value, uint32_t size, vram_t *m, board_t *board)
{
    if (a < 0x01000000) {
        mem_write(m, a, (size == 1) ? 1 : ((size == 2) ? 2 : 4), value);
        c->drew = true;
    } else if (is_control(a))
        control_write(c, a, value, size, board);
}

/* ---- The microcode loader ---- */

/* The ROM's stub stored to the loader port: the FIFO is the loader's from now
   on, and the RISC waits. */
static void
loader_begin(verite_core *c)
{
    loader_reset(&c->loader);
    c->loader.active = true;
    note(c, "[VERITE] Microcode loader started by the RISC at %08X", c->pc);
}

/* The loader takes the words in the input FIFO. */
static void
loader_pump(verite_core *c, vram_t *m)
{
    loader_t *l = &c->loader;
    uint32_t  word;

    while (l->active) {
        if (!pop_input(c, &word))
            return;
        switch (l->expect) {
            case EXPECT_ADDRESS:
                l->address = word;
                l->expect  = EXPECT_LENGTH;
                break;
            case EXPECT_LENGTH:
                if (!word) {
                    l->expect = EXPECT_ADDRESS;
                    if (!l->address) {
                        /* The end: the microcode starts. */
                        uint32_t start = l->has_start ? l->start : 0;
                        l->active      = false;
                        c->pc          = start;
                        c->npc         = risc_next(start);
                        c->halted      = false;
                        note(c, "[VERITE] Microcode loaded; it starts at %08X", start);
                    }
                    break;
                }
                l->left = word;
                if (!l->has_start) {
                    l->has_start = true;
                    l->start     = l->address;
                }
                l->nwords = 0;
                l->expect = EXPECT_WORDS;
                break;
            default:
                if (l->nwords == l->words_cap) {
                    size_t    cap = l->words_cap ? (l->words_cap * 2) : 1024;
                    uint32_t *w   = realloc(l->words, cap * sizeof(uint32_t));
                    if (!w)
                        return;
                    l->words     = w;
                    l->words_cap = cap;
                }
                l->words[l->nwords++] = word;
                l->left--;
                if (!l->left) {
                    l->expect = EXPECT_ADDRESS;
                    loader_unkey(l, l->words, l->nwords);
                    for (size_t k = 0; k < l->nwords; k++)
                        mem_write32(m, l->address + 4 * (uint32_t) k, l->words[k]);
                    c->drew = true;
                    note(c, "[VERITE] Microcode: %u words at %08X", (unsigned) l->nwords, l->address);
                    l->nwords = 0;
                }
                break;
        }
    }
}

/* ======================================================================== */
/* The pixel engine's registers and draws, as the RISC drives them          */
/* ======================================================================== */

static inline void
srmask(uint32_t *reg, uint32_t value, uint32_t mask)
{
    *reg = (*reg & ~mask) | (value & mask);
}

/* spr: the pixel engine register or register field `index` set to `value`
   (table 4); fields keep their bit positions. */
static void
spr(verite_core *c, uint32_t index, uint32_t value, const vram_t *m)
{
    static const uint8_t src_bits[6] = { 7, 9, 10, 11, 12, 13 };
    pixel_engine_t      *pe          = &c->pe;

    switch (index) {
        case 0:
            pe->src_base = value;
            break;
        case 1:
            pe->src_mode = value;
            break;
        case 2:
            pe->src_mask = value;
            break;
        case 3:
            pe->stride = value;
            break;
        case 4:
            pe->dst_base = value;
            break;
        case 5:
            pe->dst_mode = value;
            break;
        case 6:
            pe->dst_fmt = value;
            break;
        case 7:
            pe->pmask = value;
            break;
        case 8:
            pe->pattern    = value;
            pe->pat_offset = 0;
            break;
        case 10: {
            uint32_t word = 0;
            for (uint32_t k = 0; k < 4; k++)
                word = (word << 8) | mem_read8(m, value + k);
            pe->pattern    = word;
            pe->pat_offset = 0;
            break;
        }
        case 12:
            pe->pat_mode = value;
            break;
        case 13:
            pe->pat_offset = value & 31;
            break;
        case 14:
            pe->scissor_x = value;
            break;
        case 15:
            pe->scissor_y = value;
            break;
        case 16:
            pe->z_base = value;
            break;
        case 17:
            pe->dither_offset = value;
            break;
        case 19:
            pe_set_fg(pe, value, true);
            break;
        case 20:
            pe->bg = value;
            break;
        case 21:
            pe->fog_color = value;
            break;
        case 22:
            pe->dst_color = value;
            break;
        case 23:
            pe->chroma_color = value;
            break;
        case 24:
            pe->yuv_contrast = value;
            break;
        case 26:
            pe->chroma_mask = value;
            break;
        case 27:
            pe_set_fg(pe, value, false);
            break;
        case 28:
            pe->pick_valid = (value & 0x10000) != 0;
            pe->pick_hit   = (value & 0x20000) != 0;
            break;
        case 29:
            pe->alpha_thres = value;
            break;
        case 30:
            pe->spec_color = value;
            break;
        case 31:
            break;
        case 32 ... 39:
            pe->tex4pal[index - 32] = value;
            break;
        case 48:
            srmask(&pe->src_mode, value, 0xF);
            break;
        case 49:
            srmask(&pe->src_mode, value, 0x70);
            break;
        case 50 ... 55:
            srmask(&pe->src_mode, value, 1u << src_bits[index - 50]);
            break;
        case 61:
            srmask(&pe->src_mode, value, SRC_CHROMA_BLACK_YUV);
            break;
        case 62:
            /* Both clamp bits, 16:15, not U's alone: the Windows 98 Direct3D
               microcode sets a tiling texture with 62 = FFFF8000h, 63 = FFFF0000h,
               62 = 0, and Turok's tiled walls then drew with V clamped (streaks);
               Speedy3D (VQuake) writes 62 = 8000h, then 63 = 10000h, and needs
               both. Inferred: no V1000 document covers the field writes. */
            srmask(&pe->src_mode, value, SRC_U_CLAMP | SRC_V_CLAMP);
            break;
        case 63:
            srmask(&pe->src_mode, value, SRC_V_CLAMP);
            break;
        case 83:
            srmask(&pe->src_mode, value, 1u << 17);
            break;
        case 56:
            srmask(&pe->src_mask, value, 0x7FF);
            break;
        case 57:
            srmask(&pe->src_mask, value, 0x7FF0000);
            break;
        case 58 ... 60:
            srmask(&pe->stride, value, 0x7Fu << (8 * (index - 58)));
            break;
        case 64:
            srmask(&pe->dst_mode, value, 0xF);
            break;
        case 65:
            srmask(&pe->dst_mode, value, 0xF0);
            break;
        case 66:
            srmask(&pe->dst_mode, value, 0xF00);
            break;
        case 67:
            srmask(&pe->dst_mode, value, 0x7000);
            break;
        case 68:
            srmask(&pe->dst_mode, value, 1u << 16);
            break;
        case 69 ... 76:
            srmask(&pe->dst_mode, value, 1u << (index - 69 + 18));
            break;
        case 80:
            srmask(&pe->pat_mode, value, 0x1F);
            break;
        case 81:
            srmask(&pe->pat_mode, value, 1u << 16);
            break;
        case 82:
            srmask(&pe->pat_mode, value, 1u << 17);
            break;
        default:
            note(c, "[VERITE] spr %u = %08X: no such pixel engine register", index, value);
            break;
    }
}

/* The RISC waits for the Triangle Engine to finish (a write to a
   shadowed register, DrawCtl, another tri, a draw or a fill while it runs). */
static inline void
te_wait(verite_core *c)
{
    c->stall += c->te_busy;
    c->te_busy = 0;
}

/* An instruction's clocks: its own and its stalls, added to `used` (and the
   timer); the Triangle Engine runs meanwhile, and a tri just launched starts
   on its 4 + 1 a scan line + 1 a pixel clocks. */
static inline void
engine_clocks(verite_core *c, uint64_t *used)
{
    uint64_t cost = 1 + c->stall;

    if (!c->timing) {
        c->stall = c->te_busy = c->te_launch = 0;
        return;
    }
    c->stall = 0;
    *used += cost - 1;
    c->timer += (uint32_t) (cost - 1);
    c->te_busy = (c->te_busy > cost) ? (c->te_busy - cost) : 0;
    if (c->te_launch) {
        c->te_busy += c->te_launch;
        c->te_launch = 0;
    }
}

/* A register pair the parameterized draws read: field + offset. */
static inline uint32_t
draw_reg(verite_core *c, uint8_t field, uint8_t offset)
{
    return src(c, (uint8_t) (field + offset));
}

static inline void
set_draw_reg(verite_core *c, uint8_t field, uint8_t offset, uint32_t value)
{
    dst(c, (uint8_t) (field + offset), value);
}

/* A parallel draw's pixel: the foreground (or the pattern's background) or the
   source pixel, combined with the destination by the ALU mode under the plane
   mask. */
static void
pixel_parallel(verite_core *c, int32_t x, int32_t y, int32_t sx_in, int32_t sy_in, vram_t *m)
{
    pixel_engine_t *pe = &c->pe;
    int             bit = pe_pattern_bit(pe);
    bool            background;
    uint32_t        bytes, at, mask, source, code, pmask, old, out;

    if ((bit == 0) && !pe_pattern_opaque(pe))
        return;
    background = (bit >= 0) ? !bit : false;
    if (!pe_inside(pe, x, y))
        return;
    bytes = pe_dst_bytes(pe);
    at    = pe_dst_at(pe, x, y);
    mask  = (bytes == 4) ? 0xFFFFFFFF : ((1u << (8 * bytes)) - 1);
    if ((((pe->src_mode >> 4) & 7) == 0) || background) {
        /* The colour word holds a pixel for each place in a word, the first in
           its high bits. */
        uint32_t word  = background ? pe->bg : pe->fg;
        uint32_t shift = 8 * (4 - bytes - (at & 3 & ~(bytes - 1)));
        source         = (word >> shift) & mask;
    } else {
        uint32_t fmt = pe_src_fmt(pe);
        uint32_t n   = fmt_bytes(fmt);
        uint32_t sx, sy, row, raw;
        if (!n)
            n = 1;
        sx  = (uint32_t) (sx_in & (int32_t) pe->u_mask);
        sy  = (uint32_t) (sy_in & (int32_t) pe->v_mask);
        row = pe->src_base + line_bytes(pe->stride) * sy;
        raw = mem_read(m, row + sx * n, n);
        if (pe_keyed(pe, raw, n))
            return;
        source = raw;
    }
    code  = pe->dst_mode & 0xF;
    pmask = pe->pmask & mask;
    old   = (rop_reads(code) || (pmask != mask)) ? mem_read(m, at, bytes) : 0;
    out   = (rop(code, source, old) & pmask) | (old & ~pmask);
    mem_write(m, at, bytes, out & mask);
    pe->pick_hit = true;
    c->drew      = true;
}

/* The parallel draws (table 2.8): from XShadow in XDir along line Y, with the
   source walked a pixel per pixel from U, V. drawp draws to the end of the
   destination's word, rdrawp all of Cnt; the resetting ones take Y from S2 and
   leave Cnt and XShadow as they found them. */
static void
draw_parallel(verite_core *c, uint8_t op, uint8_t d, uint8_t s2, uint8_t s1, vram_t *m)
{
    pixel_engine_t *pe = &c->pe;
    uint32_t        e2 = draw_reg(c, s2 & ~1, 0), o2 = draw_reg(c, s2 & ~1, 1);
    uint32_t        e1 = draw_reg(c, s1 & ~1, 0), o1 = draw_reg(c, s1 & ~1, 1);
    bool            resetting = (op & 4) != 0;
    bool            repeated  = (op & 1) != 0;
    uint32_t        cnt, cnt0, n;
    int32_t         x0;
    uint32_t        step;

    if (resetting)
        pe->y = (int32_t) o2;
    else
        pe_set(pe, P_U, o2);
    cnt  = pe->cnt & 0xFFFF;
    x0   = pe->x_shadow;
    cnt0 = cnt;
    step = pe->x_dir ? 0xFFFF0000u : 0x10000u;
    if (repeated || resetting)
        n = cnt;
    else {
        /* To the end of the destination's word. */
        uint32_t at    = pe_dst_at(pe, pe->x_shadow >> 16, pe->y >> 16);
        uint32_t bytes = pe_dst_bytes(pe);
        uint32_t left  = pe->x_dir ? ((at & 3) / bytes + 1) : ((4 - (at & 3)) / bytes);
        n              = (left < cnt) ? left : cnt;
    }
    te_wait(c);
    if (n) {
        /* 4 / sizeof(pixel) pixels a clock; the RISC waits. */
        uint64_t per = 4 / pe_dst_bytes(pe);
        c->stall += (n + per - 1) / per;
    }
    for (uint32_t i = 0; i < n; i++) {
        int32_t x = pe->x_shadow >> 16, y = pe->y >> 16;
        int32_t sx = pe->u >> 16, sy = pe->v >> 16;
        pixel_parallel(c, x, y, sx, sy, m);
        pe->x_shadow = (int32_t) ((uint32_t) pe->x_shadow + step);
        pe->u        = (int32_t) ((uint32_t) pe->u + step);
    }
    pe->cnt = cnt - n;
    if (resetting) {
        pe->x_shadow = x0;
        pe->cnt      = cnt0;
    }
    if (resetting || (!repeated && cnt)) {
        set_draw_reg(c, d & ~1, 0, e2 + e1);
        set_draw_reg(c, d & ~1, 1, o2 + o1);
    }
}

/* A parameterized draw's pixel: the colour or the texture through the source
   function, the alpha test, fog, the Z test, blending or YUV conversion,
   dithering, and the ALU mode under the plane mask. */
static void
pixel_full(verite_core *c, int32_t x, int32_t y, bool perspective, vram_t *m)
{
    pixel_engine_t *pe  = &c->pe;
    int             bit = pe_pattern_bit(pe);
    bool            background;
    int32_t         col[4];
    uint32_t        func, z_mode, z_at, z, fmt, bytes, at, mask, code, pmask, old, dither, nw, out;
    bool            pass, blending, read_disabled, bgr;

    if ((bit == 0) && !pe_pattern_opaque(pe))
        return;
    background = (bit >= 0) ? !bit : false;
    if (!pe_inside(pe, x, y) || (pe->z_ovf && (pe->src_mode & SRC_Z_SCISSOR)))
        return;
    if (background)
        argb(pe->bg, col);
    else {
        col[0] = sat(pe->r);
        col[1] = sat(pe->g);
        col[2] = sat(pe->b);
        col[3] = sat(pe->a);
    }
    func = (pe->src_mode >> 4) & 7;
    if (func) {
        int64_t u, v;
        int32_t t[4];
        if (perspective && pe->q) {
            int64_t q = (int64_t) pe->q;
            u         = ((int64_t) pe->u * (1ll << 24)) / q;
            v         = ((int64_t) pe->v * (1ll << 24)) / q;
        } else {
            u = pe->u;
            v = pe->v;
        }
        pe_sample(pe, (int32_t) u, (int32_t) v, m, t);
        if (func == 2) {
            for (int k = 0; k < 3; k++)
                col[k] = (col[k] * (255 - t[3]) + t[k] * t[3] + 127) / 255;
        } else if (func == 3) {
            for (int k = 0; k < 4; k++)
                col[k] = (col[k] * t[k] + 127) / 255;
        } else
            memcpy(col, t, sizeof(col));
    }
    if (pe->spec_on) {
        for (int k = 0; k < 3; k++)
            col[k] = (col[k] + pe->spec[k] > 255) ? 255 : (col[k] + pe->spec[k]);
    }
    if ((pe->dst_mode & DST_TRANSP_REJECT) && (col[3] <= (int32_t) (pe->alpha_thres & 0xFF)))
        return;
    if (pe->dst_mode & DST_FOG) {
        int32_t f = sat(pe->f), fog[4];
        argb(pe->fog_color, fog);
        /* The V2x00 rounds f x Src + (255 - f) x Fog over 255 to the nearest;
           the V1000 blends in eighths of a byte,
           (f x Src + (256 - f) x Fog + 128) >> 8 (RELDIAG5 PET106 and PETEST9,
           86Box PR 9296). */
        for (int k = 0; k < 3; k++) {
            if (c->v2x00)
                col[k] = (clamp_i32(col[k], 0, 255) * f + fog[k] * (255 - f) + 127) / 255;
            else
                col[k] = (clamp_i32(col[k], 0, 255) * f + fog[k] * (256 - f) + 128) >> 8;
        }
    }
    z_mode = (pe->dst_mode >> 12) & 7;
    z_at   = pe->z_base + line_bytes(pe->stride >> 16) * (uint32_t) y + (uint32_t) x * 2;
    z      = (uint32_t) (pe->z >> 11) & 0xFFFF;
    if (z_mode == 0)
        pass = true;
    else if (z_mode == 7)
        pass = false;
    else {
        uint32_t zo = mem_read16(m, z_at);
        switch (z_mode) {
            case 1:
                pass = z < zo;
                break;
            case 2:
                pass = z == zo;
                break;
            case 3:
                pass = z <= zo;
                break;
            case 4:
                pass = z > zo;
                break;
            case 5:
                pass = z != zo;
                break;
            default:
                pass = z >= zo;
                break;
        }
    }
    if (!pass)
        return;
    fmt           = pe->dst_fmt & 0xF;
    bytes         = pe_dst_bytes(pe);
    at            = pe_dst_at(pe, x, y);
    mask          = (bytes == 4) ? 0xFFFFFFFF : ((1u << (8 * bytes)) - 1);
    code          = pe->dst_mode & 0xF;
    pmask         = pe->pmask & mask;
    blending      = (pe->dst_mode & DST_BLEND) != 0;
    read_disabled = (pe->dst_mode & DST_READ_DISABLE) != 0;
    bgr           = (pe->dst_mode & DST_BGR) != 0;
    old           = ((blending || rop_reads(code) || (pmask != mask)) && !read_disabled) ? mem_read(m, at, bytes) : 0;
    if (blending) {
        int32_t dc[4];
        if (read_disabled)
            argb(pe->dst_color, dc);
        else
            decode(fmt, old, bgr, (pe->dst_mode & DST_NO_PAD) != 0, dc);
        pe_blend(pe, col, dc);
    } else if (pe->dst_mode & DST_YUV2RGB)
        pe_yuv_to_rgb(pe, col, !c->v2x00);
    if (pe->dst_mode & DST_DITHER) {
        uint32_t ox = pe->dither_offset & 3, oy = (pe->dither_offset >> 4) & 3;
        dither      = dither_matrix[((uint32_t) y + oy) & 3][((uint32_t) x + ox) & 3];
    } else
        dither = 0;
    nw  = encode(fmt, col, dither, bgr);
    out = (rop(code, nw, old) & pmask) | (old & ~pmask);
    mem_write(m, at, bytes, out & mask);
    if (pe->dst_mode & DST_ZBUF_WRITE)
        mem_write16(m, z_at, z);
    pe->pick_hit = true;
    c->drew      = true;
}

/* The parameterized draws (table 2.9a): the parameters DrawCtl names for each
   pair, from the register groups at S2 (values) and S1 (deltas). draw1-5 draw
   one pixel and add the deltas into D; rdraw1-5 draw Cnt pixels, iterating, and
   leave Cnt at 0. */
static void
draw_param(verite_core *c, uint8_t op, uint8_t d, uint8_t s2, uint8_t s1, vram_t *m)
{
    pixel_engine_t *pe   = &c->pe;
    uint32_t        ctl  = pe->drawctl;
    int             pairs, count, align;
    uint32_t        v2;
    pair_t          p2, p3, p4;
    uint8_t         params[10];
    uint32_t        values[10] = { 0 }, deltas[10] = { 0 };
    int16_t         cnt;
    bool            perspective = false, explicit_x = false, shadow;
    uint32_t        step;
    int             n;

    switch (op & 0xFE) {
        case 0xF0:
            pairs = 1;
            break;
        case 0xF2:
            pairs = 2;
            break;
        case 0xF8:
            pairs = 3;
            break;
        case 0xFA:
            pairs = 4;
            break;
        default:
            pairs = 5;
            break;
    }
    shadow    = pair1[ctl & 15].shadow;
    params[0] = pair1[ctl & 15].e;
    params[1] = pair1[ctl & 15].o;
    v2        = (ctl >> 4) & 31;
    p2        = (v2 < 8) ? pair3[v2] : pair2[v2 - 8];
    p3        = pair3[(ctl >> 9) & 15];
    p4        = pair3[(ctl >> 13) & 7];
    params[2] = p2.e;
    params[3] = p2.o;
    params[4] = p3.e;
    params[5] = p3.o;
    params[6] = p4.e;
    params[7] = p4.o;
    params[8] = P_G;
    params[9] = P_B;
    count     = pairs * 2;
    /* The register groups are aligned to the next power of two of the count. */
    align = (count <= 2) ? 2 : ((count <= 4) ? 4 : ((count <= 8) ? 8 : 16));
    d &= (uint8_t) ~(align - 1);
    s2 &= (uint8_t) ~(align - 1);
    s1 &= (uint8_t) ~(align - 1);
    /* All the values before the deltas: a group at the FIFO pops it. */
    for (int k = 0; k < count; k++)
        values[k] = draw_reg(c, s2, (uint8_t) k);
    for (int k = 0; k < count; k++)
        deltas[k] = draw_reg(c, s1, (uint8_t) k);
    cnt = (int16_t) (uint16_t) pe->cnt;
    if (cnt <= 0)
        return;
    for (int k = 0; k < count; k++) {
        perspective |= (params[k] == P_Q);
        explicit_x |= (params[k] == P_X);
    }
    step = pe->x_dir ? 0xFFFF0000u : 0x10000u;
    n    = (op & 1) ? cnt : 1;
    /* A draw takes 3 clocks, an rdraw 2 + 2 x pairs + 1 a pixel, and the RISC
       waits for it. */
    te_wait(c);
    c->stall += (op & 1) ? (uint64_t) (1 + 2 * pairs + n) : 2;
    for (int i = 0; i < n; i++) {
        uint32_t next_q = pe->q;
        int32_t  x, y;
        for (int k = 0; k < count; k++) {
            if (params[k] == P_Q)
                next_q = values[k];
            else
                pe_set(pe, params[k], values[k]);
        }
        x = (!explicit_x && shadow) ? (pe->x_shadow >> 16) : (pe->x >> 16);
        y = pe->y >> 16;
        pixel_full(c, x, y, perspective, m);
        pe->q = next_q;
        if (!explicit_x && shadow)
            pe->x_shadow = (int32_t) ((uint32_t) pe->x_shadow + step);
        if ((op & 1) && ((i + 1) < n)) {
            for (int k = 0; k < count; k++)
                values[k] += deltas[k];
        }
    }
    if (op & 1) {
        pe->cnt = 0;
        /* The V1000 leaves D = S2 + Cnt x S1 after an rdraw, from the operands
           as they were before it (RELDIAG5 PETEST13 and others, 86Box PR
           9296); the V2x00 leaves D alone. */
        if (!c->v2x00) {
            for (int k = 0; k < count; k++)
                set_draw_reg(c, d, (uint8_t) k, values[k] + deltas[k]);
        }
    } else {
        pe->cnt = (uint32_t) (uint16_t) (cnt - 1);
        for (int k = 0; k < count; k++)
            set_draw_reg(c, d, (uint8_t) k, values[k] + deltas[k]);
    }
}

/* ======================================================================== */
/* The V2x00's Triangle Engine and Fill Engine                              */
/*                                                                          */
/* Both run whole within their instruction, as the draws do, except a fill  */
/* fed by the input FIFO, which goes on as the host's words come and stalls */
/* the RISC meanwhile.                                                      */
/* ======================================================================== */

/* A 16.16 value rounded up to a whole number (still 16.16). */
static inline int64_t
ceil16(int64_t v)
{
    return (v + 0xFFFF) & ~(int64_t) 0xFFFF;
}

/* A parameter the Triangle Engine iterates: its start, d/dx and d/dy registers
   (table 2.10d), DrawCtl's enable (table 2.10c), whether the engine corrects it
   for the sub-pixel steps to the first scan line and pixel (Z, Q, U, V), and
   what it is to the pixel engine (-1 to -3: specular red, green, blue). */
static const struct {
    uint8_t  start, ddx, ddy;
    uint16_t enable;
    bool     subpixel;
    int8_t   param;
} tri_params[12] = {
    { 130, 146, 162, 0x010, true, P_Z },
    { 131, 147, 163, 0x020, true, P_Q },
    { 140, 156, 172, 0x040, true, P_U },
    { 141, 157, 173, 0x080, true, P_V },
    { 132, 148, 164, 0x100, false, P_R },
    { 134, 150, 166, 0x100, false, P_G },
    { 135, 151, 167, 0x100, false, P_B },
    { 133, 149, 165, 0x200, false, P_A },
    { 137, 153, 169, 0x800, false, P_F },
    { 136, 152, 168, 0x400, false, -1 },
    { 138, 154, 170, 0x400, false, -2 },
    { 139, 155, 171, 0x400, false, -3 },
};

static inline int64_t
tri_reg(const verite_core *c, int r)
{
    return (int32_t) c->shadow[r - 128];
}

/* The iterated parameters' values written to the pixel engine. */
static void
tri_set(verite_core *c, const bool on[12], const int64_t value[12])
{
    pixel_engine_t *pe = &c->pe;

    /* Beige: the iterators set directly, as pe_set() would but for FGColor,
       which tri_draw() puts back afterwards anyway (a pixel's colour comes
       from the iterators): this runs for every pixel. */
    for (int k = 0; k < 12; k++) {
        int32_t v;
        if (!on[k])
            continue;
        v = (int32_t) value[k];
        switch (tri_params[k].param) {
            case P_Q:
                pe->q = (uint32_t) v;
                break;
            case P_R:
                pe->r = v;
                break;
            case P_G:
                pe->g = v;
                break;
            case P_B:
                pe->b = v;
                break;
            case P_A:
                pe->a = v;
                break;
            case P_F:
                pe->f = v;
                break;
            case P_Z:
            case P_U:
            case P_V:
                pe_set(pe, tri_params[k].param, (uint32_t) v);
                break;
            default:
                pe->spec[-tri_params[k].param - 1] = sat(v);
                break;
        }
    }
}

/* One span of a primitive: from the long edge `xl` towards the other edge
   `xs` (both 16.16), the parameters starting at `edge` on the long edge.
   Pixels are drawn at whole coordinates from the left edge (included) to the
   right one (not): from the long edge on the left, the first is the next pixel
   centre; on the right, the one before it. */
static void
tri_span(verite_core *c, int64_t xl, int64_t xs, int32_t line, bool span_dec, bool swap, bool persp,
         const bool on[12], const int64_t edge[12], vram_t *m)
{
    int64_t first, xspc, count, value[12] = { 0 };
    int     dir;

    if (!span_dec) {
        first = ceil16(xl);
        xspc  = first - xl;
        count = (ceil16(xs) - first) >> 16;
        dir   = 1;
    } else {
        first = ceil16(xl) - 0x10000;
        xspc  = xl - first;
        count = ((first - ceil16(xs)) >> 16) + 1;
        dir   = -1;
    }
    if (count <= 0)
        return;
    if (count > 2048)
        count = 2048;
    for (int k = 0; k < 12; k++) {
        if (on[k])
            value[k] = edge[k] + (tri_params[k].subpixel ? ((xspc * tri_reg(c, tri_params[k].ddx)) >> 16) : 0);
    }
    c->te_launch += (uint64_t) count;
    for (int64_t j = 0; j < count; j++) {
        int32_t a = (int32_t) (first >> 16) + dir * (int32_t) j;
        tri_set(c, on, value);
        if (swap)
            pixel_full(c, line, a, persp, m);
        else
            pixel_full(c, a, line, persp, m);
        for (int k = 0; k < 12; k++) {
            if (on[k])
                value[k] += tri_reg(c, tri_params[k].ddx);
        }
    }
}

/* tri: the primitive the shadowed registers describe. A triangle
   walks its long edge from (XTop, YTop) to YBot, one scan line at a time
   (upwards if dX's bit 0 is set), the other edge from XTop with dXTop/dy until
   YMid, then from XMid with dXBot/dy; spans run from the long edge, to the
   right unless dX's bit 31 is set. With swapxy (dX bit 5 or DrawCtl bit 12)
   X and Y are the screen's Y and X. Scan lines are drawn from YTop (included)
   to YBot (not), as pixels are across a span. A dot (type 3) is the pixel at
   (XTop, YTop); the other types (line, span, aaedge: no microcode in use was
   seen to draw them) are drawn as triangles. */
static void
tri_draw(verite_core *c, vram_t *m)
{
    pixel_engine_t *pe       = &c->pe;
    pixel_engine_t  saved    = *pe;
    uint32_t        ctl      = pe->drawctl, dx = c->shadow[160 - 128];
    bool            swap     = ((dx & 0x20) != 0) || ((ctl & 0x1000) != 0);
    bool            span_dec = (dx >> 31) != 0, walk_dec = (dx & 1) != 0;
    bool            persp    = (ctl & 0x20) != 0;
    int             type     = (dx >> 1) & 7;
    int64_t         xtop = tri_reg(c, 128), ytop = tri_reg(c, 129), xmid = tri_reg(c, 144), ymid = tri_reg(c, 145);
    int64_t         ybot = tri_reg(c, 161), dxl = tri_reg(c, 142), dxt = tri_reg(c, 158), dxb = tri_reg(c, 174);
    int64_t         yfirst, yspc, ysp2, n, n1, start[12], edge[12] = { 0 };
    bool            on[12];

    /* A tri waits for the one before; this one takes 4 + 1 a scan line + 1 a
       pixel clocks, the pixels counted by tri_span(). */
    te_wait(c);
    c->te_launch += 4;
    pe->spec_on = (pe->src_mode & (1u << 17)) != 0;
    pe->spec[0] = (int32_t) ((pe->spec_color >> 16) & 0xFF);
    pe->spec[1] = (int32_t) ((pe->spec_color >> 8) & 0xFF);
    pe->spec[2] = (int32_t) (pe->spec_color & 0xFF);
    for (int k = 0; k < 12; k++) {
        on[k]    = (ctl & tri_params[k].enable) != 0;
        start[k] = tri_reg(c, tri_params[k].start);
    }
    if (!(c->tri_types_seen & (1u << type))) {
        c->tri_types_seen |= 1u << type;
        pclog("[VERITE] first tri of type %d%s (dX %08X, DrawCtl %08X)\n", type,
              ((type != 0) && (type != 3)) ? ", drawn as a triangle" : "", dx, ctl);
    }
    if (type == 3) {
        c->te_launch += 2;
        tri_set(c, on, start);
        if (swap)
            pixel_full(c, (int32_t) (ytop >> 16), (int32_t) (xtop >> 16), persp, m);
        else
            pixel_full(c, (int32_t) (xtop >> 16), (int32_t) (ytop >> 16), persp, m);
        goto done;
    }
    if (!walk_dec) {
        yfirst = ceil16(ytop);
        yspc   = yfirst - ytop;
        n      = (ceil16(ybot) - yfirst) >> 16;
        n1     = (ceil16(ymid) - yfirst) >> 16;
    } else {
        yfirst = ceil16(ytop) - 0x10000;
        yspc   = ytop - yfirst;
        n      = ((yfirst - ceil16(ybot)) >> 16) + 1;
        n1     = ((yfirst - ceil16(ymid)) >> 16) + 1;
    }
    if (n > 2048)
        n = 2048;
    n1   = (n1 < 0) ? 0 : ((n1 > n) ? n : n1);
    ysp2 = walk_dec ? (ymid - (yfirst - (n1 << 16))) : ((yfirst + (n1 << 16)) - ymid);
    for (int64_t i = 0; i < n; i++) {
        int64_t steps = yspc + (i << 16);
        int64_t xl    = xtop + ((steps * dxl) >> 16);
        int64_t xs    = (i < n1) ? (xtop + ((steps * dxt) >> 16)) : (xmid + (((ysp2 + ((i - n1) << 16)) * dxb) >> 16));
        int32_t line  = (int32_t) (yfirst >> 16) + (walk_dec ? -(int32_t) i : (int32_t) i);
        for (int k = 0; k < 12; k++) {
            if (on[k])
                edge[k] = start[k] + (tri_params[k].subpixel ? ((yspc * tri_reg(c, tri_params[k].ddy)) >> 16) : 0)
                    + i * tri_reg(c, tri_params[k].ddy);
        }
        c->te_launch++;
        tri_span(c, xl, xs, line, span_dec, swap, persp, on, edge, m);
    }
done:
    /* The engine's iterators are its own: the pixel engine keeps what the RISC
       last set (but the pattern, and pick, move on). */
    saved.pat_offset = pe->pat_offset;
    saved.pick_hit   = pe->pick_hit;
    *pe              = saved;
    pe->spec_on      = false;
}

/* ---- The Fill Engine ---- */

/* The Fill Engine's pixel size from its format register (a0, b2:b0: 1, 2 or 4
   bytes; cbltf's 32 bpp may also be 3). */
static inline uint32_t
fill_bytes(uint32_t fmt)
{
    switch (fmt & 7) {
        case 1:
            return 1;
        case 2:
            return 2;
        default:
            return 4;
    }
}

static inline uint32_t
pixel_mask(uint32_t bytes)
{
    return (bytes == 4) ? 0xFFFFFFFF : ((1u << (8 * bytes)) - 1);
}

/* A pixel written by the Fill Engine through the write mask (SGRAM's per bit
   mask: the board reports SGRAM). */
/* The bytes of a fill's colour or mask word for the pixel at `at`: the word
   lines up with local memory's byte lanes, so a pixel takes the bytes of its
   lane, the lowest address the high bytes (a uniform colour is
   replicated across them). The Win9x Direct3D driver clears
   RGB565 in byte mode with two packed pixels, 84108410h (86Box PR 9296). */
static inline uint32_t
fill_lane(uint32_t word, uint32_t at, uint32_t bytes)
{
    return (bytes >= 4) ? word : (word >> (8 * (4 - bytes - (at & 3))));
}

static void
fill_pixel(verite_core *c, vram_t *m, uint32_t at, uint32_t bytes, uint32_t value, uint32_t wmask)
{
    uint32_t mask = pixel_mask(bytes);

    /* The write mask's bytes go by local memory lane, the pixel at a word's
       lowest address taking the high bytes (86Box PR 9296). */
    wmask = fill_lane(wmask, at, bytes) & mask;
    if (wmask != mask)
        value = (mem_read(m, at, bytes) & ~wmask) | (value & wmask);
    mem_write(m, at, bytes, value & mask);
    c->drew = true;
}

/* A colour brush's pixel `j` from a8-a15, the left pixel in the high bytes of
   a8. */
static uint32_t
brush_pixel(const verite_core *c, uint32_t j, uint32_t bytes)
{
    uint32_t o    = j * bytes;
    uint32_t word = c->reg[136 + ((o >> 2) & 7)];

    return (word >> (8 * (4 - bytes - (o & 3)))) & pixel_mask(bytes);
}

/* The FIFO-fed fill takes what words there are; done when its pixels are. */
static void
fill_pump(verite_core *c, vram_t *m)
{
    fill_t *f = &c->fill;

    while (f->active && f->left) {
        if (f->op == 0xEF) {
            /* cbltf: pixels of the destination's size, the first in the word's
               high bytes; with format bit 7, those matching the key are left. */
            uint32_t px;
            if (!f->word_left) {
                if (!pop_input(c, &f->word))
                    return;
                f->word_left = (int) (4 / f->bytes);
            }
            px      = (f->word >> (8 * (4 - f->bytes))) & pixel_mask(f->bytes);
            f->word = (f->bytes == 4) ? 0 : (f->word << (8 * f->bytes));
            f->word_left--;
            if (f->skip) {
                f->skip--;
                continue;
            }
            if (!(f->fmt & 0x80) || (px != (f->key & pixel_mask(f->bytes))))
                fill_pixel(c, m, f->addr, f->bytes, px, f->wmask);
        } else {
            /* mbltf, mbltfo: a bit a pixel, bit 31 first. */
            uint32_t bit;
            if (!f->word_left) {
                if (!pop_input(c, &f->word))
                    return;
                f->word_left = 32;
            }
            bit = f->word >> 31;
            f->word <<= 1;
            f->word_left--;
            if (f->skip) {
                f->skip--;
                continue;
            }
            if (bit)
                fill_pixel(c, m, f->addr, f->bytes, f->color, f->wmask);
            else if (f->op == 0xE7)
                fill_pixel(c, m, f->addr, f->bytes, f->bg, f->wmask);
        }
        f->addr += f->bytes;
        f->left--;
    }
    f->active = false;
}

/* The Fill Engine instructions (table 2.11a): one scan line from the address
   and length (pixels) in the S2 pair, with a0-a3 and a8-a15 as table 2.11b and
   2.11c have them; D gets the address plus S1, the next line's. */
static void
fill_op(verite_core *c, uint8_t op, uint8_t d, uint8_t s2, uint8_t s1, vram_t *m)
{
    const uint32_t *a = &c->reg[128];
    uint32_t        addr, len, delta, bytes, offset;

    /* The Triangle Engine and the Pixel Engine must be idle. */
    te_wait(c);
    src_pair(c, s2, &addr, &len);
    delta  = src(c, s1);
    bytes  = fill_bytes(a[0]);
    offset = a[3];
    len &= 0xFFFF;
    if (len > 4096)
        len = 4096;
    dst(c, d, addr + delta);
    addr &= ~(bytes - 1);
    switch (op) {
        case 0xE8:
            for (uint32_t i = 0; i < len; i++)
                fill_pixel(c, m, addr + i * bytes, bytes, fill_lane(a[2], addr + i * bytes, bytes), a[1]);
            break;
        case 0xE9:
            for (uint32_t i = 0; i < len; i++) {
                if ((a[8] >> (31 - ((i + offset) & 31))) & 1)
                    fill_pixel(c, m, addr + i * bytes, bytes, a[2], a[1]);
            }
            break;
        case 0xEA:
            for (uint32_t i = 0; i < len; i++) {
                uint32_t k = (i + offset) & 255;
                if ((a[8 + (k >> 5)] >> (31 - (k & 31))) & 1)
                    fill_pixel(c, m, addr + i * bytes, bytes, a[2], a[1]);
            }
            break;
        case 0xEC:
        case 0xED:
        case 0xEE: {
            uint32_t width = (op == 0xEC) ? 8 : ((op == 0xED) ? 16 : 32);
            for (uint32_t i = 0; i < len; i++)
                fill_pixel(c, m, addr + i * bytes, bytes, brush_pixel(c, (i + offset) % width, bytes), a[1]);
            break;
        }
        default:
            /* mbltfo, mbltf, cbltf: from the input FIFO. */
            c->fill.active    = len != 0;
            c->fill.op        = op;
            c->fill.addr      = addr;
            c->fill.left      = len;
            c->fill.bytes     = bytes;
            c->fill.fmt       = a[0];
            c->fill.wmask     = a[1];
            c->fill.color     = a[2];
            c->fill.key       = a[2];
            c->fill.bg        = a[8];
            c->fill.skip      = offset & 63;
            c->fill.word_left = 0;
            fill_pump(c, m);
            break;
    }
}

/* ======================================================================== */
/* Execution                                                                */
/* ======================================================================== */

static void
undefined_op(verite_core *c, uint8_t op, uint32_t ir, uint32_t at)
{
    if (!c->undefined_seen[op]) {
        c->undefined_seen[op] = true;
        note(c, "[VERITE] RISC instruction %08X at %08X isn't a %s's", ir, at, c->v2x00 ? "V2x00" : "V1000");
    }
}

static inline bool
is_fifo(const verite_core *c, uint8_t field)
{
    int r = resolve(c, field);
    return (r == R_SWFIFO) || (r == R_FIFO);
}

static inline bool
is_fifo_pair(const verite_core *c, uint8_t field)
{
    int r = resolve(c, field & ~1);
    return (r == R_SWFIFO) || (r == R_FIFO);
}

/* How many words the instruction `ir` pops from the input FIFO, and whether it
   writes the output FIFO, for the stalls. */
static int
fifo_use(const verite_core *c, uint32_t ir, bool *out)
{
    uint8_t op = (uint8_t) (ir >> 24), d = (uint8_t) (ir >> 16), s2 = (uint8_t) (ir >> 8), s1 = (uint8_t) ir;
    bool    d_fifo = resolve(c, d) == R_FIFO;

    *out = false;
    if ((op <= 0x0F) || ((op >= 0x40) && (op <= 0x4D))) {
        /* Immediates: S2 is the source. */
        *out = (op != 0x0E) && d_fifo;
        return is_fifo(c, s2);
    }
    if (op == 0x4F)
        return is_fifo(c, s2);
    if (((op >= 0x10) && (op <= 0x1F)) || ((op >= 0x50) && (op <= 0x5E))) {
        *out = (op != 0x1E) && d_fifo;
        return (op == 0x52) ? is_fifo(c, s1) : (is_fifo(c, s2) + is_fifo(c, s1));
    }
    if (op == 0x5F)
        return is_fifo(c, s2) + is_fifo(c, s1);
    if ((op >= 0x20) && (op <= 0x2F))
        return is_fifo_pair(c, s2) + is_fifo_pair(c, s1);
    if ((op >= 0x30) && (op <= 0x3F))
        return is_fifo_pair(c, s2) + is_fifo(c, s1);
    if (((op >= 0x60) && (op <= 0x65)) || (op == 0x6F) || ((op >= 0x70) && (op <= 0x75))) {
        *out = (op >= 0x6F) && d_fifo;
        return is_fifo(c, s1);
    }
    if ((op == 0x6B) || (op == 0x76) || (op == 0x77)) {
        *out = d_fifo;
        return 0;
    }
    if ((op >= 0x78) && (op <= 0x7F))
        return is_fifo(c, s1) + is_fifo(c, s2);
    if ((op >= 0xC0) && (op <= 0xC3))
        return is_fifo(c, s1);
    if ((op >= 0xD0) && (op <= 0xD7))
        return is_fifo(c, s2) + is_fifo(c, s1);
    if ((op >= 0xD8) && (op <= 0xDF))
        return is_fifo_pair(c, s2) + is_fifo_pair(c, s1);
    return 0;
}

/* The operations of table 2.3b. */
static void
alu_b(verite_core *c, uint8_t op, uint8_t d, uint8_t s2, uint8_t s1)
{
    uint32_t a = src(c, s2);
    uint32_t b = (op < 0x50) ? s1 : ((op == 0x52) ? 0 : src(c, s1));
    uint32_t v;

    switch (op) {
        case 0x40:
            v = a + (b << 16);
            break;
        case 0x41:
            v = a - (b << 16);
            break;
        case 0x42:
        case 0x53:
            seed_op(c, a);
            if (c->scale >= b) {
                uint32_t shift = c->scale - b;
                v              = (shift < 32) ? (c->seed >> shift) : 0;
            } else {
                uint32_t shift = b - c->scale;
                v              = (shift < 32) ? (c->seed << shift) : 0;
            }
            break;
        case 0x43:
            v = (b << 16) - a;
            break;
        case 0x44:
        case 0x54:
            v = rotr32(a, b & 31);
            break;
        case 0x45:
        case 0x55:
            v = a << (b & 31);
            break;
        case 0x46:
        case 0x56:
            v = (uint32_t) ((int32_t) a >> (b & 31));
            break;
        case 0x47:
        case 0x57:
            v = a >> (b & 31);
            break;
        case 0x48:
        case 0x58:
            v = (int32_t) a < (int32_t) b;
            break;
        case 0x49:
        case 0x59:
            v = a < b;
            break;
        case 0x4A:
        case 0x5A:
            v = a == b;
            break;
        case 0x4B:
            v = a + (b << 8);
            break;
        case 0x4C:
        case 0x5C:
            v = ((int32_t) a < (int32_t) b) ? a : b;
            break;
        case 0x4D:
        case 0x5D:
            v = ((int32_t) a > (int32_t) b) ? a : b;
            break;
        case 0x52: {
            /* abs takes S1 alone. */
            uint32_t s = src(c, s1);
            v          = ((int32_t) s < 0) ? (0u - s) : s;
            break;
        }
        case 0x5E:
            v = (a + b) & 0xFFFF0000;
            break;
        default:
            undefined_op(c, op, (uint32_t) op << 24, c->pc);
            return;
    }
    dst(c, d, v);
}

/* Sort S3, S2 and S1: the smallest's segment base into
   Seg0, the middle one's into Seg1, the largest's into Seg2, ties taking S1 as
   the smaller, then S2; four clip flags, set when all three are within 1 of
   each other. */
static void
sort_op(verite_core *c, uint8_t s3, uint8_t s2, uint8_t s1)
{
    struct {
        int32_t v;
        int     k;
        uint8_t f;
    } e[3], t;
    uint8_t  fields[3] = { s1, s2, s3 };
    uint32_t low, mid, high, flags;
    int64_t  min, max;

    for (int k = 0; k < 3; k++) {
        e[k].v = (int32_t) src(c, fields[k]);
        e[k].k = k;
        e[k].f = fields[k];
    }
    /* By value, then by position: stable for three entries. */
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 2 - i; j++) {
            if ((e[j].v > e[j + 1].v) || ((e[j].v == e[j + 1].v) && (e[j].k > e[j + 1].k))) {
                t        = e[j];
                e[j]     = e[j + 1];
                e[j + 1] = t;
            }
        }
    }
    low    = (uint32_t) (resolve(c, e[0].f) >> 4) & 7;
    mid    = (uint32_t) (resolve(c, e[1].f) >> 4) & 7;
    high   = (uint32_t) (resolve(c, e[2].f) >> 4) & 7;
    c->seg = (c->seg & ~0x777u) | low | (mid << 4) | (high << 8);
    min    = e[0].v;
    max    = e[2].v;
    flags  = ((max - 1) < min) ? 0x3C : 0;
    c->clip = ((c->clip << 4) & 0xFC) | flags;
}

/* A step's parameter to the pixel engine; X, U and V take their direction from
   the delta's sign, Q goes through the seed ROM too. */
static void
step_param(verite_core *c, int param, uint32_t value, uint32_t delta)
{
    bool negative = (int32_t) delta < 0;

    switch (param) {
        case P_XSHADOW:
            c->pe.x_dir = negative;
            break;
        case P_U:
            c->pe.u_dir = negative;
            break;
        case P_V:
            c->pe.v_dir = negative;
            break;
        case P_Q:
            seed_op(c, value);
            break;
        default:
            break;
    }
    if (param == P_Q)
        c->pe.q = value;
    else
        pe_set(&c->pe, param, value);
}

/* The step instructions: S2 to a pixel engine register, and the
   scalar or vector add of the operands into D. */
static void
step_op(verite_core *c, uint8_t op, uint8_t d, uint8_t s2, uint8_t s1)
{
    int even, odd;

    if (op < 0xD8) {
        uint32_t a = src(c, s2), b = src(c, s1);
        /* The odd parameter (y, v, u, b, a) when S2 or S1 is odd: the 2D
           microcode's colour blits (V10002D.UC 1AB0h, V20002D.UC 1EC4h) set V
           to 0 with step %0,%0,%1, and its column copies Y with S2 odd and S1
           even. Inferred. */
        bool     o = ((resolve(c, s2) | resolve(c, s1)) & 1) != 0;
        int      param;
        switch (op) {
            case 0xD0:
                param = o ? P_Y : P_XSHADOW;
                break;
            case 0xD1:
                param = P_Q;
                break;
            case 0xD2:
                param = o ? P_V : P_R;
                break;
            case 0xD3:
                param = o ? P_U : P_I;
                break;
            case 0xD4:
                param = P_F;
                break;
            case 0xD5:
                param = o ? P_B : P_G;
                break;
            case 0xD6:
                param = o ? P_A : P_Z;
                break;
            default:
                param = P_CNT;
                break;
        }
        step_param(c, param, a, b);
        dst(c, d, a + b);
        return;
    }
    {
        uint32_t a0, a1, b0, b1;
        src_pair(c, s2, &a0, &a1);
        src_pair(c, s1, &b0, &b1);
        switch (op) {
            case 0xD8:
                even = P_XSHADOW;
                odd  = P_Y;
                break;
            case 0xD9:
                even = P_Q;
                odd  = P_U;
                break;
            case 0xDA:
                even = P_R;
                odd  = P_V;
                break;
            case 0xDB:
                even = P_I;
                odd  = P_V;
                break;
            case 0xDC:
                even = P_Z;
                odd  = P_V;
                break;
            case 0xDD:
                even = P_G;
                odd  = P_B;
                break;
            case 0xDE:
                even = P_Z;
                odd  = P_A;
                break;
            default:
                even = P_CNT;
                odd  = P_NONE;
                break;
        }
        step_param(c, even, a0, b0);
        step_param(c, odd, a1, b1);
        dst_pair(c, d, a0 + b0, a1 + b1);
    }
}

static void
execute(verite_core *c, uint32_t ir, uint32_t cur, vram_t *m, board_t *board)
{
    uint8_t  op = (uint8_t) (ir >> 24), d = (uint8_t) (ir >> 16), s2 = (uint8_t) (ir >> 8), s1 = (uint8_t) ir;
    uint32_t link = risc_relative(cur, 2);

    if ((op == 0x0E) || (op == 0x1E)) {
        /* Scalar and immediate clip. */
        uint32_t b = (op == 0x0E) ? s1 : src(c, s1);
        uint32_t a = src(c, s2);
        c->clip    = ((c->clip << 1) & 0xFC) | clip_flag(a, b);
    } else if (op <= 0x1F) {
        /* Scalar and immediate ALU operations. */
        uint32_t a = src(c, s2);
        uint32_t b = (op < 0x10) ? s1 : src(c, s1);
        dst(c, d, alu(op, a, b));
    } else if ((op == 0x2E) || (op == 0x3E)) {
        /* Vector and vector-scalar clip. */
        uint32_t a0, a1, b0, b1;
        src_pair(c, s2, &a0, &a1);
        if (op == 0x2E)
            src_pair(c, s1, &b0, &b1);
        else
            b0 = b1 = src(c, s1);
        c->clip = ((c->clip << 1) & 0xFC) | clip_flag(a0, b0);
        c->clip = ((c->clip << 1) & 0xFC) | clip_flag(a1, b1);
    } else if (((op >= 0x20) && (op <= 0x2D)) || ((op >= 0x30) && (op <= 0x3D))) {
        uint32_t a0, a1, b0, b1, v0, v1;
        src_pair(c, s2, &a0, &a1);
        if (op < 0x30)
            src_pair(c, s1, &b0, &b1);
        else
            b0 = b1 = src(c, s1);
        v0 = alu(op, a0, b0);
        v1 = alu(op, a1, b1);
        dst_pair(c, d, v0, v1);
    } else if (((op >= 0x40) && (op <= 0x4D)) || ((op >= 0x52) && (op <= 0x5E))) {
        /* Table 2.3b, immediate and scalar forms. */
        alu_b(c, op, d, s2, s1);
    } else if (op == 0x4E)
        spr(c, s1, (ir >> 8) & 0xFFFF, m);
    else if (op == 0x4F) {
        uint32_t value = src(c, s2);
        spr(c, s1, value, m);
    } else if (op == 0x5F) {
        uint32_t value = src(c, s2);
        uint32_t index = src(c, s1);
        spr(c, index, value, m);
    } else if ((op >= 0x60) && (op <= 0x65)) {
        /* Branches, relative to the delay slot. */
        int32_t v = (int32_t) src(c, s1);
        bool    taken;
        switch (op) {
            case 0x60:
                taken = v == 0;
                break;
            case 0x61:
                taken = v != 0;
                break;
            case 0x62:
                taken = v >= 0;
                break;
            case 0x63:
                taken = v < 0;
                break;
            case 0x64:
                taken = v > 0;
                break;
            default:
                taken = v <= 0;
                break;
        }
        if (taken)
            c->npc = risc_relative(c->pc, (int32_t) (int16_t) (uint16_t) (ir >> 8));
    } else if ((op == 0x68) || (op == 0x6A)) {
        if (op == 0x6A)
            dst(c, R_RA, link);
        /* The 24-bit word offset, sign-extended. */
        c->npc = risc_relative(c->pc, ((int32_t) (ir << 8)) >> 8);
    } else if (op == 0x6B)
        dst(c, d, link);
    else if ((op == 0x6C) || (op == 0x6E)) {
        if (op == 0x6E)
            dst(c, R_RA, link);
        c->npc = risc_absolute(ir);
    } else if (op == 0x6D) {
        /* Halt: the last instruction, without a delay slot. */
        c->halted = true;
        c->pc     = cur;
        c->npc    = risc_next(cur);
        c->intr |= INTR_HALT;
    } else if (op == 0x6F) {
        uint32_t target = src(c, s1);
        dst(c, d, link);
        c->npc = target;
    } else if ((op >= 0x70) && (op <= 0x75)) {
        /* Loads; offsets count in the data's size. */
        uint32_t base = src(c, s1);
        uint32_t off  = s2;
        switch (op) {
            case 0x70:
                dst(c, d, load8(c, base + off, m, board));
                break;
            case 0x71:
                dst(c, d, load16(c, base + off * 2, m, board));
                break;
            case 0x72:
                dst(c, d, load32(c, base + off * 4, m, board));
                break;
            case 0x73:
                break;
            default: {
                uint32_t a  = (base + off * 8) & ~7u;
                uint32_t v0 = load32(c, a, m, board);
                uint32_t v1 = load32(c, a + 4, m, board);
                dst_pair(c, d, v0, v1);
                break;
            }
        }
    } else if (op == 0x76)
        dst(c, d, ir & 0xFFFF);
    else if (op == 0x77)
        dst(c, d, ir << 16);
    else if ((op >= 0x78) && (op <= 0x7F) && (op != 0x7B)) {
        /* Stores; offsets count in the data's size. */
        uint32_t base = src(c, s1);
        uint32_t off  = d;
        switch (op) {
            case 0x78:
                store(c, base + off, src(c, s2), 1, m, board);
                break;
            case 0x79:
                store(c, base + off * 2, src(c, s2), 2, m, board);
                break;
            case 0x7A:
                store(c, base + off * 4, src(c, s2), 4, m, board);
                break;
            case 0x7C: {
                uint32_t a = (base + off * 8) & ~7u;
                uint32_t even, odd;
                src_pair(c, s2, &even, &odd);
                store(c, a, even, 4, m, board);
                store(c, a + 4, odd, 4, m, board);
                break;
            }
            default: {
                /* sy, scr, scb: the four bytes of S2, high first, scattered 2
                   or 4 bytes apart. */
                uint32_t v = src(c, s2);
                uint32_t a = base + off * 8;
                uint32_t first, apart;
                if (op == 0x7D) {
                    first = 0;
                    apart = 2;
                } else if (op == 0x7E) {
                    first = 1;
                    apart = 4;
                } else {
                    first = 3;
                    apart = 4;
                }
                for (uint32_t k = 0; k < 4; k++)
                    store(c, a + first + apart * k, (v >> (24 - 8 * k)) & 0xFF, 1, m, board);
                break;
            }
        }
    } else if ((op >= 0xC0) && (op <= 0xC3)) {
        uint32_t v = src(c, s1);
        switch (op) {
            case 0xC0:
                dst_pair(c, d, v & 0xFFFF0000, v << 16);
                break;
            case 0xC1:
                dst_pair(c, d, v << 16, v & 0xFFFF0000);
                break;
            case 0xC2:
                dst_pair(c, d, v & 0xFF0000, (v >> 8) & 0xFF0000);
                break;
            default:
                dst_pair(c, d, (v << 8) & 0xFF0000, (v << 16) & 0xFF0000);
                break;
        }
    } else if (op == 0xC4)
        sort_op(c, d, s2, s1);
    else if ((op >= 0xD0) && (op <= 0xDF))
        step_op(c, op, d, s2, s1);
    else if ((op == 0xE0) || (op == 0xE1) || (op == 0xE4) || (op == 0xE5))
        draw_parallel(c, op, d, s2, s1, m);
    else if (((op >= 0xF0) && (op <= 0xF3)) || ((op >= 0xF8) && (op <= 0xFD)))
        draw_param(c, op, d, s2, s1, m);
    else if ((op == 0xFE) && c->v2x00) {
        /* tri: the vector add, then the primitive. */
        uint32_t a0, a1, b0, b1;
        src_pair(c, s2, &a0, &a1);
        src_pair(c, s1, &b0, &b1);
        dst_pair(c, d, a0 + b0, a1 + b1);
        tri_draw(c, m);
    } else if ((op >= 0xE7) && (op <= 0xEF) && c->v2x00)
        fill_op(c, op, d, s2, s1, m);
    else
        undefined_op(c, op, ir, cur);
}

/* Carry out the next instruction: the host's (`has_forced`) or the one at PC.
   False, having done nothing, if it waits for a FIFO. */
static bool
step(verite_core *c, bool has_forced, uint32_t forced, vram_t *m, board_t *board)
{
    uint32_t cur = c->pc;
    uint32_t ir  = has_forced ? forced : fetch(c, cur, m);
    bool     out;
    int      pops = fifo_use(c, ir, &out);

    if ((pops > c->in_fifo.len) || (out && (c->out_fifo.len >= OUT_FIFO) && !(c->flag & 0x40000000))) {
        c->stalled = true;
        return false;
    }
    c->stalled = false;
    if (c->trace_skip)
        c->trace_skip--;
    else if (c->trace_left) {
        c->trace_left--;
        if (c->v2x00 && ((ir >> 24) >= 0xE7) && ((ir >> 24) <= 0xEF)) {
            note(c, "[VERITE] %08X: %08X fill s2 %08X %08X s1 %08X fmt %X wmask %08X color %08X offset %X a8-11 %08X %08X %08X %08X",
                 cur, ir, peek(c, (uint8_t) (ir >> 8)), peek(c, (uint8_t) ((ir >> 8) | 1)), peek(c, (uint8_t) ir),
                 c->reg[128], c->reg[129], c->reg[130], c->reg[131], c->reg[136], c->reg[137], c->reg[138], c->reg[139]);
        } else if (c->v2x00 && ((ir >> 24) == 0xFE)) {
            note(c, "[VERITE] %08X: %08X tri drawctl %04X dX %08X top %08X,%08X mid %08X,%08X ybot %08X dxl %08X dxt %08X dxb %08X src %08X dst %08X",
                 cur, ir, c->pe.drawctl, c->shadow[32], c->shadow[0], c->shadow[1], c->shadow[16], c->shadow[17], c->shadow[33],
                 c->shadow[14], c->shadow[30], c->shadow[46], c->pe.src_mode, c->pe.dst_mode);
        } else if ((ir >> 28) >= 0xE) {
            const pixel_engine_t *pe = &c->pe;
            note(c,
                 "[VERITE] %08X: %08X src %08X dst %08X fmt %X mask %08X u %08X v %08X s2 %08X %08X cnt %X base %08X stride %08X y %08X "
                 "drawctl %04X srcbase %08X f %08X fog %08X fg %08X q %08X chroma %08X/%08X athres %02X",
                 cur, ir, pe->src_mode, pe->dst_mode, pe->dst_fmt, pe->src_mask, (uint32_t) pe->u, (uint32_t) pe->v,
                 peek(c, (uint8_t) (ir >> 8)), peek(c, (uint8_t) ((ir >> 8) | 1)), pe->cnt, pe->dst_base, pe->stride,
                 (uint32_t) pe->y, pe->drawctl, pe->src_base, (uint32_t) pe->f, pe->fog_color, pe->fg, pe->q,
                 pe->chroma_color, pe->chroma_mask, pe->alpha_thres & 0xFF);
        } else
            note(c, "[VERITE] %08X: %08X", cur, ir);
    }
    c->pc  = c->npc;
    c->npc = risc_next(c->npc);
    c->timer++;
    execute(c, ir, cur, m, board);
    return true;
}

/* ======================================================================== */
/* The host's registers, the DMA, and running                               */
/* ======================================================================== */

/* The instruction in the decode stage: the host's, or the one at PC. */
static inline uint32_t
decode_ir(const verite_core *c, const vram_t *m)
{
    return c->has_forced ? c->forced : fetch(c, c->pc, m);
}

/* What StateData reads with StateIndex at `index`: the pixel
   engine's state, or the decode stage's instruction, PC and first source
   register. */
static uint32_t
core_state(const verite_core *c, uint8_t index, const vram_t *m)
{
    switch (index) {
        case 0x80:
            return decode_ir(c, m);
        case 0x81:
            return c->pc;
        case 0x82:
            return peek(c, (uint8_t) decode_ir(c, m));
        default:
            return pe_state(&c->pe, index);
    }
}

/* The Status register: halted, held, the engines idle (they always
   are: draws finish within their instruction), stalled on a FIFO, and idle
   overall. */
static uint8_t
core_status(const verite_core *c)
{
    bool    held      = (core_debug(c) & DEBUG_HOLD) != 0;
    bool    stall_in  = c->stalled && !c->in_fifo.len;
    bool    stall_out = c->stalled && c->in_fifo.len;
    uint8_t status    = (uint8_t) (c->halted | (held << 1) | 0x04 | (c->fill.active ? 0 : 0x08) | (stall_in << 4) | (stall_out << 5));

    if ((c->halted || held || c->stalled) && !c->fill.active)
        status |= 0x80;
    return status;
}

/* The host's read of `len` bytes at `reg` (below 80h). */
static uint32_t
io_read(verite_core *c, uint8_t reg, uint8_t len, const vram_t *m)
{
    uint32_t value = 0, state = 0;

    if (reg < 0x10) {
        /* The output FIFO, through its byte swapping apertures. */
        uint32_t word;
        if (fifo_pop(&c->out_fifo, &word))
            c->stalled = false;
        else {
            c->intr |= INTR_FIFO_ERROR;
            word = 0;
        }
        return verite_swap(word, (reg >> 2) & 3) >> (8 * (reg & 3));
    }
    if ((reg >= IO_STATE_DATA) && (reg < IO_STATE_DATA + 4))
        state = core_state(c, core_byte(c, IO_STATE_INDEX), m);
    for (uint8_t i = 0; i < len; i++) {
        uint8_t r = (uint8_t) (reg + i);
        uint8_t byte;
        if (r == IO_FIFO_IN_FREE) {
            int free = IN_FIFO - c->in_fifo.len;
            byte     = (uint8_t) ((free < 31) ? free : 31);
        } else if (r == IO_FIFO_OUT_VALID)
            byte = (uint8_t) ((c->out_fifo.len < 7) ? c->out_fifo.len : 7);
        else if (r == IO_COMM)
            byte = (uint8_t) ((core_byte(c, IO_COMM) & 0x0F) | (c->flag & 0xF0));
        else if (r == IO_MEM_ENDIAN)
            byte = (uint8_t) (core_mem_endian(c) | (c->dma.busy ? 0x80 : 0));
        else if ((r == 0x44) || (r == 0x45))
            byte = (uint8_t) (c->intr >> (8 * (r - IO_INTR)));
        else if (r == IO_STATUS)
            byte = core_status(c);
        else if ((r >= 0x50) && (r <= 0x53))
            byte = (uint8_t) (((c->dma.ptr & ~3u) | (uint32_t) c->dma.busy) >> (8 * (r - IO_DMA_CMD_PTR)));
        else if ((r >= 0x54) && (r <= 0x57))
            byte = (uint8_t) (c->dma.addr >> (8 * (r - IO_DMA_ADDRESS)));
        else if ((r >= 0x58) && (r <= 0x5B))
            byte = (uint8_t) ((c->dma.left | c->dma.swap) >> (8 * (r - IO_DMA_LENGTH)));
        else if ((r >= 0x64) && (r <= 0x67))
            byte = (uint8_t) (state >> (8 * (r - IO_STATE_DATA)));
        else if (r >= 0x80)
            byte = 0;
        else
            byte = core_byte(c, r);
        value |= (uint32_t) byte << (8 * i);
    }
    return value;
}

static void dma_command(verite_core *c, board_t *board);

static void
dma_done(verite_core *c)
{
    c->dma.busy = false;
    c->intr |= INTR_DMA;
}

/* The command at the list pointer: a block, a link to another list, or a null
   address, the end. */
static void
dma_command(verite_core *c, board_t *board)
{
    for (int i = 0; i < 0x10000; i++) {
        uint32_t addr   = board_dma_read(board, c->dma.ptr);
        uint32_t length = board_dma_read(board, c->dma.ptr + 4);
        if (!addr) {
            dma_done(c);
            return;
        }
        if (length & 0x80000000) {
            c->dma.ptr = addr & ~3u;
            continue;
        }
        c->dma.addr = addr & ~3u;
        c->dma.left = length & 0x00FFFFFC;
        c->dma.swap = (uint8_t) (length & 3);
        if (c->dma.left)
            return;
        c->dma.ptr += 8;
    }
    dma_done(c);
}

/* DMACmdPtr written: the list it points to is carried out while the Mode
   register allows DMA. */
static void
dma_start(verite_core *c, board_t *board)
{
    uint32_t ptr = core_dword(c, IO_DMA_CMD_PTR) & ~3u;

    memset(&c->dma, 0, sizeof(c->dma));
    c->dma.busy = (ptr != 0) && (core_byte(c, IO_MODE) & MODE_DMA);
    c->dma.ptr  = ptr;
    if (c->dma.busy)
        dma_command(c, board);
}

/* Words of the current block into the input FIFO while it has room. */
static void
dma_pump(verite_core *c, board_t *board)
{
    while (c->dma.busy && (c->in_fifo.len < IN_FIFO)) {
        uint32_t word = board_dma_read(board, c->dma.addr);
        push_input(c, verite_swap(word, c->dma.swap));
        c->dma.addr += 4;
        c->dma.left -= 4;
        if (!c->dma.left) {
            c->dma.ptr += 8;
            dma_command(c, board);
        }
    }
}

/* Run up to `budget` instructions; fewer when the RISC stalls, halts or is
   held. Draws count as one. */
static uint64_t
core_run(verite_core *c, vram_t *m, board_t *board, uint64_t budget)
{
    uint64_t used = 0;

    c->polls = 0;
    while ((used < budget) && (c->polls < POLLS)) {
        if (c->dma.busy)
            dma_pump(c, board);
        if (c->loader.active) {
            loader_pump(c, m);
            if (c->loader.active)
                break;
        }
        if (c->fill.active) {
            /* The RISC waits for a FIFO-fed fill (it would stall soon anyway,
               on the FIFO, the shifter or the next fill). */
            fill_pump(c, m);
            if (c->fill.active) {
                c->stalled = true;
                break;
            }
        }
        if (!core_runnable(c))
            break;
        if (!step(c, false, 0, m, board))
            break;
        used++;
        engine_clocks(c, &used);
    }
    c->instructions += used;
    return used;
}

/* A FIFO aperture written: bits 3-2 of the port say how its bytes are swapped,
   bits 1-0 which of the word's bytes this is. */
static void
fifo_write(verite_core *c, uint8_t reg, uint32_t value, uint8_t len, vram_t *m, board_t *board)
{
    uint32_t shift = 8 * (uint32_t) (reg & 3);
    uint32_t mask  = (len >= 4) ? 0xFFFFFFFF : (((1u << (8 * len)) - 1) << shift);

    c->partial = (c->partial & ~mask) | ((value << shift) & mask);
    c->partial_mask |= mask;
    if (c->partial_mask != 0xFFFFFFFF)
        return;
    c->partial_mask = 0;
    /* A write to a full FIFO waits until the RISC takes a word. That the
       bus holds the write is inferred from what drivers do:
       Rendition's Win9x DirectDraw drivers (V1000 2.1b2, V2x00 4.10.01.3581 and
       3.0), which queue blits without reading FIFOInFree: with a word lost behind
       a large blit the microcode left its command loop and the driver hung. The
       RISC runs ahead of its time for it, which it then owes. A RISC that is held,
       halted or polling takes no word however long it runs: the word is lost. */
    for (int k = 0; (k < FULL_WAIT) && (c->in_fifo.len >= IN_FIFO); k++) {
        uint64_t used = core_run(c, m, board, 20000);
        c->credit -= (int64_t) used;
        if (!used || (c->polls >= POLLS))
            break;
    }
    push_input(c, verite_swap(c->partial, (reg >> 2) & 3));
}

/* Debug written: a soft reset while its bit is set, the hold, and a single step
   of the decode stage's instruction. */
static void
debug_written(verite_core *c, vram_t *m, board_t *board)
{
    uint8_t debug = core_debug(c);

    if (debug & DEBUG_SOFT_RESET) {
        core_reset(c, false);
        return;
    }
    if (debug & DEBUG_HOLD)
        c->intr |= INTR_IDLE;
    else {
        /* Let go: the RISC carries on from where it is. */
        c->has_forced = false;
    }
    if (debug & DEBUG_STEP) {
        if (debug & DEBUG_HOLD) {
            bool     had = c->has_forced;
            uint32_t ir  = c->forced;
            c->has_forced = false;
            c->halted     = false;
            if (!step(c, had, ir, m, board)) {
                /* Stalled on a FIFO: it stays in decode. */
                c->has_forced = had;
                c->forced     = ir;
                return;
            }
            {
                /* The step's clocks, engines' included. */
                uint64_t used = 1;
                engine_clocks(c, &used);
                c->credit -= (int64_t) used;
            }
        }
        c->regs[IO_DEBUG] &= ~DEBUG_STEP;
    }
}

/* The host's write of `len` bytes of `value` at `reg` (below 80h). */
static void
io_write(verite_core *c, uint8_t reg, uint32_t value, uint8_t len, vram_t *m, board_t *board)
{
    uint8_t end;

    if (reg < 0x10) {
        fifo_write(c, reg, value, len, m, board);
        return;
    }
    for (uint8_t i = 0; i < len; i++) {
        uint8_t r    = (uint8_t) (reg + i);
        uint8_t byte = (uint8_t) (value >> (8 * i));
        if ((r == IO_FIFO_IN_FREE) || (r == IO_FIFO_OUT_VALID) || (r == IO_STATUS) || ((r >= 0x54) && (r <= 0x5B)) || (r == IO_MEM_BASE)) {
            /* read only */
        } else if ((r == 0x44) || (r == 0x45)) {
            /* Write 1 to clear; the RISC's SignalSys goes with RISCIntr. */
            uint16_t bits = (uint16_t) (byte << (8 * (r - IO_INTR)));
            c->intr &= (uint16_t) ~bits;
            if (bits & INTR_RISC)
                c->flag &= ~1u;
        } else if (r < 0x80)
            c->regs[r] = byte;
    }
    end = (uint8_t) (reg + len);
#define COVERS(r) ((reg <= (r)) && ((r) < end))
    if (COVERS(IO_STATE_DATA + 3)) {
        c->has_forced = true;
        c->forced     = core_dword(c, IO_STATE_DATA);
    }
    if (COVERS(IO_DEBUG))
        debug_written(c, m, board);
    if (COVERS(IO_DMA_CMD_PTR + 3))
        dma_start(c, board);
    if (COVERS(IO_MODE) && !(core_byte(c, IO_MODE) & MODE_DMA))
        c->dma.busy = false;
#undef COVERS
}

/* Run the RISC up to the emulated time `now_ns`, at `mhz` million instructions
   a second. Returns the instructions run. */
/* The RISC's clock in MHz: the V1000's 25; a V2x00's SClk from SClkPLL
   (14.318 MHz x M / N / P; 66.8 MHz after reset), kept within
   25-100 MHz. */
static uint32_t
core_mhz(const verite_core *c)
{
    uint32_t pll, m, p, n;
    double   mhz;

    if (!c->v2x00)
        return c->mhz;
    pll = core_dword(c, 0x68);
    m   = pll & 0x1FF;
    p   = (pll >> 9) & 15;
    n   = (pll >> 17) & 63;
    if (!m || !p || !n)
        return c->mhz;
    mhz = 14.31818 * m / n / p;
    if (mhz < 25.0)
        mhz = 25.0;
    if (mhz > 100.0)
        mhz = 100.0;
    return (uint32_t) (mhz + 0.5);
}

static uint64_t
catch_up(verite_core *c, uint64_t now_ns, vram_t *m, board_t *board)
{
    uint64_t elapsed = (now_ns > c->last_ns) ? (now_ns - c->last_ns) : 0;
    uint64_t used    = 0;
    uint32_t mhz     = core_mhz(c);

    if (now_ns > c->last_ns)
        c->last_ns = now_ns;
    if ((mhz != c->mhz_logged) && (c->mhz_logs < 16)) {
        c->mhz_logged = mhz;
        c->mhz_logs++;
        pclog("[VERITE] RISC clock %u MHz (SClkPLL %08X)\n", mhz, core_dword(c, 0x68));
    }
    c->credit += (int64_t) (elapsed * mhz / 1000);
    if (c->credit > MOST_OWED)
        c->credit = MOST_OWED;
    if ((c->credit + AHEAD) > 0) {
        used = core_run(c, m, board, (uint64_t) (c->credit + AHEAD));
        c->credit -= (int64_t) used;
    }
    /* Time the RISC spent waiting isn't owed to it. */
    if (!core_runnable(c) || (c->polls >= POLLS)) {
        c->timer += (uint32_t) ((c->credit > 0) ? c->credit : 0);
        if (c->credit > 0)
            c->credit = 0;
    }
    return used;
}

/* ======================================================================== */
/* The interface the C device (vid_verite.c) uses: core.h                   */
/* ======================================================================== */

verite_core *
verite_core_new(void)
{
    verite_core *c = calloc(1, sizeof(verite_core));
    uint64_t     skip;

    c->rom     = rom_image();
    c->rom_len = ROM_SIZE;
    c->mhz     = 25;
    env_count("BEIGE_VERITE_RISC_TRACE", &c->trace_skip, &c->trace_left);
    env_count("BEIGE_VERITE_CTL_LOG", &skip, &c->ctl_left);
    c->timing = !getenv("BEIGE_VERITE_TIMING") || (atoi(getenv("BEIGE_VERITE_TIMING")) != 0);
    core_reset(c, true);
    return c;
}

void
verite_core_set_v2x00(verite_core *core, const uint8_t *rom, size_t len)
{
    size_t size = 1;

    while ((size < len) && (size < ROM_SIZE))
        size <<= 1;
    free(core->rom);
    core->rom     = calloc(1, size);
    core->rom_len = size;
    /* The RISC reads the ROM's words as the host sees them, little-endian: the
       BIOS's RISC code at the reset vector is stored that way. */
    for (size_t o = 0; (o + 3) < len && (o + 3) < size; o += 4) {
        core->rom[o]     = rom[o + 3];
        core->rom[o + 1] = rom[o + 2];
        core->rom[o + 2] = rom[o + 1];
        core->rom[o + 3] = rom[o];
    }
    core->v2x00 = true;
    core_reset(core, true);
}

/* Beige: Creative's CT6240 has a 128 KB flash the V1000 reads at FFF00000h
   (upstream PR 9693): its first 32 KB the x86 BIOS, the CGL loader at 10000h
   (FFF10000h, which Creative's CGL modules copy to local memory and start), the
   reset loop at 1FFF0h. It takes the place of rom_image(): the ROM's area is
   decoded from FF000000h, so FFF00000h is its offset 0 and the reset vector
   FFFFFFF0h its 1FFF0h. Stored big-endian, as rom_word() reads it. */
void
verite_core_set_flash(verite_core *core, const uint8_t *flash, size_t len)
{
    if (!core || !flash || (len != ROM_SIZE) || core->v2x00)
        return;
    memcpy(core->rom, flash, ROM_SIZE);
    core_reset(core, true);
}

void
verite_core_trace(verite_core *core, uint64_t count)
{
    core->trace_skip = 0;
    core->trace_left = count;
}

void
verite_core_dump(const verite_core *c)
{
    pclog("[VERITE] pc %08X npc %08X halted %d stalled %d credit %lld stall %llu te_busy %llu instructions %llu "
          "in %d out %d dma %d (addr %08X left %u) fill %d loader %d mode %02X debug %02X intr %04X flag %08X\n",
          c->pc, c->npc, c->halted, c->stalled, (long long) c->credit, (unsigned long long) c->stall,
          (unsigned long long) c->te_busy, (unsigned long long) c->instructions, c->in_fifo.len, c->out_fifo.len,
          c->dma.busy, c->dma.addr, c->dma.left, c->fill.active, c->loader.active, core_byte(c, IO_MODE),
          core_byte(c, IO_DEBUG), c->intr, flag_value(c));
}

void
verite_core_free(verite_core *core)
{
    if (!core)
        return;
    loader_reset(&core->loader);
    free(core->rom);
    free(core);
}

void
verite_core_reset(verite_core *core)
{
    core_reset(core, true);
}

uint32_t
verite_core_read(verite_core *core, uint8_t reg, uint8_t len, const uint8_t *vram, size_t size)
{
    vram_t m = { (uint8_t *) vram, size };
    return io_read(core, reg, len, &m);
}

void
verite_core_write(verite_core *core, uint8_t reg, uint32_t value, uint8_t len, uint8_t *vram, size_t size,
                  const verite_board *board, void *opaque)
{
    vram_t  m = { vram, size };
    board_t b = { board, opaque };
    io_write(core, reg, value, len, &m, &b);
}

void
verite_core_run(verite_core *core, uint64_t now_ns, uint8_t *vram, size_t size, const verite_board *board, void *opaque)
{
    vram_t  m = { vram, size };
    board_t b = { board, opaque };
    catch_up(core, now_ns, &m, &b);
}

void
verite_core_retrace(verite_core *core)
{
    /* The vertical retrace began: Intr's and riscintr's VertIntr. */
    core->intr |= INTR_VERT;
    core->riscintr |= 1;
}

void
verite_core_vin_field(verite_core *core, int odd)
{
    /* riscintr bit 14 (VInOddIntrLast) says which field came last. */
    if (odd) {
        core->intr |= INTR_VIN_ODD;
        core->riscintr |= 0x4008;
    } else {
        core->intr |= INTR_VIN_EVEN;
        core->riscintr = (core->riscintr & ~0x4000u) | 0x0004;
    }
}

uint32_t
verite_core_status(verite_core *core)
{
    uint32_t flags = (uint32_t) core_irq(core) | ((uint32_t) core->drew << 1);

    core->drew = false;
    return flags | ((uint32_t) core_mem_endian(core) << 8);
}

uint32_t
verite_core_bank(const verite_core *core)
{
    return core_dword(core, IO_BANK_SELECT);
}

uint8_t
verite_core_mode(const verite_core *core)
{
    return core_byte(core, IO_MODE);
}
