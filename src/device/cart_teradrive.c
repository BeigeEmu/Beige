/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Teradrive's slot for Mega Drive cartridges. The PC side does
 *          not see the cartridge: the Mega Drive takes its image.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/plat.h>
#include <beige/plat_unused.h>
#include <beige/cartridge.h>

typedef struct cart_teradrive_t {
    uint8_t *buf;
    uint32_t size;
} cart_teradrive_t;

static cart_teradrive_t carts[CART_NUM];

static void
cart_teradrive_close(int drive)
{
    free(carts[drive].buf);
    memset(&carts[drive], 0, sizeof(carts[drive]));
}

/* The two halves of each 16 KB of an SMD file: odd bytes, then even ones */
static void
cart_md_deinterleave(uint8_t *buf, uint32_t size)
{
    uint8_t block[0x4000];

    for (uint32_t i = 0; i < size; i += sizeof(block)) {
        memcpy(block, &buf[i], sizeof(block));
        for (uint32_t j = 0; j < (sizeof(block) / 2); j++) {
            buf[i + (j * 2)]     = block[j + (sizeof(block) / 2)];
            buf[i + (j * 2) + 1] = block[j];
        }
    }
}

/* A Mega Drive cartridge: the ROM as the 68000 sees it, or an SMD file. */
static int
cart_teradrive_load(int drive, const char *fn)
{
    uint8_t  header[512];
    uint8_t *buf  = NULL;
    FILE    *fp   = plat_fopen(fn, "rb");
    long     size = -1;
    int      smd  = 0;

    cart_teradrive_close(drive);

    if ((fp != NULL) && !fseek(fp, 0, SEEK_END))
        size = ftell(fp);
    if ((size < 0x200) || (size > (CART_MD_MAX + (long) sizeof(header))) || fseek(fp, 0, SEEK_SET))
        goto fail;

    if ((size & 0x3fff) == sizeof(header)) {
        if (fread(header, 1, sizeof(header), fp) != sizeof(header))
            goto fail;
        smd = (size > (long) sizeof(header)) && (header[8] == 0xaa) && (header[9] == 0xbb);
        if (smd)
            size -= sizeof(header);
        else
            rewind(fp);
    }
    if (size > CART_MD_MAX)
        goto fail;

    buf = malloc(size);
    if ((buf == NULL) || (fread(buf, 1, size, fp) != (size_t) size))
        goto fail;
    fclose(fp);

    if (smd)
        cart_md_deinterleave(buf, (uint32_t) size);
    carts[drive].buf  = buf;
    carts[drive].size = (uint32_t) size;
    return 1;

fail:
    if (fp != NULL)
        fclose(fp);
    free(buf);
    return 0;
}

const uint8_t *
cart_get_image(int drive, uint32_t *size)
{
    *size = carts[drive].size;

    return carts[drive].buf;
}

static int
cart_teradrive_read_resource(UNUSED(uint32_t address), uint8_t *value)
{
    *value = 0xff;
    return 0;
}

static void
cart_teradrive_reset(void)
{
    for (int i = 0; i < CART_NUM; i++)
        cart_teradrive_close(i);
}

static void
cart_teradrive_attach(void)
{
}

const cart_backend_t cart_teradrive_backend = {
    .load          = cart_teradrive_load,
    .close         = cart_teradrive_close,
    .reset         = cart_teradrive_reset,
    .attach        = cart_teradrive_attach,
    .read_resource = cart_teradrive_read_resource,
};
