/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA RIVA TNT / TNT2 -- units not yet modeled.
 *
 *          PME as a register file: what is written reads back and
 *          nothing raises an interrupt. It moves to its own file when
 *          it is modeled.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/plat_unused.h>
#include <beige/nv/vid_nv4.h>

/* PME */
void
nv4_pme_reset(nv4_t *nv4)
{
    memset(nv4->pme_regs, 0, sizeof(nv4->pme_regs));
}

uint32_t
nv4_pme_read(nv4_t *nv4, uint32_t addr)
{
    return nv4->pme_regs[((addr - NV4_PME_START) >> 2) & 0x3ff];
}

void
nv4_pme_write(nv4_t *nv4, uint32_t addr, uint32_t val)
{
    nv4->pme_regs[((addr - NV4_PME_START) >> 2) & 0x3ff] = val;
}

uint32_t
nv4_pme_pending(UNUSED(nv4_t *nv4))
{
    return 0;
}
