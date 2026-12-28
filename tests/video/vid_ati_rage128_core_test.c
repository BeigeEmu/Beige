/*
 * Beige: the ATI Rage 128 on the new VGA core (vid_vga_core.c).
 *
 * The display part of the chip (vid_ati_rage128_display.c, _vga.c, _ov0.c) on the core, against
 * the chip's rules: the extended CRTC's timing, pixel widths, offset and pitch, tiled scanout,
 * borders, blanking and the DAC, the pointer, interlace and double scan, the flip's load point,
 * the raster registers and the VLINE event, the drawing engines' change marks, the palette, and
 * VGA mode. Each card is also made on the old code (the "twin"), whose geometry the core's must
 * match. "legacy" as the argument runs the old code alone (it must still build and start).
 *
 * The rest of the chip (engines, CCE, GPU backend) is stubbed: the display only calls into it.
 */
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/thread.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>
#include "cpu.h"
#include <beige/vid_ati_rage128.h>
#include <beige/vid_ati_rage128_regs.h>

/* ---- Beige services ---------------------------------------------------- */

static monitor_t test_monitor;
monitor_t       *video_monitor_pending = &test_monitor;
monitor_t       *video_primary_monitor = &test_monitor;
int              disable_doubling;
uint64_t         tsc;
double           cpuclock = 33333333.0;
uint64_t         TIMER_USEC;
int              frames;
int              machine;
int              ibm8514_active;
int              vga_legacy_core;
uint64_t         VGACONST1;
uint64_t         VGACONST2;
cpu_state_t      cpu_states[1];
uint8_t          edatlookup[4][4];
int              enable_overscan;
int              suppress_overscan;
double           isa_timing;
dbcs_font_t     *fontdatksc5601;
dbcs_font_t     *fontdatksc5601_user;
int              xga_active;
int              vid_cga_contrast;
int              video_grayscale;
int              video_graytype;
uint32_t        *video_6to8;
uint32_t        *video_8togs;
uint32_t        *video_8to32;
uint32_t        *video_15to32;
uint32_t        *video_16to32;
const machine_t  machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI | MACHINE_AGP } };
int              timer_cb_active = 0;
uint128_t        timer_cb_ts     = 0;
uint32_t         video_timing_generation = 1;

void always_log(const char *fmt, ...) { (void) fmt; }
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }
void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }
void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start_timer ? TIMER_ENABLED : 0;
}
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor) { (void) timing; (void) desc; (void) type; (void) monitor; }
/* The card's bus costs (vid_ati_rage128.c's counts, in 3 CPU cycles a bus clock): set by hand, as
   the card's init isn't run here. */
static void
card_timing(video_timing_t *t)
{
    *t = (video_timing_t) { .generation = 1, .write_b = 6, .write_w = 6, .write_l = 3, .read_b = 60, .read_w = 60, .read_l = 63 };
}
void video_wait_for_buffer_monitor(monitor_t *monitor) { (void) monitor; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; }
uint8_t video_force_resize_get_monitor(monitor_t *monitor) { (void) monitor; return 0; }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { (void) res; (void) monitor; }
int machine_has_bus(int m, uintptr_t bus_flags) { (void) m; return !!(machines[0].bus_flags & bus_flags); }
void ibm8514_set_poll(svga_t *svga) { (void) svga; abort(); }
void ibm8514_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_output_recalctimings(svga_t *svga) { (void) svga; abort(); }
void ibm8514_redraw(svga_t *svga) { (void) svga; abort(); }
void xga_write_test(uint32_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t xga_read_test(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }
const char *machine_get_internal_name(void) { return "test"; }
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }
uint64_t plat_timer_read(void) { return 0; }
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
int device_get_config_int(const char *name) { (void) name; return 0; }
uint8_t log2i(uint32_t i) { uint8_t r = 0; while (i >>= 1) r++; return r; }
static int dummy_handle;
event_t *thread_create_event(void) { return (event_t *) &dummy_handle; }
thread_t *thread_create_named(void (*f)(void *param), void *param, const char *name) { (void) f; (void) param; (void) name; return (thread_t *) &dummy_handle; }
mutex_t *thread_create_mutex(void) { return (mutex_t *) &dummy_handle; }
void thread_close_mutex(mutex_t *m) { (void) m; }
int thread_wait_mutex(mutex_t *m) { (void) m; return 1; }
int thread_release_mutex(mutex_t *m) { (void) m; return 1; }
void thread_destroy_event(event_t *e) { (void) e; }
int thread_wait(thread_t *t) { (void) t; return 0; }
void thread_reset_event(event_t *e) { (void) e; }
int thread_wait_event(event_t *e, int timeout) { (void) e; (void) timeout; return 0; }
void thread_set_event(event_t *e) { (void) e; }

void
mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                uint8_t *exec, uint32_t flags, void *priv)
{
    map->base    = base;
    map->size    = size;
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
    map->exec    = exec;
    map->flags   = flags;
    map->priv    = priv;
    map->enable  = 1;
}
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void mem_mapping_set_handler(mem_mapping_t *map,
                             uint8_t (*read_b)(uint32_t addr, void *priv), uint16_t (*read_w)(uint32_t addr, void *priv), uint32_t (*read_l)(uint32_t addr, void *priv),
                             void (*write_b)(uint32_t addr, uint8_t val, void *priv), void (*write_w)(uint32_t addr, uint16_t val, void *priv), void (*write_l)(uint32_t addr, uint32_t val, void *priv))
{
    map->read_b  = read_b;
    map->read_w  = read_w;
    map->read_l  = read_l;
    map->write_b = write_b;
    map->write_w = write_w;
    map->write_l = write_l;
}
void mem_mapping_set_addr(mem_mapping_t *map, uint32_t base, uint32_t size) { map->base = base; map->size = size; map->enable = 1; }
void mem_mapping_set_base_ignore(mem_mapping_t *map, uint32_t mask) { map->base_ignore = mask; }
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- the rest of the chip: the display only calls into it ------------- */

_Thread_local int rage128_on_cce_thread;
int          rage128_do_log;
void rage128_log(const char *fmt, ...) { (void) fmt; }
void rage128_gen_int_update(rage128_t *dev) { (void) dev; }
void rage128_pm4_flip_notify(rage128_t *dev) { (void) dev; }
void rage128_synctel_scanline(rage128_t *dev, uint32_t addr, uint32_t len) { (void) dev; (void) addr; (void) len; }
void rage128_synctel_frame(rage128_t *dev) { (void) dev; }
void rage128_synctel_present(rage128_t *dev) { (void) dev; }
void rage128_synctel_cpu_read(rage128_t *dev, uint32_t addr, uint32_t len) { (void) dev; (void) addr; (void) len; }
void rage128_synctel_cpu_write(rage128_t *dev, uint32_t addr, uint32_t len) { (void) dev; (void) addr; (void) len; }
int rage128_gpu_scan_barrier(rage128_t *dev, uint32_t addr, uint32_t len) { (void) dev; (void) addr; (void) len; return 1; }
int rage128_gpu_scan_hazard(rage128_t *dev, uint32_t lo, uint32_t len) { (void) dev; (void) lo; (void) len; return 0; }
void rage128_gen_int_vblank(rage128_t *dev) { (void) dev; }
void rage128_gen_int_vsync(rage128_t *dev) { (void) dev; }
void rage128_gpu_cpu_barrier(rage128_t *dev, uint32_t addr, uint32_t len, int writes) { (void) dev; (void) addr; (void) len; (void) writes; }
void rage128_gpu_cpu_barrier_hit(rage128_t *dev, uint32_t addr, uint32_t len, int writes) { (void) dev; (void) addr; (void) len; (void) writes; }
void rage128_gpu_flip_mark(rage128_t *dev) { (void) dev; }
void rage128_gpu_ftl_flip(rage128_t *dev) { (void) dev; }
void rage128_gpu_ov0_bad(rage128_t *dev, uint64_t bad) { (void) dev; (void) bad; }
int rage128_gpu_ov0_compose(rage128_t *dev, const r128_ov0_frame_t *f) { (void) dev; (void) f; return 0; }
const uint32_t *rage128_gpu_ov0_row(rage128_t *dev, uint32_t row) { (void) dev; (void) row; return NULL; }
int rage128_gpu_ov0_verifying(rage128_t *dev) { (void) dev; return 0; }
uint64_t rage128_gpu_pace_window(rage128_t *dev, uint32_t wall_ms, unsigned *cap_out) { (void) dev; (void) wall_ms; if (cap_out) *cap_out = 0; return 0; }
void rage128_gpu_present_copy(rage128_t *dev, uint32_t src, uint32_t len) { (void) dev; (void) src; (void) len; }
void rage128_gpu_present_fence(rage128_t *dev, uint32_t src, uint32_t len) { (void) dev; (void) src; (void) len; }
void rage128_pm4_drain_wait(rage128_t *dev) { (void) dev; }
void rage128_raster_flush(rage128_t *dev) { (void) dev; }
uint32_t plat_get_ticks(void) { return 0; }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
#include "cpu_table.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"
cpu_family_t *cpu_f;
CPU          *cpu_s;
int cpu_pci_speed = 33333333;
int cpu_agp_speed = 66666666;
int rage128_gpu_snap_pick(rage128_t *dev, uint32_t want_src, uint32_t *src, uint64_t *seq) { (void) dev; (void) want_src; (void) src; (void) seq; return 0; }
void rage128_gpu_present(rage128_t *dev) { (void) dev; }

/* ---- harness ------------------------------------------------------------ */

static int        legacy;
static rage128_t *r;     /* the card under test */
static rage128_t *twin;  /* the same card on the old code */
static rage128_t *cur;   /* the card the helpers talk to */
static svga_t    *sv;
static bitmap_t   bmp;
static int        failures;
static int        checks;
static int        max_shown = 60;
static uint32_t   t6[256];
static uint32_t   t8[256];
static uint32_t   t332[256];
static uint32_t   t15[65536];
static uint32_t   t16[65536];

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            if (failures++ < max_shown) {                   \
                printf("FAIL %s:%d: ", __func__, __LINE__); \
                printf(__VA_ARGS__);                        \
                printf("\n");                               \
            }                                               \
        }                                                   \
    } while (0)

static void use(rage128_t *c) { cur = c; sv = &c->svga; }
static void reg(uint32_t off, uint32_t v) { rage128_display_reg_write(cur, off, v, 0xffffffffu); }
static uint32_t
reg_in(uint32_t off)
{
    uint32_t v = 0;

    rage128_display_reg_read(cur, off, &v);
    return v;
}
static void oreg(uint32_t off, uint32_t v) { rage128_ov0_reg_write(cur, off, v, 0xffffffffu); }
static void    out(uint16_t p, uint8_t v) { rage128_vga_out(p, v, cur); }
static uint8_t in(uint16_t p) { return rage128_vga_in(p, cur); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

/* Run the same register writes on the twin and the card. */
#define BOTH(stmt)       \
    do {                 \
        if (twin) {      \
            use(twin);   \
            stmt;        \
        }                \
        use(r);          \
        stmt;            \
    } while (0)

static rage128_t *
make_card(int old)
{
    static const device_t info = { .name = "Rage 128 test", .flags = DEVICE_AGP };
    rage128_t *c = calloc(1, sizeof(rage128_t));

    vga_legacy_core = old;
    c->vram_size    = 16u << 20;
    c->vram_mask    = c->vram_size - 1;
    c->ref_freq_hz  = 29500000.0;
    c->core         = !vgacore_legacy_forced();
    svga_init(&info, &c->svga, c, c->vram_size, rage128_recalctimings, rage128_vga_in, rage128_vga_out,
              rage128_hwcursor_draw, rage128_overlay_draw);
    card_timing(&c->svga.timing);
    c->svga.vsync_callback = rage128_vsync_callback;
    c->svga.vblank_start   = rage128_vblank_start;
    c->svga.conv_16to32    = rage128_conv_16to32;
    timer_add(&c->vline_timer, rage128_vline_timer, c, 0);
    c->svga.hwcursor.cur_xsize = 64;
    c->svga.hwcursor.cur_ysize = 64;
    c->svga.adv_flags |= FLAG_PANNING_ATI;
    rage128_display_reset(c);
    if (c->core) {
        rage128_core_init(c);
        rage128_updatemapping(c);
    }
    use(c);
    /* An identity palette at 8 bits a gun: indices and colour bytes show as themselves. */
    reg(RAGE128_DAC_CNTL, RAGE128_DAC_8BIT_EN | RAGE128_DAC_VGA_ADR_EN | 0xff000000u);
    reg(RAGE128_PALETTE_INDEX, 0);
    for (int i = 0; i < 256; i++)
        reg(RAGE128_PALETTE_DATA, (uint32_t) i * 0x010101u);
    return c;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (twin)
        memcpy(twin->svga.vram, r->svga.vram, r->svga.vram_max);
    vgacore_invalidate(&r->svga);
}

static void
run_lines(int n)
{
    vgacore_t *c = (vgacore_t *) r->svga.vgacore;

    use(r);
    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(&r->svga);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

/* Run to the start of a frame, then n whole frames. */
static void
run_frames(int n)
{
    vgacore_t *c     = (vgacore_t *) r->svga.vgacore;
    int        guard = 0;

    do
        run_lines(1);
    while ((c->vc != 0) && (guard++ < 10000));
    run_lines(c->vtotal * n);
}

/* Run until the core's line counter is v. */
static void
run_to_line(int v)
{
    vgacore_t *c     = (vgacore_t *) r->svga.vgacore;
    int        guard = 0;

    while ((c->vc != v) && (guard++ < 10000))
        run_lines(1);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) r->svga.vgacore;

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

/* ---- the extended CRTC -------------------------------------------------- */

/* A 640x480 picture: 100 characters a line, 525 lines; pw CRTC_PIX_WIDTH, off CRTC_OFFSET
   (bytes), pitch CRTC_PITCH (8 pixels); gen: further CRTC_GEN_CNTL bits. */
static void
set_crtc(int pw, uint32_t off, uint32_t pitch, uint32_t gen)
{
    reg(RAGE128_CRTC_GEN_CNTL, 0);
    reg(RAGE128_CRTC_H_TOTAL_DISP, 99 | (79u << 16));
    reg(RAGE128_CRTC_H_SYNC_STRT_WID, (83u << 3) | (8u << 16));
    reg(RAGE128_CRTC_V_TOTAL_DISP, 524 | (479u << 16));
    reg(RAGE128_CRTC_V_SYNC_STRT_WID, 489 | (2u << 16));
    reg(RAGE128_OVR_WID_LEFT_RIGHT, 0);
    reg(RAGE128_OVR_WID_TOP_BOTTOM, 0);
    reg(RAGE128_CRTC_OFFSET_CNTL, 0);
    reg(RAGE128_CRTC_PITCH, pitch);
    reg(RAGE128_CRTC_OFFSET, off);
    reg(RAGE128_CRTC_GEN_CNTL, RAGE128_CRTC_EXT_DISP_EN | RAGE128_CRTC_EN | ((uint32_t) pw << 8) | gen);
}

/* The core's geometry and line period against the old code's. */
static void
compare_old(const char *what)
{
    vgacore_t   *c       = (vgacore_t *) r->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;
    /* Both double 320-wide double-scanned modes for the shape: the old code's hdisp says 640
       then. */
    const int    oldw    = o->hdisp;

    CHECK(c->act_w == oldw, "%s: %d wide, the old code %d", what, c->act_w, oldw);
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f", what, newline, oldline);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(r->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, r->svga.bpp, o->bpp);
}

/* A pixel of the frame buffer as the chip reads it, through the identity palette. */
static uint32_t
want(int bpp, uint32_t a, int x, int lo_first)
{
    const uint8_t *v = sv->vram;
    const uint32_t m = sv->vram_mask;
    uint32_t       p;

    switch (bpp) {
        case 4:
            p = v[(a + (uint32_t) (x >> 1)) & m];
            p = ((x & 1) ^ lo_first) ? (p & 15) : (p >> 4);
            return p * 0x010101u;
        case 8:
            return v[(a + (uint32_t) x) & m] * 0x010101u;
        case 15:
            p = v[(a + 2u * x) & m] | (v[(a + 2u * x + 1) & m] << 8);
            return (((p >> 10) & 31) << 19) | (((p >> 5) & 31) << 11) | ((p & 31) << 3);
        case 16:
            p = v[(a + 2u * x) & m] | (v[(a + 2u * x + 1) & m] << 8);
            return (((p >> 11) & 31) << 19) | (((p >> 5) & 63) << 10) | ((p & 31) << 3);
        case 24:
            return v[(a + 3u * x) & m] | (v[(a + 3u * x + 1) & m] << 8) | (v[(a + 3u * x + 2) & m] << 16);
        default:
            return v[(a + 4u * x) & m] | (v[(a + 4u * x + 1) & m] << 8) | (v[(a + 4u * x + 2) & m] << 16);
    }
}

/* Every pixel of a w x h picture at start with pitch bytes a line. */
static void
picture(int bpp, uint32_t start, uint32_t pitch, int w, int h, int lo_first, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t got = pixel(x, y);
            const uint32_t exp = want(bpp, start + (uint32_t) y * pitch, x, lo_first);

            if ((got != exp) && (bad++ < 3))
                CHECK(0, "%s: (%d,%d) %06x, want %06x", what, x, y, got, exp);
        }
    CHECK(!bad, "%s: %d pixels wrong", what, bad);
}

static const int pw_bpp[7] = { 0, 4, 8, 15, 16, 24, 32 };

static void
test_formats(void)
{
    for (int pw = 1; pw <= 6; pw++) {
        const int      bpp   = pw_bpp[pw];
        const uint32_t pitch = 96; /* 768 pixels */
        const uint32_t bytes = (bpp == 4) ? (pitch * 4) : (pitch * 8 * ((bpp == 15) ? 2 : (bpp / 8)));
        char           what[32];

        for (int order = 0; order < ((bpp == 4) ? 2 : 1); order++) {
            snprintf(what, sizeof(what), "%d bpp%s", bpp, order ? " low first" : "");
            BOTH(reg(RAGE128_DAC_CNTL, (cur->dac_cntl & ~(uint32_t) RAGE128_DAC_4BPP_PIX_ORDER) | (order ? RAGE128_DAC_4BPP_PIX_ORDER : 0)));
            BOTH(set_crtc(pw, 0x2000, pitch, 0));
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            compare_old(what);
            CHECK(r->svga.bpp == ((bpp == 4) ? 8 : bpp), "%s: bpp %d", what, r->svga.bpp);
            picture(bpp, 0x2000, bytes, 640, 480, order, what);
        }
    }
    /* An undefined pixel width (0 or 7) is blank. */
    set_crtc(7, 0, 80, 0);
    run_frames(2);
    CHECK(pixel(10, 10) == 0 && pixel(600, 400) == 0, "pixel width 7: %06x", pixel(10, 10));
}

/* CRTC_OFFSET counts bytes, bits 2:0 are hard-wired 0; a new value waits for the frame's start:
   vcount = vtotal with CRTC_GEN_CNTL bit 18 clear. */
static void
test_offset(void)
{
    set_crtc(6, 0x10000, 80, 0);
    run_frames(2);
    picture(32, 0x10000, 2560, 640, 480, 0, "offset 10000h");
    run_to_line(100);
    reg(RAGE128_CRTC_OFFSET, 0x40007);
    CHECK(reg_in(RAGE128_CRTC_OFFSET) & (1u << 30), "GUI_TRIG_OFFSET set after the write: %08x", reg_in(RAGE128_CRTC_OFFSET));
    run_to_line(500);
    /* Still pending in the vertical blank: loads at vtotal, not at the blank's start. */
    CHECK(reg_in(RAGE128_CRTC_OFFSET) & (1u << 30), "GUI_TRIG_OFFSET in the blank: %08x", reg_in(RAGE128_CRTC_OFFSET));
    CHECK(r->crtc_offset_latched == 0x10000, "latched in the blank: %08x", r->crtc_offset_latched);
    run_to_line(1);
    CHECK(!(reg_in(RAGE128_CRTC_OFFSET) & (1u << 30)), "GUI_TRIG_OFFSET after vtotal: %08x", reg_in(RAGE128_CRTC_OFFSET));
    run_frames(1);
    picture(32, 0x40000, 2560, 640, 480, 0, "offset 40000h");

    /* CRTC_GEN_CNTL bit 18: the load at vsync start instead. */
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl | (1u << 18));
    run_frames(1);
    run_to_line(100);
    reg(RAGE128_CRTC_OFFSET, 0x80000);
    run_to_line(495);
    CHECK(r->crtc_offset_latched == 0x80000, "bit 18: latched at vsync start: %08x", r->crtc_offset_latched);
    run_frames(1);
    picture(32, 0x80000, 2560, 640, 480, 0, "bit 18 offset 80000h");
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl & ~(1u << 18));

    /* CRTC_OFFSET_LOCK (bit 31) holds the update back until it is cleared. */
    reg(RAGE128_CRTC_OFFSET, 0x20000 | 0x80000000u);
    run_frames(2);
    CHECK(r->crtc_offset_latched != 0x20000, "CRTC_OFFSET_LOCK held the flip: %08x", r->crtc_offset_latched);
    reg(RAGE128_CRTC_OFFSET, 0x20000);
    run_frames(2);
    CHECK(r->crtc_offset_latched == 0x20000, "the flip after the lock: %08x", r->crtc_offset_latched);
    /* CRTC_OFFSET_FLIP_CNTL: the next horizontal blank; the lines after show the new base at the
       same row offset. */
    reg(RAGE128_CRTC_OFFSET, 0x10000);
    run_frames(2);
    reg(RAGE128_CRTC_OFFSET_CNTL, 1u << 16);
    run_to_line(200);
    reg(RAGE128_CRTC_OFFSET, 0x100000);
    run_frames(0);
    run_to_line(0);
    for (int y = 0; y < 480; y += 37) {
        const uint32_t base = (y < 201) ? 0x10000 : 0x100000;

        CHECK(pixel(17, y) == want(32, base + (uint32_t) y * 2560, 17, 0), "hblank flip: line %d %06x, want base %x", y, pixel(17, y), base);
    }
    reg(RAGE128_CRTC_OFFSET_CNTL, 0);
}

/* Tiled scanout: the tile transform from the frame's anchor (r128_tile_off). */
static void
test_tiled(void)
{
    const uint32_t pitch = 2560;

    BOTH(set_crtc(6, 0, 80, 0));
    BOTH(reg(RAGE128_CRTC_OFFSET_CNTL, RAGE128_CRTC_TILE_EN));
    run_frames(2);
    compare_old("tiled 32 bpp");
    {
        int bad = 0;

        for (int y = 0; y < 480; y += 3)
            for (int x = 0; x < 640; x += 5) {
                const uint32_t a   = r128_tile_off((uint32_t) x * 4, (uint32_t) y, pitch);
                const uint32_t exp = sv->vram[a] | (sv->vram[a + 1] << 8) | (sv->vram[a + 2] << 16);

                if ((pixel(x, y) != exp) && (bad++ < 3))
                    CHECK(0, "tiled: (%d,%d) %06x, want %06x", x, y, pixel(x, y), exp);
            }
        CHECK(!bad, "tiled: %d pixels wrong", bad);
    }
    /* A CPU write into a tiled line shows (the core's own marks follow the mapped words). */
    {
        const uint32_t a = r128_tile_off(300 * 4, 222, pitch);

        run_frames(1);
        rage128_updatemapping(r);
        sv->vram[a] ^= 0xff;
        vgacore_mark(sv, a);
        run_frames(1);
        CHECK(pixel(300, 222) == (sv->vram[a] | (sv->vram[a + 1] << 8) | (sv->vram[a + 2] << 16)), "tiled write: %06x", pixel(300, 222));
    }
    reg(RAGE128_CRTC_OFFSET_CNTL, 0);
}

/* The border: OVR_WID_LEFT_RIGHT in characters, OVR_WID_TOP_BOTTOM in lines, OVR_CLR its colour
   past the palette. */
static void
test_border(void)
{
    const uint32_t clr = 0x123456;

    BOTH(set_crtc(2, 0, 80, 0));
    BOTH(reg(RAGE128_OVR_CLR, clr));
    BOTH(reg(RAGE128_OVR_WID_LEFT_RIGHT, 3 | (2u << 16)));
    BOTH(reg(RAGE128_OVR_WID_TOP_BOTTOM, 5 | (4u << 16)));
    run_frames(2);
    compare_old("border");
    CHECK(pixel(-1, 100) == clr, "left border %06x", pixel(-1, 100));
    CHECK(pixel(-16, 100) == clr, "left border's first %06x", pixel(-16, 100));
    CHECK(pixel(-17, 100) == 0, "blank left of the left border: %06x", pixel(-17, 100));
    CHECK(pixel(640, 100) == clr, "right border %06x", pixel(640, 100));
    CHECK(pixel(640 + 23, 100) == clr, "right border's last %06x", pixel(640 + 23, 100));
    CHECK(pixel(100, -1) == clr, "top border %06x", pixel(100, -1));
    CHECK(pixel(100, -4) == clr, "top border's first %06x", pixel(100, -4));
    CHECK(pixel(100, 480) == clr, "bottom border %06x", pixel(100, 480));
    CHECK(pixel(100, 484) == clr, "bottom border's last %06x", pixel(100, 484));
    CHECK(pixel(0, 0) == want(8, 0, 0, 0), "the picture inside the border %06x", pixel(0, 0));
    /* CRTC_STATUS.VBLANK_CUR: past the bottom border, not past the display. */
    run_to_line(482);
    CHECK(!(reg_in(RAGE128_CRTC_STATUS) & 1), "VBLANK_CUR in the bottom border");
    run_to_line(486);
    CHECK(reg_in(RAGE128_CRTC_STATUS) & 1, "VBLANK_CUR past the bottom border");
    BOTH(reg(RAGE128_OVR_WID_LEFT_RIGHT, 0));
    BOTH(reg(RAGE128_OVR_WID_TOP_BOTTOM, 0));
}

/* Blanking and the DAC. */
static void
test_blank(void)
{
    set_crtc(2, 0, 80, 0);
    reg(RAGE128_CRTC_EXT_CNTL, RAGE128_CRTC_DISPLAY_DIS);
    run_frames(2);
    CHECK(pixel(100, 100) == 0 && pixel(1, 1) == 0, "CRTC_DISPLAY_DIS: %06x", pixel(100, 100));
    reg(RAGE128_DAC_EXT_CNTL, RAGE128_DAC_FORCE_BLANK_OFF_EN);
    run_frames(2);
    CHECK(pixel(100, 100) == want(8, 100 * 640, 100, 0), "FORCE_BLANK_OFF_EN shows the picture: %06x", pixel(100, 100));
    reg(RAGE128_DAC_EXT_CNTL, 0);
    reg(RAGE128_CRTC_EXT_CNTL, 0);
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl | RAGE128_CRTC_DISP_REQ_EN_B);
    run_frames(2);
    CHECK(pixel(100, 100) == 0, "DISP_REQ_EN_B: %06x", pixel(100, 100));
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl & ~(uint32_t) (RAGE128_CRTC_DISP_REQ_EN_B | RAGE128_CRTC_EN));
    run_frames(2);
    CHECK(pixel(100, 100) == 0, "CRTC_EN clear: %06x", pixel(100, 100));
    set_crtc(2, 0, 80, 0);
    run_frames(2);
    CHECK(pixel(100, 100) == want(8, 100 * 640, 100, 0), "back on: %06x", pixel(100, 100));
    /* The DAC powered down: black, border too. */
    reg(RAGE128_OVR_WID_LEFT_RIGHT, 2);
    reg(RAGE128_OVR_CLR, 0xffffff);
    reg(RAGE128_DAC_CNTL, r->dac_cntl | RAGE128_DAC_PDWN);
    run_frames(2);
    CHECK(pixel(100, 100) == 0 && pixel(641, 100) == 0, "DAC_PDWN: %06x %06x", pixel(100, 100), pixel(641, 100));
    reg(RAGE128_DAC_CNTL, r->dac_cntl & ~(uint32_t) RAGE128_DAC_PDWN);
    /* Forced data: every dot the forced colour, border too. */
    reg(RAGE128_DAC_EXT_CNTL, RAGE128_DAC_FORCE_DATA_EN | 0x3ff0000u | (7u << 6));
    run_frames(2);
    {
        const uint32_t f = pixel(0, 0);

        CHECK(r->dac_const_on && (f == (r->dac_const_color & 0xffffff)), "forced data %06x, the card's %06x", f, r->dac_const_color);
        CHECK(pixel(300, 300) == f && pixel(641, 10) == f, "forced data everywhere: %06x %06x", pixel(300, 300), pixel(641, 10));
    }
    reg(RAGE128_DAC_EXT_CNTL, 0);
    reg(RAGE128_OVR_WID_LEFT_RIGHT, 0);
    run_frames(2);
    CHECK(pixel(100, 100) == want(8, 100 * 640, 100, 0), "DAC back: %06x", pixel(100, 100));
}

/* The pointer: 64 rows of 16 bytes, 8 of AND then 8 of XOR, pixel 0 in bit 7. */
static void
test_cursor(void)
{
    const uint32_t ca = 0x200000;

    set_crtc(6, 0, 80, 0);
    for (int row = 0; row < 64; row++) {
        for (int i = 0; i < 8; i++) {
            sv->vram[ca + row * 16 + i]     = (row & 1) ? 0xf0 : 0x0f; /* AND */
            sv->vram[ca + row * 16 + 8 + i] = 0xcc;                    /* XOR */
        }
    }
    reg(RAGE128_CUR_CLR0, 0x112233);
    reg(RAGE128_CUR_CLR1, 0x445566);
    reg(RAGE128_CUR_OFFSET, ca);
    reg(RAGE128_CUR_HORZ_VERT_OFF, 0);
    reg(RAGE128_CUR_HORZ_VERT_POSN, 50 | (100u << 16));
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl | RAGE128_CRTC_CUR_EN);
    vgacore_invalidate(sv);
    run_frames(2);
    for (int row = 0; row < 2; row++)
        for (int x = 0; x < 8; x++) {
            const int      a   = ((row ? 0xf0 : 0x0f) >> (7 - x)) & 1;
            const int      s   = (0xcc >> (7 - x)) & 1;
            const uint32_t pic = want(32, (50u + row) * 2560, 100 + x, 0);
            const uint32_t exp = !a ? (s ? 0x445566 : 0x112233) : (s ? (pic ^ 0xffffff) : pic);

            CHECK(pixel(100 + x, 50 + row) == exp, "cursor row %d x %d: %06x, want %06x", row, x, pixel(100 + x, 50 + row), exp);
        }
    CHECK(pixel(99, 50) == want(32, 50 * 2560, 99, 0), "left of the cursor");
    CHECK(pixel(100, 49) == want(32, 49 * 2560, 100, 0), "above the cursor");
    CHECK(pixel(100, 114) == want(32, 114 * 2560, 100, 0), "below the cursor");
    /* CUR_HORZ_VERT_OFF: HORZ_OFF (21:16) is how far into the map the first shown pixel is;
       VERT_OFF (5:0) only shortens the cursor to 64 - VERT_OFF rows. */
    reg(RAGE128_CUR_HORZ_VERT_OFF, 60 | (4u << 16));
    run_frames(2);
    CHECK(pixel(100, 54) == want(32, 54u * 2560, 100, 0), "VERT_OFF 60: four rows only: %06x", pixel(100, 54));
    CHECK(pixel(100, 53) != want(32, 53u * 2560, 100, 0), "VERT_OFF 60: the fourth row shown");
    {
        const int      a   = (0x0f >> 3) & 1; /* row 0, pixel 4 */
        const int      s   = (0xcc >> 3) & 1;
        const uint32_t pic = want(32, 50u * 2560, 100, 0);
        const uint32_t exp = !a ? (s ? 0x445566 : 0x112233) : (s ? (pic ^ 0xffffff) : pic);

        CHECK(pixel(100, 50) == exp, "cursor offsets: %06x, want %06x", pixel(100, 50), exp);
    }
    /* A blanked frame shows no pointer either. */
    reg(RAGE128_CRTC_EXT_CNTL, RAGE128_CRTC_DISPLAY_DIS);
    run_frames(2);
    CHECK(pixel(100, 50) == 0 && pixel(103, 51) == 0, "pointer in a blanked frame: %06x", pixel(100, 50));
    reg(RAGE128_CRTC_EXT_CNTL, 0);
    /* Double scan: each cursor row on two lines. */
    reg(RAGE128_CUR_HORZ_VERT_OFF, 0);
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl | RAGE128_CRTC_DBL_SCAN_EN);
    run_frames(2);
    CHECK(pixel(100 + 4, 50) == pixel(100 + 4, 51), "double scan: rows on two lines");
    CHECK(pixel(100 + 1, 52) != pixel(100 + 1, 50), "double scan: the next row on lines 52-53: %06x", pixel(101, 52));
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl & ~(uint32_t) (RAGE128_CRTC_CUR_EN | RAGE128_CRTC_DBL_SCAN_EN));
    run_frames(2);
    CHECK(pixel(100, 50) == want(32, 50 * 2560, 100, 0), "cursor off");
}

/* The video overlay: the window shows the source from its first line, whatever screen line the
   window starts at. The source is 32 lines of one colour each, 32 bpp, at 1:1. */
static void
test_overlay(void)
{
    static const uint32_t gen[3] = { 0, RAGE128_CRTC_INTERLACE_EN, RAGE128_CRTC_DBL_SCAN_EN };
    const uint32_t        va     = 0x300000;

    for (int m = 0; m < 3; m++) {
        set_crtc(6, 0, 80, gen[m]);
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 64; x++)
                *(uint32_t *) &sv->vram[va + y * 256 + x * 4] = 0x400000 + (y * 4) * 0x000101;
        oreg(RAGE128_OV0_Y_X_START, 100 | (50u << 16));
        oreg(RAGE128_OV0_Y_X_END, 163 | (81u << 16));
        oreg(RAGE128_OV0_V_INC, 0x100000);
        oreg(RAGE128_OV0_P1_V_ACCUM_INIT, 0x200000);
        oreg(RAGE128_OV0_FILTER_CNTL, 0xf); /* the hard-coded kernels */
        oreg(RAGE128_OV0_P1_BLANK_LINES_AT_TOP, 0x0fff | (31u << 16));
        oreg(RAGE128_OV0_VID_BUF0_BASE_ADRS, va);
        oreg(RAGE128_OV0_VID_BUF_PITCH0_VALUE, 256);
        oreg(RAGE128_OV0_AUTO_FLIP_CNTL, RAGE128_OV0_VID_PORT_SOFTWARE);
        oreg(RAGE128_OV0_H_INC, 0x10001000);
        oreg(RAGE128_OV0_STEP_BY, 0x101);
        oreg(RAGE128_OV0_P1_H_ACCUM_INIT, 0x300000);
        oreg(RAGE128_OV0_P1_X_START_END, 63);
        oreg(RAGE128_OV0_COLOUR_CNTL, 0x101000);
        oreg(RAGE128_OV0_KEY_CNTL, 1u << RAGE128_OV0_GRAPHIC_KEY_FN_SHIFT);
        oreg(RAGE128_OV0_SCALE_CNTL, RAGE128_OV0_SCALER_ENABLE | (RAGE128_OV0_SCALER_SOURCE_32BPP << RAGE128_OV0_SCALER_FORMAT_SHIFT));
        vgacore_invalidate(sv);
        run_frames(4);
        for (int y = 0; y < 32; y++) {
            const int      row = (m == 1) ? (y >> 1) : y; /* the accumulator steps once a field line */
            const uint32_t exp = 0x400000 + (row * 4) * 0x000101;

            CHECK(pixel(130, 50 + y) == exp, "overlay, mode %d, line %d: %06x, want %06x", m, y, pixel(130, 50 + y), exp);
        }
        CHECK(pixel(130, 49) != 0x400000 && pixel(130, 82) != 0x407c7c, "overlay, mode %d: only in its window", m);
        oreg(RAGE128_OV0_SCALE_CNTL, 0);
        run_frames(2);
    }
    set_crtc(6, 0, 80, 0);
    run_frames(2);
}

/* 320x200 double-scanned (VESA 10Dh-10Fh, 120h): each pixel twice, the line's time kept, and the
   pointer on the doubled dots. */
static void
test_hdbl(void)
{
    BOTH(set_crtc(6, 0, 40, RAGE128_CRTC_DBL_SCAN_EN));
    BOTH(reg(RAGE128_CRTC_H_TOTAL_DISP, 49 | (39u << 16)));
    BOTH(reg(RAGE128_CRTC_H_SYNC_STRT_WID, (42u << 3) | (4u << 16)));
    BOTH(reg(RAGE128_CRTC_V_TOTAL_DISP, 448 | (399u << 16)));
    BOTH(reg(RAGE128_CRTC_V_SYNC_STRT_WID, 412 | (2u << 16)));
    run_frames(2);
    compare_old("320x200 doubled");
    CHECK(((vgacore_t *) sv->vgacore)->act_w == 640, "320x200: %d wide", ((vgacore_t *) sv->vgacore)->act_w);
    for (int y = 0; y < 400; y += 37)
        for (int x = 0; x < 320; x += 29) {
            const uint32_t exp = want(32, (uint32_t) (y >> 1) * 1280, x, 0);

            CHECK(pixel(2 * x, y) == exp && pixel(2 * x + 1, y) == exp, "320x200 (%d,%d): %06x %06x, want %06x", x, y, pixel(2 * x, y),
                  pixel(2 * x + 1, y), exp);
        }
    /* The pointer at pixel 100: dots 200-201. */
    for (int row = 0; row < 64; row++)
        for (int i = 0; i < 16; i++)
            sv->vram[0x200000 + row * 16 + i] = (i < 8) ? 0x00 : 0xff; /* AND 0, XOR 1: CUR_CLR1 */
    reg(RAGE128_CUR_CLR1, 0x445566);
    reg(RAGE128_CUR_OFFSET, 0x200000);
    reg(RAGE128_CUR_HORZ_VERT_OFF, 0);
    reg(RAGE128_CUR_HORZ_VERT_POSN, 20 | (100u << 16));
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl | RAGE128_CRTC_CUR_EN);
    run_frames(2);
    CHECK(pixel(199, 40) == want(32, 20u * 1280, 99, 0), "320x200 pointer: left of it %06x", pixel(199, 40));
    CHECK(pixel(200, 40) == 0x445566 && pixel(201, 40) == 0x445566 && pixel(327, 40) == 0x445566, "320x200 pointer: %06x %06x %06x",
          pixel(200, 40), pixel(201, 40), pixel(327, 40));
    CHECK(pixel(328, 40) == want(32, 20u * 1280, 164, 0), "320x200 pointer: right of it %06x", pixel(328, 40));
    reg(RAGE128_CRTC_GEN_CNTL, r->crtc_gen_cntl & ~(uint32_t) RAGE128_CRTC_CUR_EN);
}

/* Interlace and double scan. */
static void
test_scan(void)
{
    BOTH(set_crtc(2, 0, 80, RAGE128_CRTC_DBL_SCAN_EN));
    run_frames(2);
    compare_old("double scan");
    for (int y = 0; y < 480; y += 47)
        CHECK(pixel(33, y) == want(8, (uint32_t) (y >> 1) * 640, 33, 0), "double scan line %d: %06x", y, pixel(33, y));
    BOTH(set_crtc(2, 0, 80, RAGE128_CRTC_INTERLACE_EN));
    run_frames(4);
    compare_old("interlace");
    for (int y = 0; y < 480; y += 47)
        CHECK(pixel(33, y) == want(8, (uint32_t) y * 640, 33, 0), "interlace line %d: %06x", y, pixel(33, y));
    /* The current line counts frame lines: two apart, the field's parity below. */
    run_to_line(100);
    {
        const uint32_t l = (reg_in(RAGE128_CRTC_VLINE_CRNT_VLINE) >> 16) & 0x7ff;

        CHECK((l >> 1) == 100 || (l >> 1) == 99, "interlaced CRNT_VLINE %u at field line 100", l);
    }
    /* VLINE counts frame lines too: line 400 comes in an interlaced frame of 525. */
    reg(RAGE128_CRTC_VLINE_CRNT_VLINE, 400);
    atomic_store(&r->gen_int_status, 0);
    run_frames(2);
    CHECK(atomic_load(&r->gen_int_status) & RAGE128_GIS_VLINE, "interlaced VLINE at frame line 400");
    reg(RAGE128_CRTC_VLINE_CRNT_VLINE, 0);
    BOTH(set_crtc(2, 0, 80, 0));
}

/* The raster registers and the VLINE event. */
static void
test_counter(void)
{
    set_crtc(2, 0, 80, 0);
    run_frames(1);
    run_to_line(100);
    {
        const uint32_t l = (reg_in(RAGE128_CRTC_VLINE_CRNT_VLINE) >> 16) & 0x7ff;
        const uint32_t s = reg_in(RAGE128_CRTC_STATUS);

        CHECK(l == 100 || l == 99, "CRNT_VLINE %u at line 100", l);
        CHECK(!(s & 1), "VBLANK_CUR at line 100: %08x", s);
        CHECK(((s >> 2) & 1) == (l & 1), "VLINE_SYNC is the line's parity: %08x", s);
    }
    run_to_line(490);
    CHECK(reg_in(RAGE128_CRTC_STATUS) & 1, "VBLANK_CUR at line 490");
    /* VLINE: GEN_INT_STATUS bit 1 at the line. */
    reg(RAGE128_CRTC_VLINE_CRNT_VLINE, 200);
    run_frames(0);
    run_to_line(5);
    atomic_store(&r->gen_int_status, 0);
    run_to_line(199);
    CHECK(!(atomic_load(&r->gen_int_status) & RAGE128_GIS_VLINE), "VLINE before line 200");
    run_to_line(200);
    CHECK(atomic_load(&r->gen_int_status) & RAGE128_GIS_VLINE, "VLINE at line 200");
    /* A line past the frame never comes. */
    reg(RAGE128_CRTC_VLINE_CRNT_VLINE, 600);
    atomic_store(&r->gen_int_status, 0);
    run_frames(2);
    CHECK(!(atomic_load(&r->gen_int_status) & RAGE128_GIS_VLINE), "VLINE at line 600 in 525");
    /* The snapshot counts the core's beam. */
    run_to_line(300);
    reg(RAGE128_CRTC_VLINE_CRNT_VLINE, 0);
}

/* What the drawing engines and the GPU backend write marks changedvram (4 KB pages); the core
   draws those lines again, and the CPU's window writes through its own marks. */
static void
test_marks(void)
{
    const uint32_t a = 20 * 640 + 200; /* 8 bpp, line 20, pixel 200 */

    set_crtc(2, 0, 80, 0);
    run_frames(3);
    /* Unmarked: the line is skipped (the engines always mark). */
    sv->vram[a] ^= 0x5a;
    run_frames(1);
    CHECK(pixel(200, 20) == ((sv->vram[a] ^ 0x5a) * 0x010101u), "unmarked write skipped: %06x", pixel(200, 20));
    /* Marked as the engines mark: drawn. */
    sv->changedvram[a >> 12] = sv->monitor->mon_changeframecount;
    run_frames(1);
    CHECK(pixel(200, 20) == sv->vram[a] * 0x010101u, "engine-marked write: %06x, want %06x", pixel(200, 20), sv->vram[a] * 0x010101u);
    /* The marks age: after mon_changeframecount frames nothing is forced. */
    run_frames(4);
    CHECK(!sv->changedvram[a >> 12], "change mark aged: %d", sv->changedvram[a >> 12]);
    /* The A0000 window (VGA_ATI_LINEAR paging) through the core. */
    reg(RAGE128_CRTC_EXT_CNTL, 1u << 3);
    seq(2, 0x0f); /* as a BIOS's VESA mode set leaves them */
    seq(4, 0x0e);
    gdc(1, 0);
    gdc(3, 0);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(8, 0xff);
    rage128_updatemapping(r);
    {
        mem_mapping_t *mm = &sv->mapping;

        mm->write_b(0xa0000 + a, 0x77, mm->priv);
        run_frames(1);
        CHECK(sv->vram[a] == 0x77, "window write reached memory: %02x", sv->vram[a]);
        CHECK(pixel(200, 20) == 0x777777, "window write shown: %06x", pixel(200, 20));
        CHECK(mm->read_b(0xa0000 + a, mm->priv) == 0x77, "window read");
    }
    reg(RAGE128_CRTC_EXT_CNTL, 0);
    /* A palette write through PALETTE_DATA shows at once. */
    reg(RAGE128_PALETTE_INDEX, 0x77);
    reg(RAGE128_PALETTE_DATA, 0xff0000);
    run_frames(1);
    CHECK(pixel(200, 20) == 0xff0000, "palette write: %06x", pixel(200, 20));
    reg(RAGE128_PALETTE_INDEX, 0x77);
    reg(RAGE128_PALETTE_DATA, 0x777777);
    run_frames(1);
    CHECK(pixel(200, 20) == 0x777777, "palette back: %06x", pixel(200, 20));
    /* 6-bit DAC: PALETTE_DATA writes shift left by 2. */
    reg(RAGE128_DAC_CNTL, r->dac_cntl & ~(uint32_t) RAGE128_DAC_8BIT_EN);
    reg(RAGE128_PALETTE_INDEX, 0x77);
    reg(RAGE128_PALETTE_DATA, 0x3f0010);
    run_frames(1);
    CHECK(pixel(200, 20) == 0xfc0040 || pixel(200, 20) == 0xff0041, "6-bit palette write: %06x", pixel(200, 20));
    reg(RAGE128_DAC_CNTL, r->dac_cntl | RAGE128_DAC_8BIT_EN);
    reg(RAGE128_PALETTE_INDEX, 0x77);
    reg(RAGE128_PALETTE_DATA, 0x777777);
}

/* Byte A of mode 13h as the CPU reads it through the A0000 window: the picture must be what the
   CPU wrote there, whatever layout chain 4 gives memory. */
static uint8_t
c4(uint32_t a)
{
    return sv->mapping.read_b(0xa0000 + a, sv->mapping.priv);
}

/* VGA mode (CRTC_EXT_DISP_EN clear): the core's own VGA, with DAC_MASK as programmed. */
static void
test_vga(void)
{
    BOTH(reg(RAGE128_CRTC_GEN_CNTL, 0));
    BOTH(out(0x3c6, 0xff));
    /* Mode 13h. */
    BOTH(out(0x3c2, 0x63));
    BOTH(seq(0, 3); seq(1, 1); seq(2, 0x0f); seq(3, 0); seq(4, 0x0e));
    BOTH(crtc(0x11, 0x0e));
    {
        static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0, 0, 0, 0, 0, 0,
                                        0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };

        for (int i = 0; i < 25; i++)
            BOTH(crtc(i, cr[i]));
    }
    BOTH(gdc(1, 0); gdc(3, 0); gdc(5, 0x40); gdc(6, 0x05); gdc(8, 0xff));
    for (int i = 0; i < 16; i++)
        BOTH(attr(i, i));
    BOTH(attr(0x10, 0x41); attr(0x12, 0x0f); attr(0x14, 0));
    rage128_updatemapping(r);
    run_frames(2);
    compare_old("mode 13h");
    for (int y = 0; y < 400; y += 41)
        for (int x = 0; x < 640; x += 63) {
            const uint32_t v = c4((uint32_t) (y >> 1) * 320 + (uint32_t) (x >> 1));

            CHECK(pixel(x, y) == v * 0x010101u, "mode 13h (%d,%d): %06x, want %06x", x, y, pixel(x, y), v * 0x010101u);
        }
    /* DAC_MASK (3C6h) acts in VGA mode. */
    out(0x3c6, 0x0f);
    run_frames(1);
    CHECK(pixel(64, 64) == (c4(32 * 320 + 32) & 0x0f) * 0x010101u, "DAC mask in VGA mode: %06x", pixel(64, 64));
    CHECK(in(0x3c6) == 0x0f, "3C6h reads back");
    out(0x3c6, 0xff);
    /* CRTC_DISPLAY_DIS blanks VGA mode too. */
    reg(RAGE128_CRTC_EXT_CNTL, RAGE128_CRTC_DISPLAY_DIS);
    run_frames(1);
    CHECK(pixel(64, 64) == 0, "DISPLAY_DIS in VGA mode: %06x", pixel(64, 64));
    reg(RAGE128_CRTC_EXT_CNTL, 0);
    /* Input status 1 through the core: vertical retrace (bit 3) only in the sync. */
    run_to_line(100);
    CHECK(!(in(0x3da) & 0x08), "3DAh retrace in the picture: %02x", in(0x3da));
    run_to_line(((vgacore_t *) sv->vgacore)->vsync_start + 1);
    CHECK(in(0x3da) & 0x08, "3DAh retrace in the sync: %02x (vsync %d of %d)", in(0x3da), ((vgacore_t *) sv->vgacore)->vsync_start, ((vgacore_t *) sv->vgacore)->vtotal);
    /* A planar write through the window: SR02 lets plane 1 alone take it. */
    {
        const uint8_t p0 = sv->vram[400], p2 = sv->vram[402];

        seq(4, 0x06);
        gdc(5, 0x00);
        seq(2, 0x02);
        sv->mapping.write_b(0xa0000 + 100, 0x5a, sv->mapping.priv);
        CHECK(sv->vram[401] == 0x5a, "planar write: plane 1 %02x", sv->vram[401]);
        CHECK(sv->vram[400] == p0 && sv->vram[402] == p2, "planar write: other planes %02x %02x", sv->vram[400], sv->vram[402]);
        seq(2, 0x0f);
        seq(4, 0x0e);
        gdc(5, 0x40);
    }
    /* The CR12 write reads back through CRTC_V_DISP. */
    crtc(0x12, 0x8f);
    CHECK(((reg_in(RAGE128_CRTC_V_TOTAL_DISP) >> 16) & 0x7ff) == 0x18f, "CR12 in CRTC_V_DISP: %08x", reg_in(RAGE128_CRTC_V_TOTAL_DISP));
    /* The window: chain 4 through the A0000 handlers. */
    rage128_updatemapping(r);
    sv->mapping.write_b(0xa0000 + 5 * 320 + 9, 0x42, sv->mapping.priv);
    run_frames(1);
    CHECK(pixel(18, 10) == 0x424242, "mode 13h window write: %06x", pixel(18, 10));
    /* Each window access costs the card's bus time on the core as on the old code (the core's _at
       helpers charge nothing: the card charges). */
    rage128_updatemapping(twin);
    {
        const video_timing_t *t = video_timing_get(&sv->timing);
        int                   d[2][2];

        for (int i = 0; i < 2; i++) {
            svga_t *s2 = i ? &twin->svga : sv;
            int     c0 = cycles;

            s2->mapping.write_b(0xa0000 + 7, 0x11, s2->mapping.priv);
            d[i][0] = c0 - cycles;
            c0      = cycles;
            (void) s2->mapping.read_b(0xa0000 + 7, s2->mapping.priv);
            d[i][1] = c0 - cycles;
        }
        CHECK(d[0][0] == t->write_b && d[0][1] == t->read_b, "window access time: write %d read %d, want %d %d", d[0][0], d[0][1],
              t->write_b, t->read_b);
        CHECK(d[0][0] == d[1][0] && d[0][1] == d[1][1], "window access time: write %d read %d, the old code %d %d", d[0][0], d[0][1],
              d[1][0], d[1][1]);
    }
    /* Mode 3 (text) geometry against the old code. */
    BOTH(out(0x3c2, 0x67));
    BOTH(seq(1, 0); seq(4, 0x02));
    BOTH(gdc(5, 0x10); gdc(6, 0x0e));
    {
        static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4f, 0x0d, 0x0e, 0, 0, 0, 0,
                                        0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff };

        for (int i = 0; i < 25; i++)
            BOTH(crtc(i, cr[i]));
    }
    BOTH(attr(0x10, 0x0c));
    run_frames(2);
    compare_old("mode 3");
    /* Mode 7: Misc bit 0 clear, the CRTC at 3B4h/3B5h (the core decodes them itself; the card's
       own colour-address switch must not reach it as 3D5h). */
    BOTH(out(0x3c2, 0x66));
    BOTH(seq(1, 0x00));
    {
        static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4d, 0x0b, 0x0c, 0, 0, 0, 0,
                                        0x83, 0x85, 0x5d, 0x28, 0x0d, 0x63, 0xba, 0xa3, 0xff };

        for (int i = 0; i < 25; i++)
            BOTH(out(0x3b4, i); out(0x3b5, cr[i]));
    }
    BOTH(attr(0x10, 0x0e));
    run_frames(2);
    compare_old("mode 7");
    CHECK(((vgacore_t *) sv->vgacore)->act_h == 350, "mode 7: %d lines", ((vgacore_t *) sv->vgacore)->act_h);
    out(0x3b4, 0x0a);
    CHECK(in(0x3b5) == 0x0b, "3B5h reads CR0A back: %02x", in(0x3b5));
    out(0x3d4, 0x0a);
    out(0x3d5, 0x3f);
    out(0x3b4, 0x0a);
    CHECK(in(0x3b5) == 0x0b, "3D5h ignored with Misc bit 0 clear: %02x", in(0x3b5));
    BOTH(out(0x3c2, 0x67));
}

/* The rules' small print: the retrace bit's length (8.2), the palette's one unit (8.3), the blink
   rate (8.13), CRT22 (8.14), the monitor sense (8.17) and the extended overscan in VGA modes. */
static void
test_details(void)
{
    vgacore_t *c = (vgacore_t *) r->svga.vgacore;

    use(r);
    /* VGA_VSTATUS until vcount = vtotal, in both kinds of mode; until the blanking's end with bit 17. */
    set_crtc(2, 0, 80, 0);
    run_frames(1);
    run_to_line(488);
    CHECK(!(in(0x3da) & 8), "3DAh retrace before the sync");
    run_to_line(490);
    CHECK(in(0x3da) & 8, "3DAh retrace at the sync's start");
    run_to_line(524);
    CHECK(in(0x3da) & 8, "3DAh retrace on the last line (vtotal)");
    run_to_line(0);
    CHECK(!(in(0x3da) & 8), "3DAh retrace in the new frame");
    set_crtc(2, 0, 80, 1u << 17);
    reg(RAGE128_OVR_WID_TOP_BOTTOM, 10u << 16);
    run_frames(1);
    run_to_line(514);
    CHECK(in(0x3da) & 8, "bit 17: 3DAh retrace on the blanking's last line");
    run_to_line(516);
    CHECK(!(in(0x3da) & 8), "bit 17: 3DAh retrace in the top border");
    reg(RAGE128_OVR_WID_TOP_BOTTOM, 0);

    /* The palette RAM holds 8 bits: DAC_8BIT_EN shifts what the host writes and reads, no more. */
    set_crtc(2, 0, 80, 0);
    memset(sv->vram, 0x55, 640 * 4);
    vgacore_invalidate(sv);
    reg(RAGE128_PALETTE_INDEX, 0x55);
    reg(RAGE128_PALETTE_DATA, 0x123456);
    reg(RAGE128_DAC_CNTL, r->dac_cntl & ~(uint32_t) RAGE128_DAC_8BIT_EN);
    run_frames(1);
    CHECK(pixel(8, 1) == 0x123456, "DAC_8BIT_EN cleared leaves the colours: %06x", pixel(8, 1));
    out(0x3c7, 0x55);
    {
        const uint8_t cr = in(0x3c9), cg = in(0x3c9), cb = in(0x3c9);

        CHECK(cr == 0x04 && cg == 0x0d && cb == 0x15, "3C9h in 6-bit mode: %02x %02x %02x", cr, cg, cb);
    }
    out(0x3c8, 0x55);
    out(0x3c9, 0x3f);
    out(0x3c9, 0x21);
    out(0x3c9, 0xc1);
    reg(RAGE128_PALETTE_INDEX, 0x55u << 16);
    {
        const uint32_t v = reg_in(RAGE128_PALETTE_DATA);

        CHECK(v == 0x3f2101, "PALETTE_DATA reads a 3C9h entry in 6-bit mode: %06x", v);
    }
    run_frames(1);
    CHECK(pixel(8, 1) == 0xfc8404, "a 6-bit 3C9h write shifts left by 2: %06x", pixel(8, 1));
    reg(RAGE128_DAC_CNTL, r->dac_cntl | RAGE128_DAC_8BIT_EN);
    reg(RAGE128_PALETTE_INDEX, 0x55u << 16);
    {
        const uint32_t v = reg_in(RAGE128_PALETTE_DATA);

        CHECK(v == 0xfc8404, "... and reads back whole in 8-bit mode: %06x", v);
    }

    /* The comparators: 5Ah on every gun of an attached monitor reads 1 on the raster, white 0;
       blanking is 0 V. */
    reg(RAGE128_PALETTE_INDEX, 0x55);
    reg(RAGE128_PALETTE_DATA, 0x5a5a5a);
    memset(sv->vram, 0x55, 640 * 480);
    vgacore_invalidate(sv);
    run_frames(1);
    run_to_line(100);
    tsc += (uint64_t) ((c->char_ticks * 40) >> 32); /* the beam in the middle of the line */
    CHECK(reg_in(RAGE128_DAC_CNTL) & RAGE128_DAC_CMP_OUTPUT, "comparators at 5Ah");
    CHECK(in(0x3c2) & 0x10, "3C2h sense at 5Ah");
    reg(RAGE128_PALETTE_INDEX, 0x55);
    reg(RAGE128_PALETTE_DATA, 0x00ff00);
    run_frames(1);
    run_to_line(100);
    tsc += (uint64_t) ((c->char_ticks * 40) >> 32);
    CHECK(!(reg_in(RAGE128_DAC_CNTL) & RAGE128_DAC_CMP_OUTPUT), "comparators at full green");
    CHECK(!(in(0x3c2) & 0x10), "3C2h sense at full green");
    run_to_line(500);
    CHECK(reg_in(RAGE128_DAC_CNTL) & RAGE128_DAC_CMP_OUTPUT, "comparators in the blanking");
    reg(RAGE128_PALETTE_INDEX, 0x55);
    reg(RAGE128_PALETTE_DATA, 0x555555);

    /* VGA modes, mode 3 from test_vga: the blink rate, the latches, the overscan. */
    reg(RAGE128_CRTC_GEN_CNTL, 0);
    for (int rate = 0; rate < 4; rate++) {
        int half = 0, runs = 0, last, n = 0;

        reg(RAGE128_CRTC_EXT_CNTL, (uint32_t) rate << 1);
        run_frames(1);
        last = c->cursor_blink_on;
        for (int f = 0; f < 200; f++) {
            run_frames(0);
            run_lines(c->vtotal);
            n++;
            if (c->cursor_blink_on != last) {
                if (runs++)
                    half = n;
                n    = 0;
                last = c->cursor_blink_on;
            }
        }
        /* The cursor shows for half of its period of 16, 32, 48 or 64 frames. (run_frames(0) and
           the lines after it make two frames when the counter stands at 0.) */
        CHECK(half * 2 == 8 * (rate + 1), "blink rate %d: %d frames a half", rate, half * 2);
    }
    reg(RAGE128_CRTC_EXT_CNTL, 0);
    crtc(0x11, 0x0e);
    seq(4, 0x06);
    gdc(5, 0);
    gdc(6, 0x05);
    rage128_updatemapping(r);
    for (int i = 0; i < 4; i++)
        sv->vram[0x400 + i] = (uint8_t) (0xa1 + i);
    (void) sv->mapping.read_b(0xa0100, sv->mapping.priv);
    for (int i = 0; i < 4; i++) {
        gdc(4, i);
        out(0x3d4, 0x22);
        CHECK(in(0x3d5) == 0xa1 + i, "CRT22, byte %d: %02x", i, in(0x3d5));
    }
    gdc(4, 0);
    run_frames(1);
    {
        const int w = c->act_w, h = c->act_h;

        reg(RAGE128_OVR_CLR, 0x204060);
        reg(RAGE128_OVR_WID_LEFT_RIGHT, 2u | (3u << 16));
        reg(RAGE128_OVR_WID_TOP_BOTTOM, 4u | (5u << 16));
        reg(RAGE128_CRTC_EXT_CNTL, RAGE128_CRTC_VGA_XOVERSCAN);
        run_frames(2);
        CHECK(c->act_w == w && c->act_h == h, "extended overscan leaves the picture %dx%d: %dx%d", w, h, c->act_w, c->act_h);
        CHECK(pixel(-1, 10) == 0x204060 && pixel(-(3 * c->dots * c->dot_div) + 1, 10) == 0x204060, "left border: %06x %06x",
              pixel(-1, 10), pixel(-(3 * c->dots * c->dot_div) + 1, 10));
        CHECK(pixel(w, 10) == 0x204060 && pixel(w + 2 * c->dots * c->dot_div - 1, 10) == 0x204060, "right border: %06x", pixel(w, 10));
        CHECK(pixel(10, -1) == 0x204060 && pixel(10, -5) == 0x204060, "top border: %06x %06x", pixel(10, -1), pixel(10, -5));
        CHECK(pixel(10, h) == 0x204060 && pixel(10, h + 3) == 0x204060, "bottom border: %06x %06x", pixel(10, h), pixel(10, h + 3));
        CHECK(c->vis_lines == h + 9, "%d lines shown, want %d", c->vis_lines, h + 9);
        reg(RAGE128_CRTC_EXT_CNTL, 0);
        reg(RAGE128_OVR_WID_LEFT_RIGHT, 0);
        reg(RAGE128_OVR_WID_TOP_BOTTOM, 0);
    }
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("R128_SHOW"))
        max_shown = atoi(getenv("R128_SHOW"));
    TIMER_USEC = (uint64_t) (cpuclock / 1000000.0 * 4294967296.0);
    VGACONST1  = (uint64_t) (cpuclock / 25175000.0 * (double) (1ULL << 32));
    VGACONST2  = (uint64_t) (cpuclock / 28322000.0 * (double) (1ULL << 32));
    for (int i = 0; i < 64; i++)
        t6[i] = (i * 255) / 63;
    for (int i = 0; i < 256; i++) {
        t8[i]   = makecol32(i, i, i);
        t332[i] = makecol32(((i >> 5) * 255) / 7, (((i >> 2) & 7) * 255) / 7, ((i & 3) * 255) / 3);
    }
    for (int i = 0; i < 65536; i++) {
        t15[i] = makecol32((((i >> 10) & 31) * 255) / 31, (((i >> 5) & 31) * 255) / 31, ((i & 31) * 255) / 31);
        t16[i] = makecol32((((i >> 11) & 31) * 255) / 31, (((i >> 5) & 63) * 255) / 63, ((i & 31) * 255) / 31);
    }
    video_6to8   = t6;
    video_8togs  = t8;
    video_8to32  = t332;
    video_15to32 = t15;
    video_16to32 = t16;
    bmp.w = bmp.h = 2048;
    bmp.dat       = calloc(2048 * 2048, 4);
    for (int y = 0; y < 2048; y++)
        bmp.line[y] = &bmp.dat[y * 2048];
    test_monitor.target_buffer         = &bmp;
    test_monitor.mon_changeframecount  = 2;

    twin = legacy ? NULL : make_card(1);
    r    = make_card(legacy);
    use(r);
    CHECK(r->core == !legacy, "which core");
    if (twin)
        CHECK(!twin->core, "the twin is on the old code");
    BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
    if (!legacy) {
        fill_vram();
        test_formats();
        test_offset();
        test_tiled();
        fill_vram();
        test_border();
        test_blank();
        test_cursor();
        fill_vram();
        test_overlay();
        fill_vram();
        test_scan();
        test_hdbl();
        test_counter();
        test_marks();
        fill_vram();
        test_vga();
        test_details();
    } else {
        set_crtc(2, 0, 80, 0);
        CHECK(r->svga.bpp == 8 && r->svga.hdisp == 640, "the old code's mode: %d bpp %d wide", r->svga.bpp, r->svga.hdisp);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
