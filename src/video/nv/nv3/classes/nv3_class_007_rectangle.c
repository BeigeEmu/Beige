/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NV3: Methods for class 0x07 (Rectangle)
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
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/video.h>
#include <beige/nv/vid_nv.h>
#include <beige/nv/vid_nv3.h>

void nv3_class_007_method(uint32_t param, uint32_t method_id, nv3_ramin_context_t context, nv3_grobj_t grobj)
{
    switch (method_id)
    {
        case NV3_RECTANGLE_COLOR:
            nv3->pgraph.rectangle.color = param;
            break; 
        default:
            /* Check for any rectangle point or size method. */
            /* END is the first method past rectangle 15 (0x478/0x47C) */
            if (method_id >= NV3_RECTANGLE_START && method_id < NV3_RECTANGLE_END)
            {
                uint32_t index = (method_id - NV3_RECTANGLE_START) >> 3;

                // If the size is submitted, render it.
                if (method_id & 0x04)
                {
                    nv3->pgraph.rectangle.size[index].x = param & 0xFFFF;
                    nv3->pgraph.rectangle.size[index].y = (param >> 16) & 0xFFFF;   
                    
                    nv_log("Method Execution: Rect%d Size=%d,%d Color=0x%08x\n", index, nv3->pgraph.rectangle.size[index].x, nv3->pgraph.rectangle.size[index].y, nv3->pgraph.rectangle.color);

                    nv3_render_rect(nv3->pgraph.rectangle.position[index], nv3->pgraph.rectangle.size[index], nv3->pgraph.rectangle.color, grobj);
                }
                else // position
                {
                    nv3->pgraph.rectangle.position[index].x = param & 0xFFFF;
                    nv3->pgraph.rectangle.position[index].y = (param >> 16) & 0xFFFF;
                    
                    nv_log("Method Execution: Rect%d Position=%d,%d\n", index, nv3->pgraph.rectangle.position[index].x, nv3->pgraph.rectangle.position[index].y);
                }

                return;
            }

            nv_warning("%s: Invalid or unimplemented method 0x%04x\n", nv3_class_names[context.class_id & 0x1F], method_id);
            nv3_pgraph_interrupt_invalid(NV3_PGRAPH_INTR_1_SOFTWARE_METHOD_PENDING);
            return;
    }
}