/*
 * Beige: tests of the Chips & Technologies 65545/65548 BitBLT engine
 * (src/video/vid_chips_6554x.c): the solid patterns.
 *
 * A solid pattern repeats the pattern's first line, colour or mono; a mono pattern,
 * solid or not, takes its bits' two colours. Two drivers show the solid mono case:
 * with the same control word, Windows 95's keeps zeroes in the pattern and wants the
 * background colour, OS/2's 3.2.3 keeps ones and wants the foreground colour.
 */
#include <stdio.h>
#include "../../src/video/vid_chips_6554x.c"

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            exit(1);                                                   \
        }                                                              \
    } while (0)

#define VRAM_SIZE 0x100000
#define PATTERN   0x4c400
#define PITCH     640

/* Top to bottom, left to right. */
#define INC       (BLT_INC_X | BLT_INC_Y)

cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */

/* The new core's note of a changed address: the old core's mark is enough here. */
void
vgacore_mark(svga_t *svga, uint32_t addr)
{
    (void) svga;
    (void) addr;
}

static chips_6554x_t card;
static monitor_t     monitor;
static uint8_t       vram[VRAM_SIZE];
static uint8_t       changed[VRAM_SIZE >> 12];

static void
setup(uint8_t bg)
{
    memset(&card, 0, sizeof(card));
    memset(vram, bg, sizeof(vram));
    monitor.mon_changeframecount = 2;
    card.svga.vram               = vram;
    card.svga.vram_mask          = VRAM_SIZE - 1;
    card.svga.changedvram        = changed;
    card.svga.monitor            = &monitor;
}

/* A fill of w x h bytes at dst, started as a driver does: DR07 last. */
static void
fill(uint32_t ctrl, uint32_t dst, int w, int h, uint16_t fg, uint16_t bg)
{
    const uint32_t regs[8] = { (PITCH << 16) | PITCH, PATTERN, bg, fg, ctrl, 0, dst, ((uint32_t) h << 16) | w };

    for (int i = 0; i < 8; i++)
        for (int b = 0; b < 4; b++)
            chips_6554x_dr_writeb(&card, i, b, regs[i] >> (b << 3));
}

static void
check_box(uint32_t dst, int w, int h, uint8_t in, uint8_t out)
{
    for (int y = -1; y <= h; y++)
        for (int x = -1; x <= w; x++) {
            const int inside = (x >= 0) && (x < w) && (y >= 0) && (y < h);

            CHECK(vram[dst + (y * PITCH) + x] == (inside ? in : out));
        }
}

int
main(void)
{
    const uint32_t dst = (20 * PITCH) + 33;

    /* Windows 95: the grey background of a menu's black text. */
    setup(0x55);
    memset(&vram[PATTERN], 0x00, 8);
    fill(INC | BLT_PAT_SOLID | BLT_PAT_MONO | 0xf0, dst, 497, 3, 0x0000, 0x0707);
    check_box(dst, 497, 3, 0x07, 0x55);

    /* OS/2, driver 3.2.3: a window's grey frame. */
    setup(0x55);
    memset(&vram[PATTERN], 0xff, 8);
    fill(INC | BLT_PAT_SOLID | BLT_PAT_MONO | 0xf0, dst, 497, 3, 0x0808, 0x0000);
    check_box(dst, 497, 3, 0x08, 0x55);

    /* The first line counts, whichever line the control word starts at. */
    memset(&vram[PATTERN + 1], 0x00, 7);
    fill(INC | BLT_PAT_SOLID | BLT_PAT_MONO | (4 << 16) | 0xf0, dst, 497, 3, 0x4242, 0xffff);
    check_box(dst, 497, 3, 0x42, 0x55);

    /* The same driver's inversion: two of them restore the picture. */
    setup(0x35);
    memset(&vram[PATTERN], 0xff, 8);
    fill(INC | BLT_PAT_SOLID | BLT_PAT_MONO | 0x5a, dst, 20, 5, 0xffff, 0x0000);
    check_box(dst, 20, 5, 0xca, 0x35);
    fill(INC | BLT_PAT_SOLID | BLT_PAT_MONO | 0x5a, dst, 20, 5, 0xffff, 0x0000);
    check_box(dst, 20, 5, 0x35, 0x35);

    /* A solid colour pattern: the first line of the pattern on every line. */
    setup(0);
    for (int i = 0; i < 64; i++)
        vram[PATTERN + i] = (i < 8) ? 0x77 : 0x99;
    fill(INC | BLT_PAT_SOLID | 0xf0, dst, 10, 9, 0x1111, 0x2222);
    check_box(dst, 10, 9, 0x77, 0);

    /* The later OS/2 drivers' window frames: a pattern of ones, grey on black. */
    setup(0x55);
    memset(&vram[PATTERN], 0xff, 8);
    fill(INC | BLT_PAT_MONO | 0xf0, dst, 497, 3, 0x0808, 0x0000);
    check_box(dst, 497, 3, 0x08, 0x55);

    /* A mono pattern that isn't solid: ones in the foreground, zeroes in the background colour. */
    setup(0);
    memset(&vram[PATTERN], 0xaa, 8);
    fill(INC | BLT_PAT_MONO | 0xf0, dst & ~7, 8, 2, 0x0808, 0x4242);
    for (int x = 0; x < 8; x++)
        CHECK(vram[(dst & ~7) + x] == ((x & 1) ? 0x42 : 0x08));

    printf("C&T 6554x BitBLT patterns: ok\n");
    return 0;
}
