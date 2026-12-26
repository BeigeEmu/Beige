/*
 * Beige    Tests for the Banshee/Voodoo3 2D engine's stretch: from and to
 *          linear and tiled surfaces, against a picture worked out here.
 *
 *          Copyright 2026 Beige contributors.
 */
#include "../../src/video/vid_voodoo_banshee_blitter.c"

#define VRAM (16 << 20)

/* What the headers' inline functions refer to; none of it is reached. */
uint8_t   *_mem_exec[MEM_MAPPINGS_NO];
uint8_t   *ram;
uint32_t   rammask;
cpu_state_t cpu_states[1];
uintptr_t  mem_held_read(UNUSED(uint32_t addr)) { return 0; }
int        mem_addr_is_ram(UNUSED(uint32_t addr)) { return 0; }
uint64_t   mmutranslatereal(UNUSED(uint32_t addr), UNUSED(int rw)) { return 0; }
void       addreadlookup_remapped(UNUSED(uint32_t virt), UNUSED(uint32_t phys), UNUSED(uint32_t host)) { }
void       thread_set_event(UNUSED(event_t *ev)) { }
void       thread_reset_event(UNUSED(event_t *ev)) { }
int        thread_wait_event(UNUSED(event_t *ev), UNUSED(int timeout)) { return 0; }

static voodoo_t *v;
static monitor_t mon;
static int       checks, failures;

/* The byte address of byte x of line y, as the card lays its surfaces out: tiles of 128 bytes by 32 lines. */
static uint32_t
at(uint32_t base, int tiled, int stride, int x, int y)
{
    if (tiled)
        return base + (y / 32) * stride * 4096 + (x / 128) * 4096 + (y % 32) * 128 + x % 128;
    return base + y * stride + x;
}

static uint32_t
texel(int x, int y, int bytes)
{
    const uint32_t c = 0x00010203u + (uint32_t) x * 0x00030507u + (uint32_t) y * 0x00111d01u;

    return (bytes == 1) ? (c & 0xff) : ((bytes == 2) ? (c & 0xffff) : (c & 0xffffff));
}

static void
put(uint32_t a, uint32_t c, int bytes)
{
    memcpy(&v->vram[a], &c, bytes);
}

static uint32_t
get(uint32_t a, int bytes)
{
    uint32_t c = 0;

    memcpy(&c, &v->vram[a], bytes);
    return c;
}

/* 128x64 from (0, 0) stretched to w by h at (0, 70), as 3dfx's Windows driver does it. */
static void
stretch(int bytes, uint32_t fmt, int stiled, int dtiled, int w, int h, uint32_t src, uint32_t dst)
{
    const int sstride = stiled ? 16 : 2048;
    const int dstride = dtiled ? 16 : 2048;
    int       bad     = 0;

    memset(v->vram, 0xa5, VRAM);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 128; x++)
            put(at(src, stiled, sstride, x * bytes, y), texel(x, y, bytes), bytes);

    voodoo_2d_reg_writel(v, 0x08, 0);
    voodoo_2d_reg_writel(v, 0x0c, (768 << 16) | 1024);
    voodoo_2d_reg_writel(v, 0x10, dst | (dtiled ? 0x80000000 : 0));
    voodoo_2d_reg_writel(v, 0x14, (fmt << 16) | dstride);
    voodoo_2d_reg_writel(v, 0x34, src | (stiled ? 0x80000000 : 0));
    voodoo_2d_reg_writel(v, 0x54, (fmt << 16) | sstride);
    voodoo_2d_reg_writel(v, 0x58, (64 << 16) | 128);
    voodoo_2d_reg_writel(v, 0x5c, 0);
    voodoo_2d_reg_writel(v, 0x68, (h << 16) | w);
    voodoo_2d_reg_writel(v, 0x6c, 70 << 16);
    voodoo_2d_reg_writel(v, 0x28, 0);
    voodoo_2d_reg_writel(v, 0x70, 0xcc000102);

    /* Which source pixel an enlarged one comes from may be out by one, so the middle of each is looked at. */
    for (int y = 0; y < 63; y++)
        for (int x = 0; x < 127; x++) {
            const int      dx = x * w / 128 + w / 256;
            const int      dy = y * h / 64 + h / 128;
            const uint32_t c  = get(at(dst, dtiled, dstride, dx * bytes, 70 + dy), bytes);
            int            ok = 0;

            for (int j = -1; j <= 1; j++)
                for (int i = -1; i <= 1; i++)
                    ok |= (x + i >= 0) && (y + j >= 0) && (c == texel(x + i, y + j, bytes));
            bad += !ok;
        }
    checks++;
    if (bad) {
        failures++;
        printf("FAIL %d bytes per pixel, %s to %s, %dx%d: %d of 8001 pixels wrong\n", bytes, stiled ? "tiled" : "linear",
               dtiled ? "tiled" : "linear", w, h, bad);
    }
}

int
main(void)
{
    static const struct {
        int      bytes;
        uint32_t fmt;
    } depth[3] = { { 1, 1 }, { 2, 3 }, { 4, 5 } };

    v              = (voodoo_t *) calloc(1, sizeof(voodoo_t));
    v->vram        = (uint8_t *) calloc(1, VRAM);
    v->changedvram = (uint8_t *) calloc(1, (VRAM >> 12) + 1);
    v->vram_max    = VRAM;
    v->fb_mask     = VRAM - 1;
    v->monitor     = &mon;

    for (int d = 0; d < 3; d++)
        for (int t = 0; t < 4; t++) {
            stretch(depth[d].bytes, depth[d].fmt, t & 1, t >> 1, 384, 192, 0x200000, 0x800000);
            stretch(depth[d].bytes, depth[d].fmt, t & 1, t >> 1, 300, 150, 0x200000, 0x800000);
        }

    /* A tiled source that runs off the end of the memory: nothing to read, nothing to crash on. */
    stretch(2, 3, 0, 0, 384, 192, 0x200000, 0x800000);
    voodoo_2d_reg_writel(v, 0x34, (VRAM - 4096) | 0x80000000);
    voodoo_2d_reg_writel(v, 0x54, (3 << 16) | 16);
    voodoo_2d_reg_writel(v, 0x58, (64 << 16) | 1024);
    voodoo_2d_reg_writel(v, 0x70, 0xcc000102);

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
