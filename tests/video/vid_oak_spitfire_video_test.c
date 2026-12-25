/*
 * Beige: tests of the Oak Spitfire's video windows (src/video/vid_oak_spitfire_video.c): what they
 * draw over a line of graphics unkeyed, with a destination key (equal, range) and with a source key
 * (equal, range) on 4:2:2 and 16-bit pixels. The registers are written as Oak's OAKDD32.DLL writes
 * them for UpdateOverlay; the key values expected are that driver's own sums, worked out by hand.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_oak_spitfire_video.c"

static uint32_t tab15[65536];
static uint32_t tab16[65536];
uint32_t       *video_15to32 = tab15;
uint32_t       *video_16to32 = tab16;

#define STUB(name) void name(void) { abort(); }


static spitfire_t spf;
static uint8_t    vram[65536];
static uint32_t   line[64];
static int        checks;
static int        fails;

#define GFX 0x123456u

static void
check(const char *what, uint32_t got, uint32_t want)
{
    checks++;
    if (got != want) {
        fails++;
        printf("FAIL %s: %06x, expected %06x\n", what, got, want);
    }
}

/* Window n at 8,0, 16x1, 1:1, its pixels at 1000h; ctl adds bits to the control word. */
static void
window(int n, uint32_t ctl, uint32_t key, uint8_t fmt)
{
    const int b = 0xb0 + (n << 4);

    memset(spf.mm, 0, sizeof(spf.mm));
    spf.mm[b]        = 8;
    spf.mm[b + 4]    = 15;
    spf.mm[b + 6]    = 0xff;
    spf.mm[b + 7]    = 0x07;
    spf.mm[b + 8]    = 0x00;
    spf.mm[b + 9]    = 0x02;
    spf.mm[b + 0x0b] = 4;
    spf.mm[b + 0x0f] = 8;
    ctl |= 0xa00200;
    spf.mm[b + 0x0c] = ctl & 0xff;
    spf.mm[b + 0x0d] = (ctl >> 8) & 0xff;
    spf.mm[b + 0x0e] = (ctl >> 16) & 0xff;
    for (int i = 0; i < 3; i++)
        spf.mm[0xd0 + (n << 2) + i] = (key >> (i * 8)) & 0xff;
    spf.mm[0xd3] = fmt;
}

static void
draw(void)
{
    for (int i = 0; i < 64; i++)
        line[i] = GFX;
    spitfire_windows_line(&spf, 0, line, NULL, 64);
}

/* 16 pixels: pairs of green, green, red, green-ish (Y 8 more). */
static const uint8_t yuv[4][3] = { { 112, 72, 58 }, { 112, 72, 58 }, { 65, 100, 212 }, { 120, 72, 58 } };

static void
fill(int yuy2)
{
    for (int i = 0; i < 8; i++) {
        const uint8_t *c = yuv[i & 3];
        uint8_t       *q = &vram[0x1000 + i * 4];

        q[yuy2 ? 0 : 1] = c[0];
        q[yuy2 ? 2 : 3] = c[0];
        q[yuy2 ? 1 : 0] = c[1];
        q[yuy2 ? 3 : 2] = c[2];
    }
}

/* which: bit i set = colour i's pixels are shown; the rest hold the graphics. */
static void
expect_yuv(const char *what, int which)
{
    for (int i = 0; i < 64; i++) {
        const int      c    = ((i - 8) >> 1) & 3;
        const int      in   = (i >= 8) && (i < 24);
        const uint32_t want = (in && (which & (1 << c))) ? yuv_rgb(yuv[c][0], yuv[c][1], yuv[c][2]) : GFX;

        check(what, line[i], want);
    }
}

int
main(void)
{
    /* OAKDD32 on Y 112, U 72, V 58: a = 149*112/64 = 260; R = (260 + 184 - 445) / 2 = 0;
       G = (260 - 56 - 94 + 271) / 2 = 190; B = (260 + 290 - 553) / 2 = -1 -> 0 */
    const uint32_t green = 0x00be00;
    int            keyed;

    for (int i = 0; i < 65536; i++) {
        tab15[i] = 0x500000 | i;
        tab16[i] = 0x600000 | i;
    }
    spf.chip           = SPITFIRE_64111;
    spf.svga.vram      = vram;
    spf.svga.vram_mask = sizeof(vram) - 1;
    spf.svga.bpp       = 32;

    for (int n = 0; n < 2; n++) {
        for (int yuy2 = 0; yuy2 < 2; yuy2++) {
            const uint8_t fmt = yuy2 ? 0x98 : 0x90;

            fill(yuy2);
            window(n, 0, green, fmt);
            draw();
            expect_yuv("no key", 0xf);
            window(n, 0x400000, GFX, fmt);
            draw();
            expect_yuv("destination key, equal", 0xf);
            keyed = 0;
            check("window on", spitfire_windows_on(&spf, 0, &keyed), 1);
            check("palette indexes needed", keyed, 1);
            window(n, 0x400000, GFX + 1, fmt);
            draw();
            expect_yuv("destination key, other", 0);
            window(n, 0x000400, 0x246135, fmt);
            draw();
            expect_yuv("destination key, range", 0xf);
            window(n, 0x000400, 0x246235, fmt);
            draw();
            expect_yuv("destination key, range past", 0);

            window(n, 0x400800, green, fmt);
            draw();
            expect_yuv("source key, equal", 0xc);
            keyed = 0;
            check("window on", spitfire_windows_on(&spf, 0, &keyed), 1);
            check("palette indexes not needed", keyed, 0);
            window(n, 0x400800, GFX, fmt);
            draw();
            expect_yuv("source key, the graphics' colour", 0xf);
            /* green and the one 8 brighter (R 9, G 199, B 6): R and B 0, G Bh to Ch */
            window(n, 0x000c00, 0x0c00b0, fmt);
            draw();
            expect_yuv("source key, range", 0x4);
            window(n, 0x000c00, 0x0d00d0, fmt);
            draw();
            expect_yuv("source key, range past", 0xf);
        }

        /* 16-bit pixels: magenta 7C1Fh in 5:5:5 = F800F8h, white 7FFFh, black 0 */
        for (int i = 0; i < 16; i++) {
            const uint16_t c = (i & 1) ? 0x7c1f : ((i & 2) ? 0x7fff : 0);

            vram[0x1000 + i * 2] = c & 0xff;
            vram[0x1001 + i * 2] = c >> 8;
        }
        for (int chip = 0; chip < 2; chip++) {
            uint32_t *tab = chip ? tab15 : tab16;

            spf.chip = chip;
            window(n, 0x400800, 0xf800f8, 0x20);
            if (chip) { /* the 64317's pitch and address are as the 64111's here: one line */
                spf.mm[0xb0 + (n << 4) + 0x0f] = 7;
                spf.svga.bpp                   = 16;
            }
            draw();
            for (int i = 0; i < 16; i++)
                check("source key, 16 bits", line[8 + i], (i & 1) ? GFX : tab[(i & 2) ? 0x7fff : 0]);
            window(n, 0x000c00, 0xfffe0e, 0x20); /* R Eh-Fh, G 0h-Fh, B Eh-Fh */
            draw();
            for (int i = 0; i < 16; i++)
                check("source key, 16 bits, range", line[8 + i], ((i & 1) || (i & 2)) ? GFX : tab[0]);
            spf.svga.bpp = 32;
        }
        spf.chip = SPITFIRE_64111;
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
