/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NVIDIA RIVA TNT / TNT2 -- DMA objects.
 *
 *          A DMA object is a block in instance memory that describes a
 *          window of memory the chip may reach: the DMA pusher reads its
 *          pushbuffer through one, PGRAPH writes notifiers and moves data
 *          through others. The layout (envytools "NV4 DMA objects"):
 *
 *            word 0  class 11:0 (0x02 read, 0x03 write, 0x3d read/write),
 *                    page table present 12, linear 13, target 17:16
 *                    (0 VRAM, 2 PCI, 3 AGP), adjust 31:20 (the byte offset
 *                    of the window in its first page)
 *            word 1  limit, the last valid offset
 *            word 2+ page table entries: frame address 31:12, writable 1,
 *                    present 0. A linear object needs only the first.
 *
 *          PCI and AGP addresses go to the bus (the chipset maps the AGP
 *          aperture); VRAM addresses to the framebuffer.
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
#include <beige/dma.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/nv/vid_nv4.h>
#include <beige/agpgart.h>

#define NV4_DMA_TARGET_VRAM 0
#define NV4_DMA_TARGET_PCI  2
#define NV4_DMA_TARGET_AGP  3

uint32_t
nv4_dma_class(nv4_t *nv4, uint32_t inst)
{
    return nv4_ramin_read32(nv4, inst << 4) & 0xfff;
}

uint32_t
nv4_dma_limit(nv4_t *nv4, uint32_t inst)
{
    return nv4_ramin_read32(nv4, (inst << 4) + 4);
}

/* The bytes from <offset> to the end of its page. The window starts
   <adjust> bytes into its first page, so its pages begin at offsets
   that are not multiples of 4 KB: a transfer split at offset multiples
   of 4 KB runs off the end of a page into whatever frame follows it in
   memory, not the window's next page. */
uint32_t
nv4_dma_page_left(nv4_t *nv4, uint32_t inst, uint32_t offset)
{
    return 0x1000 - ((offset + (nv4_ramin_read32(nv4, inst << 4) >> 20)) & 0xfff);
}

/* The address of byte <offset> of the window. */
int
nv4_dma_translate(nv4_t *nv4, uint32_t inst, uint32_t offset, int write, uint32_t *addr, int *target)
{
    uint32_t base  = inst << 4;
    uint32_t w0    = nv4_ramin_read32(nv4, base);
    uint32_t limit = nv4_ramin_read32(nv4, base + 4);
    uint32_t cls   = w0 & 0xfff;
    uint32_t o;
    uint32_t pte;

    if ((cls != 0x02) && (cls != 0x03) && (cls != 0x3d))
        return NV4_DMA_FAULT;
    if (offset > limit)
        return NV4_DMA_FAULT;

    o = offset + (w0 >> 20);
    if (w0 & (1u << 13))
        pte = nv4_ramin_read32(nv4, base + 8); /* linear: one frame address */
    else
        pte = nv4_ramin_read32(nv4, base + 8 + ((o >> 12) << 2));
    /* Write protection (PTE bit 1, class 0x02) is not enforced. */
    (void) write;

    if (w0 & (1u << 13))
        *addr = (pte & 0xfffff000) + o;
    else
        *addr = (pte & 0xfffff000) + (o & 0xfff);
    *target = (w0 >> 16) & 3;
    if (!(pte & 1) && (*target != NV4_DMA_TARGET_VRAM)) {
        nv4->dbg_dma_np++;
        nv4->dbg_np_inst   = inst;
        nv4->dbg_np_offset = offset;
        nv4->dbg_np_pte    = pte;
    }
    return NV4_DMA_OK;
}

int
nv4_dma_read(nv4_t *nv4, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len)
{
    while (len) {
        uint32_t addr;
        int      target;
        uint32_t chunk = nv4_dma_page_left(nv4, inst, offset);

        if (chunk > len)
            chunk = len;
        if (nv4_dma_translate(nv4, inst, offset, 0, &addr, &target) != NV4_DMA_OK)
            return NV4_DMA_FAULT;
        if (target == NV4_DMA_TARGET_VRAM) {
            for (uint32_t i = 0; i < chunk; i++)
                buf[i] = nv4->svga.vram[(addr + i) & nv4->vram_mask];
        } else {
            /* RAM, or RAM behind the AGP aperture, straight from its page;
               anything else through the bus */
            const uint8_t *host = agpgart_bus_ptr(addr, chunk);

            if (host)
                memcpy(buf, host, chunk);
            else
                dma_bm_read(addr, buf, chunk, 4);
        }
        buf += chunk;
        offset += chunk;
        len -= chunk;
    }
    return NV4_DMA_OK;
}

/* A read whose offsets count from the start of the object's first page,
   not from the window's start: the adjust is not added. The GeForce
   256's vertex buffer fetch takes its offsets so; NVIDIA's 21.83 driver
   puts 3DMark 99's vertices in a PCI object with an adjust of 100h, and
   they draw right only this way (with the adjust, every index lands six
   40-byte vertices and 16 bytes past its vertex). Offsets in the bytes
   before the window fault. */
/* NV10_DMA_DEBUG=1: each distinct (use, DMA object) once, with its words:
   word 0 bits 31:20 are the adjust, 17:16 the target, 13 the page table;
   for finding which engine reads ever go through a non-zero adjust */
void
nv4_dma_note(nv4_t *nv4, const char *use, uint32_t inst)
{
    static int         on = -1;
    static const char *seen_use[256];
    static uint32_t    seen_inst[256];
    static uint32_t    seen_w0[256];
    static uint32_t    seen_w2[256];
    static int         nseen;
    uint32_t           w0, w2;

    if (on < 0)
        on = getenv("NV10_DMA_DEBUG") ? 1 : 0;
    if (!on || !inst)
        return;
    /* the same instance holds other objects over time (an object freed and
       another made there): a change of its words is logged again */
    w0 = nv4_ramin_read32(nv4, inst << 4);
    w2 = nv4_ramin_read32(nv4, (inst << 4) + 8);
    for (int i = 0; i < nseen; i++)
        if ((seen_use[i] == use) && (seen_inst[i] == inst) && (seen_w0[i] == w0) && (seen_w2[i] == w2))
            return;
    if (nseen < 256) {
        seen_use[nseen]  = use;
        seen_inst[nseen] = inst;
        seen_w0[nseen]   = w0;
        seen_w2[nseen]   = w2;
        nseen++;
    }
    pclog("nv4 dma: %s through %04x: %08x %08x %08x (adjust %03x)\n", use, inst, w0, nv4_ramin_read32(nv4, (inst << 4) + 4),
          w2, w0 >> 20);
}

int
nv4_dma_read_page(nv4_t *nv4, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len)
{
    uint32_t adjust = nv4_ramin_read32(nv4, inst << 4) >> 20;

    if (offset < adjust)
        return NV4_DMA_FAULT;
    return nv4_dma_read(nv4, inst, offset - adjust, buf, len);
}

int
nv4_dma_write(nv4_t *nv4, uint32_t inst, uint32_t offset, const uint8_t *buf, uint32_t len)
{
    while (len) {
        uint32_t addr;
        int      target;
        uint32_t chunk = nv4_dma_page_left(nv4, inst, offset);

        if (chunk > len)
            chunk = len;
        if (nv4_dma_translate(nv4, inst, offset, 1, &addr, &target) != NV4_DMA_OK)
            return NV4_DMA_FAULT;
        if (target == NV4_DMA_TARGET_VRAM) {
            /* Notifiers need not cut unrelated 3D batches, but their
               VRAM writes must still respect batches and deferred blits. */
            uint32_t lo = addr & nv4->vram_mask;
            if ((uint64_t) lo + chunk > nv4->vram_size)
                nv4_3d_access(nv4, 0, nv4->vram_mask, NV4_SYNC_LFB);
            else
                nv4_3d_access(nv4, lo, lo + chunk - 1, NV4_SYNC_LFB);

            for (uint32_t i = 0; i < chunk; i++)
                nv4->svga.vram[(addr + i) & nv4->vram_mask] = buf[i];
            for (uint32_t a = addr & ~0xfffu; a < addr + chunk; a += 0x1000)
                nv4->svga.changedvram[(a & nv4->vram_mask) >> 12] = nv4->svga.monitor->mon_changeframecount;
        } else {
            uint32_t n = nv4->dbg_sysw_n++ & 7;

            nv4->dbg_sysw[n].inst   = inst;
            nv4->dbg_sysw[n].offset = offset;
            nv4->dbg_sysw[n].addr   = addr;
            nv4->dbg_sysw[n].len    = chunk;
            dma_bm_write(addr, buf, chunk, 4);
        }
        buf += chunk;
        offset += chunk;
        len -= chunk;
    }
    return NV4_DMA_OK;
}

int
nv4_dma_read32(nv4_t *nv4, uint32_t inst, uint32_t offset, uint32_t *val)
{
    uint8_t b[4];

    if (nv4_dma_read(nv4, inst, offset, b, 4) != NV4_DMA_OK)
        return NV4_DMA_FAULT;
    *val = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t) b[3] << 24);
    return NV4_DMA_OK;
}

int
nv4_dma_write32(nv4_t *nv4, uint32_t inst, uint32_t offset, uint32_t val)
{
    uint8_t b[4] = { val, val >> 8, val >> 16, val >> 24 };

    return nv4_dma_write(nv4, inst, offset, b, 4);
}
