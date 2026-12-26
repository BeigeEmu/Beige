/*
 * Beige: the Compaq QVision's blitter (src/video/vid_compaq_qvision.c) in the planar 16-colour mode
 * 29h, against a model that works dot by dot. The card is included as C; the registers are written
 * through its port handler and the memory is compared whole after every command.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_compaq_qvision.c"
#include "vid_svga_core_stubs.h"
#include "vid_dac_ports.h"

static int checks;
static int failed;

void *device_add(const device_t *dev) { (void) dev; return calloc(1, 4096); }
int   rom_present(const char *fn) { (void) fn; return 1; }
int   rom_load_interleaved(const char *l, const char *h, uint32_t a, int sz, int off, uint8_t *p) { (void) l; (void) h; (void) a; (void) off; memset(p, 0xff, sz); return 1; }
uint8_t  rom_read(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
uint16_t rom_readw(uint32_t a, void *p) { (void) a; (void) p; return 0xffff; }
uint32_t rom_readl(uint32_t a, void *p) { (void) a; (void) p; return 0xffffffff; }
void  mem_mapping_set_exec(mem_mapping_t *m, uint8_t *e) { (void) m; (void) e; }
uint8_t eisa_slot_occupied(uint8_t slot) { (void) slot; return 1; }
uint8_t eisa_add(uint8_t slot, const uint8_t *id, uint8_t (*rd)(uint16_t, void *), void (*wr)(uint16_t, uint8_t, void *), void (*rst)(void *), void *p)
{ (void) slot; (void) id; (void) rd; (void) wr; (void) rst; (void) p; return 0; }
void  eisa_remove(uint8_t slot) { (void) slot; }
float icd2042_getclock(int c, void *p) { (void) c; (void) p; return 25175000.0f; }
void  video_inform_card(video_timing_t *t, const video_timings_t *p, int type, monitor_t *m) { (void) type; (void) m; memset(t, 0, sizeof(*t)); (void) p; }
const device_t icd2042_6_device = { 0 };

static void
o16(qvision_t *s, uint16_t p, uint16_t v)
{
    qvision_out(p, v, s);
    qvision_out(p + 1, v >> 8, s);
}

static void
gr(qvision_t *s, uint8_t i, uint8_t v)
{
    qvision_out(0x3ce, i, s);
    qvision_out(0x3cf, v, s);
}

static uint8_t
rd(qvision_t *s, uint8_t i)
{
    qvision_out(0x3ce, i, s);
    return qvision_in(0x3cf, s);
}

/* One dot of one plane, x counted from the left of byte 0. */
static int
dot(const uint8_t *m, int64_t x, int p)
{
    return (m[(((x >> 3) << 2) & 0xfffff) + p] >> (7 - (x & 7))) & 1;
}

/* What Windows 95 and 98 ask the card (SYSDETMG.DLL, DetectQV), after finding
   "COMPAQ" 16h bytes before the ROM's end: 1 a QVision, 2 an AVGA, 0 neither. */
static int
windows_detect(qvision_t *s)
{
    uint8_t gr0;
    uint8_t gr1;
    uint8_t v;

    gr0 = rd(s, 0);
    gr1 = rd(s, 1);
    gr(s, 0x0f, 0x05);
    if ((rd(s, 0x10) & 15) == gr0) {
        gr(s, 0, ~gr0);
        if ((rd(s, 0x10) & 15) == (uint8_t) ~gr0)
            return 0;
    }
    gr(s, 0x0f, 0x0f);
    if (rd(s, 0x41) != gr1)
        return 0;
    v = ~rd(s, 1) & 15;
    gr(s, 1, v);
    if (rd(s, 0x41) != v)
        return 0;
    gr(s, 0x0f, 0x05);
    v = rd(s, 0x0c);
    gr(s, 1, gr1);
    gr(s, 0, gr0);
    if (v & 0x80)
        return 0; /* the later chips: not this card */
    v = (v >> 3) & 7;
    return (v >= 6) ? 1 : ((v == 5) ? 2 : 0);
}

int
main(void)
{
    uint64_t   seed = 0x1234567;
    uint8_t   *was;
    qvision_t *s;

    static uint32_t six_to_8[256];

    video_6to8 = six_to_8;
    stubs_init(1);
    /* Both cores; the last, the new one, does the rest. */
    for (vga_legacy_core = 1; vga_legacy_core >= 0; vga_legacy_core--) {
        s = qvision_init(&compaq_qvision_1024i_device);
        checks++;
        if (windows_detect(s) != 1) {
            failed++;
            printf("FAIL: Windows doesn't find the card (%s core)\n", vga_legacy_core ? "old" : "new");
        }
#define DAC_OUT(p, v) qvision_out((p), (v), s)
#define DAC_IN(p)     qvision_in((p), s)
#define DAC_CHECK(cond, ...)                                                     \
    do {                                                                         \
        checks++;                                                                \
        if (!(cond)) {                                                           \
            failed++;                                                            \
            printf("FAIL (%s core): ", vga_legacy_core ? "old" : "new");         \
            printf(__VA_ARGS__);                                                 \
            printf("\n");                                                        \
        }                                                                        \
    } while (0)
        DAC_PORTS_TEST(DAC_OUT, DAC_IN, DAC_CHECK, 0);
        /* 3C7h reads the VGA's DAC state; the DAC's address register stays at 83C7h (RS 0111). */
        for (int idx = 0; idx < 256; idx += 85)
            for (int mode = 0; mode < 2; mode++) {
                const uint16_t port = mode ? 0x3c7 : 0x3c8;
                uint8_t        state;
                uint8_t        addr;

                qvision_out(port, idx, s);
                state = qvision_in(0x3c7, s);
                addr  = qvision_in(0x83c7, s);
                checks++;
                if ((state != (mode ? 3 : 0)) || (addr != ((idx + mode) & 0xff))) {
                    failed++;
                    printf("FAIL: index %02x at %03x: 3C7h reads %02x, 83C7h %02x (%s core)\n", idx, port, state, addr, vga_legacy_core ? "old" : "new");
                }
            }
    }
    vga_legacy_core = 0;
    was             = malloc(1 << 20);
    qvision_out(0x3c2, 0xe3, s);
    qvision_out(0x3c4, 4, s);
    qvision_out(0x3c5, 6, s);
    gr(s, 0x0f, 0x05);
    gr(s, 0x10, 0x08);
    gr(s, 5, 0);
    gr(s, 6, 5);
    for (uint32_t i = 0; i < (1 << 20); i++)
        s->svga.vram[i] = rng_next(&seed) >> 32;

    for (int n = 0; n < 4000; n++) {
        const int fill   = rng_below(&seed, 3) == 0;
        const int back   = rng_below(&seed, 2);
        const int pre    = !fill && !rng_below(&seed, 4);
        const int useRop = rng_below(&seed, 2);
        const int func   = useRop ? 0 : rng_below(&seed, 4);
        const int rop    = rng_below(&seed, 16);
        const int rot    = rng_below(&seed, 8);
        const int skew   = rot ? (0xff00 >> rot) & 0xff : 0;
        const int first  = rng_below(&seed, 256);
        const int last   = rng_below(&seed, 256);
        const int width  = 1 + rng_below(&seed, 100);
        const int height = 1 + rng_below(&seed, 40);
        const int planes = rng_below(&seed, 16);
        const int step   = back ? -1 : 1;
        const int pitch  = back ? -100 : 100;
        const int32_t src = 8000 + rng_below(&seed, 200000);
        const int32_t dst = rng_below(&seed, 3) ? 8000 + (int32_t) rng_below(&seed, 200000) : src + (int32_t) rng_below(&seed, 400) - 200;
        const int32_t delta = dst - src;
        uint8_t   pat[8];
        uint8_t  *want;
        int       ok;

        for (int i = 0; i < 8; i++)
            pat[i] = rng_next(&seed) >> 32;
        o16(s, 0x23c0, src);
        qvision_out(0x23c2, width, s);
        o16(s, 0x23c4, height | (((src >> 16) & 3) << 14) | (((delta >> 16) & 3) << 12) | (((pitch >> 16) & 3) << 10));
        o16(s, 0x23ca, pitch);
        o16(s, 0x23cc, delta);
        qvision_out(0x33c0, first, s);
        qvision_out(0x33c1, last, s);
        qvision_out(0x33c7, rop, s);
        gr(s, 3, func << 3);
        qvision_out(0x33c8, rot, s);
        qvision_out(0x33c9, skew, s);
        qvision_out(0x33cf, useRop ? 0x30 : 0x20, s);
        qvision_out(0x3c4, 2, s);
        qvision_out(0x3c5, planes, s);
        for (int i = 0; i < 8; i++)
            qvision_out(0x33ca + (i & 3), pat[i], s);

        /* The model: byte by byte, dot by dot, reading what the earlier bytes left behind. */
        memcpy(was, s->svga.vram, 1 << 20);
        want = malloc(1 << 20);
        memcpy(want, was, 1 << 20);
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                const int32_t a = src + y * pitch + (x + pre) * step;
                uint8_t       put[4];

                for (int p = 0; p < 4; p++) {
                    int v = 0;

                    for (int b = 0; b < 8; b++) {
                        int from = b - rot;
                        int c;
                        int o = dot(want, ((int64_t) (a + delta) << 3) + b, p);

                        if (fill)
                            c = (pat[((x & 1) ? 0 : 4) + p] >> (7 - (from & 7))) & 1;
                        else if (from >= 0)
                            c = dot(want, ((int64_t) a << 3) + from, p);
                        else /* from the byte the engine read before this one */
                            c = dot(want, ((int64_t) (a - step) << 3) + from + 8, p);
                        if (useRop)
                            c = (rop >> ((c << 1) | o)) & 1;
                        else
                            c = (func == 0) ? c : ((func == 1) ? (c & o) : ((func == 2) ? (c | o) : (c ^ o)));
                        if (!(planes & (1 << p)) || (!x && !(first & (0x80 >> b))) || (x && (x == (width - 1)) && !(last & (0x80 >> b))))
                            c = o;
                        v = (v << 1) | c;
                    }
                    put[p] = v;
                }
                /* overlapping copies: only those the read-ahead byte isn't changed by are compared */
                memcpy(&want[((a + delta) << 2) & 0xfffff], put, 4);
            }
        }
        qvision_out(0x33ce, (fill ? 0x09 : 0x11) | (back ? 0x40 : 0) | (pre ? 2 : 0), s);
        if (!fill && rot && (delta >= -1) && (delta <= 1)) { /* the byte before was written over since */
            free(want);
            continue;
        }
        ok = !memcmp(want, s->svga.vram, 1 << 20) && !(qvision_in(0x33ce, s) & 1);
        checks++;
        if (!ok && (++failed <= 5)) {
            uint32_t i = 0;

            while ((i < (1 << 20)) && (want[i] == s->svga.vram[i]))
                i++;
            printf("FAIL %d: fill %d back %d pre %d rot %d w %d h %d at %x: %02x, not %02x\n", n, fill, back, pre, rot, width, height,
                   i, s->svga.vram[i], want[i]);
        }
        free(want);
    }
    printf("%d checks, %d failed\n", checks, failed);
    return !!failed;
}
