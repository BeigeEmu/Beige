/* Beige: the images of the rom_init functions are each freed once (src/mem/rom_images.c). */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *freed[256];
static int   freed_num;

static void
counted_free(void *p)
{
    if (p != NULL)
        freed[freed_num++] = p; /* kept, so that no address comes twice */
}

#define free counted_free
#include "../../src/mem/rom_images.c"
#undef free

void
fatal(const char *fmt, ...)
{
    (void) fmt;
    abort();
}

static int failures = 0;

#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            failures++;                                         \
        }                                                       \
    } while (0)

static int
times_freed(const void *p)
{
    int n = 0;

    for (int i = 0; i < freed_num; i++)
        n += freed[i] == p;

    return n;
}

int
main(void)
{
    rom_t    roms[40] = { 0 };
    rom_t    own      = { 0 };
    uint8_t *image[40];

    /* More images than the list first has room for. */
    for (int i = 0; i < 40; i++) {
        roms[i].rom = image[i] = rom_image_new(0x100);
        CHECK((image[i][0] == 0xff) && (image[i][0xff] == 0xff));
    }

    /* The first, one in the middle and the last freed by their devices. */
    rom_free(&roms[0]);
    rom_free(&roms[17]);
    rom_free(&roms[39]);
    CHECK((freed_num == 3) && (roms[0].rom == NULL) && (roms[17].rom == NULL) && (roms[39].rom == NULL));

    /* Again, or without an image: nothing to free. */
    rom_free(&roms[17]);
    CHECK(freed_num == 3);

    /* An image the device made itself. */
    own.rom = malloc(16);
    rom_free(&own);
    CHECK(freed_num == 4);

    /* The hard reset frees the others, and a second one finds nothing. */
    rom_close();
    CHECK(freed_num == 41);
    for (int i = 0; i < 40; i++)
        CHECK(times_freed(image[i]) == 1);
    rom_close();
    CHECK(freed_num == 41);

    /* The list works again after it. */
    roms[1].rom = image[1] = rom_image_new(0x100);
    rom_close();
    CHECK((freed_num == 42) && (freed[41] == image[1]));

    if (!failures)
        printf("rom_images_test: all passed\n");

    return failures ? 1 : 0;
}
