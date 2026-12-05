/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Matrox Mystique/G100/G200 -- the 3D trapezoids' GPU lane
 *          ("Draw 3D on the host GPU (Vulkan)", the gpu_raster option).
 *
 *          vid_mga.c walks a TRAP or TEXTURE_TRAP (ATYPE I/ZI, 16/32 bpp)
 *          on the CPU and hands over one state and one span per visible row
 *          (mga_gpu_add). The trapezoids collect in a batch; the batch goes
 *          to the GPU when the drawing FIFO runs dry, when a primitive the
 *          lane does not take comes, at vsync, or when the CPU reaches VRAM
 *          a batch uses (mga_gpu_access). The Vulkan kernel
 *          (vid_mga_gpu.comp) writes the bytes blit_trap() and
 *          blit_texture_trap() would.
 *
 *          Order inside a batch: the kernel runs each row (one ydst_lin)
 *          serially, in submission order, and the rows at the same time.
 *          So no two rows may touch the same bytes unless both only read:
 *          an owner map (one word per 16 bytes of VRAM) records the row
 *          that reads or writes each piece; a trapezoid that would break
 *          that ends the batch and starts the next, and one that breaks it
 *          by itself is drawn on the CPU. Textures are read by every row:
 *          their ranges are kept apart, and a page the batch writes may not
 *          be a texture's.
 *
 *          VRAM: a batch uploads every page it touches when it is sent (the
 *          one before it is waited for first: one batch in flight), and the
 *          pages it writes come back when it is done. touch[] says which
 *          pages the batches use (bit 0 written, bit 1 read) for
 *          mga_gpu_access().
 *
 *          MGA_GPU_VERIFY=1 draws every batch again on the CPU (the
 *          snapshots vid_mga.c gives, through the original functions) on a
 *          copy of the pages taken when it was sent, and compares the pages
 *          it wrote. The GPU's bytes are kept.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/device.h>
#include <beige/thread.h>
#include <beige/plat_unused.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_mga_gpu.h>

#ifndef MGA_GPU_HAVE_VULKAN

mga_gpu_t *
mga_gpu_init(UNUSED(uint8_t **vram), UNUSED(size_t vram_alloc), UNUSED(uint32_t vram_size), UNUSED(svga_t *svga),
             UNUSED(mga_gpu_replay_t replay), UNUSED(void *priv), UNUSED(size_t snap_size))
{
    pclog("MGA GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}
void
mga_gpu_close(UNUSED(mga_gpu_t *g))
{
}
int
mga_gpu_verifying(UNUSED(const mga_gpu_t *g))
{
    return 0;
}
int
mga_gpu_add(UNUSED(mga_gpu_t *g), UNUSED(const mga_gpu_state_t *st), UNUSED(const uint8_t *lut), UNUSED(uint32_t tlo),
            UNUSED(uint32_t thi), UNUSED(const mga_gpu_span_t *sp), UNUSED(int nsp), UNUSED(const void *snap))
{
    return 0;
}
void
mga_gpu_submit(UNUSED(mga_gpu_t *g))
{
}
void
mga_gpu_sync_all(UNUSED(mga_gpu_t *g))
{
}
uint8_t *
mga_gpu_touch(UNUSED(mga_gpu_t *g))
{
    static uint8_t none[4096];
    return none;
}
void
mga_gpu_cpu(UNUSED(mga_gpu_t *g), UNUSED(int why))
{
}

#else

#    include <beige/vid_mga_gpu_vk.h>
#    include <beige/mga_gpu_spv.h>

#    define MGA_STATES 1024
#    define MGA_SPANS  32768
#    define MGA_ROWS   16384
#    define MGA_PALS   128
#    define MGA_TEXES  64
#    define MGA_PAGES  4096 /* 16 MB */
#    define TAB_U32    640  /* k/255. (512), Bayer (128); palettes after */
#    define ROW_HASH   32768
#    define SHARED     0x7fffu
#    define WRITTEN    0x8000u

_Static_assert(sizeof(mga_gpu_state_t) == 34 * 4, "mga_gpu_state_t layout");
_Static_assert(sizeof(mga_gpu_span_t) == 20 * 4, "mga_gpu_span_t layout");

static const char *const cpu_why[MGA_GPU_CPU_COUNT] = {
    "ATYPE not I/ZI/RPL/RSTR/BLK (or a TEXTURE_TRAP not I/ZI)", "8 or 24 bpp", "texture format 5-7", "TEXCTL mode", "texture width/height shift",
    "fog colour past 24 bits", "Z rows misaligned or past VRAM", "rows wrap around VRAM", "its rows alias",
    "more rows than a batch", "a 2D row past x 32767"
};

struct mga_gpu_t {
    mga_vk_t vk;
    mutex_t    *lock;
    uint8_t   **vram;
    uint32_t    vram_size, vmask;
    svga_t     *svga;

    mga_gpu_replay_t replay;
    void            *rpriv;
    size_t           snap_size;
    int              verify;

    /* the batch being recorded */
    mga_gpu_state_t *st;
    uint8_t         *snaps;
    int              nst;
    uint32_t        *pal; /* MGA_PALS x 256 */
    int              npal;
    uint8_t          last_lut[768];
    mga_gpu_span_t  *sp;
    int              nsp;
    int              nrows;
    uint32_t         row_count[MGA_ROWS];
    uint32_t         row_first[MGA_ROWS];
    uint16_t         add_rows[MGA_ROWS];
    uint32_t         hkey[ROW_HASH];
    uint32_t         hkey2[ROW_HASH]; /* the row's Z start and widths: see row_of() */
    uint16_t         hrow[ROW_HASH];
    uint32_t         hgen[ROW_HASH];
    uint32_t         bgen; /* the batch's number, for hgen */
    int              xmin, xmax;
    uint32_t        *own;
    uint32_t         ogen;
    uint32_t         tlo[MGA_TEXES], thi[MGA_TEXES];
    int              ntex;
    uint8_t          bpg[MGA_PAGES]; /* this batch's pages: 1 written, 2 read */
    uint16_t         pages[MGA_PAGES];
    int              npages;

    /* the batch in flight */
    int              fly;
    mga_vk_slot_t *fslot;
    uint16_t         fpages[MGA_PAGES];
    uint8_t          fflag[MGA_PAGES];
    int              nfpages;
    uint8_t         *fsnaps;
    int              fnst;
    uint8_t         *vpre; /* verify: the pages as sent */
    int              next;

    uint8_t touch[MGA_PAGES];

    VkBufferCopy up[MGA_PAGES], down[MGA_PAGES];
    uint32_t     tab[TAB_U32];

    uint64_t batches, traps, spans, rows, cpu[MGA_GPU_CPU_COUNT], submit_fail;
    uint64_t up_bytes, down_bytes, us_wait, us_send;
    uint64_t v_batches, v_bad_pages, v_bad_bytes;
};

static void
batch_reset(mga_gpu_t *g)
{
    for (int i = 0; i < g->npages; i++)
        g->bpg[g->pages[i]] = 0;
    g->npages = 0;
    g->nst = g->nsp = g->npal = g->nrows = g->ntex = 0;
    g->xmin = INT32_MAX;
    g->xmax = INT32_MIN;
    if (++g->bgen == 0) {
        memset(g->hgen, 0, sizeof(g->hgen));
        g->bgen = 1;
    }
    if (++g->ogen == 0x10000) {
        memset(g->own, 0, (g->vram_size >> 4) * sizeof(uint32_t));
        g->ogen = 1;
    }
}

/* touch[] from the batch being recorded and the one in flight */
static void
touch_rebuild(mga_gpu_t *g)
{
    memcpy(g->touch, g->bpg, sizeof(g->touch));
    if (g->fly)
        for (int i = 0; i < g->nfpages; i++)
            g->touch[g->fpages[i]] |= g->fflag[i];
}

static void
page_mark(mga_gpu_t *g, uint32_t lo, uint32_t hi, uint8_t f)
{
    for (uint32_t p = lo >> 12; p <= ((hi - 1) >> 12); p++) {
        if (!g->bpg[p])
            g->pages[g->npages++] = p;
        g->bpg[p] |= f;
        g->touch[p] |= f;
    }
}

/* Row <id> (1-based) reads or writes [lo, hi): 0 if another row has it
   in a way the kernel's order cannot keep. */
static int
own_mark(mga_gpu_t *g, uint32_t lo, uint32_t hi, int write, uint32_t id)
{
    const uint32_t tag = g->ogen << 16;

    for (uint32_t c = lo >> 4; c <= ((hi - 1) >> 4); c++) {
        const uint32_t e = g->own[c];
        uint32_t       oid;

        if ((e & 0xffff0000u) != tag) {
            g->own[c] = tag | (write ? WRITTEN : 0) | id;
            continue;
        }
        oid = e & SHARED;
        if (oid == id) {
            if (write)
                g->own[c] = e | WRITTEN;
            continue;
        }
        if (!write && !(e & WRITTEN)) {
            g->own[c] = (e & ~SHARED) | SHARED;
            continue;
        }
        return 0;
    }
    return 1;
}

/* The kernel's row: the spans it runs one after another, pixel x of each
   on the same invocation. That keeps their order only where every span
   puts pixel x on the same bytes, so a row is one ydst_lin with one
   colour width and one Z mapping (<key2>: zrow and the widths), not just
   one ydst_lin. */
static int
row_of(mga_gpu_t *g, uint32_t ydst_lin, uint32_t key2)
{
    uint32_t h = ((ydst_lin ^ (key2 * 0x9e3779b1u)) * 2654435761u) >> 17;

    for (;;) {
        h &= ROW_HASH - 1;
        if (g->hgen[h] != g->bgen) {
            g->hgen[h]          = g->bgen;
            g->hkey[h]          = ydst_lin;
            g->hkey2[h]         = key2;
            g->hrow[h]          = g->nrows;
            g->row_count[g->nrows] = 0;
            return g->nrows++;
        }
        if ((g->hkey[h] == ydst_lin) && (g->hkey2[h] == key2))
            return g->hrow[h];
        h++;
    }
}

/* The trapezoid's accesses into the batch: -1 when it cannot be batched at
   all (why set), 0 when it conflicts with the batch, 1 when marked. */
static int
add_marks(mga_gpu_t *g, const mga_gpu_state_t *st, uint32_t tlo, uint32_t thi, const mga_gpu_span_t *sp, int nsp,
          uint16_t *rows, int *why)
{
    const uint32_t bpp = (st->flags & MGA_GS_DEST32) ? 4 : 2;
    const uint32_t zs  = (st->flags & MGA_GS_ZWIDTH) ? 4 : 2;
    const int      zw  = !!(st->flags & MGA_GS_ZWRITE);
    const int      zon = zw || st->zmode; /* without either, Z is never read */

    /* owner ids 2 row + 1 (colour) and 2 row + 2 (Z) stay below SHARED */
    if (g->nrows + nsp > MGA_ROWS - 1)
        return 0;
    for (int i = 0; i < nsp; i++) {
        const mga_gpu_span_t *s  = &sp[i];
        const uint32_t        n  = (uint32_t) (s->cx1 - s->cx0 + 1);
        const uint32_t        c0 = ((s->ydst_lin + (uint32_t) s->cx0) & (g->vmask / bpp)) * bpp;
        const uint32_t        c1 = c0 + n * bpp;
        const uint32_t        z0 = s->zrow + (uint32_t) s->cx0 * zs;
        const uint32_t        z1 = z0 + n * zs;
        uint32_t              id;

        if (c1 > g->vram_size) {
            *why = MGA_GPU_CPU_WRAP;
            return -1;
        }
        if (zon && ((s->zrow & (zs - 1)) || (z1 > g->vram_size))) {
            *why = MGA_GPU_CPU_ZALIGN;
            return -1;
        }
        if (zon && (c0 < z1) && (z0 < c1)) {
            *why = MGA_GPU_CPU_ALIAS;
            return -1;
        }
        for (int t = 0; t < g->ntex; t++) {
            if (((c0 < g->thi[t]) && (g->tlo[t] < c1)) || (zw && (z0 < g->thi[t]) && (g->tlo[t] < z1)))
                return 0;
        }
        /* the row's mapping: colour width, and with Z its start and width */
        rows[i] = row_of(g, s->ydst_lin, (zon ? ((s->zrow << 4) | 4u | ((zs == 4) ? 2u : 0u)) : 0u) | (bpp == 4));
        if ((rows[i] + 1) * 2u >= SHARED)
            return 0;
        /* colour and Z own their bytes apart: a span's colour bytes may be
           another span's Z bytes at another x, on another invocation */
        id = rows[i] * 2u + 1u;
        if (!own_mark(g, c0, c1, 1, id) || (zon && !own_mark(g, z0, z1, zw, id + 1u)))
            return 0;
        page_mark(g, c0, c1, 3);
        if (zon)
            page_mark(g, z0, z1, zw ? 3 : 2);
    }
    if (thi) {
        if (g->ntex >= MGA_TEXES)
            return 0;
        for (uint32_t p = tlo >> 12; p <= ((thi - 1) >> 12); p++)
            if (g->bpg[p] & 1)
                return 0;
        page_mark(g, tlo, thi, 2);
        g->tlo[g->ntex] = tlo;
        g->thi[g->ntex] = thi;
        g->ntex++;
    }
    return 1;
}

static int
pg_cmp(const void *a, const void *b)
{
    return (int) *(const uint16_t *) a - (int) *(const uint16_t *) b;
}

/* runs of the pages in <list> whose flag has <f> */
static int
runs(mga_gpu_t *g, const uint16_t *list, int n, const uint8_t *flag, int by_index, uint8_t f, VkBufferCopy *out)
{
    int nr = 0;

    for (int i = 0; i < n; i++) {
        const uint8_t fl = by_index ? flag[i] : flag[list[i]];
        const VkDeviceSize a = (VkDeviceSize) list[i] << 12;

        if (!(fl & f))
            continue;
        if (nr && ((out[nr - 1].srcOffset + out[nr - 1].size) == a))
            out[nr - 1].size += 4096;
        else {
            out[nr].srcOffset = out[nr].dstOffset = a;
            out[nr].size                          = 4096;
            nr++;
        }
    }
    (void) g;
    return nr;
}

static void
verify(mga_gpu_t *g)
{
    uint8_t *v = *g->vram;

    g->replay(g->rpriv, g->vpre, g->fsnaps, g->fnst);
    g->v_batches++;
    for (int i = 0; i < g->nfpages; i++) {
        const uint32_t a = (uint32_t) g->fpages[i] << 12;
        int            bad = 0;

        if (!(g->fflag[i] & 1) || !memcmp(v + a, g->vpre + a, 4096))
            continue;
        for (int b = 0; b < 4096; b++) {
            if (v[a + b] != g->vpre[a + b]) {
                if (g->v_bad_bytes + bad < 16)
                    mga_vk_log("MGA GPU verify: batch %llu, byte %06X: GPU %02X, CPU %02X\n",
                               (unsigned long long) g->batches, a + b, v[a + b], g->vpre[a + b]);
                bad++;
            }
        }
        g->v_bad_pages++;
        g->v_bad_bytes += bad;
    }
}

/* Wait for the batch in flight and take its pages back. */
static void
complete(mga_gpu_t *g)
{
    mga_vk_slot_t *sl = g->fslot;
    uint64_t          t0 = mga_vk_now_us();
    int               nd;

    if (!g->fly)
        return;
    g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    g->us_wait += mga_vk_now_us() - t0;
    nd = runs(g, g->fpages, g->nfpages, g->fflag, 1, 1, g->down);
    if (!g->vk.vram_import) {
        const uint8_t *stage = (const uint8_t *) g->vk.b[MGA_VK_B_VSTAGE].map;
        for (int i = 0; i < nd; i++)
            memcpy(*g->vram + g->down[i].srcOffset, stage + g->down[i].srcOffset, g->down[i].size);
    }
    for (int i = 0; i < nd; i++)
        g->down_bytes += g->down[i].size;
    for (int i = 0; i < g->nfpages; i++)
        if (g->fflag[i] & 1)
            g->svga->changedvram[g->fpages[i]] = g->svga->monitor->mon_changeframecount;
    if (g->verify)
        verify(g);
    g->fly = 0;
    touch_rebuild(g);
}

static void
submit_locked(mga_gpu_t *g)
{
    mga_vk_slot_t *sl;
    mga_gpu_span_t   *gsp;
    uint32_t         *grow, *gtab;
    uint32_t         *first = g->row_first;
    uint32_t          at = 0, pc[4];
    int               nup, nd, chunks;
    VkCommandBuffer   cb;
    uint64_t          t0;
    uint8_t          *tmp;

    if (!g->nst)
        return;
    complete(g);
    t0 = mga_vk_now_us();
    sl = g->fslot = &g->vk.slot[g->next];
    g->next       = (g->next + 1) % g->vk.nslots;

    /* records: states, tables + palettes, spans by row, rows */
    memcpy(sl->rech[MGA_VK_R_STATES].map, g->st, sizeof(mga_gpu_state_t) * g->nst);
    gtab = (uint32_t *) sl->rech[MGA_VK_R_TRIS].map;
    memcpy(gtab, g->tab, sizeof(g->tab));
    memcpy(gtab + TAB_U32, g->pal, (size_t) g->npal * 1024);
    grow = (uint32_t *) sl->rech[MGA_VK_R_ROWS].map;
    for (int r = 0; r < g->nrows; r++) {
        first[r]        = at;
        grow[r * 2]     = at;
        grow[r * 2 + 1] = g->row_count[r];
        at += g->row_count[r];
    }
    gsp = (mga_gpu_span_t *) sl->rech[MGA_VK_R_SPANS].map;
    for (int i = 0; i < g->nsp; i++)
        gsp[first[g->sp[i].row]++] = g->sp[i];

    /* pages in, sorted */
    qsort(g->pages, g->npages, sizeof(uint16_t), pg_cmp);
    nup = runs(g, g->pages, g->npages, g->bpg, 0, 3, g->up);
    if (!g->vk.vram_import) {
        uint8_t *stage = (uint8_t *) g->vk.b[MGA_VK_B_VSTAGE].map;
        for (int i = 0; i < nup; i++)
            memcpy(stage + g->up[i].srcOffset, *g->vram + g->up[i].srcOffset, g->up[i].size);
    }
    for (int i = 0; i < nup; i++)
        g->up_bytes += g->up[i].size;
    nd = runs(g, g->pages, g->npages, g->bpg, 0, 1, g->down);
    if (g->verify)
        for (int i = 0; i < nup; i++)
            memcpy(g->vpre + g->up[i].srcOffset, *g->vram + g->up[i].srcOffset, g->up[i].size);

    chunks = (g->xmax - g->xmin) / 64 + 1;
    cb     = sl->cb;
    {
        VkCommandBufferBeginInfo bi    = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si    = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             rc[4] = {
            { 0, 0, sizeof(mga_gpu_state_t) * g->nst },
            { 0, 0, (TAB_U32 + (VkDeviceSize) g->npal * 256) * 4 },
            { 0, 0, sizeof(mga_gpu_span_t) * g->nsp },
            { 0, 0, (VkDeviceSize) g->nrows * 8 }
        };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[MGA_VK_B_VSTAGE].buf, g->vk.b[MGA_VK_B_VRAM].buf, nup, g->up);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        mga_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        pc[0] = g->nrows;
        pc[1] = (uint32_t) g->xmin;
        pc[2] = g->vmask;
        pc[3] = 0;
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        g->vk.vkCmdDispatch(cb, g->nrows, chunks, 1);
        mga_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (nd)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[MGA_VK_B_VRAM].buf, g->vk.b[MGA_VK_B_VSTAGE].buf, nd, g->down);
        mga_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            /* drawn on the CPU instead */
            g->submit_fail++;
            mga_vk_fallback(&g->vk, MGA_VK_FB_SUBMIT);
            g->replay(g->rpriv, *g->vram, g->snaps, g->nst);
            for (int i = 0; i < g->npages; i++)
                if (g->bpg[g->pages[i]] & 1)
                    g->svga->changedvram[g->pages[i]] = g->svga->monitor->mon_changeframecount;
            batch_reset(g);
            touch_rebuild(g);
            return;
        }
    }

    /* the batch is in flight: its pages and snapshots go with it */
    g->fly     = 1;
    g->nfpages = g->npages;
    for (int i = 0; i < g->npages; i++) {
        g->fpages[i] = g->pages[i];
        g->fflag[i]  = g->bpg[g->pages[i]];
    }
    tmp       = g->fsnaps;
    g->fsnaps = g->snaps;
    g->snaps  = tmp;
    g->fnst   = g->nst;
    g->batches++;
    g->traps += g->nst;
    g->spans += g->nsp;
    g->rows += g->nrows;
    batch_reset(g);
    touch_rebuild(g);
    g->us_send += mga_vk_now_us() - t0;
}

void
mga_gpu_submit(mga_gpu_t *g)
{
    thread_wait_mutex(g->lock);
    submit_locked(g);
    thread_release_mutex(g->lock);
}

void
mga_gpu_sync_all(mga_gpu_t *g)
{
    thread_wait_mutex(g->lock);
    submit_locked(g);
    complete(g);
    thread_release_mutex(g->lock);
}

uint8_t *
mga_gpu_touch(mga_gpu_t *g)
{
    return g->touch;
}

int
mga_gpu_verifying(const mga_gpu_t *g)
{
    return g->verify;
}

void
mga_gpu_cpu(mga_gpu_t *g, int why)
{
    if ((why < 0) || (why >= MGA_GPU_CPU_COUNT))
        return;
    if (!g->cpu[why]++)
        mga_vk_log("MGA GPU: a trapezoid drawn on the CPU: %s\n", cpu_why[why]);
}

static int
add_try(mga_gpu_t *g, const mga_gpu_state_t *st, const uint8_t *lut, uint32_t tlo, uint32_t thi, const mga_gpu_span_t *sp,
        int nsp, const void *snap, int *why)
{
    uint16_t *rows = g->add_rows;
    int       r, pal = 0;

    if ((g->nst >= MGA_STATES) || (g->nsp + nsp > MGA_SPANS))
        return 0;
    if (((st->texctl & 7) <= 1) && (st->flags & MGA_GS_TEX)) {
        if (!g->npal || memcmp(g->last_lut, lut, 768)) {
            if (g->npal >= MGA_PALS)
                return 0;
            for (int i = 0; i < 256; i++)
                g->pal[g->npal * 256 + i] = lut[i * 3] | (lut[i * 3 + 1] << 8) | ((uint32_t) lut[i * 3 + 2] << 16);
            memcpy(g->last_lut, lut, 768);
            g->npal++;
        }
        pal = g->npal - 1;
    }
    r = add_marks(g, st, tlo, thi, sp, nsp, rows, why);
    if (r <= 0)
        return r;

    g->st[g->nst]     = *st;
    g->st[g->nst].pal = pal;
    memcpy(g->snaps + g->snap_size * g->nst, snap, g->snap_size);
    for (int i = 0; i < nsp; i++) {
        mga_gpu_span_t *o = &g->sp[g->nsp + i];

        *o       = sp[i];
        o->state = g->nst;
        o->row   = rows[i];
        g->row_count[rows[i]]++;
        if (sp[i].cx0 < g->xmin)
            g->xmin = sp[i].cx0;
        if (sp[i].cx1 > g->xmax)
            g->xmax = sp[i].cx1;
    }
    g->nsp += nsp;
    g->nst++;
    return 1;
}

int
mga_gpu_add(mga_gpu_t *g, const mga_gpu_state_t *st, const uint8_t *lut, uint32_t tlo, uint32_t thi,
            const mga_gpu_span_t *sp, int nsp, const void *snap)
{
    int why = MGA_GPU_CPU_ALIAS, r;

    if ((nsp > MGA_SPANS) || (nsp > MGA_ROWS)) {
        mga_gpu_cpu(g, MGA_GPU_CPU_BIG);
        return 0;
    }
    if (thi > g->vram_size) {
        mga_gpu_cpu(g, MGA_GPU_CPU_WRAP);
        return 0;
    }
    thread_wait_mutex(g->lock);
    r = add_try(g, st, lut, tlo, thi, sp, nsp, snap, &why);
    if (!r && g->nst) {
        /* conflicts with the batch, or no room: a new one */
        submit_locked(g);
        r = add_try(g, st, lut, tlo, thi, sp, nsp, snap, &why);
    }
    if (r <= 0) {
        /* nothing of it stays marked (the batch is empty, or was) */
        if (!g->nst) {
            batch_reset(g);
            touch_rebuild(g);
        }
        thread_release_mutex(g->lock);
        mga_gpu_cpu(g, why);
        return 0;
    }
    thread_release_mutex(g->lock);
    return 1;
}

mga_gpu_t *
mga_gpu_init(uint8_t **vram, size_t vram_alloc, uint32_t vram_size, svga_t *svga, mga_gpu_replay_t replay, void *priv,
             size_t snap_size)
{
    mga_gpu_t             *g = (mga_gpu_t *) calloc(1, sizeof(mga_gpu_t));
    const mga_vk_desc_t d = {
        .tag        = "MGA GPU",
        .app_name   = "Beige Matrox",
        .vram_size  = vram_size,
        .tex_arena  = 4096,
        .rec_size   = { sizeof(mga_gpu_state_t) * MGA_STATES, (TAB_U32 + MGA_PALS * 256) * 4, sizeof(mga_gpu_span_t) * MGA_SPANS,
                        8 * MGA_ROWS },
        .spv        = (const uint32_t *) mga_gpu_spv,
        .spv_size   = sizeof(mga_gpu_spv),
        .queries    = 0,
        .slots      = 2,
        .push_size  = 16,
        .vram       = vram,
        .vram_alloc = vram_alloc,
        .float64    = 1
    };
    const char *env = getenv("MGA_GPU_VERIFY");

    if (!g)
        return NULL;
    if ((vram_size > (MGA_PAGES << 12)) || (vram_size & (vram_size - 1))) {
        pclog("MGA GPU: %u bytes of VRAM not supported, 3D stays on the CPU\n", vram_size);
        free(g);
        return NULL;
    }
    g->vram_size = vram_size;
    g->vmask     = vram_size - 1;
    g->vram      = vram;
    g->svga      = svga;
    g->replay    = replay;
    g->rpriv     = priv;
    g->snap_size = snap_size;
    g->verify    = env && (*env == '1');
    g->st        = calloc(MGA_STATES, sizeof(mga_gpu_state_t));
    g->sp        = calloc(MGA_SPANS, sizeof(mga_gpu_span_t));
    g->pal       = calloc(MGA_PALS * 256, 4);
    g->snaps     = calloc(MGA_STATES, snap_size);
    g->fsnaps    = calloc(MGA_STATES, snap_size);
    g->own       = calloc(vram_size >> 4, 4);
    g->vpre      = g->verify ? calloc(vram_size + 4096, 1) : NULL;
    if (!g->st || !g->sp || !g->pal || !g->snaps || !g->fsnaps || !g->own || (g->verify && !g->vpre)
        || !mga_vk_open(&g->vk, &d)) {
        free(g->st);
        free(g->sp);
        free(g->pal);
        free(g->snaps);
        free(g->fsnaps);
        free(g->own);
        free(g->vpre);
        free(g);
        return NULL;
    }
    g->lock = thread_create_mutex();

    /* k/255. and the Bayer test, as vid_mga.c computes them */
    for (int k = 0; k < 256; k++) {
        const double v = k / 255.;
        memcpy(&g->tab[k * 2], &v, 8);
    }
    {
        static const double bayer[4][4] = {
            { 0.0, 8. / 16., 2. / 16., 10. / 16. },
            { 12. / 16., 4. / 16., 14. / 16., 6. / 16. },
            { 3. / 16., 11. / 16., 1. / 16., 9. / 16. },
            { 15. / 16., 7. / 16., 13. / 16., 5. / 16. },
        };
        for (int a = 0; a < 256; a++) {
            uint32_t bits = 0;
            for (int i = 0; i < 16; i++)
                if (((a) / 255.) >= bayer[i >> 2][i & 3])
                    bits |= 1u << i;
            g->tab[512 + (a >> 1)] |= bits << ((a & 1) * 16);
        }
    }
    g->bgen = 0;
    g->ogen = 0;
    batch_reset(g);
    pclog("MGA GPU: 3D trapezoids on the host GPU%s\n", g->verify ? ", every batch verified on the CPU" : "");
    return g;
}

void
mga_gpu_close(mga_gpu_t *g)
{
    uint64_t ncpu = 0;

    if (!g)
        return;
    mga_gpu_sync_all(g);
    for (int i = 0; i < MGA_GPU_CPU_COUNT; i++)
        ncpu += g->cpu[i];
    mga_vk_log("MGA GPU: %llu batches, %llu trapezoids (%llu spans, %llu rows) on the GPU, %llu on the CPU; "
               "%llu KB up, %llu KB down, sending %llu us, waiting %llu us\n",
               (unsigned long long) g->batches, (unsigned long long) g->traps, (unsigned long long) g->spans,
               (unsigned long long) g->rows, (unsigned long long) ncpu, (unsigned long long) (g->up_bytes >> 10),
               (unsigned long long) (g->down_bytes >> 10), (unsigned long long) g->us_send, (unsigned long long) g->us_wait);
    for (int i = 0; i < MGA_GPU_CPU_COUNT; i++)
        if (g->cpu[i])
            mga_vk_log("MGA GPU:   on the CPU, %s: %llu\n", cpu_why[i], (unsigned long long) g->cpu[i]);
    if (g->verify)
        mga_vk_log("MGA GPU verify: %llu batches compared, %llu pages differed (%llu bytes)\n",
                   (unsigned long long) g->v_batches, (unsigned long long) g->v_bad_pages, (unsigned long long) g->v_bad_bytes);
    mga_vk_fallbacks(&g->vk, 1);
    mga_vk_close(&g->vk);
    thread_close_mutex(g->lock);
    free(g->st);
    free(g->sp);
    free(g->pal);
    free(g->snaps);
    free(g->fsnaps);
    free(g->own);
    free(g->vpre);
    free(g);
}

#endif
