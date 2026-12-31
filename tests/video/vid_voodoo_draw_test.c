/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          The three ways to draw a Voodoo triangle draw the same: random
 *          triangles in random modes, on every type of card, through the
 *          interpreter, the recompiler (1, 2 or 4 render threads' shares)
 *          and, where there is a Vulkan device, the GPU lane, one triangle
 *          and whole batches at a time. Frame buffer and depth buffer are
 *          compared byte for byte, and so are the pixel counters.
 *
 *          The renderer is included as C; the GPU lane is linked as it is.
 *
 *          voodoo_draw_tests [triangles [seed]]
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include "../../src/video/vid_voodoo_render.c"
#ifdef _WIN32
#    include <windows.h>
#else
#    include <sys/mman.h>
#endif

#define W         512
#define H         256
#define AUX       0x40000u
#define FB_SIZE   0x80000u
#define FB_ALLOC  (FB_SIZE + 0x10000u)
#define TEX_WORDS 152916
#define TEXTURES  4

char    usr_path[1024];
rgba8_t rgb565[0x10000];
int     tris;

void
pclog(const char *fmt, ...)
{
    va_list ap;

    if (!getenv("VOODOO_TEST_LOG"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    sprintf(dest, "%s/%s", s1, s2);
}

void *
plat_mmap(size_t size, uint8_t executable, UNUSED(uint8_t *large))
{
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
#else
    int flags = MAP_ANON | MAP_PRIVATE;

#    if defined(__APPLE__) && defined(MAP_JIT)
    if (executable)
        flags |= MAP_JIT;
#    endif
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0), flags, -1, 0);
    return (p == MAP_FAILED) ? NULL : p;
#endif
}

void
plat_munmap(void *ptr, UNUSED(size_t size))
{
#ifdef _WIN32
    VirtualFree(ptr, 0, MEM_RELEASE);
#else
    munmap(ptr, size);
#endif
}

uint64_t plat_timer_read(void) { return 0; }
void     thread_set_event(UNUSED(event_t *arg)) { }
void     thread_reset_event(UNUSED(event_t *arg)) { }
int      thread_wait_event(UNUSED(event_t *arg), UNUSED(int timeout)) { return 0; }
void     voodoo_use_texture(UNUSED(voodoo_t *voodoo), UNUSED(voodoo_params_t *params), UNUSED(int tmu)) { }

#ifndef VOODOO_GPU_HAVE_VULKAN
void voodoo_gpu_init(voodoo_t *voodoo) { voodoo->gpu = NULL; }
void voodoo_gpu_close(UNUSED(voodoo_t *voodoo)) { }
void voodoo_gpu_queue(UNUSED(voodoo_t *voodoo), UNUSED(const voodoo_params_t *params)) { }
void voodoo_gpu_flush(UNUSED(voodoo_t *voodoo)) { }
#endif

/* xorshift64: a seed always gives the same triangles. */
static uint64_t rng = 0x86b0c5eed1234567ULL;

static uint32_t
rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t) (rng >> 16);
}

static int
range(int lo, int hi)
{
    return lo + (int) (rnd() % (uint32_t) (hi - lo + 1));
}

static int
chance(int percent)
{
    return range(0, 99) < percent;
}

/* Up to +-2^bits, the smaller sizes as likely as the large ones. */
static int64_t
gradient(int bits)
{
    const int32_t v = (int32_t) (rnd() & ((1u << range(0, bits)) - 1));

    return (rnd() & 1) ? -v : v;
}

typedef struct {
    const char *name;
    int         type;
    int         dual;
    int         sli;
} board_t;

static const board_t boards[] = {
    { "Voodoo Graphics", VOODOO_1,      0, 0 },
    { "Voodoo2",         VOODOO_2,      1, 0 },
    { "Voodoo2 SLI",     VOODOO_2,      1, 1 },
    { "Banshee",         VOODOO_BANSHEE, 0, 0 },
    { "Voodoo3",         VOODOO_3,      1, 0 },
};

static voodoo_set_t pair = { .nr_cards = 2 };
static uint32_t *textures[2][TEXTURES];
static uint8_t  *start_fb;
static int       failures;
static int       shown;

static voodoo_t *
make(int recompiler)
{
    voodoo_t *v = calloc(1, sizeof(voodoo_t));

    v->fb_mem           = calloc(1, FB_ALLOC);
    v->fb_mask          = FB_SIZE - 1;
    v->gpu_fb_alloc     = FB_ALLOC;
    v->render_threads   = 1;
    v->v_disp           = H;
    v->y_origin_swap    = H - 1;
    v->use_recompiler   = recompiler;
    v->bilinear_enabled = 1;
    v->dual_tmus        = 1;
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < TEXTURES; i++) {
            v->texture_cache[t][i].data    = textures[t][i];
            v->texture_cache[t][i].gpu_gen = 1;
        }
    }
    memcpy(v->fb_mem, start_fb, FB_ALLOC);
    return v;
}

static void
set_board(voodoo_t *v, const board_t *b, int dsub, int bil, uint32_t trex)
{
    v->type              = b->type;
    v->dual_tmus         = b->dual;
    v->set               = b->sli ? &pair : NULL;
    v->fbiInit1          = b->sli ? FBIINIT1_SLI_ENABLE : 0;
    v->dithersub_enabled = dsub;
    v->bilinear_enabled  = bil;
    v->trexInit1[0]      = trex;
}

/* W at the first corner and its steps, so that it stays over 0 all over the picture, as clipping keeps it. */
static void
random_w(int64_t *start, int64_t *dx, int64_t *dy)
{
    const int     bits = range(16, 28);
    const int32_t w    = (1 << bits) + (int32_t) (rnd() & ((1u << bits) - 1));

    *start = (int64_t) w << 2;
    *dx    = gradient(bits - 11) * 4;
    *dy    = gradient(bits - 11) * 4;
}

static void
random_texture(voodoo_params_t *p, int tmu)
{
    const int aspect  = chance(50) ? 0 : range(1, 3);
    const int lod_min = chance(60) ? 0 : range(0, 32);
    const int lod_max = chance(30) ? lod_min : range(lod_min, 35);
    int       width   = 256;
    int       height  = 256;
    int       shift   = 8;

    p->tLOD[tmu] = lod_min | (lod_max << 6) | (chance(30) ? (range(0, 63) << 12) : 0) | (aspect << 21) | (chance(20) ? LOD_ODD : 0) |
                   (chance(10) ? LOD_SPLIT : 0) | (chance(50) ? LOD_S_IS_WIDER : 0) | (chance(15) ? LOD_TMIRROR_S : 0) |
                   (chance(15) ? LOD_TMIRROR_T : 0);
    if (p->tLOD[tmu] & LOD_S_IS_WIDER)
        height >>= aspect;
    else {
        width >>= aspect;
        shift -= aspect;
    }
    for (int lod = 0; lod <= LOD_MAX + 1; lod++) {
        const int w = (width >> lod) ? (width >> lod) : 1;
        const int h = (height >> lod) ? (height >> lod) : 1;

        p->tex_w_mask[tmu][lod]  = w - 1;
        p->tex_w_nmask[tmu][lod] = ~(w - 1);
        p->tex_h_mask[tmu][lod]  = h - 1;
        p->tex_shift[tmu][lod]   = (shift > lod) ? (shift - lod) : 0;
        p->tex_lod[tmu][lod]     = lod;
    }
    p->tex_width[tmu]    = 256;
    p->tformat[tmu]      = 10;
    p->tex_entry[tmu]    = range(0, TEXTURES - 1);
    p->detail_max[tmu]   = rnd() & 0xff;
    p->detail_bias[tmu]  = (rnd() & 0x3f) << 2;
    p->detail_scale[tmu] = rnd() & 7;
    p->tmu[tmu].startS   = (int64_t) (int32_t) rnd() << 14;
    p->tmu[tmu].startT   = (int64_t) (int32_t) rnd() << 14;
    random_w(&p->tmu[tmu].startW, &p->tmu[tmu].dWdX, &p->tmu[tmu].dWdY);
    p->tmu[tmu].dSdX     = gradient(24) * 16384;
    p->tmu[tmu].dSdY     = gradient(24) * 16384;
    p->tmu[tmu].dTdX     = gradient(24) * 16384;
    p->tmu[tmu].dTdY     = gradient(24) * 16384;
    p->textureMode[tmu]  = (rnd() & 0x3ffff0fb) | (chance(20) ? TEXTUREMODE_TRILINEAR : 0) | (chance(50) ? 6 : 0);
    if (chance(25))
        p->textureMode[tmu] = (p->textureMode[tmu] & 0xfff) | TEXTUREMODE_LOCAL;
    if (((p->textureMode[tmu] >> 14) & 7) > 5)
        p->textureMode[tmu] &= ~(4u << 14);
    if (((p->textureMode[tmu] >> 23) & 7) > 5)
        p->textureMode[tmu] &= ~(4u << 23);
}

static uint32_t
random_afunc(void)
{
    const uint32_t f = rnd() & 15;

    return ((f >= 8) && (f < 15)) ? (f - 8) : f;
}

static void
random_params(voodoo_params_t *p, int tiled, int readout)
{
    int vx[3];
    int vy[3];
    int m;

    memset(p, 0, sizeof(*p));
    /* Modes: anything the registers can say but the values they have no meaning for. */
    p->fbzMode = (rnd() & 0x1ffffe) | FBZ_RGB_WMASK;
    if (chance(80))
        p->fbzMode &= ~FBZ_STIPPLE;
    if (chance(70))
        p->fbzMode &= ~(FBZ_CHROMAKEY | FBZ_ALPHA_MASK);
    if (chance(10))
        p->fbzMode &= ~FBZ_RGB_WMASK;
    if (chance(50))
        p->fbzMode = (p->fbzMode & ~(7 << 5)) | (chance(50) ? (7 << 5) : (3 << 5));
    if (chance(40))
        p->fbzMode |= 1;
    p->fbzColorPath = rnd() & 0x07ffffff;
    if ((p->fbzColorPath & 3) == 3)
        p->fbzColorPath &= ~2;
    if (((p->fbzColorPath >> 2) & 3) == 3)
        p->fbzColorPath &= ~8;
    if (((p->fbzColorPath >> 5) & 3) == 3)
        p->fbzColorPath &= ~(2 << 5);
    m = (p->fbzColorPath >> 10) & 7;
    if (m > 5)
        p->fbzColorPath &= ~(4 << 10);
    /* The TMU's configuration is read out as the texture's colour, for the detection of the card: not a factor. */
    if (readout)
        p->fbzColorPath &= ~(4 << 10);
    if (((p->fbzColorPath >> 14) & 3) == 3)
        p->fbzColorPath &= ~(2 << 14);
    m = (p->fbzColorPath >> 19) & 7;
    if (m > 4)
        p->fbzColorPath &= ~(4 << 19);
    if (((p->fbzColorPath >> 23) & 3) == 3)
        p->fbzColorPath &= ~(2 << 23);
    if (chance(75))
        p->fbzColorPath |= FBZCP_TEXTURE_ENABLED;
    else {
        /* Nothing says what a texture's colour or alpha is when there is none. */
        if ((p->fbzColorPath & 3) == 1)
            p->fbzColorPath ^= 1;
        if (((p->fbzColorPath >> 2) & 3) == 1)
            p->fbzColorPath ^= 4;
        p->fbzColorPath &= ~((1 << 7) | (4 << 10) | (4 << 19));
    }
    p->alphaMode = (random_afunc() << 8) | (random_afunc() << 12) | (random_afunc() << 16) | (random_afunc() << 20) |
                   ((rnd() & 0xff) << 24) | ((rnd() & 7) << 1) | (chance(50) ? (1 << 4) : 0) | (chance(25) ? 1 : 0);
    p->fogMode   = chance(50) ? 0 : ((rnd() & 0x3f) | FOG_ENABLE);

    p->startR = range(-20, 280) * 4096;
    p->startG = range(-20, 280) * 4096;
    p->startB = range(-20, 280) * 4096;
    p->startA = range(-20, 280) * 4096;
    p->startZ = (uint32_t) range(-1000, 67000) * 4096u;
    p->dRdX = gradient(14); p->dGdX = gradient(14); p->dBdX = gradient(14); p->dAdX = gradient(14); p->dZdX = gradient(20);
    p->dRdY = gradient(14); p->dGdY = gradient(14); p->dBdY = gradient(14); p->dAdY = gradient(14); p->dZdY = gradient(20);
    p->startW = (int64_t) (rnd() >> range(1, 20)) << 2;
    p->dWdX   = gradient(20) * 4;
    p->dWdY   = gradient(20) * 4;
    random_texture(p, 0);
    random_texture(p, 1);

    p->color0      = rnd();
    p->color1      = rnd();
    p->zaColor     = rnd();
    p->stipple     = rnd();
    p->fogColor.r  = rnd();
    p->fogColor.g  = rnd();
    p->fogColor.b  = rnd();
    p->chromaKey_r = rnd() & 0xff;
    p->chromaKey_g = rnd() & 0xff;
    p->chromaKey_b = rnd() & 0xff;
    p->chromaKey   = (p->chromaKey_r << 16) | (p->chromaKey_g << 8) | p->chromaKey_b;
    for (int i = 0; i < 64; i++) {
        p->fogTable[i].fog  = rnd();
        /* The step to the next entry, in quarters: the sum stays under 256. */
        p->fogTable[i].dfog = rnd() % ((256 - p->fogTable[i].fog) * 4 > 255 ? 256 : ((256 - p->fogTable[i].fog) * 4));
    }

    p->draw_offset   = 0;
    p->aux_offset    = AUX;
    p->col_tiled     = tiled;
    p->aux_tiled     = tiled;
    p->row_width     = tiled ? ((W / 64) * 4096) : (W * 2);
    p->aux_row_width = p->row_width;

    /* The corners, from the top down; outside the picture only where it is clipped. */
    {
        const int out  = (p->fbzMode & 1) ? 60 : 0;
        const int size = chance(60) ? 24 : W;
        const int cx   = range(0, W - 1);
        const int cy   = range(0, H - 1);

        for (int i = 0; i < 3; i++) {
            int x = range(cx - size, cx + size);
            int y = range(cy - size, cy + size);

            x     = (x < -out) ? -out : ((x > W - 1 + out) ? (W - 1 + out) : x);
            y     = (y < -out) ? -out : ((y > H - 1 + out) ? (H - 1 + out) : y);
            vx[i] = x * 16 + ((x > -out) && (x < W - 1 + out) ? (int) (rnd() & 15) : 0);
            vy[i] = y * 16 + ((y > -out) && (y < H - 1 + out) ? (int) (rnd() & 15) : 0);
        }
        for (int i = 0; i < 2; i++) {
            for (int j = 0; j < 2 - i; j++) {
                if (vy[j] > vy[j + 1]) {
                    const int x = vx[j];
                    const int y = vy[j];

                    vx[j]     = vx[j + 1];
                    vy[j]     = vy[j + 1];
                    vx[j + 1] = x;
                    vy[j + 1] = y;
                }
            }
        }
    }
    p->vertexAx = vx[0];
    p->vertexAy = vy[0];
    p->vertexBx = vx[1];
    p->vertexBy = vy[1];
    p->vertexCx = vx[2];
    p->vertexCy = vy[2];
    p->sign     = (((vx[0] - vx[1]) * (vy[1] - vy[2])) - ((vx[1] - vx[2]) * (vy[0] - vy[1]))) < 0;
    p->clipLeft   = chance(50) ? 0 : range(0, W / 2);
    p->clipRight  = chance(50) ? W : range(W / 2, W);
    p->clipLowY   = chance(50) ? 0 : range(0, H / 2);
    p->clipHighY  = chance(50) ? H : range(H / 2, H);
    p->clipRight1 = W;
    p->clipHighY1 = H;
}

static uint8_t *before; /* the picture before the last triangle */

static void
draw(voodoo_t *v, voodoo_params_t *p)
{
    if (v->gpu) {
        voodoo_gpu_queue(v, p);
        voodoo_gpu_flush(v);
    } else {
        for (int t = 0; t <= v->odd_even_mask; t++)
            voodoo_triangle(v, p, t);
    }
}

static int
still_differs(voodoo_t *want, voodoo_t *got, voodoo_params_t *p)
{
    memcpy(want->fb_mem, before, FB_ALLOC);
    memcpy(got->fb_mem, before, FB_ALLOC);
    draw(want, p);
    draw(got, p);
    return memcmp(want->fb_mem, got->fb_mem, FB_ALLOC) != 0;
}

/* The mode bits a difference needs: each is cleared, and stays so if the two still differ. */
static void
reduce(voodoo_t *want, voodoo_t *got, const voodoo_params_t *from)
{
    voodoo_params_t p         = *from;
    uint32_t       *fields[8] = { &p.fbzMode, &p.fbzColorPath, &p.alphaMode, &p.fogMode,
                                  &p.textureMode[0], &p.textureMode[1], &p.tLOD[0], &p.tLOD[1] };

    if (!still_differs(want, got, &p)) {
        printf("   (not when drawn again)\n");
        return;
    }
    for (int f = 0; f < 8; f++) {
        for (int bit = 31; bit >= 0; bit--) {
            const uint32_t old = *fields[f];

            if (!(old & (1u << bit)) || ((fields[f] == &p.fbzColorPath) && (bit == 27)))
                continue;
            *fields[f] &= ~(1u << bit);
            if (!still_differs(want, got, &p))
                *fields[f] = old;
        }
    }
    for (int t = 0; t < 2; t++) {
        int64_t *v[9] = { &p.tmu[t].startS, &p.tmu[t].startT, &p.tmu[t].startW, &p.tmu[t].dSdX, &p.tmu[t].dTdX, &p.tmu[t].dWdX,
                          &p.tmu[t].dSdY, &p.tmu[t].dTdY, &p.tmu[t].dWdY };

        for (int i = 0; i < 9; i++) {
            const int64_t old = *v[i];

            *v[i] = 0;
            if (!still_differs(want, got, &p))
                *v[i] = old;
        }
        printf("   TMU%d s %lld %lld %lld t %lld %lld %lld w %lld %lld %lld\n", t, (long long) *v[0], (long long) *v[3], (long long) *v[6],
               (long long) *v[1], (long long) *v[4], (long long) *v[7], (long long) *v[2], (long long) *v[5], (long long) *v[8]);
    }
    printf("   corners %d,%d %d,%d %d,%d (sixteenths)\n", p.vertexAx, p.vertexAy, p.vertexBx, p.vertexBy, p.vertexCx, p.vertexCy);
    (void) still_differs(want, got, &p);
    printf("   needs only fbzMode %08X fbzColorPath %08X alphaMode %08X fogMode %08X textureMode %08X %08X tLOD %08X %08X\n", p.fbzMode,
           p.fbzColorPath, p.alphaMode, p.fogMode, p.textureMode[0], p.textureMode[1], p.tLOD[0], p.tLOD[1]);
    for (uint32_t i = 0, k = 0; (i < FB_SIZE) && (k < 3); i += 2) {
        const uint16_t w = *(uint16_t *) &want->fb_mem[i];
        const uint16_t g = *(uint16_t *) &got->fb_mem[i];

        if (w != g) {
            printf("      %05X: %04X, the interpreter %04X, before %04X\n", i, g, w, *(uint16_t *) &before[i]);
            k++;
        }
    }
}

/* Everything one way of drawing leaves behind, against the interpreter's. The recompilers count only the pixels
   that come in. */
static int
compare(const char *who, const char *board, voodoo_t *want, voodoo_t *got, const voodoo_params_t *p, int n)
{
    uint32_t at  = 0;
    int      bad = 0;

    if (memcmp(want->fb_mem, got->fb_mem, FB_ALLOC)) {
        for (uint32_t i = 0; i < FB_ALLOC; i++) {
            if (want->fb_mem[i] != got->fb_mem[i]) {
                if (!bad++)
                    at = i;
            }
        }
    }
    if ((want->fbiPixelsIn != got->fbiPixelsIn) ||
        (!got->use_recompiler && ((want->fbiChromaFail != got->fbiChromaFail) || (want->fbiZFuncFail != got->fbiZFuncFail) ||
                                  (want->fbiAFuncFail != got->fbiAFuncFail) || (want->fbiPixelsOut != got->fbiPixelsOut))) ||
        memcmp(want->dirty_line, got->dirty_line, sizeof(want->dirty_line)))
        bad |= 1 << 30;
    if (!bad)
        return 0;
    failures++;
    if ((!getenv("VOODOO_TEST_ONLY") || strstr(who, getenv("VOODOO_TEST_ONLY"))) && (shown++ < 12)) {
        printf("%s, %s, triangle %d: %d bytes differ, the first at %06X (%02X, the interpreter %02X)\n", who, board, n, bad & 0x3fffffff, at,
               got->fb_mem[at], want->fb_mem[at]);
        printf("   in/chroma/z/alpha/out %u/%u/%u/%u/%u, the interpreter %u/%u/%u/%u/%u\n", (unsigned) got->fbiPixelsIn, got->fbiChromaFail,
               got->fbiZFuncFail, got->fbiAFuncFail, got->fbiPixelsOut, (unsigned) want->fbiPixelsIn, want->fbiChromaFail, want->fbiZFuncFail,
               want->fbiAFuncFail, want->fbiPixelsOut);
        printf("   fbzMode %08X fbzColorPath %08X alphaMode %08X fogMode %08X textureMode %08X %08X tLOD %08X %08X sign %d tiled %d\n",
               p->fbzMode, p->fbzColorPath, p->alphaMode, p->fogMode, p->textureMode[0], p->textureMode[1], p->tLOD[0], p->tLOD[1], p->sign,
               p->col_tiled);
    }
    if ((bad & 0x3fffffff) && (shown <= 12) && before) {
        const uint32_t in  = want->fbiPixelsIn;
        const uint32_t c   = want->fbiChromaFail;
        const uint32_t z   = want->fbiZFuncFail;
        const uint32_t a   = want->fbiAFuncFail;
        const uint32_t out = want->fbiPixelsOut;
        uint8_t       *now = malloc(FB_ALLOC + sizeof(want->dirty_line));

        memcpy(now, want->fb_mem, FB_ALLOC);
        memcpy(now + FB_ALLOC, want->dirty_line, sizeof(want->dirty_line));
        reduce(want, got, p);
        memcpy(want->fb_mem, now, FB_ALLOC);
        memcpy(want->dirty_line, now + FB_ALLOC, sizeof(want->dirty_line));
        free(now);
        atomic_store(&want->fbiPixelsIn, in);
        want->fbiChromaFail = c;
        want->fbiZFuncFail  = z;
        want->fbiAFuncFail  = a;
        want->fbiPixelsOut  = out;
    }
    /* Go on from the same picture. */
    memcpy(got->fb_mem, want->fb_mem, FB_ALLOC);
    memcpy(got->dirty_line, want->dirty_line, sizeof(want->dirty_line));
    atomic_store(&got->fbiPixelsIn, want->fbiPixelsIn);
    got->fbiChromaFail = want->fbiChromaFail;
    got->fbiZFuncFail  = want->fbiZFuncFail;
    got->fbiAFuncFail  = want->fbiAFuncFail;
    got->fbiPixelsOut  = want->fbiPixelsOut;
    return 1;
}

int
main(int argc, char **argv)
{
    const int       count = (argc > 1) ? atoi(argv[1]) : 10000;
    voodoo_t       *cpu;
    voodoo_t       *jit;
    voodoo_t       *gpu;
    int             bad_jit = 0;
    int             bad_gpu = 0;
    int             batches = 0;
    voodoo_params_t p;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 2)
        rng ^= strtoull(argv[2], NULL, 0) * 0x9e3779b97f4a7c15ULL;
    voodoo_lod_table_init();
    for (int c = 0; c < 0x10000; c++) {
        rgb565[c].r = ((c >> 8) & 0xf8) | ((c >> 13) & 7);
        rgb565[c].g = ((c >> 3) & 0xfc) | ((c >> 9) & 3);
        rgb565[c].b = ((c << 3) & 0xf8) | ((c >> 2) & 7);
        rgb565[c].a = 0xff;
    }
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < TEXTURES; i++) {
            textures[t][i] = malloc(TEX_WORDS * 4);
            for (int j = 0; j < TEX_WORDS; j++)
                textures[t][i][j] = rnd();
        }
    }
    start_fb = malloc(FB_ALLOC);
    before   = malloc(FB_ALLOC);
    for (uint32_t i = 0; i < FB_ALLOC; i++)
        start_fb[i] = rnd();
    cpu = make(0);
    jit = make(1);
    gpu = make(0);
#ifndef NO_CODEGEN
    voodoo_codegen_init(jit);
#endif
    voodoo_gpu_init(gpu);

    for (int n = 0; n < count; n++) {
        const board_t *b       = &boards[rnd() % (sizeof(boards) / sizeof(boards[0]))];
        /* No recompiler has the dither subtraction: only the GPU lane is asked for it. */
        const int      dsub    = gpu->gpu && chance(20);
        const int      bil     = chance(80);
        const uint32_t trex    = chance(5) ? (1 << 18) : 0;
        const int      threads = 1 << range(0, 2);
        /* One in twenty is a batch: the GPU lane draws them all at once. */
        const int      batch   = chance(5) ? range(2, 60) : 1;
        const int      tiled   = (b->type >= VOODOO_BANSHEE) && chance(50);

        set_board(cpu, b, dsub, bil, trex);
        set_board(jit, b, dsub, bil, trex);
        set_board(gpu, b, dsub, bil, trex);
        for (int i = 0; i < batch; i++) {
            random_params(&p, tiled, trex != 0);
            memcpy(before, cpu->fb_mem, FB_ALLOC);
            voodoo_triangle(cpu, &p, 0);
#ifndef NO_CODEGEN
            if (!dsub) {
                /* Every render thread turns a stipple of its own. */
                jit->odd_even_mask = ((p.fbzMode & (FBZ_STIPPLE | FBZ_STIPPLE_PATT)) == FBZ_STIPPLE) ? 0 : (threads - 1);
                draw(jit, &p);
                bad_jit += compare("recompiler", b->name, cpu, jit, &p, n);
            }
#endif
            if (gpu->gpu)
                voodoo_gpu_queue(gpu, &p);
        }
        batches += (batch > 1);
        if (dsub) {
            memcpy(jit->fb_mem, cpu->fb_mem, FB_ALLOC);
            memcpy(jit->dirty_line, cpu->dirty_line, sizeof(cpu->dirty_line));
            atomic_store(&jit->fbiPixelsIn, cpu->fbiPixelsIn);
        }
        if (gpu->gpu) {
            voodoo_gpu_flush(gpu);
            bad_gpu += compare((batch > 1) ? "GPU, a batch" : "GPU", b->name, cpu, gpu, &p, n);
        }
        /* Depths and colours that only ever pass leave little to test. */
        if (!(n % 500)) {
            memcpy(cpu->fb_mem, start_fb, FB_ALLOC);
            memcpy(jit->fb_mem, start_fb, FB_ALLOC);
            memcpy(gpu->fb_mem, start_fb, FB_ALLOC);
        }
    }
    printf("%d draws, %d of them batches, %u pixels in, %u out; recompiler: %s, %d differ; GPU: %s, %d differ\n", count, batches,
           (unsigned) cpu->fbiPixelsIn, cpu->fbiPixelsOut,
#ifndef NO_CODEGEN
           "tested",
#else
           "none for this host",
#endif
           bad_jit, gpu->gpu ? "tested" : "no Vulkan device", bad_gpu);
    voodoo_gpu_close(gpu);
    return failures ? 1 : 0;
}
