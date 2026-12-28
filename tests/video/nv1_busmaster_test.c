/*
 * Beige: the NVIDIA NV1 / SGS-Thomson STG2000's DMA and the bus master bit of its PCI command.
 *
 * With bit 2 of the NV function's PCI command clear the chip generates no PCI accesses (STG2000
 * data sheet). Every path that reaches system memory runs here twice, with the bit clear and set:
 * the graphics engine's notifier, image from memory and image to memory, the audio engine's wave
 * out, notes and capture. With the bit clear not one byte of memory may be read or written; with
 * it set each must do its transfer. Sample data in the frame buffer is played either way.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/nv/nv1/nv1_engine.c"
#include "../../src/video/nv/nv1/nv1_audio.c"
#include <beige/plat_unused.h>

static int checks;
static int failures;

#define CHECK(cond, ...)                   \
    do {                                   \
        checks++;                          \
        if (!(cond)) {                     \
            failures++;                    \
            printf("line %d: ", __LINE__); \
            printf(__VA_ARGS__);           \
            printf("\n");                  \
        }                                  \
    } while (0)

/* System memory, and how often the card reached it. */
#define RAM 0x10000
static uint8_t  memory[RAM];
static unsigned reads;
static unsigned writes;

uint8_t
mem_readb_phys(uint32_t addr)
{
    reads++;
    return memory[addr & (RAM - 1)];
}

void
mem_writeb_phys(uint32_t addr, uint8_t val)
{
    writes++;
    memory[addr & (RAM - 1)] = val;
}

/* The rest of what the two files reach outside themselves. */
uint64_t TIMER_USEC;
void     pclog(const char *fmt, ...) { (void) fmt; }
void     pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
FILE    *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
uint64_t nv_gpu_now_us(void) { return 0; }
void     nv1_raise(UNUSED(nv1_t *nv1), UNUSED(uint32_t intr_reg), UNUSED(uint32_t bits)) { }
uint64_t nv1_ptimer_ns(UNUSED(nv1_t *nv1)) { return 0; }
struct nv1_gpu_t *nv1_gpu_init(UNUSED(uint32_t vram_size)) { return NULL; }
void nv1_gpu_close(UNUSED(struct nv1_gpu_t *g)) { }
int  nv1_gpu_draw(UNUSED(struct nv1_gpu_t *g), UNUSED(const nv1_gpu_state_t *st), UNUSED(int nst), UNUSED(const nv1_gpu_prim_t *pr), UNUSED(int npr),
                  UNUSED(const nv1_gpu_span_t *sp), UNUSED(int nsp), UNUSED(const uint8_t *src), UNUSED(uint8_t *dst), UNUSED(const uint32_t *lo),
                  UNUSED(const uint32_t *hi), UNUSED(int nr), UNUSED(int *why)) { return 0; }
int sound_backend_input_get_rate(void) { return 48000; }
void sound_in_add_handler(void (*put_buffer)(int16_t *buffer, int len, void *priv), void *priv) { (void) put_buffer; (void) priv; }
void sound_in_start_input(void) { }
void sound_in_stop_input(void) { }
void * sound_source_add_stream(uint8_t stream, void (*get_buffer)(int32_t *buffer, uint16_t len, void *priv), void *priv) { (void) stream; (void) get_buffer; (void) priv; return NULL; }
int sound_source_get_rate(void *src) { (void) src; return 48000; }
void sound_source_remove(void *src) { (void) src; }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer) { (void) timer; (void) callback; (void) priv; (void) start_timer; }
void timer_disable(pc_timer_t *timer) { (void) timer; }
void timer_enable(pc_timer_t *timer) { (void) timer; }

#define VRAM     (1u << 20)
#define DMA_INST 0x100 /* a DMA object: pages 4000h-7FFFh of memory */
#define OBJ_INST 0x200 /* an audio object */

static nv1_t *card;

uint32_t
nv1_ramin_to_vram(UNUSED(const nv1_t *nv1), uint32_t addr)
{
    return (VRAM / 2) + (addr & 0xffff);
}

static void
obj(uint32_t off, uint32_t val)
{
    ri_wr(card, (OBJ_INST << 4) + off, val);
}

static void
card_reset(int master)
{
    memset(card->svga.vram, 0, VRAM);
    memset(card->r_pgraph, 0, sizeof(card->r_pgraph));
    memset(&card->eng, 0, sizeof(card->eng));
    memset(memory, 0x5a, sizeof(memory));
    card->r_pfb[0x200 >> 2] = 0x221; /* 640x480, 16 bpp */
    card->command[1]        = master ? 0x06 : 0x02;
    ri_wr(card, DMA_INST << 4, 0x10000);
    ri_wr(card, (DMA_INST << 4) + 4, 0x3fff);
    for (int i = 0; i < 4; i++)
        ri_wr(card, (DMA_INST << 4) + 8 + (i * 4), 0x4003 + (i << 12));
    card->r_pgraph[(PGRAPH_CANVAS_MAX - 0x400000) >> 2] = (479u << 16) | 639u;
    reads = writes = 0;
}

int
main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    card                   = calloc(1, sizeof(nv1_t));
    card->vram_size        = VRAM;
    card->svga.vram        = calloc(1, VRAM);
    card->svga.changedvram = calloc(VRAM >> 12, 1);
    card->svga.monitor     = calloc(1, sizeof(monitor_t));
    nv1_audio_t *au        = calloc(1, sizeof(nv1_audio_t));
    au->nv1                = card;
    card->audio            = au;

    for (int on = 0; on < 2; on++) {
        const char *bit = on ? "set" : "clear";
        int         l   = 0;
        int         r   = 0;
        int         irq = 0;

        /* The notifier: 16 bytes, and the interrupt either way. */
        card_reset(on);
        card->r_pgraph[(PGRAPH_NOTIFY - 0x400000) >> 2] = 0x10000 | DMA_INST;
        nv1_op_done(card);
        CHECK(writes == (on ? 16 : 0), "bit %s: the notifier wrote %u bytes", bit, writes);
        CHECK(memory[0x4000] == (on ? 0x00 : 0x5a), "bit %s: the notifier's first byte is %02x", bit, memory[0x4000]);

        /* Image from memory: 4x2 pixels of 16 bits. */
        card_reset(on);
        card->r_pgraph[(PGRAPH_DMA - 0x400000) >> 2] = DMA_INST;
        card->eng.itm_size                           = (2 << 16) | 4;
        nv1_ifm(card, 0);
        CHECK(reads == (on ? 16 : 0), "bit %s: image from memory read %u bytes", bit, reads);

        /* Image to memory. */
        card_reset(on);
        card->r_pgraph[(PGRAPH_DMA - 0x400000) >> 2] = DMA_INST;
        card->eng.itm_size                           = (2 << 16) | 4;
        nv1_itm(card, 0x20);
        CHECK(writes == (on ? 8 * nv1_cpp(card) : 0), "bit %s: image to memory wrote %u bytes", bit, writes);
        CHECK(memory[0x4020] == (on ? 0x00 : 0x5a), "bit %s: its first byte is %02x", bit, memory[0x4020]);

        /* Wave out, 16-bit stereo, buffer 0 handed over; the position moves on either way. */
        card_reset(on);
        obj(0x10, 0x10001000);
        obj(0x14, 0x10000);
        obj(0x18, 0x10001000);
        obj(0x1c, 0x41000000);
        obj(0x24, DMA_INST);
        obj(0x2c, 4);
        l = r = 0;
        au_out_frame(card, OBJ_INST, &l, &r, &irq);
        CHECK(reads == (on ? 4 : 0), "bit %s: wave out read %u bytes", bit, reads);
        CHECK((l != 0) == on, "bit %s: wave out played %d", bit, l);
        CHECK(ri_rd(card, (OBJ_INST << 4) + 0x04) == 1, "bit %s: wave out is at frame %u", bit, ri_rd(card, (OBJ_INST << 4) + 0x04));

        /* A note's samples: from memory, and from the frame buffer. */
        card_reset(on);
        au_fetch(card, 0, DMA_INST, 0, &l, &r);
        CHECK(reads == (on ? 2 : 0), "bit %s: a sample read %u bytes", bit, reads);
        card->svga.vram[0x101] = 0x12;
        au_fetch(card, 0x80000000, 0, 0x80, &l, &r);
        CHECK(l == 0x1200, "bit %s: the frame buffer's sample is %x", bit, l);

        /* Capture, 16-bit stereo. */
        card_reset(on);
        obj(0x10, 0x41000000);
        obj(0x1c, DMA_INST);
        obj(0x24, 4);
        au_in_frame(card, OBJ_INST, 0x1234, 0x5678, &irq);
        CHECK(writes == (on ? 4 : 0), "bit %s: capture wrote %u bytes", bit, writes);
        CHECK(memory[0x4000] == (on ? 0x34 : 0x5a), "bit %s: capture's first byte is %02x", bit, memory[0x4000]);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
