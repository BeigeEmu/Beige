/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NV3 User Submission Area (NV_USER, conceptually considered "Cache1 Pusher")
 *
 *
 *
 * Authors: Connor Hyde, <mario64crashed@gmail.com> I need a better email address ;^)
 *          Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2024-2025 starfrost
 *          Copyright 2026 Marcos Alves
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h> // DEPENDENT!!!
#include <beige/video.h>
#include <beige/nv/vid_nv.h>
#include <beige/nv/vid_nv3.h>

// PIO Method Submission
// 128 channels conceptually supported - a hangover from nv1 where multiple windows all directly programming the gpu were supported? total lunacy.
/* Reads: each subchannel's first 256 bytes are the control area. FREE is a 16-bit
   count at 10h (NVIDIA's NV_USER_FREE016: bits 9:2 are the count, 1:0 and 15:10 zero) and
   12h-1Fh read zero (NV_USER_ZERO016/ZERO032). Anything else is a method, write only: reading
   one is an illegal access, which the pusher puts in RAMRO as a read (envytools' NV1_RAMRO,
   reason ILLEGAL_ACCESS "you tried to read a normal method"); the data read is unknown, 0 here. */
uint32_t nv3_user_read(uint32_t address)
{
    uint16_t method_offset = (address & 0x1FFC);

    switch (method_offset)
    {
        case NV3_SUBCHANNEL_PIO_IS_PFIFO_FREE:
            return nv3_pfifo_cache1_num_free_spaces() & 0x3FC;
        case 0x14:
        case 0x18:
        case 0x1C:
            return 0x00;
    }

    nv_log_verbose_only("NV_USER read of write-only offset 0x%04x (channel %d subchannel %d)\n", method_offset,
                        (address >> NV3_OBJECT_SUBMIT_CHANNEL) & 0x7F, (address >> NV3_OBJECT_SUBMIT_SUBCHANNEL) & 7);

    nv3_pfifo_runout(address, 0, nv3_runout_reason_illegal_access, true);
    return 0x00;
}

// Although NV3 doesn't have DMA mode unlike NV4 and later, it's conceptually similar to a "pusher" that pushes graphics commands that you write into CACHE1 that are then pulled out.
// So we send the writes here. This might do other stuff, so we keep this function
void nv3_user_write(uint32_t address, uint32_t value)
{
    nv3_pfifo_cache1_push(address, value);

    // This isn't ideal, but otherwise, the dynarec causes the GPU to write so many objects into CACHE1, it starts overwriting the old objects
    // This basically makes the fifo not a fifo, but oh well
    nv3_pfifo_cache1_pull();
}
