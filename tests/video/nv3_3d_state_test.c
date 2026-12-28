/* State reuse across texture snapshots, and bounded texture page mapping. */
#include "../../src/video/nv/nv3/render/nv3_render_d3d.c"
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

static nv3_t card;
nv3_t *nv3 = &card;
static int reusable, resolves;
static uint32_t mapped_pages, adjust;

int nv3_gpu_state_reusable(struct nv3_gpu_s *g, const nv3_d3d_batch_t *b, int state)
{
    return reusable;
}

uint32_t nv3_dma_map_pages(uint32_t inst, uint32_t off, uint32_t *addr, uint32_t pages, uint32_t *lin)
{
    mapped_pages = pages;
    *lin = off + adjust;
    for (uint32_t i = 0; i < pages; i++)
        addr[i] = 0x100000 + i * 4096;
    return NV3_DMA_TARGET_NODE_AGP;
}

int agpgart_resolve(uint32_t addr, uint32_t *ram_addr)
{
    resolves++;
    *ram_addr = addr + 0x100000;
    return 1;
}

/* The chip's 8 to 5 bit ordered dither written out as logic, to check the renderer's table */
static uint32_t dither_ref(uint32_t v, int x, int y, int green)
{
    static const uint8_t tab[4][4] = {{0, 1, 1, 0}, {0, 0, 1, 0}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    int step = v & 7, tx = x & 1, ty = y & 1, same = tx == ty;
    int z = tab[(y >> 2) & 3][(x >> 2) & 3] ^ green;
    if (step & 1)
        z ^= ((x ^ y) >> 1) & 1;
    const int up[8] = {0, !tx && !ty && z, same && (tx ^ z), same && (!tx || z), same,
                       same || (tx && !ty && z), same || (ty ^ z), tx || !ty || z};
    v >>= 3;
    return (v < 31) ? v + up[step] : v;
}

/* Colour, alpha (over black) and fog from full at the left to none at the
   right of a quad whose 1/w goes from 1 to <qr>: each pixel has the value of its own place on
   the surface, not of its place on the screen */
static void test_perspective(void)
{
    static const float qr[3] = { 1.0f, 0.25f, 0.1f };
    static uint8_t     vram[0x10000], changed[16];
    static monitor_t   mon;
    int                wrong = 0;

    memset(&card, 0, sizeof(card));
    card.nvbase.svga.vram        = vram;
    card.nvbase.svga.vram_max    = sizeof(vram);
    card.nvbase.svga.vram_mask   = sizeof(vram) - 1;
    card.nvbase.svga.monitor     = &mon;
    card.nvbase.svga.changedvram = changed;
    card.pgraph.bpitch[0]        = 512;
    card.pgraph.dst_canvas_max   = (64 << 16) | 256;
    card.pgraph.prim.d3d.tex_mapped = true;
    nv3_d3d_init(1, 0);
    for (int what = 0; what < 3; what++)
        for (int i = 0; i < 3; i++) {
            nv3_d3d_vertex_t v[4] = { 0 };
            nv3_grobj_t      obj  = { 0 };

            obj.grobj_0            = 1u << NV3_PGRAPH_CTX_SWITCH_DST_BUFFER0_ENABLED;
            card.pgraph.d3d_config = 0x01081150; /* A8R8G8B8, no culling, source alpha blending, colour always written */
            card.pgraph.d3d_alpha  = 0x800;
            memset(vram, 0, sizeof(vram));
            for (int k = 0; k < 4; k++) {
                int right = k & 1;

                v[k].x     = right ? 200.0f : 0.0f;
                v[k].y     = (k & 2) ? 32.0f : 0.0f;
                v[k].z     = 0.5f;
                v[k].rhw   = right ? qr[i] : 1.0f;
                v[k].color = !right ? 0xffffffff : ((what == 0) ? 0xff000000 : ((what == 1) ? 0x00ffffff : 0xffffffff));
                v[k].fog   = ((what == 2) && right) ? 255 : 0; /* the amount of fog, black here */
            }
            nv3_d3d_triangle(obj, &v[0], &v[1], &v[2]);
            nv3_d3d_triangle(obj, &v[1], &v[3], &v[2]);
            nv3_d3d_flush();
            for (int x = 0; x < 200; x++) {
                float t    = (float) x / 200.0f;
                float want = 31.0f * (1.0f - t) / (1.0f - t + t * qr[i]);
                int   got  = ((uint16_t *) vram)[16 * 256 + x] & 31;

                if (fabsf((float) got - want) > ((what == 1) ? 3.2f : 2.1f)) { /* 5-bit colours, a 4-bit alpha */
                    if (!wrong)
                        fprintf(stderr, "perspective %d, right 1/w %.2f, x %d: %d of 31, expected %.1f\n", what, qr[i], x, got, want);
                    wrong++;
                }
            }
        }
    nv3_d3d_close();
    if (wrong)
        fprintf(stderr, "%d values wrong\n", wrong);
    CHECK(wrong == 0);
}

int main(void)
{
    nv3_d3d_batch_t *b = calloc(1, sizeof(*b));
    nv3_d3d_dstate_t s = {0};
    b->nstates = 2;
    b->states[1].config = 1;
    CHECK(nv3_d3d_find_state(b, &s) == 0); /* A, B, A */
    s.textured = 1;
    b->states[0] = s;
    b->nsealed = 2;
    CHECK(nv3_d3d_find_state(b, &s) == -1);
    b->gpu = (struct nv3_gpu_s *) b;
    reusable = 1;
    CHECK(nv3_d3d_find_state(b, &s) == 0);
    reusable = 0; /* the driver replaced the system-memory texture */
    CHECK(nv3_d3d_find_state(b, &s) == -1);
    b->nsealed = 0;
    CHECK(nv3_d3d_find_state(b, &s) == 0);
    b->nsealed = 2;
    s.tex_vram = b->states[0].tex_vram = 1;
    CHECK(nv3_d3d_find_state(b, &s) == 0);
    s.config = 7;
    CHECK(nv3_d3d_find_state(b, &s) == -1);
    s.config = 0;
    s.tex_size = 32;
    s.tex_pages[0] = 0x1000;
    b->states[0] = s;
    b->parallel = 1;
    b->nregions = 1;
    card.nvbase.svga.vram_mask = 0xfffff;
    b->regions[0].wlo = 0x1000;
    b->regions[0].whi = 0x101f;
    CHECK(nv3_d3d_find_state(b, &s) == -1); /* intervening render to texture */
    b->regions[0].wlo = 0x2000;
    b->regions[0].whi = 0x201f;
    CHECK(nv3_d3d_find_state(b, &s) == 0);
    free(b);

    const uint32_t sizes[] = {32, 4096, 4097, 8192, 262144};
    const uint32_t offsets[] = {0, 1, 4095};
    for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++)
        for (unsigned j = 0; j < sizeof(offsets)/sizeof(offsets[0]); j++) {
            memset(&card, 0xa5, sizeof(card));
            card.pgraph.prim.d3d.tex_mapped = false;
            card.pgraph.prim.d3d.tex_offset = 0;
            adjust = offsets[j];
            resolves = 0;
            nv3_d3d_map_texture(sizes[i]);
            uint32_t pages = MIN(D3_TEX_PAGES, (sizes[i] + adjust + 4095) >> 12);
            CHECK(mapped_pages == pages && resolves == pages);
            for (uint32_t p = 0; p < D3_TEX_PAGES; p++) {
                CHECK(card.pgraph.prim.d3d.tex_pages[p] == (p < pages ? 0x100000 + p * 4096 : 0));
                CHECK(card.pgraph.prim.d3d.tex_rpages[p] == (p < pages ? 0x200000 + p * 4096 : 0));
            }
            nv3_d3d_map_texture(sizes[i]);
            CHECK(resolves == pages);
        }
    /* Point sampling (both kinds) takes the texel that (u, v) falls in, not one half a texel on */
    static uint8_t vram[0x1000];
    memset(&card, 0, sizeof(card));
    card.nvbase.svga.vram      = vram;
    card.nvbase.svga.vram_mask = sizeof(vram) - 1;
    memset(&s, 0, sizeof(s));
    s.tex_vram   = 1;
    s.tex_size   = 32;
    s.tex_format = 0x22100000; /* 4x4, X1R5G5B5 */
    for (uint32_t t = 0; t < 4; t++)
        for (uint32_t x = 0; x < 4; x++)
            ((uint16_t *) vram)[nv3_d3d_swizzle(x, t)] = (uint16_t) (t * 4 + x);
    for (s.config = 0; s.config < 2; s.config++)
        for (uint32_t y = 0; y < 16; y++)
            for (uint32_t x = 0; x < 16; x++) {
                uint32_t c = nv3_d3d_sample(&s, ((float) x + 0.5f) / 16.0f, ((float) y + 0.5f) / 16.0f, 0);
                CHECK(((c & 0xff) >> 3) == (y / 4) * 4 + x / 4);
            }
    /* SRCCOLOR's colour inverse leaves the alpha alone: destination x (1 - source), written with
       COLOR_WRITE_ALPHA and X8R8G8B8, as NV3DD32 programs D3DBLEND_ZERO / D3DBLEND_INVSRCCOLOR */
    nv3_d3d_batch_t *ib = calloc(1, sizeof(*ib));
    static monitor_t mon;
    static uint8_t   changed[16];
    nv3_d3d_span_t   sp = { 0, 0, 1, 0 };

    card.nvbase.svga.monitor     = &mon;
    card.nvbase.svga.changedvram = changed;
    ib->states[0].bpp    = 2;
    ib->states[0].buf_on = 1;
    ib->states[0].config    = 0x61281450;
    ib->states[0].alpha_ctl = 0x800;
    ib->tris[0].c[D3_AT_A] = 0x80;
    ib->tris[0].c[D3_AT_R] = 0xc0;
    ib->tris[0].c[D3_AT_G] = 0x40;
    ib->tris[0].c[D3_AT_B] = 0xa0;
    ib->tris[0].c[D3_AT_Q] = 1.0f;
    ((uint16_t *) vram)[0] = 0x7fff;
    nv3_d3d_span(ib, &sp);
    CHECK(((uint16_t *) vram)[0] == (((0x3f >> 3) << 10) | ((0xbf >> 3) << 5) | (0x5f >> 3)));
    free(ib);

    for (int g = 0; g < 2; g++)
        for (uint32_t v = 0; v < 256; v++)
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++)
                    CHECK(nv3_d3d_dither_8to5(v, x, y, g) == dither_ref(v, x, y, g));
    /* Blending: 5-bit colours, a 4-bit factor, and only the source is dithered */
    memset(&s, 0, sizeof(s));
    for (s.dither = 0; s.dither < 2; s.dither++)
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) {
                for (uint32_t d = 0; d < 32; d++) {
                    uint16_t dst = (uint16_t) ((d << 10) | ((31 - d) << 5) | d);

                    s.config = 0; /* a transparent pixel leaves what lies under it */
                    CHECK(nv3_d3d_blend(&s, 0x00ffffff, dst, x, y) == dst);
                    s.config = 0x10000000; /* so does adding black */
                    CHECK(nv3_d3d_blend(&s, 0xff000000, dst, x, y) == dst);
                }
                s.config = 0; /* half of white over black: 31 x 8 / 16 */
                CHECK(nv3_d3d_blend(&s, 0x80ffffff, 0, x, y) == ((15 << 10) | (15 << 5) | 15));
                CHECK(nv3_d3d_blend(&s, 0xffffffff, 0, x, y) == 0x7fff);
                s.config = 0x60000000; /* source x destination, half intensity destination */
                CHECK(nv3_d3d_blend(&s, 0xffffffff, (16 << 10) | (16 << 5) | 16, x, y) == ((15 << 10) | (15 << 5) | 15));
            }
    test_perspective();
    puts("NV3 state reuse and texture mapping tests passed");
    return 0;
}

/* Unused emulator services fail loudly if a focused test reaches them. */
void pclog(const char *fmt, ...) {}
/* Beige: the renderer's trace output (nv3_d3d_trace_left), off in tests */
void always_log(const char *fmt, ...) {}
uint32_t nv3_ramin_read32(uint32_t addr, void *priv) { abort(); }
void nv_warning(const char *fmt, ...) { abort(); }
void nv3_pgraph_interrupt_invalid(uint32_t num) { abort(); }
void nv3_render_copy_run(const nv3_render_copy_t *c) { abort(); }
uint32_t nv3_render_surface_format(nv3_grobj_t g) { abort(); }
uint32_t nv3_render_cpp(uint32_t f) { abort(); }
bool nv3_render_fill_value(nv3_color_expanded_t c, nv3_grobj_t g, uint32_t *v) { abort(); }
nv3_color_expanded_t nv3_render_expand_color(uint32_t c, nv3_grobj_t g) { abort(); }
struct nv3_gpu_s *nv3_gpu_init(void) { abort(); }
void nv3_gpu_wait(struct nv3_gpu_s *g) { abort(); }
void nv3_gpu_close(struct nv3_gpu_s *g) { abort(); }
int nv3_gpu_shade(struct nv3_gpu_s *g, const nv3_d3d_batch_t *b) { abort(); }
int nv3_gpu_seal(struct nv3_gpu_s *g, nv3_d3d_batch_t *b) { abort(); }
int nv3_gpu_pending_overlaps(struct nv3_gpu_s *g, uint32_t lo, uint32_t hi) { abort(); }
int nv3_gpu_copy_later(struct nv3_gpu_s *g, const nv3_render_copy_t *c) { abort(); }
void nv3_gpu_counts(struct nv3_gpu_s *g, uint64_t *b, uint64_t *f) { abort(); }
thread_t *thread_create_named(void (*fn)(void *), void *p, const char *name) { abort(); }
int thread_wait(thread_t *t) { abort(); }
event_t *thread_create_event(void) { abort(); }
void thread_set_event(event_t *e) { abort(); }
void thread_reset_event(event_t *e) { abort(); }
int thread_wait_event(event_t *e, int t) { abort(); }
void thread_destroy_event(event_t *e) { abort(); }
uint8_t mem_readb_phys(uint32_t a) { abort(); }
uint32_t mem_size;
uint8_t *ram;
