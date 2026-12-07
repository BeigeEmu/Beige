/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          S3 Savage3D/Savage4 -- the 3D engine's GPU lane.
 *
 *          vid_s3_savage.c sets each triangle up as the CPU renderer does
 *          and hands it here as records (vid_s3_savage_gpu.h); the lane
 *          batches them and draws a batch with one Vulkan compute dispatch
 *          (vid_s3_savage_gpu.comp) over a mirror of VRAM, through the
 *          its own Vulkan plumbing (vid_s3_savage_vk.c).
 *
 *          A batch is drawn when the emulator next looks at VRAM (the
 *          caller's sync points) and waited for there: the mirror gets the
 *          bytes the batch reads (its surfaces' and textures' ranges) from
 *          svga.vram first, and svga.vram the surfaces' bytes back. The
 *          screen is cut into 8x8 tiles, one workgroup each, an invocation
 *          a pixel walking its tile's triangles in order: overlapping
 *          triangles land as they were sent. What a tile cannot express --
 *          a texture or palette inside a surface the batch writes, surfaces
 *          of different layouts sharing bytes -- either closes the batch
 *          first or, within one triangle, leaves that triangle to the CPU.
 *
 *          Textures and palettes in system (AGP) memory are copied into
 *          the arena when the triangle is queued, so the batch reads them
 *          as the CPU would have then.
 *
 *          The CPU renderer's level of detail is 0.5 log2f(rho), and
 *          log2f is the C library's: on Windows (ucrtbase) not correctly
 *          rounded. The kernel computes a series that matches a correctly
 *          rounded log2 on all but a known set of inputs, and takes those
 *          from a table of the host library's results: every positive
 *          float where the two differ, built once in the background (a few
 *          seconds on four threads) and kept in the global data folder.
 *          Until it is ready, triangles that need a level of detail are
 *          drawn on the CPU.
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
#include <math.h>
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include "vid_s3_savage_gpu.h"
#include "vid_s3_savage_gpu_math.h"

#ifdef SAVAGE_GPU_HAVE_VULKAN
#    include <beige/vid_s3_savage_vk.h>
#    include <beige/savage_gpu_spv.h>

/* ------------------------------------------------------------------------ */
/* log2f exceptions                                                          */
/* ------------------------------------------------------------------------ */

#    define SG_LOG2_CAP     (1u << 20) /* table room: 8 MB of the arena */
#    define SG_LOG2_THREADS 4
#    define SG_LOG2_MAGIC   0x32474c53u /* "SLG2" */
#    define SG_LOG2_END     0x7f800001u /* inputs 1 .. +infinity */

static struct {
    uint32_t    *keys, *vals;
    uint32_t     n;
    volatile int state; /* 0 not started, 1 building, 2 ready, -1 unusable */
    thread_t    *thread;
} sg_log2;

typedef struct {
    uint32_t  lo, hi;
    uint32_t *k, *v;
    uint32_t  n, cap;
} sg_log2_job_t;

static float (*volatile sg_log2f_fn)(float) = log2f; /* the library's, as vid_s3_savage.c calls it */

static inline uint32_t
sg_fbits(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

static inline float
sg_bitsf(uint32_t u)
{
    float f;

    memcpy(&f, &u, 4);
    return f;
}

static void
sg_log2_worker(void *p)
{
    sg_log2_job_t *j = (sg_log2_job_t *) p;

    for (uint32_t x = j->lo; x < j->hi; x++) {
        float    f = sg_bitsf(x);
        uint32_t a = sg_fbits(sg_log2f_fn(f));

        if (a == sg_fbits(sg_log2_base(f)))
            continue;
        if (j->n == j->cap) {
            j->cap = j->cap ? (j->cap << 1) : 4096;
            j->k   = (uint32_t *) realloc(j->k, j->cap * 4);
            j->v   = (uint32_t *) realloc(j->v, j->cap * 4);
        }
        j->k[j->n]   = x;
        j->v[j->n++] = a;
    }
}

static void
sg_log2_path(char *buf, size_t len)
{
    char   dir[1024];
    size_t l;

    plat_get_global_data_dir(dir, sizeof(dir));
    l = strlen(dir);
    snprintf(buf, len, "%s%ssavage-gpu-log2f.bin", dir, (l && ((dir[l - 1] == '/') || (dir[l - 1] == '\\'))) ? "" : "/");
}

/* The cached table, if it still holds for this host's log2f: every entry,
   and a million random inputs outside it. */
static int
sg_log2_load(void)
{
    char     path[1100];
    FILE    *f;
    uint32_t hdr[2];
    int      ok = 0;

    sg_log2_path(path, sizeof(path));
    if (!(f = plat_fopen(path, "rb")))
        return 0;
    if ((fread(hdr, 4, 2, f) == 2) && (hdr[0] == SG_LOG2_MAGIC) && (hdr[1] <= SG_LOG2_CAP)
        && (fread(sg_log2.keys, 4, hdr[1], f) == hdr[1]) && (fread(sg_log2.vals, 4, hdr[1], f) == hdr[1])) {
        uint32_t seed = 0x12345679u;

        ok = 1;
        for (uint32_t i = 0; ok && (i < hdr[1]); i++) {
            float x = sg_bitsf(sg_log2.keys[i]);

            if ((i && (sg_log2.keys[i] <= sg_log2.keys[i - 1])) || (sg_fbits(sg_log2f_fn(x)) != sg_log2.vals[i])
                || (sg_log2.vals[i] == sg_fbits(sg_log2_base(x))))
                ok = 0;
        }
        for (uint32_t i = 0; ok && (i < 1000000); i++) {
            uint32_t x, lo = 0, hi = hdr[1];

            seed = seed * 1664525u + 1013904223u;
            x    = 1 + (seed % (SG_LOG2_END - 1));
            while (lo < hi) {
                uint32_t mid = (lo + hi) >> 1;

                if (sg_log2.keys[mid] < x)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if ((lo < hdr[1]) && (sg_log2.keys[lo] == x))
                continue;
            if (sg_fbits(sg_log2f_fn(sg_bitsf(x))) != sg_fbits(sg_log2_base(sg_bitsf(x))))
                ok = 0;
        }
        if (ok)
            sg_log2.n = hdr[1];
    }
    fclose(f);
    return ok;
}

static void
sg_log2_build(UNUSED(void *p))
{
    uint64_t      t0 = savage_vk_now_us();
    sg_log2_job_t job[SG_LOG2_THREADS];
    thread_t     *th[SG_LOG2_THREADS];
    uint32_t      n = 0;

    if (sg_log2_load()) {
        pclog("Savage GPU: log2f table loaded, %u exceptions\n", sg_log2.n);
        sg_log2.state = 2;
        return;
    }
    memset(job, 0, sizeof(job));
    for (int i = 0; i < SG_LOG2_THREADS; i++) {
        job[i].lo = 1 + (uint32_t) (((uint64_t) (SG_LOG2_END - 1) * i) / SG_LOG2_THREADS);
        job[i].hi = 1 + (uint32_t) (((uint64_t) (SG_LOG2_END - 1) * (i + 1)) / SG_LOG2_THREADS);
        th[i]     = thread_create_named(sg_log2_worker, &job[i], "Savage log2f");
    }
    for (int i = 0; i < SG_LOG2_THREADS; i++)
        thread_wait(th[i]);
    for (int i = 0; i < SG_LOG2_THREADS; i++)
        n += job[i].n;
    if (n > SG_LOG2_CAP) {
        pclog("Savage GPU: log2f differs from the series on %u inputs, more than the table holds: levels of detail stay on the CPU\n", n);
        sg_log2.state = -1;
    } else {
        char  path[1100];
        FILE *f;

        n = 0;
        for (int i = 0; i < SG_LOG2_THREADS; i++) {
            memcpy(sg_log2.keys + n, job[i].k, job[i].n * 4);
            memcpy(sg_log2.vals + n, job[i].v, job[i].n * 4);
            n += job[i].n;
        }
        sg_log2.n = n;
        sg_log2_path(path, sizeof(path));
        if ((f = plat_fopen(path, "wb"))) {
            uint32_t hdr[2] = { SG_LOG2_MAGIC, n };

            fwrite(hdr, 4, 2, f);
            fwrite(sg_log2.keys, 4, n, f);
            fwrite(sg_log2.vals, 4, n, f);
            fclose(f);
        }
        pclog("Savage GPU: log2f table built, %u exceptions in %.1f s\n", n, (double) (savage_vk_now_us() - t0) / 1e6);
        sg_log2.state = 2;
    }
    for (int i = 0; i < SG_LOG2_THREADS; i++) {
        free(job[i].k);
        free(job[i].v);
    }
}

/* ------------------------------------------------------------------------ */
/* The lane                                                                  */
/* ------------------------------------------------------------------------ */

#    define SG_STATES     4096
#    define SG_TRIS       32768
#    define SG_ENTRIES    (4u << 20)
#    define SG_GRID       512 /* tiles a side: 4096 pixels */
#    define SG_TILES      (SG_GRID * SG_GRID)
#    define SG_RANGES     64
#    define SG_SYS        256
#    define SG_ARENA_BASE (SG_LOG2_CAP * 8)
#    define SG_ARENA      (SG_ARENA_BASE + (40u << 20))

typedef struct {
    uint32_t lo, hi, key;
} sg_range_t;

static const char *const sg_fb_names[SAVAGE_GPU_FB_COUNT] = {
    "the log2f table is not ready",
    "the log2f table is unusable",
    "a surface or texture runs past the end of VRAM",
    "a surface is narrower than the triangle (its addresses alias)",
    "a texture or palette lies in a surface the triangle draws",
    "the triangle's colour and depth surfaces share bytes",
    "its system memory textures do not fit the arena",
    "a batch's records are full with nothing in it",
    "vkQueueSubmit failed"
};

struct savage_gpu_t {
    savage_vk_t vk;
    uint32_t    vram_size;

    /* the batch */
    int                nstates, ntris;
    uint32_t           nentries;
    savage_gpu_state_t last; /* the last state queued */
    int16_t           *tx0, *tx1, *ty0, *ty1;
    int                gx0, gx1, gy0, gy1; /* its tiles */
    sg_range_t         rd[SG_RANGES], wr[SG_RANGES];
    int                nrd, nwr;
    uint32_t           sys_addr[SG_SYS], sys_size[SG_SYS], sys_off[SG_SYS];
    const void        *sys_src[SG_SYS];
    int                nsys;
    uint32_t           arena; /* bytes of the arena used past SG_ARENA_BASE */
    int                lod;   /* a triangle needs the log2f table */
    int                log2_up;

    /* the last batch drawn: what it wrote */
    sg_range_t done[SG_RANGES * 2];
    int        ndone;

    uint32_t *cell; /* SG_TILES: a cell's count, then its tile */
    sg_range_t merge[SG_RANGES * 3];

    uint64_t batches, tris, entries, up_bytes, down_bytes, us;
    uint64_t fb[SAVAGE_GPU_FB_COUNT];
};

static int
sg_overlap(uint32_t alo, uint32_t ahi, uint32_t blo, uint32_t bhi)
{
    return (alo < bhi) && (blo < ahi);
}

void
savage_gpu_fallback(savage_gpu_t *g, int why)
{
    if (!g || (why < 0) || (why >= SAVAGE_GPU_FB_COUNT))
        return;
    if (!g->fb[why]++)
        savage_vk_log("Savage GPU: a triangle drawn on the CPU: %s (logged once; totals at close)\n", sg_fb_names[why]);
}

savage_gpu_t *
savage_gpu_open(uint32_t vram_size)
{
    savage_gpu_t          *g = (savage_gpu_t *) calloc(1, sizeof(savage_gpu_t));
    const savage_vk_desc_t d = {
        .tag       = "Savage GPU",
        .app_name  = "Beige S3 Savage",
        .vram_size = vram_size,
        .tex_arena = SG_ARENA,
        .rec_size  = { sizeof(savage_gpu_state_t) * SG_STATES, sizeof(savage_gpu_tri_t) * SG_TRIS, 4ull * SG_ENTRIES,
                       sizeof(savage_gpu_tile_t) * SG_TILES },
        .spv       = (const uint32_t *) savage_gpu_spv,
        .spv_size  = sizeof(savage_gpu_spv),
        .queries   = 0,
        .slots     = 1,
        .push_size = sizeof(savage_gpu_push_t),
        .vram      = NULL,
        .int64     = 1,
        .float64   = 1
    };

    if (!g)
        return NULL;
    if (!savage_vk_open(&g->vk, &d)) {
        free(g);
        return NULL;
    }
    g->vram_size = vram_size;
    g->tx0       = (int16_t *) malloc(SG_TRIS * 2);
    g->tx1       = (int16_t *) malloc(SG_TRIS * 2);
    g->ty0       = (int16_t *) malloc(SG_TRIS * 2);
    g->ty1       = (int16_t *) malloc(SG_TRIS * 2);
    g->cell      = (uint32_t *) calloc(SG_TILES, 4);

    /* the log2f table, once per run */
    if (!sg_log2.state) {
        sg_log2.keys = (uint32_t *) malloc(SG_LOG2_CAP * 4);
        sg_log2.vals = (uint32_t *) malloc(SG_LOG2_CAP * 4);
        sg_log2.state = 1;
        sg_log2.thread = thread_create_named(sg_log2_build, NULL, "Savage log2f table");
    }
    savage_vk_log("Savage GPU: 3D on the host GPU\n");
    return g;
}

void
savage_gpu_close(savage_gpu_t *g)
{
    if (!g)
        return;
    savage_vk_log("Savage GPU: %llu batches, %llu triangles (%llu tile entries) on the GPU in %llu us; %llu KB up, %llu KB down\n",
               (unsigned long long) g->batches, (unsigned long long) g->tris, (unsigned long long) g->entries,
               (unsigned long long) g->us, (unsigned long long) (g->up_bytes >> 10), (unsigned long long) (g->down_bytes >> 10));
    for (int i = 0; i < SAVAGE_GPU_FB_COUNT; i++)
        if (g->fb[i])
            savage_vk_log("Savage GPU: %llu triangles on the CPU: %s\n", (unsigned long long) g->fb[i], sg_fb_names[i]);
    savage_vk_close(&g->vk);
    free(g->tx0);
    free(g->tx1);
    free(g->ty0);
    free(g->ty1);
    free(g->cell);
    free(g);
}

int
savage_gpu_pending(const savage_gpu_t *g)
{
    return g && g->ntris;
}

int
savage_gpu_writes(const savage_gpu_t *g, uint32_t lo, uint32_t hi)
{
    if (!g || !g->ntris)
        return 0;
    for (int i = 0; i < g->nwr; i++)
        if (sg_overlap(lo, hi, g->wr[i].lo, g->wr[i].hi))
            return 1;
    return 0;
}

int
savage_gpu_done(const savage_gpu_t *g, int i, uint32_t *lo, uint32_t *hi)
{
    if (!g || (i >= g->ndone))
        return 0;
    *lo = g->done[i].lo;
    *hi = g->done[i].hi;
    return 1;
}

/* Add [lo, hi) to a list, joined with any range of the same key it meets */
static void
sg_add_range(sg_range_t *list, int *n, uint32_t lo, uint32_t hi, uint32_t key)
{
    for (int i = 0; i < *n; i++) {
        if ((list[i].key == key) && (lo <= list[i].hi) && (list[i].lo <= hi)) {
            list[i].lo = MIN(list[i].lo, lo);
            list[i].hi = MAX(list[i].hi, hi);
            return;
        }
    }
    list[*n].lo  = lo;
    list[*n].hi  = hi;
    list[*n].key = key;
    (*n)++;
}

static int
sg_range_cmp(const void *a, const void *b)
{
    const sg_range_t *x = (const sg_range_t *) a, *y = (const sg_range_t *) b;

    return (x->lo < y->lo) ? -1 : (x->lo > y->lo);
}

/* The union of ranges, sorted: n entries of r in place */
static int
sg_union(sg_range_t *r, int n)
{
    int m = 0;

    if (!n)
        return 0;
    qsort(r, n, sizeof(*r), sg_range_cmp);
    for (int i = 1; i < n; i++) {
        if (r[i].lo <= r[m].hi)
            r[m].hi = MAX(r[m].hi, r[i].hi);
        else
            r[++m] = r[i];
    }
    return m + 1;
}

int
savage_gpu_add(savage_gpu_t *g, savage_gpu_state_t *st, const savage_gpu_tri_t *t, const savage_gpu_use_t *u)
{
    uint32_t need = 0, tiles;
    int      nsys_new = 0;

    if (u->lod && (sg_log2.state != 2)) {
        savage_gpu_fallback(g, (sg_log2.state < 0) ? SAVAGE_GPU_FB_LOG2_BAD : SAVAGE_GPU_FB_LOG2_WAIT);
        return SAVAGE_GPU_CPU;
    }

    /* within the triangle */
    for (int w = 0; w < u->nwr; w++) {
        if (u->wr_hi[w] > g->vram_size) {
            savage_gpu_fallback(g, SAVAGE_GPU_FB_PASTVRAM);
            return SAVAGE_GPU_CPU;
        }
        for (int r = 0; r < u->nrd; r++)
            if (sg_overlap(u->rd_lo[r], u->rd_hi[r], u->wr_lo[w], u->wr_hi[w])) {
                savage_gpu_fallback(g, SAVAGE_GPU_FB_SELF_TEX);
                return SAVAGE_GPU_CPU;
            }
        for (int w2 = w + 1; w2 < u->nwr; w2++)
            if (sg_overlap(u->wr_lo[w2], u->wr_hi[w2], u->wr_lo[w], u->wr_hi[w])) {
                savage_gpu_fallback(g, SAVAGE_GPU_FB_SELF_DZ);
                return SAVAGE_GPU_CPU;
            }
    }
    for (int r = 0; r < u->nrd; r++)
        if (u->rd_hi[r] > g->vram_size) {
            savage_gpu_fallback(g, SAVAGE_GPU_FB_PASTVRAM);
            return SAVAGE_GPU_CPU;
        }

    /* the arena it needs */
    for (int s = 0; s < u->nsys; s++) {
        int found = 0;

        for (int i = 0; (i < g->nsys) && !found; i++)
            found = (g->sys_addr[i] == u->sys_addr[s]) && (g->sys_size[i] >= u->sys_size[s]) && (g->sys_src[i] == u->sys_src[s]);
        if (!found) {
            need += (u->sys_size[s] + 7) & ~7;
            nsys_new++;
        }
    }
    if (need > (SG_ARENA - SG_ARENA_BASE)) {
        savage_gpu_fallback(g, SAVAGE_GPU_FB_ARENA);
        return SAVAGE_GPU_CPU;
    }
    tiles = (uint32_t) ((t->maxx >> 3) - (t->minx >> 3) + 1) * (uint32_t) ((t->maxy >> 3) - (t->miny >> 3) + 1);

    /* against the batch: close it first if the triangle cannot join it */
    if (g->ntris) {
        int flush = (g->nstates >= SG_STATES) || (g->ntris >= SG_TRIS) || ((g->nentries + tiles) > SG_ENTRIES)
            || ((g->nrd + u->nrd) > SG_RANGES) || ((g->nwr + u->nwr) > SG_RANGES) || ((g->nsys + nsys_new) > SG_SYS)
            || ((g->arena + need) > (SG_ARENA - SG_ARENA_BASE));

        for (int r = 0; !flush && (r < u->nrd); r++)
            for (int i = 0; !flush && (i < g->nwr); i++)
                flush = sg_overlap(u->rd_lo[r], u->rd_hi[r], g->wr[i].lo, g->wr[i].hi);
        for (int w = 0; !flush && (w < u->nwr); w++) {
            for (int i = 0; !flush && (i < g->nrd); i++)
                flush = sg_overlap(u->wr_lo[w], u->wr_hi[w], g->rd[i].lo, g->rd[i].hi);
            for (int i = 0; !flush && (i < g->nwr); i++)
                flush = (g->wr[i].key != u->wr_key[w]) && sg_overlap(u->wr_lo[w], u->wr_hi[w], g->wr[i].lo, g->wr[i].hi);
        }
        if (flush)
            return SAVAGE_GPU_FLUSH;
    } else if (tiles > SG_ENTRIES) {
        savage_gpu_fallback(g, SAVAGE_GPU_FB_FULL);
        return SAVAGE_GPU_CPU;
    }

    /* system memory into the arena */
    for (int s = 0; s < u->nsys; s++) {
        uint32_t off = 0;
        int      i;

        for (i = 0; i < g->nsys; i++)
            if ((g->sys_addr[i] == u->sys_addr[s]) && (g->sys_size[i] >= u->sys_size[s]) && (g->sys_src[i] == u->sys_src[s]))
                break;
        if (i < g->nsys)
            off = g->sys_off[i];
        else {
            uint8_t *dst = (uint8_t *) g->vk.b[SAVAGE_VK_B_TSTAGE].map + SG_ARENA_BASE + g->arena;
            uint32_t a   = u->sys_addr[s];

            if (u->sys_src[s])
                memcpy(dst, u->sys_src[s], u->sys_size[s]);
            else
                for (uint32_t k = 0; k < u->sys_size[s]; k += 4) {
                    uint32_t v = mem_readl_phys(a + k);

                    memcpy(dst + k, &v, 4);
                }
            off                   = SG_ARENA_BASE + g->arena;
            g->sys_addr[g->nsys]  = u->sys_addr[s];
            g->sys_size[g->nsys]  = u->sys_size[s];
            g->sys_src[g->nsys]   = u->sys_src[s];
            g->sys_off[g->nsys++] = off;
            g->arena += (u->sys_size[s] + 7) & ~7;
        }
        *u->sys_out[s] = off;
    }

    /* the state, unless it is the last one again */
    if (!g->nstates || memcmp(st, &g->last, sizeof(*st))) {
        memcpy((savage_gpu_state_t *) g->vk.slot[0].rech[SAVAGE_VK_R_STATES].map + g->nstates, st, sizeof(*st));
        g->last = *st;
        g->nstates++;
    }

    {
        savage_gpu_tri_t *o = (savage_gpu_tri_t *) g->vk.slot[0].rech[SAVAGE_VK_R_TRIS].map + g->ntris;
        int               tx0 = t->minx >> 3, tx1 = t->maxx >> 3, ty0 = t->miny >> 3, ty1 = t->maxy >> 3;

        memcpy(o, t, sizeof(*t));
        o->state = g->nstates - 1;
        g->tx0[g->ntris] = tx0;
        g->tx1[g->ntris] = tx1;
        g->ty0[g->ntris] = ty0;
        g->ty1[g->ntris] = ty1;
        if (!g->ntris) {
            g->gx0 = tx0;
            g->gx1 = tx1;
            g->gy0 = ty0;
            g->gy1 = ty1;
        } else {
            g->gx0 = MIN(g->gx0, tx0);
            g->gx1 = MAX(g->gx1, tx1);
            g->gy0 = MIN(g->gy0, ty0);
            g->gy1 = MAX(g->gy1, ty1);
        }
        g->ntris++;
        g->nentries += tiles;
    }
    for (int r = 0; r < u->nrd; r++)
        sg_add_range(g->rd, &g->nrd, u->rd_lo[r], u->rd_hi[r], 0);
    for (int w = 0; w < u->nwr; w++)
        sg_add_range(g->wr, &g->nwr, u->wr_lo[w], u->wr_hi[w], u->wr_key[w]);
    g->lod |= u->lod;
    return SAVAGE_GPU_QUEUED;
}

static void
sg_reset_batch(savage_gpu_t *g)
{
    g->nstates  = 0;
    g->ntris    = 0;
    g->nentries = 0;
    g->nrd      = 0;
    g->nwr      = 0;
    g->nsys     = 0;
    g->arena    = 0;
    g->lod      = 0;
}

/* Draw the batch: VRAM is read from vram, the bytes it writes go to out
   (vram itself, or a copy for SAVAGE_3D_VERIFY). 0 if it could not run:
   out is then untouched and the caller draws the batch's triangles. */
int
savage_gpu_flush(savage_gpu_t *g, const uint8_t *vram, uint8_t *out)
{
    savage_vk_slot_t *sl    = &g->vk.slot[0];
    uint32_t         *E     = (uint32_t *) sl->rech[SAVAGE_VK_R_SPANS].map;
    savage_gpu_tile_t *TL   = (savage_gpu_tile_t *) sl->rech[SAVAGE_VK_R_ROWS].map;
    uint8_t          *stage = (uint8_t *) g->vk.b[SAVAGE_VK_B_VSTAGE].map;
    int               gw, gh, nup, ndown;
    uint32_t          ntiles = 0, at = 0;
    VkBufferCopy      up[SG_RANGES * 2], down[SG_RANGES], rc[4], ac[2];
    int               nac = 0;
    uint64_t          t0 = savage_vk_now_us();
    VkCommandBuffer   cb = sl->cb;
    savage_gpu_push_t pc;

    g->ndone = 0;
    if (!g->ntris)
        return 1;

    /* tiles: count, place, fill (each in the triangles' order) */
    gw = g->gx1 - g->gx0 + 1;
    gh = g->gy1 - g->gy0 + 1;
    memset(g->cell, 0, (size_t) gw * gh * 4);
    for (int i = 0; i < g->ntris; i++)
        for (int ty = g->ty0[i]; ty <= g->ty1[i]; ty++)
            for (int tx = g->tx0[i]; tx <= g->tx1[i]; tx++)
                g->cell[(ty - g->gy0) * gw + (tx - g->gx0)]++;
    for (int c = 0; c < gw * gh; c++) {
        if (!g->cell[c])
            continue;
        TL[ntiles].tx    = g->gx0 + (c % gw);
        TL[ntiles].ty    = g->gy0 + (c / gw);
        TL[ntiles].first = at;
        TL[ntiles].count = 0;
        at += g->cell[c];
        g->cell[c] = ntiles++;
    }
    for (int i = 0; i < g->ntris; i++)
        for (int ty = g->ty0[i]; ty <= g->ty1[i]; ty++)
            for (int tx = g->tx0[i]; tx <= g->tx1[i]; tx++) {
                savage_gpu_tile_t *tl = &TL[g->cell[(ty - g->gy0) * gw + (tx - g->gx0)]];

                E[tl->first + tl->count++] = i;
            }

    /* VRAM in: everything the batch reads or writes */
    nup = 0;
    for (int i = 0; i < g->nrd; i++)
        g->merge[nup++] = g->rd[i];
    for (int i = 0; i < g->nwr; i++)
        g->merge[nup++] = g->wr[i];
    nup = sg_union(g->merge, nup);
    for (int i = 0; i < nup; i++) {
        memcpy(stage + g->merge[i].lo, vram + g->merge[i].lo, g->merge[i].hi - g->merge[i].lo);
        up[i].srcOffset = up[i].dstOffset = g->merge[i].lo;
        up[i].size                        = g->merge[i].hi - g->merge[i].lo;
        g->up_bytes += up[i].size;
    }
    /* and out: what it writes */
    for (int i = 0; i < g->nwr; i++)
        g->done[i] = g->wr[i];
    ndown = sg_union(g->done, g->nwr);
    for (int i = 0; i < ndown; i++) {
        down[i].srcOffset = down[i].dstOffset = g->done[i].lo;
        down[i].size                          = g->done[i].hi - g->done[i].lo;
    }

    /* the arena: the log2f table once, then the batch's copies */
    if (!g->log2_up && (sg_log2.state == 2)) {
        uint8_t *a = (uint8_t *) g->vk.b[SAVAGE_VK_B_TSTAGE].map;

        memcpy(a, sg_log2.keys, sg_log2.n * 4);
        memcpy(a + SG_LOG2_CAP * 4, sg_log2.vals, sg_log2.n * 4);
        if (sg_log2.n) {
            ac[nac].srcOffset = ac[nac].dstOffset = 0;
            ac[nac++].size                        = sg_log2.n * 4;
            ac[nac].srcOffset = ac[nac].dstOffset = SG_LOG2_CAP * 4;
            ac[nac++].size                        = sg_log2.n * 4;
        }
        g->log2_up = 1;
    }
    pc.ntiles    = ntiles;
    pc.log2_n    = g->log2_up ? sg_log2.n : 0;
    pc.log2_keys = 0;
    pc.log2_vals = SG_LOG2_CAP;

    rc[0] = (VkBufferCopy) { 0, 0, sizeof(savage_gpu_state_t) * g->nstates };
    rc[1] = (VkBufferCopy) { 0, 0, sizeof(savage_gpu_tri_t) * g->ntris };
    rc[2] = (VkBufferCopy) { 0, 0, 4ull * g->nentries };
    rc[3] = (VkBufferCopy) { 0, 0, sizeof(savage_gpu_tile_t) * ntiles };
    {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        VkBufferCopy             arena = { SG_ARENA_BASE, SG_ARENA_BASE, g->arena };

        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g->vk.vkResetCommandBuffer(cb, 0);
        g->vk.vkBeginCommandBuffer(cb, &bi);
        if (nup)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[SAVAGE_VK_B_VSTAGE].buf, g->vk.b[SAVAGE_VK_B_VRAM].buf, nup, up);
        if (nac)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[SAVAGE_VK_B_TSTAGE].buf, g->vk.b[SAVAGE_VK_B_TEX].buf, nac, ac);
        if (g->arena)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[SAVAGE_VK_B_TSTAGE].buf, g->vk.b[SAVAGE_VK_B_TEX].buf, 1, &arena);
        for (int i = 0; i < 4; i++)
            if (rc[i].size)
                g->vk.vkCmdCopyBuffer(cb, sl->rech[i].buf, sl->rec[i].buf, 1, &rc[i]);
        savage_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        g->vk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pl, 0, 1, &sl->dset, 0, NULL);
        g->vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->vk.pipe);
        g->vk.vkCmdPushConstants(cb, g->vk.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        g->vk.vkCmdDispatch(cb, MIN(ntiles, 32768u), (ntiles + 32767) / 32768, 1);
        savage_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_ACCESS_TRANSFER_READ_BIT);
        if (ndown)
            g->vk.vkCmdCopyBuffer(cb, g->vk.b[SAVAGE_VK_B_VRAM].buf, g->vk.b[SAVAGE_VK_B_VSTAGE].buf, ndown, down);
        savage_vk_barrier(&g->vk, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                          VK_ACCESS_HOST_READ_BIT);
        g->vk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->vk.vkResetFences(g->vk.dev, 1, &sl->fence);
        if (g->vk.vkQueueSubmit(g->vk.queue, 1, &si, sl->fence) != VK_SUCCESS) {
            g->fb[SAVAGE_GPU_FB_SUBMIT] += g->ntris;
            if (g->fb[SAVAGE_GPU_FB_SUBMIT] == (uint64_t) g->ntris)
                savage_vk_log("Savage GPU: a batch drawn on the CPU: %s\n", sg_fb_names[SAVAGE_GPU_FB_SUBMIT]);
            g->ndone = 0;
            return 0;
        }
        g->vk.vkWaitForFences(g->vk.dev, 1, &sl->fence, VK_TRUE, UINT64_MAX);
    }
    for (int i = 0; i < ndown; i++) {
        memcpy(out + g->done[i].lo, stage + g->done[i].lo, g->done[i].hi - g->done[i].lo);
        g->down_bytes += g->done[i].hi - g->done[i].lo;
    }
    g->ndone = ndown;
    g->batches++;
    g->tris += g->ntris;
    g->entries += g->nentries;
    g->us += savage_vk_now_us() - t0;
    sg_reset_batch(g);
    return 1;
}

/* Forget the batch (its triangles were drawn some other way) */
void
savage_gpu_drop(savage_gpu_t *g)
{
    if (g)
        sg_reset_batch(g);
}

#else /* no Vulkan headers: the CPU renderer only */

savage_gpu_t *
savage_gpu_open(UNUSED(uint32_t vram_size))
{
    pclog("Savage GPU: built without Vulkan headers, 3D stays on the CPU\n");
    return NULL;
}

void
savage_gpu_close(UNUSED(savage_gpu_t *g))
{
}

int
savage_gpu_pending(UNUSED(const savage_gpu_t *g))
{
    return 0;
}

int
savage_gpu_writes(UNUSED(const savage_gpu_t *g), UNUSED(uint32_t lo), UNUSED(uint32_t hi))
{
    return 0;
}

int
savage_gpu_done(UNUSED(const savage_gpu_t *g), UNUSED(int i), UNUSED(uint32_t *lo), UNUSED(uint32_t *hi))
{
    return 0;
}

int
savage_gpu_add(UNUSED(savage_gpu_t *g), UNUSED(savage_gpu_state_t *st), UNUSED(const savage_gpu_tri_t *t),
               UNUSED(const savage_gpu_use_t *u))
{
    return SAVAGE_GPU_CPU;
}

int
savage_gpu_flush(UNUSED(savage_gpu_t *g), UNUSED(const uint8_t *vram), UNUSED(uint8_t *out))
{
    return 1;
}

void
savage_gpu_drop(UNUSED(savage_gpu_t *g))
{
}

void
savage_gpu_fallback(UNUSED(savage_gpu_t *g), UNUSED(int why))
{
}

#endif
