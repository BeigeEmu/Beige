/*
 * Beige    Tests for the Intel 810/815 3D engine's state parsing and mapping
 *          engine: the colour and chroma key instruction as Intel's Windows
 *          driver sends it, and the mip level a biased LOD picks.
 *
 *          Copyright 2026 Beige contributors.
 */
#include "../../src/video/vid_intel_i81x_3d.c"

static uint8_t vram[65536];
static int     checks, failures;

void pclog(UNUSED(const char *fmt), ...) { }

uint8_t *
i81x_ga_map(UNUSED(void *priv), uint32_t ga, uint32_t *run)
{
    if (ga >= sizeof(vram))
        return NULL;
    *run = (uint32_t) sizeof(vram) - ga;
    return &vram[ga];
}

event_t  *thread_create_event(void) { return NULL; }
void      thread_destroy_event(UNUSED(event_t *ev)) { }
void      thread_set_event(UNUSED(event_t *ev)) { }
void      thread_reset_event(UNUSED(event_t *ev)) { }
int       thread_wait_event(UNUSED(event_t *ev), UNUSED(int timeout)) { return 0; }
int       thread_wait(UNUSED(thread_t *t)) { return 0; }
thread_t *
thread_create_named(UNUSED(void (*rout)(void *param)), UNUSED(void *param), UNUSED(const char *name))
{
    return NULL;
}

static void
check(int ok, const char *what, double at, long got, long want)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s (%.4f): got %lX, wanted %lX\n", what, at, got, want);
    }
}
#define EQ(what, at, got, want) check((long) (got) == (long) (want), what, at, (long) (got), (long) (want))

static i81x_3d_t   r;
static i3d_state_t s;
static i3d_map_t   mp;

/* A 64x64 RGB 565 map with all its levels, each filled with its own colour. */
static void
make_map(void)
{
    static const uint32_t info[4] = { 0x7d000002, 0x02000404, 0x80060006, 0x00000000 };

    i3d_state(&r, &s, info, 4);
    i3d_map_setup(&s, 0, &mp);
    for (int l = 0; l < mp.levels; l++)
        for (int y = 0; y < mp.lh[l]; y++)
            for (int x = 0; x < mp.lw[l]; x++) {
                uint8_t *p = &vram[(uint32_t) (mp.row[l] + y) * mp.pitch + x * 2];

                p[0] = l + 1;
                p[1] = 0;
            }
}

static int
level_at(float lod)
{
    int            key = 0;
    const uint32_t v   = i3d_sample(&r.ctx, &s, &mp, 0, 0, 0.5f, 0.5f, lod, &key);

    return (int) ((v & 0xff) >> 3) - 1;
}

static void
test_levels(void)
{
    const uint32_t nearest = 0x7c100240, limits = 0x7c180016, bias = 0x7c200088;

    make_map();
    i3d_state(&r, &s, &nearest, 1);
    i3d_state(&r, &s, &limits, 1);
    EQ("mip mode", 0, s.mip[0], 1);
    EQ("coarsest level", 0, s.lod_min[0], 6);

    /* With no bias the level is the LOD's integer part. */
    for (float l = 0.0625f; l < 5.9f; l += 0.125f)
        EQ("level, no bias", l, level_at(l), (int) l);

    /* The bias Intel's Windows driver always sets, 8/16: the nearest level. */
    i3d_state(&r, &s, &bias, 1);
    EQ("bias", 0, s.lod_bias[0], 8);
    for (float l = 0.0625f; l < 5.9f; l += 0.125f)
        EQ("level, bias 0.5", l, level_at(l), (int) (l + 0.5f));
    EQ("limit", 9.0, level_at(9.0f), 6);
}

/* It read 1 too much, which put every map half a level too coarse. */
static void
test_log2(void)
{
    for (float x = 0.01f; x < 5000.0f; x *= 1.13f) {
        const double d = i3d_log2f(x) - log2(x);

        check(fabs(d) < 0.01, "log2, error in thousandths", x, (long) (d * 1000.0), 0);
    }
}

static void
test_key(void)
{
    /* Direct3D's key FF00FFh on a 565 map, as the driver sends it. */
    static const uint32_t opcode[2] = { 0x7d840001, 0x7d020001 };
    const uint32_t        on        = 0x63003000;
    int                   key;

    make_map();
    for (int o = 0; o < 2; o++) {
        uint32_t c[3] = { opcode[o], 0x1ff800f8, 0x5aff03ff };

        i3d_defaults(&s);
        make_map();
        i3d_state(&r, &s, &on, 1);
        EQ("chroma key on", o, s.chroma_en, 1);
        i3d_state(&r, &s, c, 3);
        EQ("kill", o, s.kill, 1);
        EQ("algorithm kept", o, s.key_new, 1);
        EQ("index", o, s.cidx, 0x5a);
        EQ("low", o, s.chroma_lo, 0xf800f8);
        EQ("high", o, s.chroma_hi, 0xff03ff);

        vram[0] = 0x1f;
        vram[1] = 0xf8;
        key     = 0;
        i3d_sample(&r.ctx, &s, &mp, 0, 0, 0.001f, 0.001f, 0.0f, &key);
        EQ("magenta is keyed", o, key, 1);
        key = 0;
        i3d_sample(&r.ctx, &s, &mp, 0, 0, 0.5f, 0.5f, 0.0f, &key);
        EQ("blue is not", o, key, 0);

        /* Only the algorithm (bits 30:29), then only kill off (28:27). */
        c[1] = 0x40000000;
        i3d_state(&r, &s, c, 3);
        EQ("old algorithm", o, s.key_new, 0);
        EQ("kill unchanged", o, s.kill, 1);
        c[1] = 0x10000000;
        i3d_state(&r, &s, c, 3);
        EQ("kill off", o, s.kill, 0);
        EQ("low unchanged", o, s.chroma_lo, 0xf800f8);
    }
}

int
main(void)
{
    i3d_lut_init();
    i3d_tlb_flush(&r.ctx);
    i3d_defaults(&s);
    test_log2();
    test_levels();
    i3d_defaults(&s);
    test_key();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
