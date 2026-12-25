/* Beige: the memory of the images the rom_init functions load (rom.c), freed at each hard reset. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/rom.h>

/* The images of the rom_init functions. */
static uint8_t **rom_images;
static size_t    rom_images_num;
static size_t    rom_images_size;

/* Allocate a rom_init image, all FFh. */
uint8_t *
rom_image_new(size_t sz)
{
    uint8_t *image = malloc(sz);

    if (rom_images_num == rom_images_size) {
        const size_t size = rom_images_size ? (rom_images_size * 2) : 16;
        uint8_t    **p    = realloc(rom_images, size * sizeof(uint8_t *));

        if (p == NULL)
            fatal("No memory for the list of ROM images\n");
        rom_images      = p;
        rom_images_size = size;
    }
    if (image == NULL)
        fatal("No memory for a ROM image of %u bytes\n", (unsigned) sz);

    memset(image, 0xff, sz);
    rom_images[rom_images_num++] = image;

    return image;
}

/* Free a ROM's image before the next hard reset. */
void
rom_free(rom_t *rom)
{
    for (size_t i = 0; i < rom_images_num; i++) {
        if (rom_images[i] == rom->rom) {
            rom_images[i] = rom_images[--rom_images_num];
            break;
        }
    }

    free(rom->rom);
    rom->rom = NULL;
}

/* Free every image, once all the devices are closed. */
void
rom_close(void)
{
    while (rom_images_num > 0)
        free(rom_images[--rom_images_num]);
}
