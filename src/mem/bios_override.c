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

uint32_t
bios_override_window(uint32_t size)
{
    uint32_t win = 0x00002000;

    while ((win < size) && (win < 0x00100000))
        win <<= 1;

    return win;
}
