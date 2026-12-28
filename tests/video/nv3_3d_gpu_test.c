/* The RIVA 128's triangles on the GPU lane: every batch is drawn by the CPU and by the GPU
   (NV3_3D_VERIFY) and must come out the same, here with vertex colours, alpha and fog under all
   kinds of perspective. Skipped without a Vulkan device. */
#include <stdarg.h>
#include "../../src/video/nv/nv3/render/nv3_render_d3d.c"
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

#define VRAM_SIZE (1 << 20)

static nv3_t     card;
nv3_t           *nv3 = &card;
static monitor_t mon;

int main(void)
{
    static const float q[6][3] = { { 1.0f, 0.1f, 0.4f }, { 0.02f, 3.0f, 0.7f }, { 0.5f, 0.5f, 0.5f },
                                   { 0.0f, 1.0f, 0.3f }, { 1e-6f, 1e-3f, 1.0f }, { 40.0f, 7.0f, 0.9f } };
    nv3_grobj_t      obj = { 0 };
    nv3_d3d_batch_t *b;
    uint64_t         batches, fallbacks;
    int              divided = 0;

    putenv("NV3_3D_VERIFY=1");
    card.nvbase.svga.vram        = calloc(1, VRAM_SIZE + 4096); /* as svga_init: the lane moves it */
    card.nvbase.svga.vram_max    = VRAM_SIZE;
    card.nvbase.svga.vram_mask   = VRAM_SIZE - 1;
    card.nvbase.svga.monitor     = &mon;
    card.nvbase.svga.changedvram = calloc(1, VRAM_SIZE >> 12);
    card.pgraph.bpitch[0]        = 512;
    card.pgraph.dst_canvas_max   = (128 << 16) | 256;
    card.pgraph.d3d_alpha        = 0x800;
    card.pgraph.prim.d3d.fog_color  = 0x30a0e0;
    card.pgraph.prim.d3d.tex_mapped = true;
    obj.grobj_0 = 1u << NV3_PGRAPH_CTX_SWITCH_DST_BUFFER0_ENABLED;
    nv3_d3d_init(1, 1);
    b = card.batch3d;
    if (!b->gpu) {
        puts("no Vulkan device: NV3 GPU tests skipped");
        return 0;
    }
    for (int round = 0; round < 2; round++) {
        card.pgraph.d3d_config = 0x01081150 | (round ? (1u << 28) : 0); /* source alpha blending; then adding */
        for (int i = 0; i < 48; i++) {
            nv3_d3d_vertex_t v[3] = { 0 };

            for (int k = 0; k < 3; k++) {
                v[k].x     = (float) ((i * 37 + (k == 1) * 190 + (k == 2) * 60) % 251) + 0.3f;
                v[k].y     = (float) (i + (k == 2) * 70) + 0.6f;
                v[k].z     = 0.5f;
                v[k].rhw   = q[i % 6][k];
                v[k].color = 0x9e3779b9u * (uint32_t) (i * 3 + k + 1);
                v[k].fog   = (uint8_t) ((0x7f4a7c15u * (uint32_t) (i * 3 + k + 5)) >> 24);
            }
            nv3_d3d_triangle(obj, &v[0], &v[1], &v[2]);
        }
        for (int i = 0; i < b->ntris; i++)
            divided += b->tris[i].cpersp;
        nv3_d3d_flush();
    }
    nv3_gpu_counts(b->gpu, &batches, &fallbacks);
    printf("%d triangles divided, %u of %u flushes differ, GPU %u batches, %u left to the CPU\n", divided, b->vbad, b->vflushes,
           (unsigned) batches, (unsigned) fallbacks);
    CHECK(divided > 0);
    CHECK((b->vflushes == 2) && (b->vbad == 0));
    CHECK((batches == 2) && (fallbacks == 0));
    nv3_d3d_close();
    puts("NV3 3D GPU tests passed");
    return 0;
}

/* What the 3D code reaches outside itself */
char usr_path[1024];
void pclog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
void always_log(const char *fmt, ...) {}
uint32_t nv3_ramin_read32(uint32_t addr, void *priv) { abort(); }
void nv_warning(const char *fmt, ...) { abort(); }
void nv3_pgraph_interrupt_invalid(uint32_t num) { abort(); }
void nv3_render_copy_run(const nv3_render_copy_t *c) { abort(); }
uint32_t nv3_render_surface_format(nv3_grobj_t g) { abort(); }
uint32_t nv3_render_cpp(uint32_t f) { abort(); }
bool nv3_render_fill_value(nv3_color_expanded_t c, nv3_grobj_t g, uint32_t *v) { abort(); }
nv3_color_expanded_t nv3_render_expand_color(uint32_t c, nv3_grobj_t g) { abort(); }
event_t *thread_create_event(void) { abort(); }
void thread_set_event(event_t *e) { abort(); }
void thread_reset_event(event_t *e) { abort(); }
int thread_wait_event(event_t *e, int t) { abort(); }
void thread_destroy_event(event_t *e) { abort(); }
uint8_t mem_readb_phys(uint32_t a) { abort(); }
uint32_t mem_size;
uint8_t *ram;
uint32_t nv3_dma_map_pages(uint32_t inst, uint32_t off, uint32_t *addr, uint32_t pages, uint32_t *lin) { abort(); }
int agpgart_resolve(uint32_t addr, uint32_t *ram_addr) { return 0; }
void fatal(const char *fmt, ...) { abort(); }
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
void path_append_filename(char *dest, const char *s1, const char *s2) { sprintf(dest, "%s/%s", s1, s2); }
/* the lane's compiler thread, if it has one, runs at once */
thread_t *thread_create_named(void (*fn)(void *), void *p, const char *name) { fn(p); return NULL; }
int thread_wait(thread_t *t) { return 0; }
uint64_t tsc;
double cpuclock = 1.0;
