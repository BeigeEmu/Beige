/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS override: laying an outside image into the BIOS window
 *          (no emulator state, so the unit tests build it alone).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/mem.h>
#include <beige/rom.h>

void
bios_override_place(uint8_t *dst, uint32_t win, const uint8_t *img, uint32_t size)
{
    if ((size == 0) || (win == 0))
        return;

    if (size >= win) {
        memcpy(dst, img + (size - win), win);
        return;
    }

    /* Mirror down from the top, as an under-sized chip in a bigger decode. */
    for (int64_t end = win; end > 0; end -= size) {
        const int64_t start = end - (int64_t) size;

        if (start >= 0)
            memcpy(dst + start, img, size);
        else
            memcpy(dst, img + (-start), (size_t) end);
    }
}

/* Swaps each pair of 64K blocks (offset ^ 10000h), as bios_load_intel()
   lays a chip out for boards that invert A16; a window under 128K is left. */
void
bios_override_swap64k(uint8_t *dst, uint32_t win)
{
    uint8_t t[256];

    if (win < 0x20000)
        return;
    for (uint32_t o = 0; o < win; o += 0x20000) {
        for (uint32_t i = 0; i < 0x10000; i += sizeof(t)) {
            memcpy(t, dst + o + i, sizeof(t));
            memcpy(dst + o + i, dst + o + 0x10000 + i, sizeof(t));
            memcpy(dst + o + 0x10000 + i, t, sizeof(t));
        }
    }
}

uint32_t
bios_override_window(uint32_t size)
{
    uint32_t win = 0x00002000;

    while ((win < size) && (win < 0x00100000))
        win <<= 1;

    return win;
}
