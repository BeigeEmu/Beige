/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Laguna3D's GPU lane (vid_cl_gd546x.c, the
 *          gpu_raster option) against the CPU: two cards get the same
 *          VRAM, TLUT and random primitives -- points, lines, polygons;
 *          flat and Gouraud; Z modes, 8- and 16-bit Z; linear and
 *          perspective textures of every texel mode with and without the
 *          TLUT, point and bilinear; patterns, stipples, dither, alpha,
 *          the pixel modes -- one drawing each at once on the CPU, the
 *          other batching them for the GPU. After every flush no byte of
 *          VRAM may differ. A second pass runs LAGUNA_3D_VERIFY's check
 *          (every GPU batch shaded again by the CPU) and wants no
 *          mismatch. Skipped without a Vulkan device.
 *
 *          The card's code is included as C; the rest of the emulator is
 *          stand-ins below. Its Vulkan plumbing, vid_cl_gd546x_vk.c, is
 *          linked as it is.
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

#include "../../src/video/vid_cl_gd546x.c"

static int failures;
static int verbose;
static int each;
static int stop_at = -1; /* LAGUNA_TEST_STOP=K: the first pass ends after K primitives (bisecting) */

/* ---- what the card's code reaches outside itself ---- */
cpu_state_t cpu_states[8];
uint64_t    tsc;
uint64_t    TIMER_USEC = 1;
double      cpuclock   = 1.0;
monitor_t  *video_monitor_pending;
uint32_t   *video_6to8;
uint32_t   *video_8togs;

void
pclog_ex(const char *fmt, va_list ap)
{
    if (verbose)
        vfprintf(stderr, fmt, ap);
}

void
pclog(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    pclog_ex(fmt, ap);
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

/* vid_cl_gd546x_vk.c's telemetry file (LAGUNA_VK_TELEMETRY, never set here) */
char usr_path[1024];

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

/* each card its own host memory (its host colour/Z buffers and maps) */
#define HOST_RAM (1 << 20)
static uint8_t  host_ram_a[HOST_RAM], host_ram_b[HOST_RAM];
static uint8_t *host_ram = host_ram_a;

void
dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t)
{
    (void) t;
    for (uint32_t i = 0; i < n; i++)
        d[i] = host_ram[(a + i) & (HOST_RAM - 1)];
}

void
dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t)
{
    (void) t;
    for (uint32_t i = 0; i < n; i++)
        host_ram[(a + i) & (HOST_RAM - 1)] = d[i];
}

/* the new VGA core: the cards here are made without it (dev->core 0) */
void      vgacore_beam(svga_t *s, int *h, int *v) { (void) s; *h = 0; *v = 0; }
void      vgacore_catch_up(svga_t *s) { (void) s; }
uint32_t  vgacore_char_addr(svga_t *s, int k) { (void) s; (void) k; return 0; }
uint32_t *vgacore_char_cell(svga_t *s, int k) { (void) s; (void) k; return NULL; }
void      vgacore_close(svga_t *s) { (void) s; }
uint8_t   vgacore_in(uint16_t a, svga_t *s) { (void) a; (void) s; return 0xff; }
void      vgacore_init(svga_t *s, uint32_t f) { (void) s; (void) f; }
void      vgacore_invalidate(svga_t *s) { (void) s; }
int       vgacore_legacy_forced(void) { return 1; }
void      vgacore_path_changed(svga_t *s) { (void) s; }
void      vgacore_mark(svga_t *s, uint32_t a) { (void) s; (void) a; }
void      vgacore_out(uint16_t a, uint8_t v, svga_t *s) { (void) a; (void) v; (void) s; }
void      vgacore_reset(svga_t *s) { (void) s; }
void      vgacore_set_ramdac_type(svga_t *s, int t) { (void) s; (void) t; }
int       vgacore_vretrace(svga_t *s) { (void) s; return 0; }

/* never reached: the card is never initialised through its device */
void  ddc_close(void *p) { (void) p; }
void *ddc_init(void *i) { (void) i; return NULL; }
void  debug_cmd_set_device_hook(void (*h)(const char *)) { (void) h; }
const char *device_get_bios_file(const device_t *d, const char *n, unsigned int f) { (void) d; (void) n; (void) f; return NULL; }
const char *device_get_config_bios(const char *n) { (void) n; return NULL; }
int   device_get_config_int(const char *n) { (void) n; return 0; }
void    i2c_gpio_close(void *d) { (void) d; }
void   *i2c_gpio_get_bus(void *d) { (void) d; return NULL; }
uint8_t i2c_gpio_get_scl(void *d) { (void) d; return 1; }
uint8_t i2c_gpio_get_sda(void *d) { (void) d; return 1; }
void   *i2c_gpio_init(char *n) { (void) n; return NULL; }
void    i2c_gpio_set(void *d, uint8_t c, uint8_t a) { (void) d; (void) c; (void) a; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                      uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                      void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p;
}
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *),
                   uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *),
                   void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p;
}
void mem_mapping_add(mem_mapping_t *m, uint32_t b, uint32_t s, uint8_t (*rb)(uint32_t, void *),
                     uint16_t (*rw)(uint32_t, void *), uint32_t (*rl)(uint32_t, void *),
                     void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                     void (*wl)(uint32_t, uint32_t, void *), uint8_t *e, uint32_t f, void *p)
{
    (void) m; (void) b; (void) s; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl; (void) e; (void) f; (void) p;
}
void mem_mapping_disable(mem_mapping_t *m) { (void) m; }
void mem_mapping_set_addr(mem_mapping_t *m, uint32_t b, uint32_t s) { (void) m; (void) b; (void) s; }
void mem_mapping_set_handler(mem_mapping_t *m, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                             uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *),
                             void (*ww)(uint32_t, uint16_t, void *), void (*wl)(uint32_t, uint32_t, void *))
{
    (void) m; (void) rb; (void) rw; (void) rl; (void) wb; (void) ww; (void) wl;
}
void pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *s)
{
    (void) t; (void) r; (void) w; (void) p; (void) s;
}
void pci_irq(uint8_t s, uint8_t i, int l, int st, uint8_t *is) { (void) s; (void) i; (void) l; (void) st; (void) is; }
int  rom_init(rom_t *r, const char *f, uint32_t a, int s, int m, int o, uint32_t fl)
{
    (void) r; (void) f; (void) a; (void) s; (void) m; (void) o; (void) fl;
    return 0;
}
void svga_close(svga_t *s) { (void) s; }
uint8_t svga_in(uint16_t a, void *p) { (void) a; (void) p; return 0xff; }
void    svga_out(uint16_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
int svga_init(const device_t *i, svga_t *s, void *p, int m, void (*r)(struct svga_t *), uint8_t (*vi)(uint16_t, void *),
              void (*vo)(uint16_t, uint8_t, void *), void (*h)(struct svga_t *, int), void (*o)(struct svga_t *, int))
{
    (void) i; (void) s; (void) p; (void) m; (void) r; (void) vi; (void) vo; (void) h; (void) o;
    return 0;
}
uint8_t  svga_read(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
uint16_t svga_readw(uint32_t a, void *p) { (void) a; (void) p; return 0xffff; }
uint32_t svga_readl(uint32_t a, void *p) { (void) a; (void) p; return 0xffffffff; }
uint8_t  svga_read_linear(uint32_t a, void *p) { (void) a; (void) p; return 0xff; }
void     svga_write(uint32_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writew(uint32_t a, uint16_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_writel(uint32_t a, uint32_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_write_linear(uint32_t a, uint8_t v, void *p) { (void) a; (void) v; (void) p; }
void     svga_recalctimings(svga_t *s) { (void) s; }
void     svga_render_4bpp_highres(svga_t *s) { (void) s; }
void     svga_render_8bpp_lowres(svga_t *s) { (void) s; }
void     svga_render_8bpp_highres(svga_t *s) { (void) s; }
void     svga_render_15bpp_highres(svga_t *s) { (void) s; }
void     svga_render_16bpp_highres(svga_t *s) { (void) s; }
void     svga_render_24bpp_highres(svga_t *s) { (void) s; }
void     svga_render_32bpp_highres(svga_t *s) { (void) s; }
void     svga_render_text_80(svga_t *s) { (void) s; }
void     svga_set_ramdac_type(svga_t *s, int t) { (void) s; (void) t; }
int      svga_vert_int_active(const svga_t *s) { (void) s; return 0; }
void     svga_vert_int_crtc_write(svga_t *s) { (void) s; }
void     timer_add(pc_timer_t *t, void (*c)(void *), void *p, int s) { (void) t; (void) c; (void) p; (void) s; }
void     timer_disable(pc_timer_t *t) { (void) t; }
void     timer_on_auto(pc_timer_t *t, double p) { (void) t; (void) p; }
void     video_inform_card(video_timing_t *v, const video_timings_t *p, int t, monitor_t *m) { (void) v; (void) p; (void) t; (void) m; }
uint32_t video_timing_generation;
void     video_timing_update(video_timing_t *v) { v->generation = video_timing_generation; }
vinput_t      *vinput_init(void) { return NULL; }
void           vinput_close(vinput_t *v) { (void) v; }
int            vinput_width(const vinput_t *v) { (void) v; return 720; }
int            vinput_field_lines(const vinput_t *v) { (void) v; return 240; }
double         vinput_field_period(const vinput_t *v) { (void) v; return 16683.0; }
void           vinput_next_field(vinput_t *v) { (void) v; }
int            vinput_field(const vinput_t *v) { (void) v; return 0; }
const uint8_t *vinput_line(const vinput_t *v, int l) { (void) v; (void) l; return NULL; }
void          *saa711x_init_config(void *i) { (void) i; return NULL; }
void           saa711x_close(void *p) { (void) p; }
void           saa711x_reset(void *p) { (void) p; }
void           saa711x_set_source(void *p, vinput_t *v) { (void) p; (void) v; }

/* ---- the two cards ---- */
#define PHYS (4 << 20)

static monitor_t mon;

static laguna_t *
card_new(int gpu)
{
    laguna_t *dev = (laguna_t *) calloc(1, sizeof(laguna_t));

    dev->chip              = LAGUNA_5465;
    dev->phys_size         = PHYS;
    dev->vram_size         = PHYS << 1;
    dev->vram_mask         = dev->vram_size - 1;
    dev->svga.vram         = (uint8_t *) calloc(1, dev->vram_size);
    dev->svga.vram_mask    = dev->vram_mask;
    dev->svga.changedvram  = (uint8_t *) calloc(1, dev->vram_size >> 12);
    dev->svga.monitor      = &mon;
    dev->tex_cache         = (uint8_t *) calloc(1, LAGUNA_TEX_CACHE);
    dev->blt.tile_ctrl     = 20; /* 20 tiles of 128 bytes: 2560-byte lines */
    if (gpu)
        laguna_b3_init(dev, 1);
    return dev;
}

static void
card_free(laguna_t *dev)
{
    laguna_b3_close(dev);
    free(dev->svga.vram);
    free(dev->svga.changedvram);
    free(dev->tex_cache);
    free(dev);
}

static uint32_t seed = 12345;

static uint32_t
rnd(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int32_t
srnd(int32_t range)
{
    return (int32_t) (rnd() % (uint32_t) (2 * range + 1)) - range;
}

/* A random primitive into a register file and its instruction. */
static uint32_t
prim(uint8_t *r)
{
#define S(o, v) do { uint32_t v_ = (v); r[(o)] = v_; r[(o) + 1] = v_ >> 8; r[(o) + 2] = v_ >> 16; r[(o) + 3] = v_ >> 24; } while (0)
    uint32_t op   = (rnd() % 8 < 6) ? 2 : (rnd() & 1);
    uint32_t inst = (op << 27) | (rnd() & (IM_GOURAUD | IM_Z_ON | IM_LIGHTING | IM_STIPPLE | IM_PATTERN | IM_DITHER | IM_ALPHA | IM_FETCH | IM_WIDTH));
    uint32_t tex  = rnd() % 4;
    uint32_t ctl0 = rnd();
    uint32_t zmode = rnd() % 4;
    uint32_t base0, base1;
    /* the buffers' geometry (pixel mode, 8-bit Z, offsets) stays for a
       while, as in a frame: the batch keeps growing */
    static uint32_t scene_pm, scene_z8, scene_b0, scene_b1;
    static int      scene_left;

    if (!scene_left--) {
        scene_left = 1 + rnd() % 120;
        scene_pm   = (rnd() % 4 == 0) ? 0 : (1 + rnd() % 4);
        scene_z8   = !(rnd() % 6);
        scene_b0   = (rnd() % 8) << 6;
        scene_b1   = ((rnd() % 10) << 5) | ((22 + rnd() % 14) << 21);
        if (!(rnd() % 10))
            scene_b1 = (scene_b1 & ~(0xffu << 21)) | (((scene_b1 >> 5) & 0xff) << 21); /* Z on the colour lines */
    }

    if (tex == 1)
        tex = 2;
    inst |= tex << 16;
    if (!(rnd() % 30))
        inst |= IM_COLOR_OFF;
    if (rnd() % 3)
        inst &= ~(IM_STIPPLE | IM_PATTERN);
    /* no Z collision (it stays on the CPU) but now and then */
    ctl0 &= ~0x71000000;
    ctl0 |= zmode << 28;
    if (!(rnd() % 50))
        ctl0 |= 0x01000000;
    ctl0 = (ctl0 & ~0x10007) | scene_pm | (scene_z8 << 16);

    base0 = scene_b0 | (rnd() & 0x0fff0000);
    if (!(rnd() % 40))
        base0 |= 0x2000 << (rnd() & 1); /* a host buffer: on the CPU */
    if (tex && !(rnd() % 20))
        base0 |= 0x8000; /* a host texture */
    base1 = scene_b1;

    S(0x00, ((rnd() & 1) << 31) | ((uint32_t) (rnd() % 480) << 16) | (rnd() & 0xffff));
    S(0x04, (rnd() % 300) << 16);
    S(0x08, rnd() & 0xffffff);
    S(0x0c, rnd() & 0xffffff);
    S(0x10, rnd() & 0xffffff);
    S(0x14, (uint32_t) (srnd(4 << 16)) & 0x1fffffff);
    S(0x18, (rnd() % 48) | ((rnd() % 48) << 16));
    S(0x1c, (rnd() % 150) << 16 | (rnd() & 0xffff));
    S(0x20, (rnd() % 150) << 16 | (rnd() & 0xffff));
    S(0x24, (uint32_t) srnd(3 << 16) & 0x1fffffff);
    S(0x28, (uint32_t) srnd(3 << 16) & 0x1fffffff);
    for (int k = 0; k < 6; k++)
        S(0x2c + k * 4, (uint32_t) srnd(0x40000));
    S(0x44, rnd());
    S(0x48, (uint32_t) srnd(0x2000000));
    S(0x4c, (uint32_t) srnd(0x2000000));
    S(0x50, rnd() % (512 << 16));
    S(0x54, rnd() % (512 << 16));
    for (int k = 0; k < 4; k++)
        S(0x58 + k * 4, (uint32_t) srnd(0x30000));
    for (int k = 0; k < 4; k++)
        S(0x68 + k * 4, (uint32_t) srnd(0x400));
    S(0x78, (uint32_t) srnd(0x30000));
    S(0x7c, (uint32_t) srnd(0x30000));
    S(0xc0, rnd() & 0xffffff);
    S(0xc4, (uint32_t) srnd(0x80000) & 0x1ffffff);
    S(0xc8, (uint32_t) srnd(0x80000) & 0x1ffffff);
    S(0x104, ctl0);
    S(0x108, rnd());
    S(0x10c, rnd());
    S(0x110, rnd());
    S(0x114, base0);
    S(0x118, base1);
    S(0x120, (rnd() % 5) | ((rnd() % 5) << 4) | ((rnd() & 15) << 8) | (rnd() & 0xf0850000));
    S(0x124, ((rnd() & 0xff) << 5) | ((rnd() % 140) << 20));
    S(0x128, rnd());
    S(0x12c, rnd());
    S(0x130, rnd());
    S(0x134, rnd());
    for (int k = 0; k < 8; k++)
        S(0x140 + k * 4, rnd());
    if (rnd() % 4) { /* no clipping */
        S(0x160, 0x7ff0000);
        S(0x164, 0x7ff0000);
    } else {
        S(0x160, ((rnd() % 600) << 16) | (rnd() % 200));
        S(0x164, ((rnd() % 600) << 16) | (rnd() % 200));
    }
    S(0x210, rnd() & 0xff000);
    S(0x214, rnd() & 0x3fffc);
    S(0x240, rnd());
#undef S
    return inst;
}

static int
compare(const laguna_t *a, const laguna_t *b, const char *where, int n)
{
    for (uint32_t i = 0; i < a->vram_size; i++) {
        if (a->svga.vram[i] != b->svga.vram[i]) {
            fprintf(stderr, "%s, primitive %d: VRAM %06x CPU %02x GPU %02x (line %u, byte %u)\n", where, n, i,
                    a->svga.vram[i], b->svga.vram[i], i / 2560, i % 2560);
            failures++;
            return 0;
        }
    }
    if (memcmp(host_ram_a, host_ram_b, HOST_RAM)) {
        fprintf(stderr, "%s, primitive %d: host memory differs\n", where, n);
        failures++;
        return 0;
    }
    return 1;
}

static int
run(int verify, int nprims)
{
    laguna_t *a = card_new(0);
    laguna_t *b = card_new(1);
    uint8_t   regs[0x1000];
    int       ok = 1;

    if (!b->b3) {
        card_free(a);
        card_free(b);
        return -1;
    }
    b->b3->verify = verify;
    for (uint32_t i = 0; i < PHYS; i++)
        a->svga.vram[i] = b->svga.vram[i] = rnd();
    for (int i = 0; i < 256; i++)
        a->tlut[i] = b->tlut[i] = rnd();
    for (uint32_t i = 0; i < HOST_RAM; i++)
        host_ram_a[i] = host_ram_b[i] = rnd();
    memset(regs, 0, sizeof(regs));

    if (!verify && (stop_at >= 0) && (stop_at < nprims))
        nprims = stop_at;
    for (int n = 0; ok && (n < nprims); n++) {
        uint32_t inst = prim(regs);

        regs[0xfc] = inst; regs[0xfd] = inst >> 8; regs[0xfe] = inst >> 16; regs[0xff] = inst >> 24;
        memcpy(a->regs3d, regs, sizeof(regs));
        memcpy(b->regs3d, regs, sizeof(regs));
        host_ram = host_ram_a;
        laguna_3d_draw(a, inst);
        host_ram = host_ram_b; /* b's flushes too: only b batches */
        laguna_3d_draw(b, inst);

        switch (rnd() % 200) {
            case 0: /* the CPU writes a line, as through the frame buffer */
            case 1: {
                uint32_t o = (rnd() % (PHYS - 1280)) & ~3u;

                laguna_3d_sync(b);
                for (int k = 0; k < 1280; k++)
                    a->svga.vram[o + k] = b->svga.vram[o + k] = rnd();
                laguna_mark(a, o);
                laguna_mark(b, o);
                laguna_mark(a, o + 1279);
                laguna_mark(b, o + 1279);
                break;
            }
            case 2: { /* a new TLUT */
                laguna_3d_sync(b);
                for (int i = 0; i < 256; i++)
                    a->tlut[i] = b->tlut[i] = rnd();
                a->tlut_gen++;
                b->tlut_gen++;
                break;
            }
            case 3: /* a register read, a vblank: everything drawn */
            case 4:
            case 5:
                laguna_3d_sync(b);
                ok = compare(a, b, verify ? "verify pass" : "GPU pass", n);
                break;
            default:
                if (each) {
                    laguna_3d_sync(b);
                    ok = compare(a, b, verify ? "verify pass" : "GPU pass", n);
                }
                break;
        }
        if (!ok)
            fprintf(stderr, "  inst %08x ctl0 %08x ctl1 %08x base0 %08x base1 %08x tx0 %08x txbase %08x X %08x Y %08x YC %08x\n",
                    inst, laguna_r3d32(a, 0x104), laguna_r3d32(a, 0x110), laguna_r3d32(a, 0x114), laguna_r3d32(a, 0x118),
                    laguna_r3d32(a, 0x120), laguna_r3d32(a, 0x124), laguna_r3d32(a, 0x00), laguna_r3d32(a, 0x04),
                    laguna_r3d32(a, 0x18));
    }
    laguna_3d_sync(b);
    if (ok && !compare(a, b, verify ? "verify pass" : "GPU pass", nprims))
        fprintf(stderr, "  last: inst %08x ctl0 %08x ctl1 %08x base0 %08x base1 %08x tx0 %08x txbase %08x X %08x Y %08x YC %08x\n",
                laguna_r3d32(a, 0xfc), laguna_r3d32(a, 0x104), laguna_r3d32(a, 0x110), laguna_r3d32(a, 0x114),
                laguna_r3d32(a, 0x118), laguna_r3d32(a, 0x120), laguna_r3d32(a, 0x124), laguna_r3d32(a, 0x00),
                laguna_r3d32(a, 0x04), laguna_r3d32(a, 0x18));

    printf("%s: %llu batches, %llu on the GPU, %llu primitives batched, %llu spans",
           verify ? "verify" : "GPU", (unsigned long long) b->b3->batches, (unsigned long long) b->b3->gpu_batches,
           (unsigned long long) b->b3->prims_total, (unsigned long long) b->b3->spans_total);
    if (verify)
        printf(", %llu checked, %llu bad", (unsigned long long) b->b3->v_flushes, (unsigned long long) b->b3->v_bad);
    printf("\n");
    for (int i = 0; i < LG_FB_COUNT; i++) {
        if (b->b3->fb[i])
            printf("  on the CPU %llu x: %s\n", (unsigned long long) b->b3->fb[i], laguna_fb_name[i]);
    }
    if (!b->b3->gpu_batches) {
        fprintf(stderr, "no batch ran on the GPU\n");
        failures++;
    }
    if (verify && b->b3->v_bad) {
        fprintf(stderr, "the verifier found %llu bad batches\n", (unsigned long long) b->b3->v_bad);
        failures++;
    }
    card_free(a);
    card_free(b);
    return 0;
}

/* ---- the 2D side: auto-BitBLT headers (5465 TRM table 14-5) ---- */
static void
hdr_put(laguna_t *dev, uint32_t a, int hw, uint16_t v)
{
    dev->svga.vram[laguna_va(dev, a + hw * 2)]     = v;
    dev->svga.vram[laguna_va(dev, a + hw * 2 + 1)] = v >> 8;
}

/* A solid fill header at byte X hx, line hy: first halfword ctl, fill
   colour fg (FG and BGCOLOR), destination (dx, dy) and extent w x h in pixels, next header
   at (nx, ny) bytes/lines. */
static void
hdr_fill(laguna_t *dev, uint32_t hx, uint32_t hy, uint16_t ctl, uint8_t fg, int dx, int dy, int w, int h, int nx, int ny)
{
    uint32_t a = laguna_lin(dev, hx, hy);

    for (int i = 0; i < 34; i++)
        hdr_put(dev, a, i, 0);
    hdr_put(dev, a, 0x00, ctl);
    hdr_put(dev, a, 0x02, 0x00cc);                   /* DRAWDEF: source copy */
    hdr_put(dev, a, 0x03, (1 << 12) | (OPS_FILL << 4)); /* BLTDEF: fill to RDRAM */
    hdr_put(dev, a, 0x04, fg | (fg << 8));
    hdr_put(dev, a, 0x05, fg | (fg << 8));
    hdr_put(dev, a, 0x06, fg | (fg << 8));           /* a fill draws BGCOLOR */
    hdr_put(dev, a, 0x07, fg | (fg << 8));
    hdr_put(dev, a, 0x08, dx);
    hdr_put(dev, a, 0x09, dy);
    hdr_put(dev, a, 0x14, w);
    hdr_put(dev, a, 0x15, h);
    hdr_put(dev, a, 0x1a, nx);
    hdr_put(dev, a, 0x1b, ny);
}

static int
fill_seen(laguna_t *dev, int x, int y, int bpp, uint8_t fg)
{
    return dev->svga.vram[laguna_lin(dev, x * bpp, y)] == fg;
}

static void
expect(int cond, const char *what)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

static void
test_autoblt(void)
{
    for (int chip = 0; chip < 2; chip++) {
        for (int depth = 0; depth < 2; depth++) {
            laguna_t *dev = card_new(0);
            int       bpp = depth + 1;
            char      what[128];

            dev->chip         = chip ? LAGUNA_5464 : LAGUNA_5462;
            dev->blt.control  = 0x0100 | (depth << 13); /* AUTO_BLT_EN, 8 or 16 bpp */
            dev->blt.tile_ctrl = 20;
            dev->blt.bitmask   = 0xffffffff;

            /* a chain of two fills: the chain bit is LNCNTL bit 9 on the
               5462, STRETCH_CNTL bit 7 on the 5464 */
            hdr_fill(dev, 0, 100, chip ? 0x0080 : 0x0200, 0x55, 10, 10, 4, 2, 128, 100);
            hdr_fill(dev, 128, 100, 0, 0x77, 20, 20, 3, 1, 0, 0);
            laguna_2d_write16(dev, 0x408, 0);
            laguna_2d_write16(dev, 0x40a, 0x8000 | 100); /* TRIGGER */
            sprintf(what, "%s %d bpp: first header's fill", chip ? "5464" : "5462", 8 * bpp);
            expect(fill_seen(dev, 10, 10, bpp, 0x55) && fill_seen(dev, 13, 11, bpp, 0x55) && !fill_seen(dev, 14, 10, bpp, 0x55), what);
            sprintf(what, "%s %d bpp: chained header's fill", chip ? "5464" : "5462", 8 * bpp);
            expect(fill_seen(dev, 20, 20, bpp, 0x77) && fill_seen(dev, 22, 20, bpp, 0x77) && !fill_seen(dev, 23, 20, bpp, 0x77), what);
            expect(dev->ab_count == 2, "two headers ran");

            /* the other chip's chain bit does not chain: on the 5462
               halfword 0 bit 7 is LNCNTL's reserved bit; on the 5464 bit 9
               is STRETCH_CNTL's */
            memset(dev->svga.vram, 0, PHYS);
            hdr_fill(dev, 0, 100, chip ? 0x0200 : 0x0080, 0x55, 10, 10, 4, 2, 128, 100);
            hdr_fill(dev, 128, 100, 0, 0x77, 20, 20, 3, 1, 0, 0);
            laguna_2d_write16(dev, 0x40a, 0x8000 | 100);
            sprintf(what, "%s: the other layout's chain bit chained", chip ? "5464" : "5462");
            expect(fill_seen(dev, 10, 10, bpp, 0x55) && !fill_seen(dev, 20, 20, bpp, 0x77), what);

            /* without AUTO_BLT_EN nothing runs */
            memset(dev->svga.vram, 0, PHYS);
            dev->blt.control &= ~0x0100;
            hdr_fill(dev, 0, 100, 0, 0x55, 10, 10, 4, 2, 0, 0);
            laguna_2d_write16(dev, 0x40a, 0x8000 | 100);
            expect(!fill_seen(dev, 10, 10, bpp, 0x55), "a header ran without AUTO_BLT_EN");
            card_free(dev);
        }
    }
}

/* ---- the 5465's filter regions (TRM 10.2.11) ---- */
static void
test_tj(void)
{
    struct {
        uint32_t tx2;
        int      f, w;
    } t[] = {
        { 0u << 24, 0x3f, 0 },     /* mask 3Fh: the lower quarter is A */
        { 0u << 24, 0x40, 0x40 },  /* the middle half interpolates */
        { 0u << 24, 0xbf, 0xbf },
        { 0u << 24, 0xc0, 256 },   /* the upper quarter is B */
        { 3u << 24, 0x07, 0 },     /* mask 07h: 1/32 edges */
        { 3u << 24, 0x08, 0x08 },
        { 3u << 24, 0xf7, 0xf7 },
        { 3u << 24, 0xf8, 256 },
        { 7u << 24, 0x01, 1 },     /* true bilinear */
        { 7u << 24, 0xfe, 0xfe },
        { 0x08000000u, 0x40, 0 },  /* smooth: (4 frac - 1) / 2 */
        { 0x08000000u, 0x80, 128 },
        { 0x08000000u, 0xbf, 254 },
        { 0x08000000u, 0xc0, 256 },
        { 0x10000000u, 0x7f, 0x40 }, /* step: the fraction masked */
        { 0x10000000u, 0xff, 0xc0 },
    };

    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        int w = laguna_tj_frac(t[i].tx2, t[i].f);

        if (w != t[i].w) {
            fprintf(stderr, "FAIL: tj_frac(%08x, %02x) = %d, want %d\n", t[i].tx2, t[i].f, w, t[i].w);
            failures++;
        }
    }
}

int
main(int argc, char **argv)
{
    int n = (argc > 1) ? atoi(argv[1]) : 20000;

    verbose = getenv("LAGUNA_TEST_VERBOSE") != NULL;
    each    = getenv("LAGUNA_TEST_EACH") != NULL;
    if (getenv("LAGUNA_TEST_STOP"))
        stop_at = atoi(getenv("LAGUNA_TEST_STOP"));
    mon.mon_changeframecount = 2;
    test_autoblt();
    test_tj();
    printf("auto-BitBLT headers and filter regions: %s\n", failures ? "FAILED" : "passed");
    if (run(0, n) < 0) {
        printf("no Vulkan device: skipped\n");
        return failures ? 1 : 0;
    }
    if (stop_at < 0)
        run(1, n / 4);
    if (failures)
        printf("%d failure(s)\n", failures);
    else
        printf("all passed\n");
    return failures ? 1 : 0;
}
