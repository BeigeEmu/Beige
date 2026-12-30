/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          The EMU8000 skips the samples of a voice that only repeats
 *          itself. Two chips get the same random register writes at the
 *          same samples: one runs in steps of one sample, where nothing can
 *          be skipped, the other from one write to the next. Their voices,
 *          readable registers and output must stay equal to the last bit.
 */
#include <stdarg.h>

#include "../../src/sound/snd_emu8k.c"

#define ROUNDS 400
#define FRAMES WTBUFLEN

int      wavetable_pos_global;
uint64_t TIMER_USEC;

void fatal(const char *fmt, ...) { (void) fmt; abort(); }
int sound_clock_pos(const int *clock) { return *clock; }
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }
/* The chips here have no worker and no ports. */
void snd_worker_sync(snd_worker_t *w, int pos) { (void) w; (void) pos; }
void snd_worker_reset(snd_worker_t *w) { (void) w; }
void snd_worker_write(snd_worker_t *w, int pos, uint32_t addr, uint8_t val) { (void) w; (void) pos; (void) addr; (void) val; abort(); }
void io_removehandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                      uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                      void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv)
{
    (void) base; (void) size; (void) inb; (void) inw; (void) inl; (void) outb; (void) outw; (void) outl; (void) priv;
}
void emu8k_trace_advance(int samples) { (void) samples; }
void emu8k_trace_write(uint16_t addr, uint16_t val) { (void) addr; (void) val; }
void emu8k_trace_read(uint16_t addr, uint16_t val) { (void) addr; (void) val; }
void emu8k_trace_wav(const int32_t *buf, int samples) { (void) buf; (void) samples; }

static uint32_t seed = 1;

static uint32_t
rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int     clk[2];
static emu8k_t chip[2];

static void
put(uint16_t port, uint16_t val)
{
    emu8k_outw(port, val, &chip[0]);
    emu8k_outw(port, val, &chip[1]);
}

/* One register of one voice, 16 or 32 bits wide. */
static void
reg(int r, int voice, uint16_t port, uint32_t val, int wide)
{
    put(0xe22, (uint16_t) ((r << 5) | voice));
    put(port, (uint16_t) val);
    if (wide)
        put(port + 2, (uint16_t) (val >> 16));
}

static void
random_write(void)
{
    const int      v    = (int) (rnd() % 32);
    const uint32_t loop = 0x200000 + (rnd() % 0x3000);

    switch (rnd() % 16) {
        case 0: /* DCYSUSV: the envelope engine on or off, release */
            reg(5, v, 0xa20, rnd() & 0xffff, 0);
            break;
        case 1: /* ATKHLDV */
            reg(4, v, 0xa22, rnd() & 0x7f7f, 0);
            break;
        case 2: /* ENVVOL */
            reg(4, v, 0xa20, 0x8000 - (rnd() % 32), 0);
            break;
        case 3: /* ENVVAL */
            reg(6, v, 0xa20, 0x8000 - (rnd() % 32), 0);
            break;
        case 4: /* ATKHLD */
            reg(6, v, 0xa22, rnd() & 0x7f7f, 0);
            break;
        case 5: /* DCYSUS */
            reg(7, v, 0xa20, rnd() & 0x7fff, 0);
            break;
        case 6: /* LFO delays */
            reg((rnd() & 1) ? 5 : 7, v, 0xa22, 0x8000 - (rnd() % 64), 0);
            break;
        case 7: /* IP, IFATN */
            reg(0, v, 0xe20, 0xc000 + (rnd() % 0x3000), 0);
            reg(1, v, 0xe20, rnd() & 0xffff, 0);
            break;
        case 8: /* PEFE, FMMOD */
            reg(2, v, 0xe20, (rnd() & 1) ? (rnd() & 0xffff) : 0, 0);
            reg(3, v, 0xe20, (rnd() & 1) ? (rnd() & 0xffff) : 0, 0);
            break;
        case 9: /* TREMFRQ, FM2FRQ2: with and without depth */
            reg(4, v, 0xe20, rnd() & ((rnd() & 1) ? 0xffff : 0x00ff), 0);
            reg(5, v, 0xe20, rnd() & ((rnd() & 1) ? 0xffff : 0x00ff), 0);
            break;
        case 10: /* PTRX */
            reg(1, v, 0x620, rnd(), 1);
            break;
        case 11: /* VTFT, often silent */
            reg(3, v, 0x620, (rnd() & 1) ? (rnd() & 0xffff) : rnd(), 1);
            break;
        case 12: /* PSST, CSL: short loops, long ones, none, or behind the address */
            reg(6, v, 0x620, (rnd() & 0xff000000) | loop, 1);
            reg(7, v, 0x620, (rnd() & 0xff000000) | (loop + ((rnd() & 3) ? (rnd() % 0x400) : 0)), 1);
            break;
        case 13: /* CCCA */
            reg(0, v, 0xa20, ((rnd() & 0xf0) << 24) | (0x200000 + (rnd() % 0x4000)), 1);
            break;
        case 14: /* CPF, CVCF */
            reg(0, v, 0x620, rnd(), 1);
            reg(2, v, 0x620, rnd(), 1);
            break;
        default: /* a note's end: engine off, silent */
            reg(5, v, 0xa20, 0x0080, 0);
            reg(3, v, 0x620, 0x0000ffff, 1);
            break;
    }
}

static int
compare(int round, int frame)
{
    if (memcmp(chip[0].voice, chip[1].voice, sizeof(chip[0].voice))) {
        for (int v = 0; v < 32; v++)
            if (memcmp(&chip[0].voice[v], &chip[1].voice[v], sizeof(chip[0].voice[v])))
                printf("round %d, frame %d: voice %d differs\n", round, frame, v);
        return 1;
    }
    return 0;
}

int
main(void)
{
    int64_t energy = 0;

    for (int i = 0; i < 2; i++) {
        chip[i].clock = &clk[i];
        emu8k_init(&chip[i], 0, 512);
        for (uint32_t w = 0; w < (512u << 9); w++)
            chip[i].ram[w] = (int16_t) ((w * 2654435761u) >> 16);
    }
    /* HWCF3: unmuted. */
    reg(1, 31, 0xa20, 0x0004, 0);
    chip[0].hwcf3 = chip[1].hwcf3 = 0x04;

    for (int round = 0; round < ROUNDS; round++) {
        int frame = 0;

        /* Every fourth round the writes stop, and voices come to rest. */
        while (frame < FRAMES) {
            int next = frame + 1 + (int) (rnd() % ((round & 3) ? 200 : 2000));
            if (next > FRAMES)
                next = FRAMES;
            for (int p = frame + 1; p <= next; p++) {
                clk[0] = p;
                emu8k_update(&chip[0]);
            }
            clk[1] = next;
            emu8k_update(&chip[1]);
            frame = next;
            if (compare(round, frame))
                return 1;
            for (int n = (int) (rnd() % 6); n > 0; n--)
                random_write();
        }
        if (memcmp(chip[0].buffer, chip[1].buffer, FRAMES * 2 * sizeof(int32_t))) {
            printf("round %d: the output differs\n", round);
            return 1;
        }
        for (int i = 0; i < (FRAMES * 2); i++)
            energy += abs(chip[1].buffer[i]);
        emu8k_reset_buffer(&chip[0]);
        emu8k_reset_buffer(&chip[1]);
        clk[0] = clk[1] = 0;
    }
    if (energy == 0) {
        printf("the chip played nothing\n");
        return 1;
    }
    printf("equal, mean level %d\n", (int) (energy / (ROUNDS * FRAMES * 2)));
    return 0;
}
