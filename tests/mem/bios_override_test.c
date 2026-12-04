/* Beige: the BIOS override's placement rules (src/mem/bios_override.c). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/mem.h>
#include <beige/rom.h>

static int failures = 0;

#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            failures++;                                             \
        }                                                           \
    } while (0)

static void
fill(uint8_t *p, uint32_t n, uint8_t seed)
{
    for (uint32_t i = 0; i < n; i++)
        p[i] = (uint8_t) (seed + i * 7 + (i >> 8));
}

int
main(void)
{
    uint8_t *img = malloc(0x60000);
    uint8_t *win = malloc(0x100000);

    /* Same size: copied as is. */
    fill(img, 0x10000, 1);
    memset(win, 0xff, 0x10000);
    bios_override_place(win, 0x10000, img, 0x10000);
    CHECK(!memcmp(win, img, 0x10000));

    /* 64K image in a 128K window: at the top, mirrored below. */
    memset(win, 0xff, 0x20000);
    bios_override_place(win, 0x20000, img, 0x10000);
    CHECK(!memcmp(win + 0x10000, img, 0x10000));
    CHECK(!memcmp(win, img, 0x10000));

    /* 8K option-ROM-sized image in a 64K window: 8 copies, top one last. */
    fill(img, 0x2000, 9);
    bios_override_place(win, 0x10000, img, 0x2000);
    for (int i = 0; i < 8; i++)
        CHECK(!memcmp(win + i * 0x2000, img, 0x2000));

    /* 384K image (49LF003-style) in a 512K window: top 384K is the image,
       the low 128K is the image's top 128K (mirror of its tail). */
    fill(img, 0x60000, 3);
    bios_override_place(win, 0x80000, img, 0x60000);
    CHECK(!memcmp(win + 0x20000, img, 0x60000));
    CHECK(!memcmp(win, img + 0x40000, 0x20000));

    /* Larger than the window: its top part, so the reset vector stays. */
    fill(img, 0x40000, 5);
    bios_override_place(win, 0x10000, img, 0x40000);
    CHECK(!memcmp(win, img + 0x30000, 0x10000));

    /* Window sizes: powers of two from 8K, capped at 1M. */
    CHECK(bios_override_window(1) == 0x2000);
    CHECK(bios_override_window(0x2000) == 0x2000);
    CHECK(bios_override_window(0x2001) == 0x4000);
    CHECK(bios_override_window(0x10000) == 0x10000);
    CHECK(bios_override_window(0x60000) == 0x80000);
    CHECK(bios_override_window(0x200000) == 0x100000);

    /* Inverted A16: each pair of 64K blocks swapped; under 128K untouched. */
    fill(img, 0x40000, 6);
    memcpy(win, img, 0x40000);
    bios_override_swap64k(win, 0x40000);
    CHECK(!memcmp(win, img + 0x10000, 0x10000));
    CHECK(!memcmp(win + 0x10000, img, 0x10000));
    CHECK(!memcmp(win + 0x20000, img + 0x30000, 0x10000));
    CHECK(!memcmp(win + 0x30000, img + 0x20000, 0x10000));
    memcpy(win, img, 0x10000);
    bios_override_swap64k(win, 0x10000);
    CHECK(!memcmp(win, img, 0x10000));

    free(img);
    free(win);

    if (failures)
        printf("%d failure(s)\n", failures);
    else
        printf("bios_override_test: all passed\n");

    return failures ? 1 : 0;
}
