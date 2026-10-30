/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NV3: Methods for class 0x01 (Beta factor)
 *
 *
 *
 * Authors: Connor Hyde, <mario64crashed@gmail.com> I need a better email address ;^)
 *          Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2024-2026 Connor Hyde
 *          Copyright 2026 Marcos Alves
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <beige/beige.h>
#include <beige/plat_unused.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/video.h>
#include <beige/nv/vid_nv.h>
#include <beige/nv/vid_nv3.h>

void nv3_class_001_method(uint32_t param, uint32_t method_id, nv3_ramin_context_t context, UNUSED(nv3_grobj_t grobj))
{
    switch (method_id)
    {
        /* even if we don't do anything with this yet... */
        case NV3_BETA_FACTOR:
            if (param & 0x80000000) /* bit0 */
                nv3->pgraph.beta_factor = 0;
            else 
                nv3->pgraph.beta_factor = param & 0x7F800000;

            nv_log("Method Execution: Beta Factor = %02x", nv3->pgraph.beta_factor);

            break;
        default:
            nv_warning("%s: Invalid or unimplemented method 0x%04x\n", nv3_class_names[context.class_id & 0x1F], method_id);
            nv3_pgraph_interrupt_invalid(NV3_PGRAPH_INTR_1_SOFTWARE_METHOD_PENDING);
            break;
    }
}