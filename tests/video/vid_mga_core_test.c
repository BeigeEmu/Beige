/*
 * Beige: tests of the Matrox Ultima, Ultima Plus, Millennium, Mystique, Mystique 220, Millennium II,
 * Productiva G100 and MGA-G200 (src/video/vid_mga.c with vid_mga_core.c and vid_mga_athena_core.c)
 * on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real vid_svga.c
 * and RAMDACs; a small bus model stands for the machine, and the GPU lane, the video input port
 * and the I2C buses are stubs. With "legacy" as the first argument the same cards run on the old
 * code and only the checks that hold for both run (the CPU's window and the linear aperture). On
 * the core, every card also gets a twin on the old code with the same registers, whose picture
 * width, height, line period and line count the core's must match; the picture is checked against
 * the memory as the chips lay it out.
 */
#include <stddef.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef USE_G100
#    define USE_G100 /* built only with it (DEV_BRANCH) */
#endif
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/machine.h>
#include <beige/thread.h>
#ifdef MGA_TEST_IMPRESSION
#    include "../../src/video/vid_mga_impression.c"

/* This card under the names the tests know. */
typedef athena_t mystique_t;
#    define mystique_in                 athena_in
#    define mystique_out                athena_out
#    define mystique_pci_write          athena_pci_write
#    define mystique_close              athena_close
#    define mga_is_athena(m)            1
#    define mga_athena_in(p, m)         athena_vga_in(p, m)
#    define mga_athena_out(p, val, m)   athena_vga_out(p, val, m)
#    define ATHENA_STATUS_VSYNCSTS      8
#else
#    include "../../src/video/vid_mga.c"
#endif
#include "cpu.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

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

static int dummy_handle;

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

/* The card's bus costs: what video_inform_card() was given, taken as they are. */
void
video_timing_update(video_timing_t *timing)
{
    if (timing->desc) {
        timing->read_b  = timing->desc->read_b;
        timing->read_w  = timing->desc->read_w;
        timing->read_l  = timing->desc->read_l;
        timing->write_b = timing->desc->write_b;
        timing->write_w = timing->desc->write_w;
        timing->write_l = timing->desc->write_l;
    }
    timing->generation = video_timing_generation;
}
void
video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    (void) type;
    (void) monitor;
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation - 1;
        video_timing_update(timing);
    }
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
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }

/* The device layer: 8 MB cards (the Athena boards 4 MB); the devices they add are the RAMDACs and
   the clock chip. */
static int memory_mb = 8;

int video_set_override(int val) { (void) val; return 0; }
int  device_get_config_hex20(const char *name) { (void) name; return 0xc8000; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? memory_mb : (!strcmp(name, "mapsel") ? 2 : 0); }
int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
/* Guest memory: 64 KB at GUEST, FFh elsewhere. */
#define GUEST 0x100000u
static uint8_t guest[65536];
void
dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t)
{
    (void) t;
    for (uint32_t i = 0; i < n; i++)
        d[i] = ((a + i) - GUEST < sizeof(guest)) ? guest[a + i - GUEST] : 0xff;
}
void dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t) { (void) a; (void) d; (void) n; (void) t; }

#ifndef MGA_TEST_IMPRESSION
/* The GPU lane and the video input port: never opened. */
mga_gpu_t *mga_gpu_init(uint8_t **vram, size_t vram_alloc, uint32_t vram_size, svga_t *svga, mga_gpu_replay_t replay, void *priv, size_t snap_size) { (void) vram; (void) vram_alloc; (void) vram_size; (void) svga; (void) replay; (void) priv; (void) snap_size; return NULL; }
void mga_gpu_close(mga_gpu_t *g) { (void) g; }
int mga_gpu_add(mga_gpu_t *g, const mga_gpu_state_t *st, const uint8_t *lut, uint32_t tlo, uint32_t thi, const mga_gpu_span_t *sp, int nsp, const void *snap) { (void) g; (void) st; (void) lut; (void) tlo; (void) thi; (void) sp; (void) nsp; (void) snap; return 0; }
void mga_gpu_submit(mga_gpu_t *g) { (void) g; }
void mga_gpu_sync_all(mga_gpu_t *g) { (void) g; }
uint8_t *mga_gpu_touch(mga_gpu_t *g) { (void) g; return NULL; }
void mga_gpu_cpu(mga_gpu_t *g, int why) { (void) g; (void) why; }
mga_vin_t *mga_vin_init(const mga_vin_host_t *host) { (void) host; return NULL; }
void mga_vin_close(mga_vin_t *v) { (void) v; }
uint8_t mga_vin_read(mga_vin_t *v, uint32_t addr) { (void) v; (void) addr; return 0; }
void mga_vin_write(mga_vin_t *v, uint32_t addr, uint8_t val) { (void) v; (void) addr; (void) val; }
int mga_vin_irq(const mga_vin_t *v) { (void) v; return 0; }
int mga_vin_has_misc_bus(const mga_vin_t *v) { (void) v; return 0; }
void mga_vin_misc_set(mga_vin_t *v, uint8_t genioctrl, uint8_t geniodata) { (void) v; (void) genioctrl; (void) geniodata; }
uint8_t mga_vin_misc_get(const mga_vin_t *v) { (void) v; return 0; }
#endif

/* The engines' threads: never started. */
event_t *thread_create_event(void) { return (event_t *) &dummy_handle; }
thread_t *thread_create_named(void (*f)(void *param), void *param, const char *name) { (void) f; (void) param; (void) name; return (thread_t *) &dummy_handle; }
void thread_destroy_event(event_t *e) { (void) e; }
int thread_wait(thread_t *t) { (void) t; return 0; }
void thread_reset_event(event_t *e) { (void) e; }
/* wait_fifo_idle()'s wait (1 ms) runs what is queued, when a test asks for it. */
static void (*fifo_pump)(int timeout);
int thread_wait_event(event_t *e, int timeout) { (void) e; if (fifo_pump) fifo_pump(timeout); return 0; }
void thread_set_event(event_t *e) { (void) e; }
mutex_t *thread_create_mutex(void) { return (mutex_t *) &dummy_handle; }
void thread_close_mutex(mutex_t *m) { (void) m; }
int thread_wait_mutex(mutex_t *m) { (void) m; return 1; }
int thread_release_mutex(mutex_t *m) { (void) m; return 1; }

/* DDC and the I2C buses. */
void *i2c_gpio_init(char *bus_name) { (void) bus_name; return &dummy_handle; }
void i2c_gpio_close(void *dev_handle) { (void) dev_handle; }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { (void) dev_handle; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { (void) dev_handle; return 1; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { (void) dev_handle; return 1; }
void *i2c_gpio_get_bus(void *dev_handle) { (void) dev_handle; return NULL; }
void *ddc_init(void *i2c) { (void) i2c; return NULL; }
void ddc_close(void *eeprom) { (void) eeprom; }

/* The memory map: mappings kept so the CPU's accesses find them; the I/O ports the card claims. */
#define MAX_MAPPINGS 128

static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            n_mappings;
static uint16_t       io_base;
static uint16_t       io_size;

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
    if (n_mappings < MAX_MAPPINGS)
        mappings[n_mappings++] = map;
}
void mem_mapping_enable(mem_mapping_t *map) { map->enable = 1; }
void mem_mapping_disable(mem_mapping_t *map) { map->enable = 0; }
void
mem_mapping_set_handler(mem_mapping_t *map,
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
/* Who answers at 3C4h. */
static uint8_t (*seq_in)(uint16_t, void *);
static void (*seq_out)(uint16_t, uint8_t, void *);
static void *seq_priv;

void
io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *),
              void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) iw; (void) il; (void) ow; (void) ol;
    if ((b <= 0x3c4) && (b + s > 0x3c4)) {
        seq_in   = ib;
        seq_out  = ob;
        seq_priv = p;
    }
    if ((ib == mystique_in) && (ob == mystique_out)) {
        io_base = b;
        io_size = s;
    }
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p;
    if ((b <= 0x3c4) && (b + s > 0x3c4))
        seq_in = NULL;
}

/* ---- harness ------------------------------------------------------------ */

typedef struct {
    const char     *name;
    const device_t *dev;
} card_t;

#ifndef MGA_TEST_IMPRESSION
static const card_t cards[] = {
    { "Millennium", &millennium_device },
    { "Mystique", &mystique_device },
    { "Mystique 220", &mystique_220_device },
    { "Millennium II", &millennium_ii_device },
    { "G100", &productiva_g100_device },
    { "G200", &mga_g200_agp_device },
};
#endif

static const card_t *card;
static int           legacy;
static mystique_t   *v;     /* the card the helpers talk to */
static mystique_t   *card0; /* the card under test */
static mystique_t   *twin;  /* the same board on the old code (core runs only) */
static svga_t       *sv;
static bitmap_t      bmp;
static int           failures;
static int           checks;
static int           max_shown = 80;
static uint32_t      t6[256];
static uint32_t      t8[256];
static uint32_t      t332[256];
static uint32_t      t15[65536];
static uint32_t      t16[65536];

#define LFB  0xe0000000u
#define CTRL 0xd0000000u

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        checks++;                                                          \
        if (!(cond)) {                                                     \
            if (failures++ < max_shown) {                                  \
                printf("FAIL %s %s:%d: ", card->name, __func__, __LINE__); \
                printf(__VA_ARGS__);                                       \
                printf("\n");                                              \
            }                                                              \
        }                                                                  \
    } while (0)

static void
use(mystique_t *c)
{
    v  = c;
    sv = &c->svga;
}

static vgacore_t *
core(void)
{
    return (vgacore_t *) card0->svga.vgacore;
}

#ifndef MGA_TEST_IMPRESSION
static int
tvp(void)
{
    return (v->type == MGA_2064W) || (v->type == MGA_2164W);
}
#endif

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == v) || (mappings[i]->priv == sv)))
            return mappings[i];
    return NULL;
}

static int
wr(uint32_t a, uint32_t val, int n)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    if (n == 4)
        mp->write_l(a, val, mp->priv);
    else if ((n == 2) && mp->write_w)
        mp->write_w(a, val, mp->priv);
    else if (n == 2) {
        mp->write_b(a, val, mp->priv);
        mp->write_b(a + 1, val >> 8, mp->priv);
    } else
        mp->write_b(a, val, mp->priv);
    return 1;
}

static uint32_t
rd(uint32_t a, int n)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0xdeadbeefu >> ((4 - n) * 8);
    if (n == 4)
        return mp->read_l(a, mp->priv);
    return (n == 2) ? mp->read_w(a, mp->priv) : mp->read_b(a, mp->priv);
}

static void
out(uint16_t p, uint8_t val)
{
    if (mga_is_athena(v))
        mga_athena_out(p, val, v);
    else
        mystique_out(p, val, v);
}
static uint8_t  in(uint16_t p) { return mga_is_athena(v) ? mga_athena_in(p, v) : mystique_in(p, v); }
static void     crtc(int i, int val) { out(0x3d4, i); out(0x3d5, val); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     ext(int i, int val) { out(0x3de, i); out(0x3df, val); }
static uint8_t  ext_in(int i) { out(0x3de, i); return in(0x3df); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(0x3da); out(0x3c0, i); out(0x3c0, val); in(0x3da); out(0x3c0, 0x20); }
#ifndef MGA_TEST_IMPRESSION
/* The control aperture, and an indexed register of the DAC through it (the TVP3026's too). */
static void     mm(uint32_t off, uint32_t val, int n) { wr(CTRL + off, val, n); }
static uint32_t mm_in(uint32_t off, int n) { return rd(CTRL + off, n); }
static void     xreg(int i, int val) { mm(REG_PALWTADD, i, 1); mm(REG_X_DATAREG, val, 1); }
static uint8_t  xreg_in(int i) { mm(REG_PALWTADD, i, 1); return mm_in(REG_X_DATAREG, 1); }
#endif

/* The palette through 3C8h/3C9h: a scrambled one (6 bits a colour). */
static uint8_t pal_rgb[256][3];

static void
load_pal(void)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = i & 63;
        pal_rgb[i][1] = (i >> 2) & 63;
        pal_rgb[i][2] = (i * 5) & 63;
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
}

static uint32_t
pal(int i)
{
    if (sv->ramdac_type == RAMDAC_8BIT)
        return makecol32(pal_rgb[i][0], pal_rgb[i][1], pal_rgb[i][2]) & 0xffffff;
    return makecol32(t6[pal_rgb[i][0] & 63], t6[pal_rgb[i][1] & 63], t6[pal_rgb[i][2] & 63]) & 0xffffff;
}

#ifndef MGA_TEST_IMPRESSION
/* The pixel clock: a PLL setting near hz, for either DAC. */
static void
pll_for(double hz)
{
    if (tvp()) {
        int    bm = 0, bn = 0, bp = 0;
        double best = 1e30;

        for (int p = 0; p < 4; p++)
            for (int n = 1; n < 63; n++)
                for (int m = 1; m < 63; m++) {
                    const double e = fabs(((14318184.0 * 8.0 * (65 - m)) / (65 - n)) / (double) (1 << p) - hz);

                    if (e < best) {
                        best = e;
                        bm   = m;
                        bn   = n;
                        bp   = p;
                    }
                }
        xreg(0x2c, 0);
        xreg(0x2d, 0xc0 | bn);
        xreg(0x2d, bm);
        xreg(0x2d, 0xb0 | bp);
    } else {
        int    bm = 1, bn = 1, bp = 0;
        double best = 1e30;

        for (int p = 0; p < 8; p = (p << 1) | 1)
            for (int n = 7; n < 128; n++)
                for (int m = 1; m < 32; m++) {
                    const double e = fabs(v->pll_ref_clock * (n + 1) / (double) (m + 1) / (p + 1) - hz);

                    if (e < best) {
                        best = e;
                        bm   = m;
                        bn   = n;
                        bp   = p;
                    }
                }
        xreg(XREG_XPIXPLLCM, bm);
        xreg(XREG_XPIXPLLCN, bn);
        xreg(XREG_XPIXPLLCP, bp);
    }
}

static void
depth(int bpp)
{
    if (tvp()) {
        /* The TVP3026's true colour and multiplex control: pseudo-colour, or direct colour. */
        xreg(0x18, (bpp == 8) ? 0x80 : ((bpp == 15) ? 0x04 : ((bpp == 16) ? 0x05 : ((bpp == 24) ? 0x16 : 0x06))));
        xreg(0x19, 0x4c);
        xreg(0x1e, (bpp == 8) ? 0x04 : 0x24);
    } else {
        xreg(XREG_XMULCTRL, (bpp == 8) ? XMULCTRL_DEPTH_8 : ((bpp == 15) ? XMULCTRL_DEPTH_15 : ((bpp == 16) ? XMULCTRL_DEPTH_16 : ((bpp == 24) ? XMULCTRL_DEPTH_24 : XMULCTRL_DEPTH_32))));
        xreg(XREG_XMISCCTRL, 0x07);
    }
}

static void
setup_regs(void)
{
    out(0x3c2, 0x2f);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    depth(8);
    load_pal();
}

static mystique_t *
make_card(const card_t *d, int old)
{
    mystique_t *c;
    int         ctl;
    int         fb;

    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    ctl = (c->type >= MGA_1164SG) ? 0x14 : 0x10;
    fb  = 0x24 - ctl;
    mystique_pci_write(0, PCI_REG_COMMAND, 1, 3, c);
    mystique_pci_write(0, ctl + 1, 1, 0, c);
    mystique_pci_write(0, ctl + 2, 1, 0, c);
    mystique_pci_write(0, ctl + 3, 1, CTRL >> 24, c);
    mystique_pci_write(0, fb + 2, 1, 0, c);
    mystique_pci_write(0, fb + 3, 1, LFB >> 24, c);
    setup_regs();
    return c;
}
#endif

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
make_bitmap(void)
{
    if (!bmp.dat) {
        bmp.w   = 4096;
        bmp.h   = 2048;
        bmp.dat = calloc(4096 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 4096];
        test_monitor.target_buffer        = &bmp;
        test_monitor.mon_changeframecount = 2;
    }
}

#ifndef MGA_TEST_IMPRESSION
static void
start_card(const card_t *d)
{
    card = d;
    make_bitmap();
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1);
    card0      = make_card(d, legacy);
    use(card0);
    fill_vram();
}
#endif

/* Run the same register writes on the twin and the card. */
#define BOTH(stmt)       \
    do {                 \
        if (twin) {      \
            use(twin);   \
            stmt;        \
        }                \
        use(card0);      \
        stmt;            \
    } while (0)

static void
run_lines(int n)
{
    vgacore_t *c = core();

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(&card0->svga);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

static void
run_frames(int n)
{
    vgacore_t *c     = core();
    int        guard = 0;

    do
        run_lines(1);
    while ((c->vc != 0) && (guard++ < 10000));
    run_lines(c->vtotal * n);
}

/* Up to the start of line l of the frame. */
static void
run_to_line(int l)
{
    int guard = 0;

    while ((core()->vc != l) && (guard++ < 20000))
        run_lines(1);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = core();

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 4095] & 0xffffff;
}

/* ---- modes -------------------------------------------------------------- */

/* A mode's timing, in character clocks (8 pixels each) and lines. */
typedef struct {
    const char *name;
    int         hd, hs, he, ht;
    int         vd, vs, ve, vt;
    double      hz;
} tm_t;

static const tm_t m640  = { "640x480", 80, 82, 94, 100, 480, 490, 492, 525, 25175000.0 };
static const tm_t m800  = { "800x600", 100, 105, 121, 132, 600, 601, 605, 628, 40000000.0 };
static const tm_t m1024 = { "1024x768", 128, 131, 148, 168, 768, 771, 777, 806, 65000000.0 };
static const tm_t m1600 = { "1600x1200", 200, 208, 232, 270, 1200, 1201, 1204, 1250, 162000000.0 };

static double
line_ticks(void)
{
    const vgacore_t *c = core();

    return (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
}

/* The core's raster against the old code's (twin), and the expected line period when given. */
static void
compare_old(const char *what, double book)
{
    vgacore_t   *c       = core();
    svga_t      *o       = &twin->svga;
    const double newline = line_ticks();
    const double oldline = (double) (o->dispontime + o->dispofftime); /* (modulo 2^64: the old code's display part is 8 times too long, the rest negative) */

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline, oldline,
          c->dot_clock);
    if (book > 0.0)
        CHECK(fabs(newline - book) <= (book * 0.002 + 2.0), "%s: line period %.0f, expected %.0f", what, newline, book);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
}

/* The expected line period: dots pixel clocks at hz, in the core's ticks. */
static double
book_line(int dots, double hz)
{
    return (double) dots * (cpuclock * 4294967296.0 / hz);
}

static int
bytes_of(int bpp)
{
    return (bpp == 32) ? 4 : ((bpp == 24) ? 3 : ((bpp >= 15) ? 2 : 1));
}

/* A pixel of the memory at byte a, as the display formats have it. */
static uint32_t
want_at(int bpp, uint32_t a)
{
    const uint8_t *m  = sv->vram;
    const uint32_t mk = sv->vram_mask;
    const uint8_t  b0 = m[a & mk];
    const uint8_t  b1 = m[(a + 1) & mk];
    const uint8_t  b2 = m[(a + 2) & mk];
    const uint32_t w  = b0 | (b1 << 8);

    switch (bpp) {
        case 8:
            return pal(b0);
        case 15:
            return t15[w & 0x7fff] & 0xffffff;
        case 16:
            return t16[w] & 0xffffff;
        default:
            return makecol32(b2, b1, b0) & 0xffffff;
    }
}

/* The picture against linear memory: start in bytes, pitch in bytes. Every step-th pixel. */
static int
picture(int bpp, uint32_t start, uint32_t pitch, int w, int h, int step, const char *what)
{
    const int b   = bytes_of(bpp);
    int       bad = 0;

    for (int y = 0; y < h; y += step)
        for (int x = 0; x < w; x += step) {
            const uint32_t e = want_at(bpp, start + (uint32_t) y * pitch + (uint32_t) (x * b));

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
    return !bad;
}

#ifndef MGA_TEST_IMPRESSION
/* The bytes one unit of the offset and of the start address stand for in Power
   Graphic mode (no interleave, but on the Millennium II, tested as it is). */
static uint32_t
offset_unit(void)
{
    return ((v->type == MGA_1064SG) || (v->type == MGA_1164SG) || (v->type == MGA_G200)) ? 16 : 8;
}

static uint32_t
start_unit(int bpp)
{
    if (v->type == MGA_G200)
        return (bpp == 24) ? 24 : 8;
    return ((v->type == MGA_1064SG) || (v->type == MGA_1164SG)) ? 8 : 4;
}

static void
set_start(uint32_t start)
{
    crtc(0x0c, start >> 8);
    crtc(0x0d, start);
    ext(0, (ext_in(0) & 0xb0) | ((start >> 16) & 0x0f) | (((start >> 20) & 1) << 6));
}

/* Program a Power Graphic mode as Matrox's drivers do: offset and start in the chip's
   units, no blanking but the display's. */
static void
set_mode(const tm_t *t, int bpp, int offset, uint32_t start)
{
    const int ht  = t->ht - 5;
    const int hd  = t->hd - 1;
    const int hbe = t->ht - 1;
    const int vt  = t->vt - 2;
    const int vd  = t->vd - 1;
    const int vs  = t->vs - 1;
    const int vbe = t->vt - 1;

    out(0x3c2, 0x2f);
    pll_for(t->hz);
    seq(1, 0x01);
    crtc(0x11, 0x00);
    crtc(0x00, ht);
    crtc(0x01, hd);
    crtc(0x02, hd);
    crtc(0x03, 0x80 | (hbe & 0x1f));
    crtc(0x04, t->hs);
    crtc(0x05, ((hbe & 0x20) << 2) | (t->he & 0x1f));
    crtc(0x06, vt);
    crtc(0x07, ((vt >> 8) & 1) | (((vd >> 8) & 1) << 1) | (((vs >> 8) & 1) << 2) | (((vd >> 8) & 1) << 3) | 0x10 |
                   (((vt >> 9) & 1) << 5) | (((vd >> 9) & 1) << 6) | (((vs >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, 0x40 | (((vd >> 9) & 1) << 5));
    crtc(0x10, vs);
    crtc(0x11, 0x20 | ((t->ve - 1) & 0x0f));
    crtc(0x12, vd);
    crtc(0x13, offset);
    crtc(0x14, 0x00);
    crtc(0x15, vd);
    crtc(0x16, vbe);
    crtc(0x17, 0xc3);
    crtc(0x18, 0xff);
    ext(1, ((ht >> 8) & 1) | (((hd >> 8) & 1) << 1) | (((t->hs >> 8) & 1) << 2) | (((hbe >> 6) & 1) << 6));
    ext(2, ((vt >> 10) & 3) | (((vd >> 10) & 1) << 2) | (((vd >> 10) & 3) << 3) | (((vs >> 10) & 3) << 5) | 0x80);
    ext(3, 0x80);
    ext(4, 0);
    depth(bpp);
    ext(0, ((offset >> 8) & 3) << 4);
    set_start(start);
    gdc(5, 0x40);
    seq(4, 0x0e);
    if (!v->core) /* (XMULCTRL alone does not make the old code look at the depth) */
        svga_recalctimings(sv);
}

static int
pitch_units(const tm_t *t, int bpp)
{
    return (int) (((uint32_t) (t->hd * 8 * bytes_of(bpp)) + offset_unit() - 1) / offset_unit());
}

static void
test_modes(void)
{
    static const tm_t *const tms[]  = { &m640, &m800, &m1024, &m1600 };
    static const int         bpps[] = { 8, 15, 16, 24, 32 };

    for (unsigned i = 0; i < 4; i++)
        for (unsigned j = 0; j < 5; j++) {
            const tm_t *t   = tms[i];
            const int   bpp = bpps[j];
            const int   off = pitch_units(t, bpp);
            char        what[64];

            snprintf(what, sizeof(what), "%s x %d", t->name, bpp);
            BOTH(set_mode(t, bpp, off, 0));
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            compare_old(what, 0.0);
            CHECK(core()->act_w == t->hd * 8, "%s: %d wide", what, core()->act_w);
            CHECK(core()->act_h == t->vd, "%s: %d high", what, core()->act_h);
            CHECK(core()->vtotal == t->vt, "%s: %d lines a frame", what, core()->vtotal);
            CHECK(fabs(core()->dot_clock - t->hz) < t->hz * 0.01, "%s: dot clock %.0f Hz", what, core()->dot_clock);
            CHECK((card0->svga.bpp == bpp) && (twin->svga.bpp == bpp), "%s: bpp %d, the old code %d", what, card0->svga.bpp, twin->svga.bpp);
            CHECK(core()->ext.fb_step == (uint32_t) twin->svga.rowoffset << 3, "%s: pitch %u, the old code %u", what, core()->ext.fb_step, (uint32_t) twin->svga.rowoffset << 3);
            picture(bpp, 0, (uint32_t) off * offset_unit(), t->hd * 8, t->vd, 3, what);
        }
    /* The palette mask works on 8 bpp pixels; the attribute controller and SR01 bit 3 are not there. */
    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
    attr(5, 0x3a);
    attr(0x13, 3);
    attr(0x11, 7);
    seq(1, 0x09);
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "AR05, AR11, AR13 and SR01 bit 3 set");
    seq(1, 0x01);
    attr(5, 5);
    attr(0x13, 0);
    attr(0x11, 0);
    out(0x3c0, 0x00); /* PAS clear */
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "PAS clear");
    out(0x3c0, 0x20);
    (void) in(0x3da);
}

/* ---- start address and offset -------------------------------------------- */

static void
test_start(void)
{
    static const int bpps[] = { 8, 16, 24, 32 };

    for (unsigned j = 0; j < 4; j++) {
        const int      bpp   = bpps[j];
        const uint32_t start = 0x2a120;
        const int      off   = pitch_units(&m640, bpp) + 0x105;
        char           what[48];

        snprintf(what, sizeof(what), "start and wide offset at %d bpp", bpp);
        BOTH(set_mode(&m640, bpp, off, start));
        run_frames(3);
        picture(bpp, start * start_unit(bpp), (uint32_t) off * offset_unit(), 640, 480, 3, what);
        if (v->type >= MGA_1064SG)
            CHECK(core()->ext.fb_start == twin->svga.memaddr_latch << 2, "%s: start %x, the old code %x", what, core()->ext.fb_start, twin->svga.memaddr_latch << 2);
    }
    /* A start address written at line 200: the next line has it from the 1064SG on, the
       Millennium takes it with the next frame. */
    {
        const uint32_t u  = start_unit(8);
        const uint32_t s1 = 0x100000 / u;
        int            bad = 0;

        set_mode(&m640, 8, pitch_units(&m640, 8), 0);
        run_frames(2);
        run_to_line(200);
        crtc(0x0c, s1 >> 8);
        crtc(0x0d, s1);
        ext(0, (s1 >> 16) & 0x0f);
        run_lines(core()->vtotal - 200);
        for (int y = 0; y < 480; y++)
            for (int x = 0; x < 640; x += 13) {
                const uint32_t b = ((v->type >= MGA_1064SG) && (y > 200)) ? 0x100000 : 0;
                const uint32_t e = want_at(8, b + (uint32_t) (y * 640 + x));

                if ((y != 200) && (pixel(x, y) != e) && !bad++)
                    CHECK(0, "start written at line 200: %d,%d %06x not %06x", x, y, pixel(x, y), e);
            }
        checks++;
        run_frames(1);
        picture(8, 0x100000, 640, 640, 480, 3, "the frame after");
        if (v->type >= MGA_1064SG) {
            /* CRTC0C and 0D alone: nothing until CRTCEXT0 is written. */
            crtc(0x0c, 0);
            crtc(0x0d, 0);
            run_frames(2);
            picture(8, 0x100000, 640, 640, 480, 3, "CRTC0C/0D without CRTCEXT0");
            ext(0, 0);
            run_frames(1);
            picture(8, 0, 640, 640, 480, 3, "then CRTCEXT0");
        }
    }
    if (v->type == MGA_G200) {
        /* CRTCEXT0 bit 6: bit 20 of the start (8 bytes each: 8 MB, past this card's memory: 0). */
        set_mode(&m640, 8, 40, 0);
        ext(0, 0x40);
        CHECK(core()->ext.fb_start == 0x800000, "CRTCEXT0 bit 6: %x", core()->ext.fb_start);
        ext(0, 0x00);
    } else {
        /* Interleave (OPTION bit 12) doubles both. */
        BOTH(set_mode(&m640, 8, pitch_units(&m640, 8) / 2, 0x1000));
        BOTH(mystique_pci_write(0, 0x41, 1, 0x11, v));
        run_frames(2);
        compare_old("interleave", 0.0);
        picture(8, 0x1000 * start_unit(8) * 2, 640, 640, 480, 3, "interleave");
        BOTH(mystique_pci_write(0, 0x41, 1, 0x01, v));
    }
}

/* ---- counters, zoom, interlace ---------------------------------------------- */

static void
test_shape(void)
{
    vgacore_t *c = core();
    int        a;
    int        bad = 0;

    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
#define BIT(reg, bit, field, by)                                                                                  \
    a = c->field;                                                                                                 \
    ext(reg, ext_in(reg) ^ (bit));                                                                                \
    CHECK(abs(c->field - a) == (by), "CRTCEXT%d bit %02x: " #field " %d, was %d", reg, bit, c->field, a);          \
    ext(reg, ext_in(reg) ^ (bit));                                                                                \
    CHECK(c->field == a, "CRTCEXT%d bit %02x back: " #field " %d, was %d", reg, bit, c->field, a)
    BIT(1, 0x01, htotal, 0x100);
    BIT(1, 0x04, hsync_start, 0x100);
    BIT(2, 0x01, vtotal, 0x400);
    BIT(2, 0x02, vtotal, 0x800);
    BIT(2, 0x04, vdispend, 0x400);
    BIT(2, 0x20, vsync_start, 0x400);
    BIT(2, 0x40, vsync_start, 0x800);
    BIT(2, 0x80, line_compare, 0x400);
    ext(3, 0x00);
    BIT(1, 0x02, hblank_start, 0x100);
    BIT(2, 0x08, vblank_start, 0x400);
    BIT(2, 0x10, vblank_start, 0x800);
#undef BIT
    ext(3, 0x80);

    /* CRTC9: every line maxscan + 1 times; bit 7 twice more. */
    for (int n = 1; n <= 4; n++) {
        for (int d = 0; d < 2; d++) {
            const int rep = n << d;

            set_mode(&m640, 16, pitch_units(&m640, 16), 0);
            crtc(0x09, 0x60 | (d << 7) | (n - 1));
            run_frames(2);
            bad = 0;
            for (int y = 0; y < 480; y++)
                for (int x = 0; x < 640; x += 9) {
                    const uint32_t e = want_at(16, (uint32_t) ((y / rep) * 1280 + x * 2));

                    if ((pixel(x, y) != e) && !bad++)
                        CHECK(0, "maxscan %d, bit 7 %d: %d,%d %06x not %06x", n - 1, d, x, y, pixel(x, y), e);
                }
            checks++;
        }
    }
    /* XZOOMCTRL: every pixel on 2 or 4 dots. */
    if (!tvp()) {
        for (int z = 1; z <= 3; z += 2) {
            const int f   = (z == 1) ? 2 : 4;
            double    was;

            for (int bpp = 8; bpp <= 32; bpp += 8) {
                set_mode(&m640, bpp, pitch_units(&m640, bpp), 0);
                was = line_ticks();
                xreg(XREG_XZOOMCTRL, z);
                run_frames(2);
                bad = 0;
                CHECK(core()->act_w == 640, "XZOOMCTRL %d: %d wide", z, core()->act_w);
                CHECK(fabs(line_ticks() - was) < was * 0.0001, "XZOOMCTRL %d: line %.0f, was %.0f", z, line_ticks(), was);
                for (int y = 0; y < 480; y += 7)
                    for (int x = 0; x < 640; x++) {
                        const uint32_t e = want_at(bpp, (uint32_t) (y * 640 * bytes_of(bpp) + (x / f) * bytes_of(bpp)));

                        if ((pixel(x, y) != e) && !bad++)
                            CHECK(0, "XZOOMCTRL %d at %d bpp: %d,%d %06x not %06x", z, bpp, x, y, pixel(x, y), e);
                    }
                checks++;
                xreg(XREG_XZOOMCTRL, 0);
            }
        }
    }
    /* Interlaced: the CRTC counts a field, the offset is twice the pitch. */
    {
        static const tm_t mi  = { "640x480i", 80, 82, 94, 100, 240, 245, 246, 262, 12587500.0 };
        const int         off = pitch_units(&m640, 8) * 2;

        BOTH(set_mode(&mi, 8, off, 0));
        BOTH(ext(0, 0x80 | ((off >> 8) & 3) << 4));
        svga_recalctimings(&twin->svga);
        run_frames(4);
        CHECK(core()->ext.ilace && twin->svga.interlace, "CRTCEXT0 bit 7: interlace %d, the old code %d", core()->ext.ilace, twin->svga.interlace);
        CHECK(core()->act_h == 480, "interlaced: %d high", core()->act_h);
        picture(8, 0, 640, 640, 480, 1, "interlaced");
        BOTH(ext(0, 0));
    }
    /* CRTCEXT1 bits 4 and 5: no syncs, the monitor sleeps. */
    set_mode(&m640, 8, pitch_units(&m640, 8), 0);
    ext(1, 0x10);
    CHECK(sv->dpms, "CRTCEXT1 bit 4: dpms");
    ext(1, 0x00);
    CHECK(!sv->dpms, "CRTCEXT1 bits 4 and 5 clear: dpms");
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "awake again");
}

/* ---- split screen --------------------------------------------------------------- */

/* CRTC18: from the line after the line compare the picture starts again at address 0, at every
   depth, with the vertical zoom, interlaced, and past line 1023 (CRTCEXT2 bit 7). */
static void
set_linecomp(int l)
{
    crtc(0x18, l);
    crtc(0x07, (crtc_in(0x07) & ~0x10) | ((l & 0x100) ? 0x10 : 0));
    crtc(0x09, (crtc_in(0x09) & ~0x40) | ((l & 0x200) ? 0x40 : 0));
    ext(2, (ext_in(2) & 0x7f) | ((l & 0x400) ? 0x80 : 0));
}

static void
check_split(const char *what, int bpp, uint32_t start, uint32_t pitch, int w, int h, int first, int rep)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x += 7) {
            const uint32_t b = (y < first) ? start + (uint32_t) (y / rep) * pitch : (uint32_t) ((y - first) / rep) * pitch;
            const uint32_t e = want_at(bpp, b + (uint32_t) (x * bytes_of(bpp)));

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "split, %s: %d,%d %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
}

static void
test_split(void)
{
    static const int bpps[] = { 8, 16, 24, 32 };
    const uint32_t   u8     = start_unit(8);

    for (unsigned j = 0; j < 4; j++) {
        const int bpp = bpps[j];
        const int off = pitch_units(&m640, bpp);
        char      what[32];

        snprintf(what, sizeof(what), "%d bpp", bpp);
        set_mode(&m640, bpp, off, 0x2a120);
        set_linecomp(199);
        run_frames(3);
        check_split(what, bpp, 0x2a120 * start_unit(bpp), (uint32_t) off * offset_unit(), 640, 480, 200, 1);
    }
    set_mode(&m640, 8, pitch_units(&m640, 8), 0x80000 / u8);
    crtc(0x09, 0x42);
    set_linecomp(300);
    run_frames(3);
    check_split("maxscan 2", 8, 0x80000, 640, 640, 480, 301, 3);
    set_mode(&m1600, 8, pitch_units(&m1600, 8), 0x80000 / u8);
    set_linecomp(1099);
    run_frames(3);
    check_split("line 1099", 8, 0x80000, 1600, 1600, 1200, 1100, 1);
    {
        static const tm_t mi  = { "640x480i", 80, 82, 94, 100, 240, 245, 246, 262, 12587500.0 };
        const int         off = pitch_units(&m640, 8) * 2;

        set_mode(&mi, 8, off, 0x80000 / u8);
        ext(0, (ext_in(0) & 0x4f) | 0x80 | (((off >> 8) & 3) << 4));
        set_linecomp(99);
        run_frames(4);
        check_split("interlaced", 8, 0x80000, 640, 640, 480, 200, 1);
        ext(0, 0);
    }
    set_mode(&m640, 8, pitch_units(&m640, 8), 0x80000 / u8);
    set_linecomp(0x7ff);
    run_frames(3);
    picture(8, 0x80000, 640, 640, 480, 3, "line compare past the frame");
    /* Line compare 0 with a start address: the G100's Windows 9x driver's desktop, whole. */
    set_linecomp(0);
    run_frames(3);
    picture(8, 0x80000, 640, 640, 480, 3, "line compare 0");
    set_linecomp(0x7ff);
}

/* ---- the DAC ------------------------------------------------------------------ */

static void
test_dac(void)
{
    int bad = 0;

    /* 8-bit palette, old and new alike; back to 6. */
    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
    if (tvp())
        BOTH(xreg(0x1e, 0x0c));
    else
        BOTH(xreg(XREG_XMISCCTRL, 0x0f));
    CHECK((sv->ramdac_type == RAMDAC_8BIT) && (twin->svga.ramdac_type == RAMDAC_8BIT), "8-bit palette");
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "8-bit palette");
    BOTH(depth(8));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "6-bit palette again");
    /* Reading it back, through the ports and the aperture. */
    for (int k = 0; k < 2; k++) {
        if (k)
            mm(REG_PALRDADD, 40, 1);
        else
            out(0x3c7, 40);
        for (int i = 40; i < 48; i++)
            for (int j = 0; j < 3; j++) {
                const uint8_t got = k ? mm_in(REG_PALDATA, 1) : in(0x3c9);

                if ((got != pal_rgb[i][j]) && !bad++)
                    CHECK(0, "%s: entry %d.%d reads %02x, %02x written", k ? "PALDATA" : "3C9h", i, j, got, pal_rgb[i][j]);
            }
    }
    checks++;

    /* The palette as gamma ramps (the TVP3026's code has none at 24 bpp). */
    for (int bpp = 15; bpp <= 32; bpp = (bpp == 15) ? 16 : (bpp + 8)) {
        if (tvp() && (bpp == 24))
            continue;
        set_mode(&m640, bpp, pitch_units(&m640, bpp), 0);
        if (tvp()) {
            xreg(0x18, (bpp == 15) ? 0x44 : ((bpp == 16) ? 0x45 : ((bpp == 24) ? 0x56 : 0x46)));
            xreg(0x1e, 0x04);
        } else
            xreg(XREG_XMISCCTRL, 0x17);
        CHECK(sv->lut_map, "%d bpp: no gamma", bpp);
        run_frames(2);
        bad = 0;
        for (int y = 0; y < 480; y += 7)
            for (int x = 0; x < 640; x += 3) {
                const uint8_t *m = &sv->vram[y * 640 * bytes_of(bpp) + x * bytes_of(bpp)];
                const uint32_t w = m[0] | (m[1] << 8);
                const int      s = tvp() ? 1 : 0; /* fields at the index's top */
                uint32_t       r, g, b, e;

                if (bpp == 15) {
                    r = ((w >> 10) & 31) << (s * 3);
                    g = ((w >> 5) & 31) << (s * 3);
                    b = (w & 31) << (s * 3);
                } else if (bpp == 16) {
                    r = (w >> 11) << (s * 3);
                    g = ((w >> 5) & 63) << (s * 2);
                    b = (w & 31) << (s * 3);
                } else {
                    r = m[2];
                    g = m[1];
                    b = m[0];
                }
                e = (pal(r) & 0xff0000) | (pal(g) & 0xff00) | (pal(b) & 0xff);
                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "gamma at %d bpp: %d,%d %06x not %06x", bpp, x, y, pixel(x, y), e);
            }
        checks++;
    }
    depth(8);
}

/* ---- the pointers ------------------------------------------------------------- */

static void
cursor_check(const char *what, int px, int py, uint32_t (*want)(int x, int y, uint32_t under))
{
    int bad = 0;

    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++) {
            const uint32_t under = want_at(16, (uint32_t) (y * 1280 + x * 2));
            const int      cx    = x - px;
            const int      cy    = y - py;
            uint32_t       e     = under;

            if ((cx >= 0) && (cx < 64) && (cy >= 0) && (cy < 64))
                e = want(cx, cy, under);
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s: %d,%d (pointer's %d,%d) %06x not %06x", what, x, y, cx, cy, pixel(x, y), e);
        }
    checks++;
}

static int cursor_mode;
static int cursor_row0;

/* Plane 0 is bit 2 of the column's 8-pixel group ^ row, plane 1 bit 3. */
static int
cur_bits(int x, int y)
{
    return (((x >> 3) ^ y) & 1) | (((((x >> 4) ^ (y >> 1)) & 1)) << 1);
}

static uint32_t
want_mga(int x, int y, uint32_t under)
{
    static const uint32_t col[3] = { 0x112233, 0x4a5b6c, 0xf0e0d0 };
    const int             b      = cur_bits(x, y + cursor_row0);

    switch (cursor_mode) {
        case XCURCTRL_CURMODE_3COL:
            return b ? col[b - 1] : under;
        case XCURCTRL_CURMODE_XGA:
            return (b < 2) ? col[b] : ((b == 3) ? (under ^ 0xffffff) : under);
        default:
            return (b >= 2) ? col[b - 2] : under;
    }
}

static uint32_t
want_16col(int x, int y, uint32_t under)
{
    const int c = (x + y) & 15;

    if ((x ^ y) & 1)
        return under;
    if (y & 4)
        return under ^ 0xffffff;
    return makecol32(c * 16, 255 - c * 16, c * 8) & 0xffffff;
}

static void
cursor_pos(int x, int y)
{
    mm(REG_CURPOSX, x + 64, 2);
    mm(REG_CURPOSY, y + 64, 2);
}

static void
test_cursor_mga(void)
{
    static const uint8_t rgb[3][3] = { { 0x11, 0x22, 0x33 }, { 0x4a, 0x5b, 0x6c }, { 0xf0, 0xe0, 0xd0 } };
    const uint32_t       base      = 0x312400;

    set_mode(&m640, 16, pitch_units(&m640, 16), 0);
    for (int y = 0; y < 64; y++) {
        uint64_t p0 = 0, p1 = 0;

        for (int x = 0; x < 64; x++) {
            p0 |= (uint64_t) (cur_bits(x, y) & 1) << (63 - x);
            p1 |= (uint64_t) (cur_bits(x, y) >> 1) << (63 - x);
        }
        memcpy(&sv->vram[base + y * 16], &p0, 8);
        memcpy(&sv->vram[base + y * 16 + 8], &p1, 8);
    }
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++)
            xreg(XREG_XCURCOL0R + i * 4 + k, rgb[i][k]);
    xreg(XREG_XCURADDL, (base >> 10) & 0xff);
    xreg(XREG_XCURADDH, base >> 18);
    for (cursor_mode = 1; cursor_mode <= 3; cursor_mode++) {
        xreg(XREG_XCURCTRL, cursor_mode);
        cursor_pos(201, 99);
        run_frames(2);
        cursor_check("pointer", 201, 99, want_mga);
        /* Half off each corner. */
        cursor_pos(-20, -30);
        run_frames(2);
        cursor_check("pointer off the top left", -20, -30, want_mga);
        cursor_pos(610, 450);
        run_frames(2);
        cursor_check("pointer off the bottom right", 610, 450, want_mga);
    }
    cursor_mode = 0;
    /* A move part way down the picture counts from the next frame on. */
    xreg(XREG_XCURCTRL, XCURCTRL_CURMODE_XGA);
    cursor_mode = XCURCTRL_CURMODE_XGA;
    cursor_pos(100, 300);
    run_frames(2);
    run_to_line(320);
    cursor_pos(300, 100);
    run_lines(core()->vtotal - 320);
    cursor_check("pointer moved at line 320", 100, 300, want_mga);
    run_frames(1);
    cursor_check("the frame after", 300, 100, want_mga);
    if (v->type == MGA_G200) {
        for (int y = 0; y < 64; y++) {
            uint64_t d[6] = { 0 };

            for (int x = 0; x < 64; x++) {
                d[x >> 4] |= (uint64_t) ((x + y) & 15) << ((15 - (x & 15)) * 4);
                d[4] |= (uint64_t) ((y >> 2) & 1) << (63 - x);
                d[5] |= (uint64_t) ((x ^ y) & 1) << (63 - x);
            }
            memcpy(&sv->vram[base + y * 48], d, 48);
        }
        for (int i = 0; i < 16; i++) {
            const int r = (i < 3) ? (XREG_XCURCOL0R + i * 4) : (XREG_XCURCOL3RED + (i - 3) * 3);

            xreg(r, i * 16);
            xreg(r + 1, 255 - i * 16);
            xreg(r + 2, i * 8);
        }
        xreg(XREG_XCURCTRL, XCURCTRL_CURMODE_16COL);
        cursor_pos(77, 111);
        run_frames(2);
        cursor_check("16-colour pointer", 77, 111, want_16col);
    }
    xreg(XREG_XCURCTRL, 0);
    run_frames(2);
    picture(16, 0, 1280, 640, 480, 1, "pointer off");
    fill_vram();
}

/* The TVP3026's: compared with what the DAC's own line routine makes of the same pixels. */
static void
test_cursor_tvp(void)
{
    int bad  = 0;
    int seen = 0;

    set_mode(&m640, 16, pitch_units(&m640, 16), 0);
    mm(0x3c04, 1, 1); /* cursor colours: entries 1-3 of the extended palette */
    for (int i = 0; i < 9; i++)
        mm(0x3c05, 5 + i * 6, 1);
    xreg(0x06, 0x02); /* XGA pointer, 64x64, RAM bank 0 */
    mm(0x3c00, 0, 1);
    for (int i = 0; i < 1024; i++)
        mm(0x3c0b, (i * 73) >> 2, 1);
    mm(0x3c0c, 200 + 64, 1);
    mm(0x3c0d, (200 + 64) >> 8, 1);
    mm(0x3c0e, 100 + 64, 1);
    mm(0x3c0f, 0, 1);
    run_frames(2);
    for (int y = 0; y < 64; y++) {
        uint32_t line[64];

        for (int x = 0; x < 64; x++)
            line[x] = want_at(16, (uint32_t) ((y + 100) * 1280 + (x + 200) * 2));
        tvp3026_cursor_line(sv, y, 0, line, 64);
        for (int x = 0; x < 64; x++) {
            if ((pixel(x + 200, y + 100) != (line[x] & 0xffffff)) && !bad++)
                CHECK(0, "TVP3026 pointer: %d,%d %06x not %06x", x, y, pixel(x + 200, y + 100), line[x] & 0xffffff);
            seen += (line[x] & 0xffffff) != want_at(16, (uint32_t) ((y + 100) * 1280 + (x + 200) * 2));
        }
    }
    checks++;
    CHECK(seen > 1000, "TVP3026 pointer: %d of its pixels change the picture", seen);
    CHECK(pixel(199, 100) == want_at(16, 100 * 1280 + 199 * 2) && pixel(264, 100) == want_at(16, 100 * 1280 + 264 * 2), "TVP3026 pointer: past its sides");
    xreg(0x06, 0x00);
    run_frames(2);
    picture(16, 0, 1280, 640, 480, 1, "TVP3026 pointer off");
}

/* ---- the G200's backend scaler -------------------------------------------------- */

static void
test_scaler(void)
{
    const uint32_t src = 0x400000;
    int            bad;

    if (v->type != MGA_G200)
        return;
    for (int keyed = 0; keyed < 2; keyed++) {
        set_mode(&m640, 16, pitch_units(&m640, 16), 0);
        /* 160x120 of 4:2:2, grey, each line and column its own; shown 1:1 at 100,50. */
        for (int y = 0; y < 120; y++)
            for (int x = 0; x < 160; x++) {
                sv->vram[src + y * 320 + x * 2]     = 16 + ((x + y) % 200);
                sv->vram[src + y * 320 + x * 2 + 1] = 128;
            }
        mm(REG_BESA1ORG, src, 4);
        mm(REG_BESPITCH, 160, 4);
        mm(REG_BESHCOORD, (100 << 16) | 259, 4);
        mm(REG_BESVCOORD, (50 << 16) | 169, 4);
        mm(REG_BESHISCAL, 1 << 16, 4);
        mm(REG_BESVISCAL, 1 << 16, 4);
        mm(REG_BESHSRCST, 0, 4);
        mm(REG_BESHSRCEND, 159 << 16, 4);
        mm(REG_BESHSRCLST, 159 << 16, 4);
        mm(REG_BESV1WGHT, 0, 4);
        mm(REG_BESV1SRCLST, 119, 4);
        mm(REG_BESGLOBCTL, 0, 4);
        card0->g200.xkeyopmode = keyed ? XKEYOPMODE_COLKEYEN0 : 0;
        card0->g200.xcolmsk0[0] = 0x01; /* red's lowest bit set */
        card0->g200.xcolmsk0[1] = card0->g200.xcolmsk0[2] = 0;
        card0->g200.xcolkey0[0] = 0x01;
        mm(REG_BESCTL, BESCTL_BESEN, 4);
        run_frames(2);
        bad = 0;
        for (int y = 0; y < 480; y++)
            for (int x = 0; x < 640; x++) {
                uint32_t e = want_at(16, (uint32_t) (y * 1280 + x * 2));

                if ((x >= 100) && (x < 260) && (y >= 50) && (y < 170) && (!keyed || (sv->vram[y * 1280 + x * 2 + 1] & 0x08)))
                    e = mystique_g200_yuv_rgb(16 + ((x - 100 + y - 50) % 200), 128, 128);
                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "scaler%s: %d,%d %06x not %06x", keyed ? ", keyed" : "", x, y, pixel(x, y), e);
            }
        checks++;
        mm(REG_BESCTL, 0, 4);
        run_frames(2);
        picture(16, 0, 1280, 640, 480, 3, "scaler off");
    }
    fill_vram();
}

/* ---- interrupts and status ------------------------------------------------------- */

static void
test_irq(void)
{
    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
    run_frames(1);
    /* CRTC11: bit 4 clear clears VSYNCPEN and holds it, bit 5 clear lets it out on INTA (IEN has no
       bit for it, ICLEAR neither). */
    mm(REG_IEN, 0, 4);
    crtc(0x11, 0x00);
    crtc(0x11, 0x10);
    CHECK(!(mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN) && !card0->irq_state, "VSYNCPEN cleared by CRTC11");
    run_to_line(100);
    CHECK(!(mm_in(REG_STATUS, 4) & (STATUS_VSYNCPEN | REG_STATUS_VSYNCSTS)), "at line 100: STATUS %08x", mm_in(REG_STATUS, 4));
    CHECK(mm_in(REG_VCOUNT, 4) == 100, "VCOUNT %u at line 100", mm_in(REG_VCOUNT, 4));
    CHECK(!(in(0x3c2) & 0x80), "INSTS0 bit 7 before the retrace");
    run_to_line(491);
    CHECK(mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN, "VSYNCPEN in the retrace");
    CHECK(mm_in(REG_STATUS, 4) & REG_STATUS_VSYNCSTS, "VSYNCSTS in the retrace");
    CHECK(in(0x3da) & 0x08, "3DAh bit 3 in the retrace");
    CHECK(card0->irq_state, "INTA in the retrace");
    CHECK(in(0x3c2) & 0x80, "INSTS0 bit 7 in the retrace");
    mm(REG_ICLEAR, 0xffffffff, 4);
    CHECK(card0->irq_state && (mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN), "ICLEAR leaves VSYNCPEN");
    crtc(0x11, 0x00);
    CHECK(!card0->irq_state && !(mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN) && !(in(0x3c2) & 0x80), "CRTC11 bit 4 clear");
    run_frames(1);
    run_to_line(491);
    CHECK(!(mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN), "VSYNCPEN with CRTC11 bit 4 clear");
    crtc(0x11, 0x30);
    run_frames(1);
    run_to_line(491);
    CHECK((mm_in(REG_STATUS, 4) & STATUS_VSYNCPEN) && !card0->irq_state, "CRTC11 bit 5: pending, no INTA");
    crtc(0x11, 0x20);
    /* VLINEPEN at LINECOMP, where a split screen starts too: past the frame again for the pictures after. */
    mm(REG_IEN, STATUS_VLINEPEN, 4);
    crtc(0x18, 200);
    crtc(0x07, crtc_in(0x07) & ~0x10);
    crtc(0x09, crtc_in(0x09) & ~0x40);
    ext(2, ext_in(2) & 0x7f);
    run_to_line(10);
    mm(REG_ICLEAR, 0xffffffff, 4);
    run_to_line(199);
    CHECK(!(mm_in(REG_STATUS, 4) & STATUS_VLINEPEN), "VLINEPEN at line 199");
    run_to_line(201);
    CHECK((mm_in(REG_STATUS, 4) & STATUS_VLINEPEN) && card0->irq_state, "VLINEPEN at line 201: STATUS %08x", mm_in(REG_STATUS, 4));
    mm(REG_ICLEAR, 0xffffffff, 4);
    CHECK(!card0->irq_state, "INTA after VLINEPEN's ICLEAR");
    mm(REG_IEN, 0, 4);
    run_frames(2);
    check_split("LINECOMP 200", 8, 0, 640, 640, 480, 201, 1);
    set_linecomp(0x7ff);
}

/* ---- registers --------------------------------------------------------------------- */

static void
test_regs(void)
{
    int bad = 0;

    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
    /* Every VGA register reads the same as with the old code, by port and through the aperture. */
    for (int i = 0; i < 0x40; i++) {
        uint8_t o;

        if ((i == 0x22) || (i == 0x26)) /* the latch; the attribute index, whose bit 5 (PAS) the old code drops */
            continue;
        use(twin);
        o = crtc_in(i);
        use(card0);
        if ((crtc_in(i) != o) && !bad++)
            CHECK(0, "CRTC%02X reads %02x, the old code %02x", i, crtc_in(i), o);
        mm(REG_CRTC_IDX, i, 1);
        if ((mm_in(REG_CRTC_DATA, 1) != o) && !bad++)
            CHECK(0, "CRTC%02X reads %02x through the aperture, the old code %02x", i, mm_in(REG_CRTC_DATA, 1), o);
    }
    for (int i = 0; i < 8; i++) {
        uint8_t o;

        use(twin);
        if (i != 4)
            ext(i, ext_in(i));
        o = ext_in(i);
        use(card0);
        if ((ext_in(i) != o) && !bad++)
            CHECK(0, "CRTCEXT%d reads %02x, the old code %02x", i, ext_in(i), o);
        mm(REG_CRTCEXT_IDX, i, 1);
        if ((mm_in(REG_CRTCEXT_DATA, 1) != o) && !bad++)
            CHECK(0, "CRTCEXT%d reads %02x through the aperture", i, mm_in(REG_CRTCEXT_DATA, 1));
    }
    if (v->type == MGA_G200) {
        CHECK((mm_in(REG_WBUSY, 4) & 0x0a) == 0, "1E74h: nothing is busy (driver 4.33 waits for it)");
        /* The bits there are: the BIOS refuses its VESA modes if CRTCEXT7 keeps A0h. */
        for (int t = 0; t < 2; t++) {
            use(t ? twin : card0);
            ext(7, 0xa0);
            CHECK(ext_in(7) == 0x00, "CRTCEXT7 keeps %02x of A0h", ext_in(7));
            ext(7, 0xff);
            CHECK(ext_in(7) == 0x01, "CRTCEXT7 reads %02x", ext_in(7));
            ext(6, 0xff);
            CHECK(ext_in(6) == 0x77, "CRTCEXT6 reads %02x", ext_in(6));
            ext(6, 0);
            ext(7, 0);
        }
        use(card0);
    }
    for (int i = 0; i < 0x20; i++) {
        uint8_t o;

        use(twin);
        (void) in(0x3da);
        out(0x3c0, i | 0x20);
        o = in(0x3c1);
        use(card0);
        (void) in(0x3da);
        out(0x3c0, i | 0x20);
        if ((in(0x3c1) != o) && !bad++)
            CHECK(0, "ATTR%02X reads %02x, the old code %02x", i, in(0x3c1), o);
    }
    for (int i = 0; i < 9; i++) {
        uint8_t o;

        use(twin);
        out(0x3ce, i);
        o = in(0x3cf);
        use(card0);
        out(0x3ce, i);
        if ((in(0x3cf) != o) && !bad++)
            CHECK(0, "GCTL%d reads %02x, the old code %02x", i, in(0x3cf), o);
    }
    checks++;
    /* Writes through the aperture. */
    mm(REG_CRTC_IDX, 0x0e, 1);
    mm(REG_CRTC_DATA, 0x5a, 1);
    CHECK(crtc_in(0x0e) == 0x5a, "CRTC0E through the aperture: %02x", crtc_in(0x0e));
    mm(REG_GCTL_IDX, 0x02, 1);
    mm(REG_GCTL_DATA, 0x0a, 1);
    out(0x3ce, 2);
    CHECK(in(0x3cf) == 0x0a, "GCTL2 through the aperture: %02x", in(0x3cf));
    gdc(2, 0);
    mm(REG_SEQ_IDX, 0x02, 1);
    mm(REG_SEQ_DATA, 0x03, 1);
    out(0x3c4, 2);
    CHECK(in(0x3c5) == 0x03, "SEQ2 through the aperture: %02x", in(0x3c5));
    seq(2, 0x0f);
    CHECK(mm_in(REG_MISCREAD, 1) == 0x2f, "MISC through the aperture: %02x", mm_in(REG_MISCREAD, 1));
    /* Mono: the CRTC at 3B4h/3B5h, not at 3D4h; CRTCEXT stays at 3DEh. */
    out(0x3c2, 0x2e);
    out(0x3b4, 0x0f);
    out(0x3b5, 0x77);
    CHECK(in(0x3b5) == 0x77, "mono: CRTC0F at 3B5h %02x", in(0x3b5));
    CHECK(in(0x3d5) == 0xff, "mono: 3D5h %02x", in(0x3d5));
    ext(5, 0x31);
    CHECK(ext_in(5) == 0x31, "mono: CRTCEXT5 %02x", ext_in(5));
    mm(REG_CRTC_IDX, 0x0f, 1);
    CHECK(mm_in(REG_CRTC_DATA, 1) == 0x77, "mono: CRTC0F through the aperture %02x", mm_in(REG_CRTC_DATA, 1));
    out(0x3c2, 0x2f);
    CHECK(in(0x3b5) == 0xff, "colour: 3B5h %02x", in(0x3b5));
    CHECK(crtc_in(0x0f) == 0x77, "colour: CRTC0F %02x", crtc_in(0x0f));
}

/* ---- memory (both cores) ------------------------------------------------------------- */

static void
test_memory(void)
{
    const int banks = 0x7f; /* 8 MB */

    set_mode(&m640, 8, pitch_units(&m640, 8), 0);
    if (!legacy)
        run_frames(2);
    /* The linear aperture: each width, in the picture on the next frame. */
    wr(LFB + 1000, 0x5a, 1);
    wr(LFB + 1002, 0x1234, 2);
    wr(LFB + 1004, 0xa1b2c3d4, 4);
    CHECK((sv->vram[1000] == 0x5a) && (rd(LFB + 1000, 1) == 0x5a), "aperture byte");
    CHECK((sv->vram[1002] == 0x34) && (sv->vram[1003] == 0x12) && (rd(LFB + 1002, 2) == 0x1234), "aperture word");
    CHECK((sv->vram[1004] == 0xd4) && (rd(LFB + 1004, 4) == 0xa1b2c3d4), "aperture dword");
    if (!legacy) {
        run_frames(1);
        picture(8, 0, 640, 640, 3, 1, "aperture writes");
        /* The drawing engine marks changedvram only. */
        sv->vram[640 * 300 + 5]                          ^= 0xff;
        sv->changedvram[(640 * 300 + 5) >> 12] = test_monitor.mon_changeframecount;
        run_frames(1);
        CHECK(pixel(5, 300) == want_at(8, 640 * 300 + 5), "an engine write");
        run_frames(4);
        CHECK(!sv->changedvram[(640 * 300 + 5) >> 12], "its mark ages");
    }
    /* The window: 64 KB pages (GCTL6 = 05h) and 128 KB ones (01h). */
    gdc(6, 0x05);
    for (int b = 0; b <= banks; b += 0x13) {
        const uint32_t a = (((uint32_t) b << 16) + 0x1235) & sv->vram_mask;

        ext(4, b);
        sv->vram[a] = (uint8_t) (b ^ 0x3c);
        CHECK(rd(0xa1235, 1) == (uint8_t) (b ^ 0x3c), "page %02x reads %02x", b, rd(0xa1235, 1));
        wr(0xa1235, b ^ 0x99, 1);
        CHECK(sv->vram[a] == (uint8_t) (b ^ 0x99), "page %02x: write", b);
    }
    gdc(6, 0x01);
    ext(4, 0x07); /* bit 0 not there */
    sv->vram[0x60000 + 0x13456] = 0xc7;
    CHECK(rd(0xb3456, 1) == 0xc7, "128 KB page reads %02x", rd(0xb3456, 1));
    gdc(6, 0x05);
    ext(4, 0);
    wr(0xa0010, 0x11223344, 4);
    CHECK((sv->vram[0x10] == 0x44) && (sv->vram[0x13] == 0x11), "window dword");
    if (!legacy) {
        run_frames(1);
        picture(8, 0, 640, 640, 2, 1, "window writes");
    }
    if (!legacy) {
        /* "Direct access": the sequencer's and the graphics controller's masks and modes have no part. The
           Millennium II's and G100's BIOSes leave GR08 at 50h in mode 107h. */
        static const uint8_t gr[7][2] = { { 8, 0x50 }, { 3, 0x18 }, { 1, 0x0f }, { 5, 0x42 }, { 5, 0x48 }, { 4, 2 }, { 7, 0 } };

        memset(&sv->vram[0x100], 0xff, 16);
        (void) rd(0xa0100, 4);
        for (int i = 0; i < 8; i++) {
            if (i < 7)
                gdc(gr[i][0], gr[i][1]);
            else {
                out(0x3c4, 2);
                out(0x3c5, 1);
            }
            wr(0xa0111, 0x21 + i, 1);
            wr(0xa0112, 0x3456 + i, 2);
            wr(0xa0114, 0x789abcd0 + i, 4);
            CHECK((sv->vram[0x111] == 0x21 + i) && (rd(0xa0111, 1) == (uint32_t) (0x21 + i)), "direct window %d: byte %02x", i, sv->vram[0x111]);
            CHECK((*(uint16_t *) &sv->vram[0x112] == 0x3456 + i) && (rd(0xa0112, 2) == (uint32_t) (0x3456 + i)), "direct window %d: word", i);
            CHECK((*(uint32_t *) &sv->vram[0x114] == 0x789abcd0u + i) && (rd(0xa0114, 4) == 0x789abcd0u + i), "direct window %d: dword", i);
        }
        out(0x3c4, 2);
        out(0x3c5, 0x0f);
        gdc(8, 0xff);
        gdc(3, 0);
        gdc(1, 0);
        gdc(5, 0x40);
        gdc(4, 0);
        gdc(7, 0x0f);
    }
    /* PCI: no window without memory space, or it comes back. */
    mystique_pci_write(0, PCI_REG_COMMAND, 1, 1, v);
    CHECK(find(0xa1235) == NULL, "window with memory space off");
    gdc(6, 0x01);
    gdc(6, 0x05);
    out(0x3c2, 0x2d);
    out(0x3c2, 0x2f);
    CHECK(find(0xa1235) == NULL, "window with memory space off, after GCTL6 and MISC writes");
    mystique_pci_write(0, PCI_REG_COMMAND, 1, 3, v);
    CHECK(find(0xa1235) != NULL, "window with memory space on");
}

/* ---- VGA modes ------------------------------------------------------------------------- */

static void
test_vga(void)
{
    /* Mode 13h: 320x200, each pixel on 2 dots and 2 lines, chain 4; the start's bits 19:16 come
       from CRTCEXT0 here too. */
    static const uint8_t cr13h[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0, 0, 0, 0, 0, 0,
                                       0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };
    int                  bad       = 0;

    BOTH(set_mode(&m640, 8, 40, 0));
    BOTH({
        ext(0, 0);
        ext(1, 0);
        ext(2, 0);
        ext(3, 0);
        out(0x3c2, 0x63);
        crtc(0x11, 0);
        for (int i = 0; i < 25; i++)
            crtc(i, cr13h[i]);
        attr(0x10, 0x41);
    });
    run_frames(2);
    CHECK(!core()->ext.fb && !core()->ext.packed, "mode 13h: fb %d packed %d", core()->ext.fb, core()->ext.packed);
    CHECK(core()->act_w == 640 && core()->act_h == 400, "mode 13h: %dx%d", core()->act_w, core()->act_h);
    CHECK(core()->vtotal == twin->svga.vtotal, "mode 13h: %d lines, the old code %d", core()->vtotal, twin->svga.vtotal);
    CHECK(fabs(line_ticks() - (double) (twin->svga.dispontime + twin->svga.dispofftime)) < line_ticks() * 0.002, "mode 13h: the line period");
    for (uint32_t k = 0; k < 2; k++) {
        ext(0, k);
        run_frames(2);
        bad = 0;
        for (int y = 0; y < 400; y += 3)
            for (int x = 0; x < 640; x += 3) {
                /* Doubleword mode: MA12 and MA13 come out as the address's bits 0 and 1. */
                const uint32_t n  = (uint32_t) ((y >> 1) * 320 + (x >> 1));
                const uint32_t ma = n >> 2;
                const uint32_t e  = want_at(8, k * 0x40000 + ((((ma << 2) & 0xfffc) | ((ma >> 12) & 3)) << 2) + (n & 3));

                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "mode 13h, CRTCEXT0 %u: %d,%d %06x not %06x", k, x, y, pixel(x, y), e);
            }
        checks++;
    }
    /* The whole screen through the window. */
    ext(0, 0);
    for (uint32_t n = 0; n < 64000; n++)
        wr(0xa0000 + n, (n * 7 + (n >> 8)) & 0xff, 1);
    run_frames(1);
    bad = 0;
    for (int y = 0; y < 400; y++)
        for (int x = 0; x < 640; x++) {
            const uint32_t n = (uint32_t) ((y >> 1) * 320 + (x >> 1));
            const uint32_t e = pal((n * 7 + (n >> 8)) & 0xff);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "mode 13h through the window: %d,%d %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;
    /* The window writes what is shown. */
    ext(0, 0);
    wr(0xa0000 + 320 * 50 + 7, 0x2b, 1);
    wr(0xa0000 + 320 * 50 + 8, 0x4d, 1);
    run_frames(1);
    CHECK(pixel(14, 100) == pal(0x2b) && pixel(15, 101) == pal(0x2b), "mode 13h: a window write shows %06x not %06x", pixel(14, 100), pal(0x2b));
    CHECK(pixel(16, 100) == pal(0x4d), "mode 13h: the next one %06x not %06x", pixel(16, 100), pal(0x4d));
    /* Blanking set to start with the last character, as the later BIOSes do in mode 102h: it stays shown. */
    BOTH(crtc(0x11, 0x0e)); /* CR00-CR07 unlocked */
    BOTH(crtc(0x02, 0x4f));
    run_frames(2);
    CHECK(core()->act_w == 640, "CR02 = CR01: %d wide", core()->act_w);
    CHECK(pixel(638, 0) == pal((319 * 7 + 1) & 0xff), "CR02 = CR01: the last pixel %06x not %06x", pixel(638, 0), pal((319 * 7 + 1) & 0xff));
    BOTH(crtc(0x02, 0x4e));
    run_frames(2);
    CHECK((core()->act_w < 640) || !pixel(630, 0), "CR02 before the last character: %d wide, %06x", core()->act_w, pixel(630, 0));
    /* And back. */
    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "Power Graphic mode after mode 13h");
}
#endif

/* ---- the MGA-Atlas and MGA-Athena boards ----------------------------------------- */

static const card_t athena_cards[] = {
#ifdef MGA_TEST_IMPRESSION
    { "Impression Plus PCI", &mga_impression_plus_pci_device },
    { "Impression Plus VLB", &mga_impression_plus_vlb_device },
    { "PC-9821A-E11", &pc9821a_e11_device },
#else
    { "Ultima PCI", &mga_ultima_pci_device },
    { "Ultima Plus PCI", &mga_ultima_plus_pci_device },
    { "Ultima VLB", &mga_ultima_vlb_device },
#endif
};

static uint32_t awin; /* the 16 KB window */

static void     aw(uint32_t off, uint32_t val, int n) { wr(awin + off, val, n); }
static uint32_t ar(uint32_t off, int n) { return rd(awin + off, n); }
static void     aux(int i, int val) { out(0x3de, i); out(0x3df, val); }
static uint8_t  aux_in(int i) { out(0x3de, i); return in(0x3df); }
static void     dac(int rs, int val) { aw(0x3c00 + rs * 4, val, 1); }
static void     tvp20(int i, int val) { dac(6, i); dac(7, val); }

#ifdef MGA_TEST_IMPRESSION
static void     tvp26(int i, int val) { dac(0, i); dac(10, val); }
static int      has_3020(void) { return 0; }
static int      has_3026(void) { return !v->is_e11; }
#else
static int
has_3020(void)
{
    return v->athena.ramdac == ATHENA_RAMDAC_TVP3020;
}
static int      has_3026(void) { return 0; }
static void     tvp26(int i, int val) { (void) i; (void) val; }
#endif

/* (NEC's board has no PC VGA window.) */
static int
has_vga(void)
{
#ifdef MGA_TEST_IMPRESSION
    return !v->is_e11;
#else
    return 1;
#endif
}

static void
athena_vga(int on)
{
    aw(0x1e51, on ? 0x06 : 0x02, 1);
}

static void
athena_depth(int bpp)
{
    if (has_3020()) {
        tvp20(0x18, (bpp == 8) ? 0x80 : ((bpp == 15) ? 0x44 : ((bpp == 16) ? 0x45 : 0x46)));
        tvp20(0x19, 0x1c);
    } else if (has_3026()) {
        tvp26(0x18, (bpp == 8) ? 0x80 : ((bpp == 15) ? 0x04 : ((bpp == 16) ? 0x05 : 0x06)));
        tvp26(0x19, 0x4c);
        tvp26(0x1e, (bpp == 8) ? 0x04 : 0x24);
    } else {
        dac(8, (bpp == 8) ? 0x40 : ((bpp == 15) ? 0x30 : ((bpp == 16) ? 0x38 : 0x10)));
        dac(9, 0x20);
    }
}

static mystique_t *
make_athena(const card_t *d, int old)
{
    mystique_t *c;

    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
#ifdef MGA_TEST_IMPRESSION
    if (c->is_e11) {
        /* The window at F0F80000h, and the board's picture on the monitor. */
        awin = 0xf0f80000u;
        e11_out(0xfa2, 3, c);
        e11_out(0xfa3, 3, c);
    } else if (!c->is_pci)
        awin = mapsel_base[(c->config & CFG_MAPSEL_MASK) >> CFG_MAPSEL_SHIFT];
#else
    if (c->athena.isa)
        awin = athena_isa_bases[c->athena.mapsel];
#endif
    else {
        awin = CTRL;
        mystique_pci_write(0, 0x04, 1, 3, c);
        mystique_pci_write(0, 0x11, 1, 0, c);
        mystique_pci_write(0, 0x12, 1, 0, c);
        mystique_pci_write(0, 0x13, 1, CTRL >> 24, c);
    }
    out(0x3c2, 0x23);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    load_pal();
    return c;
}

/* CRTC_CTRL 1:0: the pixel's width, which the start and offset go by. */
static int
athena_pwid(int bpp)
{
    return (bpp == 8) ? 0 : ((bpp == 32) ? 2 : 1);
}

/* A Power Graphic mode: 8-pixel characters, start and offset in 8 and 16 pixels. */
static void
athena_mode(const tm_t *t, int bpp, int offset, uint32_t start)
{
    const int hd  = t->hd - 1;
    const int vt  = t->vt - 2;
    const int vd  = t->vd - 1;
    const int vs  = t->vs - 1;

    out(0x3c2, 0x23);
    crtc(0x11, 0x00);
    crtc(0x00, t->ht - 5);
    crtc(0x01, hd);
    crtc(0x02, hd);
    crtc(0x03, 0x80); /* as Matrox's drivers have it: the blanking ends in the next line */
    crtc(0x04, t->hs);
    crtc(0x05, t->he & 0x1f);
    crtc(0x06, vt);
    crtc(0x07, ((vt >> 8) & 1) | (((vd >> 8) & 1) << 1) | (((vs >> 8) & 1) << 2) | (((vd >> 8) & 1) << 3) | 0x10 |
                   (((vt >> 9) & 1) << 5) | (((vd >> 9) & 1) << 6) | (((vs >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, 0x40 | (((vd >> 9) & 1) << 5));
    crtc(0x10, vs);
    crtc(0x11, 0x20 | ((t->ve - 1) & 0x0f));
    crtc(0x12, vd);
    crtc(0x13, offset);
    crtc(0x14, 0x40);
    crtc(0x15, vd);
    crtc(0x16, t->vt - 1);
    crtc(0x17, 0xc3);
    crtc(0x18, 0xff);
    aux(0x0a, 0x10 | ((start >> 16) & 3));
    crtc(0x0c, start >> 8);
    crtc(0x0d, start);
    athena_vga(0);
    aw(0x1e5c, athena_pwid(bpp), 4);
    athena_depth(bpp);
}

static void
test_athena_modes(void)
{
    static const tm_t *const tms[]  = { &m640, &m800, &m1024 };
    static const int         bpps[] = { 8, 15, 16, 32 };

    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) {
            const tm_t *t   = tms[i];
            const int   bpp = bpps[j];
            const int   off = (t->hd + 1) / 2;
            const int   b   = bytes_of(bpp);
            char        what[64];

            snprintf(what, sizeof(what), "%s x %d", t->name, bpp);
            BOTH(athena_mode(t, bpp, off, 0));
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            compare_old(what, book_line(t->ht * 8, 25175000.0));
            CHECK((core()->act_w == t->hd * 8) && (core()->act_h == t->vd) && (core()->vtotal == t->vt), "%s: %dx%d, %d lines", what, core()->act_w, core()->act_h, core()->vtotal);
            CHECK((card0->svga.bpp == bpp) && (twin->svga.bpp == bpp), "%s: bpp %d, the old code %d", what, card0->svga.bpp, twin->svga.bpp);
            CHECK(core()->ext.fb_step == (uint32_t) twin->svga.rowoffset << 3, "%s: pitch %u, the old code %u", what, core()->ext.fb_step, (uint32_t) twin->svga.rowoffset << 3);
            picture(bpp, 0, (uint32_t) (off * 16 * b), t->hd * 8, t->vd, 3, what);
            BOTH(athena_mode(t, bpp, 64, 0x12346));
            run_frames(2);
            CHECK(core()->ext.fb_start == (uint32_t) twin->svga.memaddr_latch << 2, "%s: start %x, the old code %x", what, core()->ext.fb_start, (uint32_t) twin->svga.memaddr_latch << 2);
            picture(bpp, 0x12346u * 8 * b, (uint32_t) (1024 * b), t->hd * 8, t->vd, 5, "panned");
        }
    /* Panning without a mode set, each of the registers. */
    athena_mode(&m640, 16, 40, 0);
    crtc(0x0d, 0x10);
    run_frames(2);
    picture(16, 0x10 * 16, 1280, 640, 480, 5, "CRTC0D");
    crtc(0x0c, 0x02);
    run_frames(2);
    picture(16, 0x210 * 16, 1280, 640, 480, 5, "CRTC0C");
    aux(0x0a, 0x11);
    run_frames(2);
    picture(16, 0x10210 * 16, 1280, 640, 480, 5, "auxiliary 0Ah");
    crtc(0x13, 64);
    run_frames(2);
    picture(16, 0x10210 * 16, 2048, 640, 480, 5, "CRTC13");
}

static void
test_athena_shape(void)
{
    int bad;

    /* The vertical zoom and the double scan. */
    for (int z = 1; z <= 4; z++)
        for (int d = 0; d < 2; d++) {
            athena_mode(&m640, 8, 40, 0);
            crtc(0x09, 0x40 | (d << 7) | (z - 1));
            run_frames(2);
            bad = 0;
            for (int y = 0; y < 480; y++)
                if ((pixel(77, y) != want_at(8, (uint32_t) (y / (z << d)) * 640 + 77)) && !bad++)
                    CHECK(0, "zoom %d, double scan %d: line %d", z, d, y);
            checks++;
        }
    /* The line compare: the lines after it from address 0. */
    athena_mode(&m640, 16, 40, 0x1000);
    crtc(0x18, 200);
    crtc(0x07, crtc_in(0x07) & ~0x10);
    crtc(0x09, 0x00);
    run_frames(2);
    bad = 0;
    for (int y = 0; y < 480; y++) {
        const uint32_t a = (y <= 200) ? (0x1000 * 16 + (uint32_t) y * 1280) : ((uint32_t) (y - 201) * 1280);

        if ((pixel(33, y) != want_at(16, a + 66)) && !bad++)
            CHECK(0, "line compare 200: line %d", y);
    }
    checks++;
    /* Interlaced: the vertical registers count a field. */
    BOTH(athena_mode(&m640, 8, 40, 0));
    BOTH(aw(0x1e5c, 0x08, 4));
    run_frames(4);
    CHECK(twin->svga.interlace && core()->ext.ilace, "CRTC_CTRL 4:3 = 01b: interlaced");
    CHECK(core()->act_h == 960, "interlaced: %d lines", core()->act_h);
    picture(8, 0, 640, 640, 960, 7, "interlaced");
    aw(0x1e5c, 0, 4);
}

static void
test_athena_cursor(void)
{
    int bad  = 0;
    int seen = 0;

    athena_mode(&m640, 16, 40, 0);
    if (has_3020()) {
        for (int i = 0; i < 6; i++)
            tvp20(0x23 + i, 20 + i * 37);
        tvp20(0x08, 0);
        tvp20(0x09, 0);
        dac(6, 0x0a);
        for (int i = 0; i < 1024; i++)
            dac(7, (i * 73) >> 2);
        tvp20(0x04, 0);
        tvp20(0x05, 0);
        tvp20(0x00, 200);
        tvp20(0x01, 0);
        tvp20(0x02, 100);
        tvp20(0x03, 0);
        tvp20(0x06, 0x40);
    } else {
        dac(4, 1);
        for (int i = 0; i < 9; i++)
            dac(5, 5 + i * 6);
        if (has_3026())
            tvp26(0x06, 0x02);
        else {
            dac(6, 0x80);
            dac(0, 1);
            dac(10, 0x04); /* 64x64 */
        }
        dac(0, 0);
        for (int i = 0; i < 1024; i++)
            dac(11, (i * 73) >> 2);
        dac(12, (200 + 64) & 0xff);
        dac(13, (200 + 64) >> 8);
        dac(14, 100 + 64);
        dac(15, 0);
        if (!has_3026())
            dac(9, 0x22); /* the pixel port, the PM/Windows cursor */
    }
    run_frames(2);
    for (int y = 0; y < 64; y++) {
        uint32_t line[64];

        for (int x = 0; x < 64; x++)
            line[x] = want_at(16, (uint32_t) ((y + 100) * 1280 + (x + 200) * 2));
        if (has_3020())
            tvp3020_cursor_line(sv, y, 0, line, 64);
        else if (has_3026())
            tvp3026_cursor_line(sv, y, 0, line, 64);
        else
            bt48x_cursor_line(sv, y, 0, line, 64);
        for (int x = 0; x < 64; x++) {
            if ((pixel(x + 200, y + 100) != (line[x] & 0xffffff)) && !bad++)
                CHECK(0, "cursor: %d,%d %06x not %06x", x, y, pixel(x + 200, y + 100), line[x] & 0xffffff);
            seen += (line[x] & 0xffffff) != want_at(16, (uint32_t) ((y + 100) * 1280 + (x + 200) * 2));
        }
    }
    checks++;
    CHECK(seen > 1000, "cursor: %d of its pixels change the picture", seen);
    CHECK((pixel(199, 100) == want_at(16, 100 * 1280 + 199 * 2)) && (pixel(264, 100) == want_at(16, 100 * 1280 + 264 * 2)), "cursor: past its sides");
    if (has_3020())
        tvp20(0x06, 0);
    else if (has_3026())
        tvp26(0x06, 0);
    else {
        dac(9, 0x20);
        dac(0, 1);
        dac(10, 0);
        dac(6, 0);
    }
    run_frames(2);
    picture(16, 0, 1280, 640, 480, 1, "cursor off");
}

/* The TVP3026's palette as gamma ramps: the fields index it from their top. */
static void
test_athena_gamma(void)
{
    int bad = 0;

    if (!has_3026())
        return;
    athena_mode(&m640, 16, 40, 0);
    tvp26(0x18, 0x45);
    tvp26(0x1e, 0x04);
    CHECK(sv->lut_map, "no gamma");
    run_frames(2);
    for (int y = 0; y < 480; y += 7)
        for (int x = 0; x < 640; x += 3) {
            const uint32_t w = sv->vram[y * 1280 + x * 2] | (sv->vram[y * 1280 + x * 2 + 1] << 8);
            const uint32_t e = (pal((w >> 11) << 3) & 0xff0000) | (pal(((w >> 5) & 63) << 2) & 0xff00) | (pal((w & 31) << 3) & 0xff);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "gamma: %d,%d %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;
}

/* What the CPU and the engine write is shown, though the core never sees it go by. */
static void
test_athena_window(void)
{
    athena_mode(&m640, 8, 40, 0);
    run_frames(4);
    aw(0x1e00, 0, 4);
    aw(100, 0x12, 1);
    aw(102, 0x3456, 2);
    aw(104, 0x789abcde, 4);
    run_frames(1);
    CHECK((sv->vram[100] == 0x12) && (sv->vram[103] == 0x34) && (sv->vram[107] == 0x78), "the VRAM window writes");
    CHECK((pixel(100, 0) == pal(0x12)) && (pixel(103, 0) == pal(0x34)) && (pixel(107, 0) == pal(0x78)), "the VRAM window's writes show");
    run_frames(4);
    sv->vram[640 * 300 + 9] ^= 0x55;
    sv->changedvram[(640 * 300 + 9) >> 12] = 2;
    run_frames(1);
    picture(8, 0, 640, 640, 480, 3, "an engine write shows");
    CHECK((ar(104, 4) == 0x789abcde) && (ar(102, 2) == 0x3456) && (ar(100, 1) == 0x12), "the VRAM window reads");
    /* STATUS follows the retrace. */
    run_to_line(100);
    CHECK(!(ar(0x1e14, 4) & ATHENA_STATUS_VSYNCSTS), "VSYNCSTS at line 100");
    run_to_line(490);
    CHECK(ar(0x1e14, 4) & ATHENA_STATUS_VSYNCSTS, "VSYNCSTS in the retrace");
}

/* The VGA's ports answer only while the VGA is on (the Windows VxDs' test: the sequencer index at
   3C4h); the window's copy always does. */
static int
seq_answers(void)
{
    uint8_t old;
    uint8_t now;

    if (!seq_in)
        return 0;
    old = seq_in(0x3c4, seq_priv);
    seq_out(0x3c4, old ^ 7, seq_priv);
    now = seq_in(0x3c4, seq_priv);
    seq_out(0x3c4, old, seq_priv);
    return now == (uint8_t) (old ^ 7);
}

static void
test_athena_ports(void)
{
    athena_vga(1);
    CHECK(seq_answers(), "3C4h answers with the VGA on");
    athena_vga(0);
    CHECK(!seq_answers(), "3C4h does not answer with the VGA off");
    aw(0x1fc4, 2, 1);
    CHECK((ar(0x1fc4, 1) & 7) == 2, "the window's 3C4h with the VGA off");
    athena_vga(1);
    CHECK(seq_answers(), "3C4h answers with the VGA back on");
}

#ifndef MGA_TEST_IMPRESSION
/* One pass of the FIFO thread: its own wait for work (-1) ends the loop. */
static void
run_fifo(int timeout)
{
    if (timeout == 1) {
        v->thread_run = 1;
        mach64_fifo_thread(v);
    } else
        v->thread_run = 0;
}

/* NT 4.0's vMgaGet8bppSliceFromScreen() with one double word to read: STATUS must not say busy. */
static void
test_athena_idump(void)
{
    const uint32_t at = 700 * 640 + 33;

    athena_mode(&m640, 8, 40, 0);
    fifo_pump      = run_fifo;
    sv->vram[at]   = 0x5a;
    aw(REG_SGN, 0, 4);
    aw(REG_SHIFT, 0, 4);
    aw(REG_FXLEFT, 0, 4);
    aw(REG_AR5, 640, 4);
    aw(REG_LEN, 1, 4);
    aw(REG_DWGCTL, 0x040c000a, 4);
    aw(REG_FXRIGHT, 0, 4);
    aw(REG_AR3, at, 4);
    aw(REG_AR0, at, 4);
    aw(0x1e54, 0x0c, 1);
    aw(0x1e54, 0x0d, 1);
    aw(REG_LEN | 0x100, 1, 4);
    CHECK(!(ar(0x1e14, 4) & STATUS_DWGENGSTS), "a one-dword IDUMP leaves the engine idle");
    CHECK((ar(0, 4) & 0xff) == 0x5a, "the IDUMP's pixel");
    CHECK(!(ar(0x1e14, 4) & STATUS_DWGENGSTS), "idle after the IDUMP");
    aw(0x1e54, 0, 1);
    fifo_pump = NULL;
}
#endif

/* 3C7h reads the VGA's DAC state; the RAMDAC's address register stays in its window at 3C00h. */
static void
test_athena_dac_state(void)
{
    for (int idx = 0; idx < 256; idx += 85) { /* even and odd */
        BOTH(out(0x3c8, idx));
        CHECK(in(0x3c7) == 0, "3C7h is %02x after the write index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == idx, "3C8h is %02x after the write index %02x", in(0x3c8), idx);
        BOTH(out(0x3c7, idx));
        CHECK(in(0x3c7) == 3, "3C7h is %02x after the read index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == ((idx + 1) & 0xff), "3C8h is %02x after the read index %02x", in(0x3c8), idx);
        if (!has_3020()) {
            CHECK(ar(0x3c0c, 1) == ((idx + 1) & 0xff), "RS 0011 is %02x after the read index %02x", ar(0x3c0c, 1), idx);
        }
    }
}

static void
test_athena_regs(void)
{
    static const uint8_t patterns[4] = { 0x00, 0xff, 0x55, 0xaa };

    for (int i = 0; i < 16; i++)
        for (int p = 0; p < 4; p++) {
            uint8_t a, b;

            if ((i == 1) || (i == 9) || (i == 10) || (i == 13))
                continue; /* (they move the picture: below) */
            use(twin);
            aux(i, patterns[p]);
            b = aux_in(i);
            use(card0);
            aux(i, patterns[p]);
            a = aux_in(i);
            CHECK(a == b, "auxiliary %02X reads %02x, the old code %02x", i, a, b);
        }
    BOTH(aux(4, 0));
    /* The CRTC at 3Bxh or 3Dxh by Misc Output bit 0, and in the window. */
    out(0x3c2, 0x23);
    crtc(0x0f, 0x5a);
    CHECK((crtc_in(0x0f) == 0x5a) && (ar(0x1fd5, 1) == 0x5a), "colour: CRTC0F");
    out(0x3b4, 0x0f);
    CHECK(in(0x3b5) == 0xff, "colour: 3B5h reads %02x", in(0x3b5));
    out(0x3c2, 0x22);
    out(0x3b4, 0x0f);
    CHECK((in(0x3b5) == 0x5a) && (ar(0x1fb5, 1) == 0x5a), "mono: CRTC0F %02x", in(0x3b5));
    CHECK(in(0x3d5) == 0xff, "mono: 3D5h reads %02x", in(0x3d5));
    out(0x3de, 4);
    out(0x3df, 0x77);
    CHECK(in(0x3df) == 0x77, "mono: the auxiliary registers");
    out(0x3c2, 0x23);
    aux(4, 0);
    /* The palette reads back through the RAMDAC. */
    load_pal();
    out(0x3c7, 7);
    for (int i = 0; i < 6; i++) {
        const uint8_t e = pal_rgb[7 + i / 3][i % 3];
        const uint8_t g = in(0x3c9);

        CHECK(g == e, "palette byte %d reads %02x not %02x", i, g, e);
    }
}

/* Mode 13h, 256 colours at a pixel a dot (HR256) and the interlaced VGA, through the CPU's window. */
static void
athena_mode13(void)
{
    static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0, 0x41, 0, 0, 0, 0, 0, 0, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };

    athena_vga(1);
    athena_depth(8);
    if (has_3026())
        tvp26(0x19, 0x98);
    else if (!has_3020())
        dac(9, 0);
    else
        tvp20(0x19, 0x98);
    out(0x3c2, 0x63);
    aux(1, 0);
    aux(9, 0);
    aux(0x0a, 0);
    aux(0x0d, 0);
    crtc(0x11, 0);
    for (int i = 0; i < 25; i++)
        crtc(i, cr[i]);
    seq(1, 1);
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    attr(0x10, 0x41);
    attr(0x13, 0);
}

static uint8_t
pat(uint32_t n)
{
    return (uint8_t) (n * 7 + (n >> 8) * 3 + (n >> 16) * 41);
}

static void
window_fill(uint32_t size)
{
    for (uint32_t n = 0; n < size; n++) {
        if (!(n & 0xffff))
            aux(9, n >> 16);
        wr(0xa0000 + (n & 0xffff), pat(n), 1);
    }
    for (uint32_t n = 0; n < size; n += 4999) {
        aux(9, n >> 16);
        CHECK(rd(0xa0000 + (n & 0xffff), 1) == pat(n), "the window reads %05x back", n);
    }
    aux(9, 0);
}

static void
test_athena_vga(void)
{
    int bad;

    for (int e = 0; e < 2; e++) {
        BOTH(athena_mode13());
        BOTH(aux(1, e)); /* extended page enable */
        window_fill(64000);
        run_frames(2);
        CHECK((core()->act_w == 640) && (core()->act_h == 400), "mode 13h: %dx%d", core()->act_w, core()->act_h);
        CHECK(core()->vtotal == twin->svga.vtotal, "mode 13h: %d lines, the old code %d", core()->vtotal, twin->svga.vtotal);
        bad = 0;
        for (int y = 0; y < 400; y++)
            for (int x = 0; x < 640; x++)
                if ((pixel(x, y) != pal(pat((uint32_t) ((y >> 1) * 320 + (x >> 1))))) && !bad++)
                    CHECK(0, "mode 13h, auxiliary 01h = %d: %d,%d", e, x, y);
        checks++;
    }
    /* Page 1 through the start address: 64 KB on is 16384 doublewords. */
    aux(0x0a, 0x10);
    window_fill(0x30000);
    crtc(0x0c, 0x40);
    run_frames(2);
    CHECK(pixel(20, 10) == pal(pat(0x10000 + 5 * 320 + 10)), "mode 13h: the second page");
    crtc(0x0c, 0x00);
    aux(0x0a, 0x11);
    run_frames(2);
    CHECK(pixel(0, 0) != pal(pat(0)), "mode 13h: start address bit 16");
    /* HR256, 640x400. */
    BOTH(athena_mode13());
    BOTH(aux(1, 0x09));
    BOTH(aux(0x0a, 0x10));
    BOTH(crtc(0x13, 0x28)); /* the counter counts 8 pixels: what MGAVESA.COM sets for 640 */
    BOTH(crtc(0x09, 0x40));
    window_fill(640 * 400);
    run_frames(2);
    CHECK((core()->act_w == 640) && (core()->act_h == 400), "HR256: %dx%d", core()->act_w, core()->act_h);
    CHECK((twin->svga.hdisp == 640) && (twin->svga.dispend == 400), "HR256: the old code %dx%d", twin->svga.hdisp, twin->svga.dispend);
    bad = 0;
    for (int y = 0; y < 400; y++)
        for (int x = 0; x < 640; x++)
            if ((pixel(x, y) != pal(pat((uint32_t) (y * 640 + x)))) && !bad++)
                CHECK(0, "HR256: %d,%d %06x not %06x", x, y, pixel(x, y), pal(pat((uint32_t) (y * 640 + x))));
    checks++;
    /* Blanking starts with the last character, as MGAVESA.COM's 105h has it: that one stays shown. */
    crtc(0x11, 0x0e); /* CR00-CR07 unlocked */
    crtc(0x02, 0x4f);
    run_frames(2);
    CHECK((core()->act_w == 640) && (pixel(639, 9) == pal(pat(9 * 640 + 639))), "HR256, CR02 = CR01: %d wide", core()->act_w);
    crtc(0x02, 0x50);
    /* Interlaced: 200 lines a field, the offset register holding two of the picture's. */
    crtc(0x11, 0x0e);
    crtc(0x06, 0xde);
    crtc(0x07, 0x10);
    crtc(0x09, 0x40);
    crtc(0x10, 0xd0);
    crtc(0x12, 0xc7);
    crtc(0x15, 0xc8);
    crtc(0x16, 0xd8);
    aux(0x0d, 0x44);
    crtc(0x13, 0x50); /* after the interlace bit: it counts all the same */
    run_frames(4);
    CHECK(core()->act_h == 400, "interlaced HR256: %d lines", core()->act_h);
    bad = 0;
    for (int y = 0; y < 400; y++)
        for (int x = 0; x < 640; x += 3)
            if ((pixel(x, y) != pal(pat((uint32_t) (y * 640 + x)))) && !bad++)
                CHECK(0, "interlaced HR256: %d,%d %06x not %06x", x, y, pixel(x, y), pal(pat((uint32_t) (y * 640 + x))));
    checks++;
    aux(0x0d, 0);
    /* The start address counts 8 pixels too: line 3, pixel 16. */
    crtc(0x13, 0x28);
    crtc(0x0d, 3 * 80 + 2);
    run_frames(2);
    CHECK(pixel(5, 0) == pal(pat(3 * 640 + 16 + 5)), "HR256: start address 242 shows %06x not %06x", pixel(5, 0), pal(pat(3 * 640 + 21)));
    crtc(0x0d, 0);
    /* 16 colours: the page is bits 3:2 with 18-bit addressing, as MGAVESA.COM's 104h has it, else none. */
    aux(1, 0x01);
    seq(4, 0x06);
    gdc(5, 0x00);
    for (int hi = 1; hi >= 0; hi--) {
        aux(0x0a, hi ? 0x10 : 0x00);
        aux(9, 0x00);
        wr(0xa0000 + 0x1234, 0x5a, 1);
        aux(9, 0x04);
        wr(0xa0000 + 0x1234, 0xa5, 1);
        CHECK(rd(0xa0000 + 0x1234, 1) == 0xa5, "16 colours, page 1: %02x", rd(0xa0000 + 0x1234, 1));
        aux(9, 0x03);
        CHECK(rd(0xa0000 + 0x1234, 1) == (hi ? 0x5a : 0xa5), "16 colours, page bits 1:0 (18-bit %d): %02x", hi, rd(0xa0000 + 0x1234, 1));
    }
    aux(9, 0);
    aux(1, 0);
}

/* The CPU's ways to the memory, on either core. */
static void
test_athena_memory(void)
{
    if (has_vga()) {
        athena_vga(1);
        aux(1, 0x09);
        aux(0x0a, 0x10);
        window_fill(0x100000);
        aux(1, 0);
    }
    athena_vga(0);
    for (uint32_t pg = 0; pg < (sv->vram_max >> 20); pg++) {
        aw(0x1e00, pg << 20, 4);
        aw(0x40, 0x01020304 + pg, 4);
    }
    for (uint32_t pg = 0; pg < (sv->vram_max >> 20); pg++) {
        aw(0x1e00, pg << 20, 4);
        CHECK(ar(0x40, 4) == 0x01020304 + pg, "VRAMPAGE %u MB", pg);
    }
    aw(0x1e00, 0, 4);
}

/* 16 colours in planes, as the DACs' 4 bpp settings show the serial port's words. */
static void
test_athena_4bpp(void)
{
#ifndef MGA_TEST_IMPRESSION
    int bad = 0;

    BOTH(athena_mode(&m640, 8, 40, 0x100));
    if (has_3020())
        BOTH(tvp20(0x18, 0x80); tvp20(0x19, 0x14));
    else
        BOTH(dac(8, 0x60));
    run_frames(2);
    CHECK((card0->svga.bpp == 4) && (twin->svga.bpp == 4), "4 bpp: %d, the old code %d", card0->svga.bpp, twin->svga.bpp);
    CHECK(core()->ext.fb_start == (uint32_t) twin->svga.memaddr_latch << 2, "4 bpp: start %x, the old code %x", core()->ext.fb_start, (uint32_t) twin->svga.memaddr_latch << 2);
    for (int y = 0; y < 480; y += 7)
        for (int x = 0; x < 640; x++) {
            const uint8_t *m = &sv->vram[0x100 * 8 + y * 640 + (x >> 3) * 4];
            int            i = 0;

            for (int p = 0; p < 4; p++)
                i |= ((m[p] >> (7 - (x & 7))) & 1) << p;
            if ((pixel(x, y) != pal(i)) && !bad++)
                CHECK(0, "4 bpp: %d,%d %06x not %06x", x, y, pixel(x, y), pal(i));
        }
    checks++;
#endif
}

/* 8 bits a colour, and back. */
static void
test_athena_dac8(void)
{
    athena_mode(&m640, 8, 40, 0);
    for (int on = 1; on >= 0; on--) {
        if (has_3020()) {
            tvp20(0x2a, on);
            tvp20(0x2b, on);
        } else if (has_3026())
            tvp26(0x1e, 0x04 | (on << 3));
        else
            dac(6, on << 1);
        CHECK(sv->ramdac_type == (on ? RAMDAC_8BIT : RAMDAC_6BIT), "%s bits a colour", on ? "8" : "6");
        run_frames(1);
        picture(8, 0, 640, 640, 480, 7, on ? "8 bits a colour" : "6 bits a colour again");
        load_pal();
        run_frames(1);
        picture(8, 0, 640, 640, 480, 7, on ? "8 bits a colour, loaded" : "6 bits a colour, loaded");
    }
}

/* A register written in the middle of a line: the dots before it are drawn already. */
static void
test_athena_midline(void)
{
    vgacore_t *c = core();

    for (int k = 0; k < 2; k++) {
        const uint32_t a = 200 * 640;

        athena_mode(&m640, 8, 40, 0);
        run_frames(2);
        run_to_line(200);
        tsc = (uint64_t) ((c->line_start_full + (uint128_t) (line_ticks() / 2.0)) >> 32);
        if (k == 0)
            out(0x3c6, 0x0f);
        else
            for (int i = 0; i < 256; i++) {
                out(0x3c8, i);
                out(0x3c9, 0x3f);
                out(0x3c9, 0);
                out(0x3c9, 0);
            }
        run_lines(4);
        for (int x = 300; x < 308; x++)
            CHECK(pixel(x, 200) == pal(sv->vram[a + x]), "mid-line write %d: the dot %d before it", k, x);
        for (int x = 560; x < 568; x++)
            CHECK(pixel(x, 200) == (k ? 0xff0000 : pal(sv->vram[a + x] & 0x0f)), "mid-line write %d: the dot %d after it", k, x);
        load_pal();
    }
}

/* The TVP3026's colour key over 32 bpp. */
static void
test_athena_key(void)
{
    uint32_t want[640];
    int      seen = 0;
    int      bad  = 0;

    if (!has_3026())
        return;
    athena_mode(&m640, 32, 40, 0x40);
    tvp26(0x32, 0x00);
    tvp26(0x33, 0x7f);
    tvp26(0x38, 0x12);
    run_frames(2);
    for (int y = 0; y < 480; y += 9) {
        tvp3026_color_key_px(sv, 0x40 * 32 + y * 2560, want, 640);
        for (int x = 0; x < 640; x++) {
            if ((pixel(x, y) != (want[x] & 0xffffff)) && !bad++)
                CHECK(0, "colour key: %d,%d %06x not %06x", x, y, pixel(x, y), want[x] & 0xffffff);
            seen += (want[x] & 0xffffff) != want_at(32, 0x40 * 32 + y * 2560 + x * 4);
        }
    }
    checks++;
    CHECK(seen > 1000, "colour key: %d keyed pixels", seen);
    tvp26(0x38, 0x00);
}

/* The other clocks of Misc Output, and one programmed. */
static void
icd_bit(int d)
{
    out(0x3c2, 0x23 | (d << 3));
    out(0x3c2, 0x27 | (d << 3));
}

static void
test_athena_clock(void)
{
    double hz;

    athena_mode(&m640, 8, 40, 0);
    out(0x3c2, 0x27);
    run_frames(1);
    CHECK(fabs(line_ticks() / book_line(800, 28322000.0) - 1.0) < 0.002, "28.322 MHz: a dot clock of %.0f Hz", core()->dot_clock);
    if (has_3026()) {
        tvp26(0x2c, 0);
        tvp26(0x2d, 0xc0 | 51);
        tvp26(0x2d, 30);
        tvp26(0x2d, 0xb0 | 3);
        out(0x3c2, 0x2b);
        hz = 14318184.0 * 8.0 * 35.0 / 14.0 / 8.0;
    } else {
        const uint32_t word = (64 << 11) | (1 << 8) | (22 << 1); /* register 0: P 67, M 2, Q 24 */

        for (int i = 0; i < 6; i++)
            icd_bit(1);
        icd_bit(0);
        for (int i = 0; i < 26; i++)
            icd_bit((word >> i) & 1);
        out(0x3c2, 0x23);
        hz = 14318184.0 * 2.0 * 67.0 / (24.0 * 2.0);
    }
    run_frames(1);
    CHECK(fabs(line_ticks() / book_line(800, hz) - 1.0) < 0.002, "a programmed clock: %.0f Hz, not %.0f", core()->dot_clock, hz);
    out(0x3c2, 0x23);
}

/* The VGA's window follows GR06 and Misc Output bit 1, not in Power Graphic mode; the extensions. */
static void
test_athena_mapping(void)
{
    athena_mode13();
    CHECK(find(0xa0000) && !find(0xb8000), "GR06 = 05h: A0000h");
    gdc(6, 0x0f);
    CHECK(find(0xb8000) && !find(0xa0000), "GR06 = 0Fh: B8000h");
    gdc(6, 0x05);
    out(0x3c2, 0x21);
    out(0x3c2, 0x23);
    CHECK(find(0xa0000) != NULL, "A0000h again");
    /* Without CRTC extended addressing there are 256 KB. */
    aux(9, 0);
    wr(0xa0123, 0x5a, 1);
    aux(9, 4);
    CHECK(rd(0xa0123, 1) == 0x5a, "bank 4 is bank 0 without auxiliary 0Ah bit 4");
    aux(0x0a, 0x1e);
    CHECK(core()->ext.cursor_hi == 0x30000, "auxiliary 0Ah 3:2: %x", core()->ext.cursor_hi);
    wr(0xa0123, 0xa5, 1);
    aux(9, 0);
    CHECK(rd(0xa0123, 1) == 0x5a, "bank 4 is its own with it");
    /* Extended page enable: address bits 16 and 17 in the place of 0 and 1. */
    aux(1, 1);
    aux(9, 2);
    wr(0xa4567, 0x77, 1);
    CHECK(sv->vram[(0x4566 & ~3) * 4 + 2 * 4 + 3] == 0x77, "extended page: where bank 2's byte goes");
    aux(9, 0);
    aux(1, 0);
    aux(0x0a, 0);
    /* What the engine writes in a VGA mode shows. */
    run_frames(4);
    CHECK(!sv->changedvram[0], "the change marks run out");
    sv->vram[0] ^= 0x3f;
    sv->changedvram[0] = 2;
    run_frames(2);
    CHECK(pixel(0, 0) == pal(sv->vram[0]), "an engine write in mode 13h");
    athena_vga(0);
    out(0x3c2, 0x21);
    out(0x3c2, 0x23);
    CHECK(!find(0xa0000), "no VGA window in Power Graphic mode");
#ifndef MGA_TEST_IMPRESSION
    in(0x3da);
    out(0x3c0, 0x35);
    CHECK(in(0x3c1) == 0x00, "attribute index 15h reads 0");
    in(0x3da);
    out(0x3c0, 0x20);
#endif
}

static void
test_athena(const card_t *d)
{
    card = d;
    make_bitmap();
    memory_mb  = 4;
    n_mappings = 0;
    twin       = legacy ? NULL : make_athena(d, 1);
    card0      = make_athena(d, legacy);
    use(card0);
    CHECK(card0->core == !legacy, "which core");
    test_athena_memory();
    if (has_vga()) {
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_athena_dac_state();
    }
    if (!legacy) {
        fill_vram();
        test_athena_modes();
        test_athena_shape();
        test_athena_cursor();
        test_athena_gamma();
        test_athena_4bpp();
        test_athena_dac8();
        test_athena_midline();
        test_athena_key();
        test_athena_window();
#ifndef MGA_TEST_IMPRESSION
        test_athena_idump();
#endif
        test_athena_regs();
        if (has_vga()) {
            test_athena_ports();
            test_athena_vga();
            test_athena_mapping();
        }
        fill_vram();
        athena_mode(&m640, 8, 40, 0);
        run_frames(2);
        picture(8, 0, 640, 640, 480, 3, "Power Graphic mode after the VGA's");
        test_athena_clock();
    }
    mystique_close(card0);
    if (twin)
        mystique_close(twin);
    twin      = NULL;
    memory_mb = 8;
}

#ifndef MGA_TEST_IMPRESSION
#define TOL 3.01 /* (each term is cut to a whole number) */
/* The YUV formats' colours, worked out in floating point from BT.601: studio (Y 16-235, Cb and Cr around 128) or full
   range (Y 0-255, U and V signed). */
static const uint8_t yuv_in[][3] = {
    { 16, 128, 128 }, { 235, 128, 128 }, { 0, 128, 128 }, { 255, 128, 128 }, /* black, white, and past both */
    { 81, 90, 240 }, { 145, 54, 34 }, { 41, 240, 110 },                      /* red, green, blue */
    { 100, 128, 168 }, { 100, 168, 128 }, { 180, 100, 90 },
};

static int
yuv_near(uint32_t got, int y, int u, int v, int studio)
{
    const double l  = studio ? ((y - 16) * 1.16438) : y;
    const double cb = studio ? (u - 128) : (int8_t) u;
    const double cr = studio ? (v - 128) : (int8_t) v;
    const double e[3] = { l + cr * (studio ? 1.59603 : 1.402),
                          l - cb * (studio ? 0.39176 : 0.34414) - cr * (studio ? 0.81297 : 0.71414),
                          l + cb * (studio ? 2.01723 : 1.772) };

    for (int i = 0; i < 3; i++) {
        const double w = (e[i] < 0.0) ? 0.0 : ((e[i] > 255.0) ? 255.0 : e[i]);
        const double d = (double) ((got >> (16 - i * 8)) & 0xff) - w;

        if ((d > TOL) || (d < -TOL))
            return 0;
    }
    return 1;
}
#define YUV_COLOURS (sizeof(yuv_in) / sizeof(yuv_in[0]))

/* The engine's YUV sources (BLTMOD BUYUV: Y0 U Y1 V) at 32 bpp, by each ILOAD that takes them. */
static void
test_yuv(void)
{
    static void (*const op[4])(mystique_t *, uint32_t, int) = { blit_iload_iload, blit_iload_iload_scale, blit_iload_iload_high, NULL };
    const __typeof__(v->dwgreg) dwg = v->dwgreg;
    const uint32_t              maccess = v->maccess_running;

    for (int k = 0; k < 4; k++)
        for (unsigned i = 0; i < YUV_COLOURS; i++) {
            const uint32_t src = yuv_in[i][0] | (yuv_in[i][1] << 8) | (yuv_in[i][0] << 16) | ((uint32_t) yuv_in[i][2] << 24);
            const uint32_t *px = (const uint32_t *) sv->vram;

            memset(sv->vram, 0, 64);
            v->dwgreg.dwgctrl_running = DWGCTRL_BLTMOD_BUYUV | DWGCTRL_ATYPE_RPL | (0xc << 16); /* replace, source copy */
            v->maccess_running        = MACCESS_PWIDTH_32;
            v->dwgreg.plnwt           = 0xffffffff;
            v->dwgreg.xdst = v->dwgreg.fxleft = v->dwgreg.cxleft = 0;
            v->dwgreg.fxright = v->dwgreg.cxright = 64;
            v->dwgreg.ydst_lin = v->dwgreg.ytop = 0;
            v->dwgreg.ybot             = 0xffffff;
            v->dwgreg.length_cur       = 2;
            v->dwgreg.iload_rem_count  = 0;
            v->dwgreg.iload_rem_data   = 0;
            v->dwgreg.filter_have_prev = 0;
            v->dwgreg.ar[2]            = 64;
            v->dwgreg.ar[6]            = 0;
            v->busy                    = 1;
            for (int n = 0; n < 4; n++) {
                if (op[k])
                    op[k](v, src, 32);
                else
                    blit_iload_iload_filter(v, src);
            }
            CHECK(yuv_near(px[3] & 0xffffff, yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], 1), "ILOAD %d, Y %d U %d V %d: %06x", k,
                  yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], px[3]);
        }
    v->dwgreg          = dwg;
    v->maccess_running = maccess;
    v->busy            = 0;
}
#endif

#ifndef MGA_TEST_IMPRESSION
/* ---- the G200's triangles (vid_mga_g200_3d.c) ---- */

#define W3D 64 /* the surface's pixels a row, and its rows */
#define Z3D 0x40000u
#define T3D 0x60000u

static void
r3d(uint32_t reg, uint32_t val)
{
    mystique_accel_ctrl_write_l(reg, val, card0);
}

static uint32_t
fl(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

/* 32 bits a pixel, 16-bit Z, no Z test, no texture, the long programs' registers */
static void
setup_3d(void)
{
    memset(sv->vram, 0, 0x80000);
    r3d(REG_MACCESS, 0x00000002);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_TRAP | DWGCTRL_ATYPE_I | (0xc << 16));
    r3d(REG_PITCH, W3D);
    r3d(REG_YDSTORG, 0);
    r3d(REG_DSTORG, 0);
    r3d(REG_ZORG, Z3D);
    r3d(REG_CXBNDRY, (W3D - 1) << 16);
    r3d(REG_YTOP, 0);
    r3d(REG_YBOT, W3D * (W3D - 1));
    r3d(REG_PLNWT, 0xffffffff);
    r3d(REG_FCOL, 0);
    r3d(REG_ALPHACTRL, 0x01000101);
    r3d(REG_TEXCTL2, 0);
    r3d(REG_TEXTRANS, 0x0000ffff);
    r3d(REG_TEXTRANSHIGH, 0x0000ffff);
    r3d(REG_TEXFILTER, 0x02000000);
    r3d(REG_WVRTXSZ, 7);
    r3d(REG_WFLAG, 0);
    r3d(0x2d00 + 24 * 4, 0x1c);
    r3d(0x2d00 + 34 * 4, 0x1c);
    r3d(0x2d00 + 42 * 4, 0xffff);
    r3d(0x2d00 + 60 * 4, 0xffff);
    r3d(REG_WIADDR, 3);
}

static uint32_t
px3d(int x, int y)
{
    uint32_t p;

    memcpy(&p, &sv->vram[(y * W3D + x) * 4], 4);
    return p;
}

static void
vtx(uint32_t *d, float x, float y, float z, uint32_t color, float u, float vv)
{
    d[0] = fl(x);
    d[1] = fl(y);
    d[2] = fl(z);
    d[3] = fl(1.0f);
    d[4] = color;
    d[5] = 0xff000000;
    d[6] = fl(u);
    d[7] = fl(vv);
}

/* A rectangle of one colour a corner's row, as two triangles (48 dwords), clockwise. */
static void
quad(uint32_t *d, float x0, float y0, float x1, float y1, float z, uint32_t top, uint32_t bottom)
{
    vtx(d, x0, y0, z, top, 0, 0);
    vtx(d + 8, x1, y0, z, top, 1, 0);
    vtx(d + 16, x1, y1, z, bottom, 1, 1);
    vtx(d + 24, x0, y0, z, top, 0, 0);
    vtx(d + 32, x1, y1, z, bottom, 1, 1);
    vtx(d + 40, x0, y1, z, bottom, 0, 1);
}

static void
draw3d(const uint32_t *d, int dwords)
{
    mystique_g200_warp_vertices(card0, d, dwords);
}

/* How many pixels differ from: <in> in [x0, x1) x [y0, y1), <out> elsewhere. */
static int
wrong(int x0, int y0, int x1, int y1, uint32_t in_c, uint32_t out_c)
{
    int n = 0;

    for (int y = 0; y < W3D; y++) {
        for (int x = 0; x < W3D; x++)
            n += (px3d(x, y) & 0xffffff) != (((x >= x0) && (x < x1) && (y >= y0) && (y < y1)) ? in_c : out_c);
    }
    return n;
}

/* Without the alpha a 32-bit pixel holds */
static uint32_t
rgb3d(int x, int y)
{
    return px3d(x, y) & 0xffffff;
}

/* The pixels that are not black */
static int
lit(void)
{
    int n = 0;

    for (int y = 0; y < W3D; y++) {
        for (int x = 0; x < W3D; x++)
            n += !!(px3d(x, y) & 0xffffff);
    }
    return n;
}

/* Commands submitted and not completed: STATUS says busy while there are any. */
static int
open_blits(void)
{
    return card0->blitter_submit_refcount + card0->blitter_submit_dma_refcount - card0->blitter_complete_refcount;
}

/* A shaded line by register: red 16 a major step and 48 on a diagonal, from 32 */
static void
shaded_line(uint32_t op, uint32_t atype)
{
    r3d(REG_DWGCTL, op | atype | (0xc << 16));
    r3d(REG_DR0, 0);
    r3d(REG_DR2, 0);
    r3d(REG_DR3, 0);
    r3d(REG_DR4, 32 << 15);
    r3d(REG_DR6, 16 << 15);
    r3d(REG_DR7, 48 << 15);
    for (uint32_t i = REG_DR8; i <= REG_DR15; i += 4)
        r3d(i, 0);
    r3d(REG_XYEND, (12 << 16) | 14);
    r3d(REG_XYSTRT | 0x100, (10 << 16) | 10);
}

static void
test_g200_lines(void)
{
    uint32_t d[48];
    int      open;

    /* 4 across and 2 down: the steps are diagonal, across, diagonal, across. The second two
       rounds are the engine of the cards before the G200. */
    for (int round = 0; round < 4; round++) {
        const int closed = round & 1;
        const int type   = card0->type;

        setup_3d();
        if (round & 2)
            card0->type = MGA_G100;
        shaded_line(closed ? DWGCTRL_OPCODE_AUTOLINE_CLOSE : DWGCTRL_OPCODE_AUTOLINE_OPEN, DWGCTRL_ATYPE_I);
        card0->type = type;
        CHECK(rgb3d(10, 10) == 0x200000, "line, first pixel %08x", rgb3d(10, 10));
        CHECK(rgb3d(11, 11) == 0x500000, "line, after a diagonal step %08x", rgb3d(11, 11));
        CHECK(rgb3d(12, 11) == 0x600000, "line, after a step across %08x", rgb3d(12, 11));
        CHECK(rgb3d(13, 12) == 0x900000, "line, second diagonal %08x", rgb3d(13, 12));
        CHECK(rgb3d(14, 12) == (closed ? 0xa00000 : 0), "line, last pixel (%d) %08x", closed, rgb3d(14, 12));
        CHECK(lit() == 4 + closed, "line: %d pixels", lit());
    }

    /* WARP, plain: pairs of vertices, whole parts, the last pixel left out */
    setup_3d();
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_AUTOLINE_OPEN | DWGCTRL_ATYPE_I | (0xc << 16));
    vtx(d, 10.5f, 5.499f, 0, 0xff000000, 0, 0);
    vtx(d + 8, 26.5f, 5.499f, 0, 0xff80f010, 0, 0);
    vtx(d + 16, 40.5f, 30.499f, 0, 0xffffffff, 0, 0);
    vtx(d + 24, 40.5f, 20.499f, 0, 0xffffffff, 0, 0);
    vtx(d + 32, 50.5f, 50.499f, 0, 0xffffffff, 0, 0); /* of no length */
    vtx(d + 40, 50.5f, 50.499f, 0, 0xffffffff, 0, 0);
    open = open_blits();
    draw3d(d, 13); /* in pieces, as DMA brings them */
    draw3d(d + 13, 35);
    CHECK(open_blits() == open, "plain lines leave the engine busy: %d", open_blits() - open);
    CHECK(rgb3d(11, 5) == 0x080f01, "plain line, second pixel %08x", rgb3d(11, 5));
    CHECK(rgb3d(25, 5) == 0x78e10f, "plain line, last pixel %08x", rgb3d(25, 5));
    CHECK(!rgb3d(26, 5), "plain line, its end is drawn");
    CHECK(rgb3d(40, 30) && rgb3d(40, 21) && !rgb3d(40, 20), "plain line upwards");
    CHECK(lit() == 25, "plain lines: %d pixels", lit());

    /* with Z, and clipped */
    setup_3d();
    memset(&sv->vram[Z3D], 0x40, W3D * W3D * 2);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_AUTOLINE_OPEN | DWGCTRL_ATYPE_ZI | DWGCTRL_ZMODE_ZLT | (0xc << 16));
    r3d(REG_CXBNDRY, 4 | (60 << 16));
    vtx(d, 0.5f, 5.499f, 0, 0xffffffff, 0, 0);
    vtx(d + 8, 64.5f, 5.499f, 1.0f, 0xffffffff, 0, 0);
    draw3d(d, 16);
    CHECK(!rgb3d(3, 5) && rgb3d(4, 5) && rgb3d(16, 5) && !rgb3d(17, 5), "Z along a line: %d pixels", lit());
    CHECK((sv->vram[Z3D + (W3D * 5 + 8) * 2 + 1] == 0x20) && (sv->vram[Z3D + (W3D * 5 + 20) * 2 + 1] == 0x40), "Z of a line in memory");

    /* fog */
    setup_3d();
    r3d(REG_MACCESS, 0x04000002);
    r3d(REG_FOGCOL, 0x0000ff00);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_AUTOLINE_OPEN | DWGCTRL_ATYPE_I | (0xc << 16));
    vtx(d, 0.5f, 5.499f, 0, 0xffff0000, 0, 0);
    vtx(d + 8, 16.5f, 5.499f, 0, 0xffff0000, 0, 0);
    d[5] = d[13] = 0x40000000;
    draw3d(d, 16);
    CHECK(rgb3d(3, 5) == 0x40bf00, "fog on a line: %08x", rgb3d(3, 5));

    /* WARP, antialiased: a strip of 3 vertices, then one of 2, blended by alpha. The two
       pixels side by side always add up to the whole line. */
    for (int up = 0; up < 2; up++) {
        const float yb = up ? 0.499f : 16.499f;
        uint32_t    n  = 0;

        setup_3d();
        r3d(REG_DWGCTL, DWGCTRL_OPCODE_LINE_OPEN | DWGCTRL_ATYPE_I | (0xc << 16));
        r3d(REG_WVRTXSZ, 3);
        r3d(REG_ALPHACTRL, 0x01000154);
        d[n++] = 3;
        for (int i = 0; i < 5; i++) {
            static const float x[5] = { 4, 36, 60, 10, 14 };
            const float        y[5] = { 8.499f, yb, yb, 40.499f, 56.499f };

            if (i == 3)
                d[n++] = 2;
            d[n++] = fl(x[i] + 0.5f);
            d[n++] = fl(y[i]);
            d[n++] = 0;
            d[n++] = 0xffffffff;
        }
        open = open_blits();
        draw3d(d, 6);
        draw3d(d + 6, (int) n - 6);
        CHECK(open_blits() == open, "smooth lines leave the engine busy: %d", open_blits() - open);
        CHECK((rgb3d(4, 8) == 0xffffff) && !rgb3d(4, 9) && !rgb3d(4, 7), "smooth line, start %08x", rgb3d(4, 8));
        CHECK(rgb3d(8, up ? 7 : 9) == 0xffffff, "smooth line, a whole pixel down %08x", rgb3d(8, up ? 7 : 9));
        for (int x = 4; x < 36; x++) {
            int sum = 0;

            for (int y = 0; y < 32; y++)
                sum += rgb3d(x, y) & 0xff;
            CHECK((sum >= 253) && (sum <= 257), "smooth line at %d: %d", x, sum);
        }
        CHECK((rgb3d(6, 8) & 0xff) >= 126 && (rgb3d(6, 8) & 0xff) <= 129, "smooth line, halfway %08x", rgb3d(6, 8));
        CHECK(rgb3d(50, (int) yb) == 0xffffff, "smooth strip, second line %08x", rgb3d(50, (int) yb));
        CHECK(!rgb3d(60, (int) yb) && !rgb3d(20, 30), "strips are joined");
        CHECK(rgb3d(11, 44) == 0xffffff, "smooth line, steep %08x", rgb3d(11, 44));
        CHECK(((rgb3d(10, 42) & 0xff) + (rgb3d(11, 42) & 0xff)) / 4 == 63, "steep, halfway %08x %08x", rgb3d(10, 42), rgb3d(11, 42));
    }
}

/* The host's thread, started at the third wait. */
static int late_reads;

static void
late_reader(int timeout)
{
    (void) timeout;
    if (++late_reads == 3)
        run_dma(card0);
}

/* Random registers and triangles: the code for any processor, the one for AVX2 and rows drawn
   in parts must give the same picture. */
#define G3_VRAM 0x80000

static uint32_t
g3_random(void)
{
    static uint64_t x = 0x9e3779b97f4a7c15ull;

    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return (uint32_t) (x >> 16);
}

static void
g3_read(uint32_t addr, uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
        data[i] = (uint8_t) (((addr + i) * 2654435761u) >> 21);
}

static void
test_g200_3d_same(void)
{
    static const int      formats[7] = { 0, 1, 2, 3, 4, 6, 10 };
    static const int      filters[7] = { 0, 2, 3, 8, 9, 10, 12 };
    static uint8_t        vram[3][G3_VRAM + 64];
    static uint8_t        changed[3][G3_VRAM >> 12];
    static uint8_t        lut[768];
    static uint8_t        trans[16];
    static int8_t         d5[256][2][2];
    static int8_t         d6[256][2][2];
    static const uint8_t  bias[2][2] = { { 0, 6 }, { 4, 2 } };
    static g200_3d_t      g[3];
    static g200_3d_t      part;
    g200_3d_vertex_t      v[4 * 3];
    int                   differ[2] = { 0, 0 };
    int                   drawn     = 0;
    int                   row0      = 0;
    int                   row1      = 0;

    for (int i = 0; i < 1024; i++) {
        const int y = (i >> 9) & 1;
        const int x = (i >> 8) & 1;

        d5[i & 255][y][x] = (int8_t) MIN(((i & 255) + bias[y][x]) >> 3, 31);
        d6[i & 255][y][x] = (int8_t) MIN(((i & 255) + (bias[y][x] >> 1)) >> 2, 63);
    }
    for (int n = 0; n < 1500; n++) {
        const uint32_t r    = g3_random();
        const uint32_t s    = g3_random();
        const int      door = (r & 7) ? 0 : (int) ((r >> 3) & 15);
        g200_3d_t     *a    = &g[0];

        for (int i = 0; i < G3_VRAM; i += 4) {
            const uint32_t w = (i >= 0x20000) && (i < 0x40000) ? 0x60006000u : g3_random();

            memcpy(&vram[0][i], &w, 4);
        }
        for (int i = 0; i < 768; i++)
            lut[i] = (uint8_t) g3_random();
        for (int i = 0; i < 16; i++)
            trans[i] = !door || (g3_random() & 1);
        memset(g, 0, sizeof(g));
        memset(changed, 0, sizeof(changed));
        a->vram_mask   = G3_VRAM - 1;
        a->changed_val = 1;
        a->dither5     = d5;
        a->dither6     = d6;
        a->trans       = trans;
        a->lut         = lut;
        a->read        = g3_read;
        a->dwgctl      = ((r & 0x300) ? 6 : 4) | ((r & 0x400) ? 0x30 : 0x70) | (((r >> 11) & 7) << 8) | (((r & 0xc000) ? 0xc : ((r >> 16) & 15)) << 16) | ((uint32_t) door << 20);
        a->maccess     = (1 + ((r >> 20) & 1)) | ((r & 0x600000) ? 0 : 8) | ((r & 0x1800000) ? 0 : (1u << 26)) | (((r >> 25) & 3) << 30);
        a->dither      = (int) (a->maccess >> 30);
        a->plnwt       = (r & 0x18000000) ? 0xffffffff : g3_random();
        a->fcol        = g3_random();
        a->fogcol      = g3_random();
        a->alphactrl   = (s % 10) | (((s >> 4) % 10) << 4) | (g3_random() & 0x03ff0300) | (((s >> 28) & 3) ? 0 : (1 << 12)) | (((s >> 26) & 3) ? 0 : (((s >> 20) & 7) << 13));
        a->log2_w      = (int) (g3_random() % 7);
        a->log2_h      = (int) (g3_random() % 7);
        a->mask_w      = (1 << a->log2_w) - 1;
        a->mask_h      = (1 << a->log2_h) - 1;
        a->texctl      = formats[g3_random() % 7] | (g3_random() & 0xffe000f0) | ((g3_random() & 1) ? 0x10000 * (g3_random() & 3) : (0x100 | (16 << 9)));
        a->texctl2     = g3_random() & 0x77;
        a->textrans    = (r & 1) ? 0x0000ffff : (g3_random() & 0x000f000f);
        a->textranshigh = 0x0000ffff;
        a->texfilter   = filters[g3_random() % 7] | (filters[g3_random() % 7] << 4) | (g3_random() & 0xfff80000);
        a->texbordercol = g3_random();
        for (int i = 0; i < 5; i++)
            a->texorg[i] = ((g3_random() & 1) ? ((g3_random() & 0xffe0) | 1) : (0x40000 + (g3_random() & 0x1ffe0)));
        a->pitch   = 96;
        a->zorg    = 0x20000;
        a->ytop    = 8 * 96;
        a->ybot    = 80 * 96;
        a->cxleft  = 5;
        a->cxright = 90;
        a->zscale  = 65536.0 * ((a->maccess & 8) ? 65536.0 : 1.0);
        a->sample  = (s & 0x80000000) ? 0.5f : 0.0f;
        for (int i = 0; i < 12; i++) {
            v[i].x        = (float) (g3_random() % 2000) / 16.0f - 12.0f;
            v[i].y        = (float) (g3_random() % 2000) / 16.0f - 12.0f;
            v[i].z        = (float) (g3_random() % 1100) / 1000.0f;
            v[i].rhw      = 0.05f + (float) (g3_random() % 1000) / 1000.0f;
            v[i].color    = g3_random();
            v[i].specular = g3_random();
            v[i].u        = (float) (g3_random() % 4000) / 500.0f - 2.0f;
            v[i].v        = (float) (g3_random() % 4000) / 500.0f - 2.0f;
        }
        for (int k = 0; k < 3; k++) {
            if (k) {
                memcpy(&g[k], a, offsetof(g200_3d_t, ready));
                memcpy(vram[k], vram[0], G3_VRAM);
            }
            g[k].vram    = vram[k];
            g[k].changed = changed[k];
        }
        for (int k = 0; k < 3; k++) {
            g200_3d_no_avx2 = !k;
            g200_3d_begin(&g[k]);
            if (k < 2) {
                for (int i = 0; i < 4; i++)
                    g200_3d_triangle(&g[k], &v[i * 3]);
                continue;
            }
            CHECK(g200_3d_area(&g[k], v, 4, &row0, &row1) >= 0, "case %d: the memory overlaps", n);
            for (int j = 4; j >= 0; j--) {
                g200_3d_share(&part, &g[k]);
                part.row0 = row0 + (((row1 - row0) * j) / 5);
                part.row1 = row0 + (((row1 - row0) * (j + 1)) / 5);
                for (int i = 0; i < 4; i++)
                    g200_3d_triangle(&part, &v[i * 3]);
            }
        }
        for (int k = 1; k < 3; k++)
            differ[k - 1] += (memcmp(vram[0], vram[k], G3_VRAM) != 0) || (memcmp(changed[0], changed[k], sizeof(changed[0])) != 0);
        drawn += memchr(changed[0], 1, sizeof(changed[0])) != NULL;
    }
    CHECK(drawn > 1000, "only %d of 1500 cases draw", drawn);
    CHECK(!differ[0], "AVX2 draws %d of 1500 cases differently", differ[0]);
    CHECK(!differ[1], "rows drawn in parts: %d of 1500 cases differ", differ[1]);

    /* Memory that rows read and others write must not be shared: the Z over the colours. */
    g[0].zorg = g[0].pitch;
    CHECK(((g[0].dwgctl = 0x00000436) != 0) && (g200_3d_area(&g[0], v, 4, &row0, &row1) < 0), "Z over the colours is shared");
}

static void
test_g200_3d(void)
{
    static uint8_t keep[W3D * W3D * 4];
    uint32_t       d[48];
    int            bad;

    use(card0);
    BOTH(set_mode(&m640, 8, pitch_units(&m640, 8), 0));

    /* Nothing is drawn before a program is started. */
    setup_3d();
    card0->g200.warp_on = 0;
    quad(d, 8, 8, 40, 40, 0, 0xffffffff, 0xffffffff);
    draw3d(d, 48);
    CHECK(wrong(0, 0, 0, 0, 0, 0) == 0, "vertices before a program draw");

    /* Whole coordinates are where pixels are: left and top edges in, right and bottom out. */
    setup_3d();
    draw3d(d, 48);
    CHECK(!wrong(8, 8, 40, 40, 0xffffff, 0), "rectangle: %d pixels wrong", wrong(8, 8, 40, 40, 0xffffff, 0));
    setup_3d();
    quad(d, 8.25f, 8.25f, 39.75f, 39.75f, 0, 0xff102030, 0xff102030);
    draw3d(d, 48);
    CHECK(!wrong(9, 9, 40, 40, 0x102030, 0), "rectangle at fractions: %d pixels wrong", wrong(9, 9, 40, 40, 0x102030, 0));

    /* WR60 of 7FFFh, as OpenGL has it: pixels are sampled at their centres. Its points are
       triangles that hold one centre. */
    setup_3d();
    r3d(0x2d00 + 60 * 4, 0x7fff);
    quad(d, 8.25f, 8.5f, 39.75f, 39.5f, 0, 0xff102030, 0xff102030);
    draw3d(d, 48);
    CHECK(!wrong(8, 8, 40, 39, 0x102030, 0), "rectangle by centres: %d pixels wrong", wrong(8, 8, 40, 39, 0x102030, 0));
    vtx(d, 50, 21, 0, 0xffffffff, 0, 0);
    vtx(d + 8, 50, 20, 0, 0xffffffff, 0, 0);
    vtx(d + 16, 52, 21, 0, 0xffffffff, 0, 0);
    memset(sv->vram, 0, 0x4000);
    draw3d(d, 24);
    CHECK((rgb3d(50, 20) == 0xffffff) && (lit() == 1), "a point: %08x, %d pixels", px3d(50, 20), lit());

    /* A fan with added colours: every pixel once, none missed on the shared edges. */
    setup_3d();
    r3d(REG_ALPHACTRL, 0x01000111);
    for (int i = 0; i < 16; i++) {
        static const float ex[17] = { 4, 17.3f, 32.1f, 47, 60, 60, 60, 60, 60, 45, 30.6f, 15.2f, 4, 4, 4, 4, 4 };
        static const float ey[17] = { 4, 4, 4, 4, 4, 19.7f, 31, 44.4f, 60, 60, 60, 60, 60, 44.9f, 30, 14.1f, 4 };

        vtx(d, 31.37f, 29.81f, 0, 0xff404040, 0, 0);
        vtx(d + 8, ex[i], ey[i], 0, 0xff404040, 0, 0);
        vtx(d + 16, ex[i + 1], ey[i + 1], 0, 0xff404040, 0, 0);
        draw3d(d, 24);
    }
    CHECK(!wrong(4, 4, 60, 60, 0x404040, 0), "fan: %d pixels wrong", wrong(4, 4, 60, 60, 0x404040, 0));

    /* Shading, clipping and the plane mask */
    setup_3d();
    r3d(REG_CXBNDRY, 10 | (20 << 16));
    r3d(REG_YTOP, W3D * 4);
    r3d(REG_YBOT, W3D * 30);
    r3d(REG_PLNWT, 0x00ff00ff);
    quad(d, 0, 0, 64, 64, 0, 0xff000000, 0xff404040);
    draw3d(d, 48);
    bad = 0;
    for (int y = 0; y < W3D; y++) {
        for (int x = 0; x < W3D; x++)
            bad += px3d(x, y) != (((x >= 10) && (x <= 20) && (y >= 4) && (y <= 30)) ? (uint32_t) (y * 0x010001) : 0);
    }
    CHECK(!bad, "shaded, clipped: %d pixels wrong", bad);

    /* Z: ZI with ZLT, 16 and 32 bits; 1.0 is the largest */
    for (int z32 = 0; z32 < 2; z32++) {
        setup_3d();
        memset(&sv->vram[Z3D], 0xff, W3D * W3D * 4);
        r3d(REG_MACCESS, 0x00000002 | (z32 << 3));
        r3d(REG_DWGCTL, DWGCTRL_OPCODE_TRAP | DWGCTRL_ATYPE_ZI | DWGCTRL_ZMODE_ZLT | (0xc << 16));
        quad(d, 0, 0, 64, 64, 1.0f, 0xff111111, 0xff111111);
        draw3d(d, 48);
        CHECK(!wrong(0, 0, 0, 0, 0, 0), "a Z of 1.0 is below the farthest (%d)", z32);
        quad(d, 0, 0, 32, 64, 0.25f, 0xff222222, 0xff222222);
        draw3d(d, 48);
        quad(d, 0, 0, 64, 64, 0.5f, 0xff333333, 0xff333333);
        draw3d(d, 48);
        CHECK((px3d(31, 5) & 0xffffff) == 0x222222, "the nearer stays: %08x", px3d(31, 5));
        CHECK((px3d(32, 5) & 0xffffff) == 0x333333, "the farther is seen beside it: %08x", px3d(32, 5));
        CHECK(sv->vram[Z3D + (z32 ? 3 : 1)] == 0x40, "Z in memory: %02x", sv->vram[Z3D + (z32 ? 3 : 1)]);
    }

    /* Culling */
    for (int f = 0; f < 3; f++) {
        static const uint32_t flag[3] = { 0, 0x0800, 0x10820 };

        for (int ccw = 0; ccw < 2; ccw++) {
            const int seen = (f == 0) || ((f == 1) && !ccw) || ((f == 2) && ccw);

            setup_3d();
            r3d(REG_WFLAG, flag[f]);
            vtx(d, 0, 0, 0, 0xffffffff, 0, 0);
            vtx(d + (ccw ? 16 : 8), 60, 0, 0, 0xffffffff, 0, 0);
            vtx(d + (ccw ? 8 : 16), 0, 60, 0, 0xffffffff, 0, 0);
            draw3d(d, 24);
            CHECK(!!(px3d(5, 5) & 0xffffff) == seen, "WFLAG %05x, %s", flag[f], ccw ? "counter-clockwise" : "clockwise");
        }
    }

    /* Textures: 4 x 4 of 5:6:5, in the frame buffer and in system memory, repeated twice; the
       two families' registers for its size */
    for (int m = 0; m < 4; m++) {
        setup_3d();
        for (int i = 0; i < 16; i++) {
            const uint16_t c = (uint16_t) ((i << 11) | (i << 5) | (15 - i));

            memcpy((m & 1) ? &guest[i * 2] : &sv->vram[T3D + i * 2], &c, 2);
        }
        r3d(REG_TEXORG, (m & 1) ? (GUEST | 1) : T3D);
        r3d(REG_TEXCTL, 0x100 | (4 << 9) | 3);
        r3d(REG_DWGCTL, DWGCTRL_OPCODE_TEXTURE_TRAP | DWGCTRL_ATYPE_I | (0xc << 16));
        r3d(0x2d00 + ((m & 2) ? 26 : 24) * 4, (3 << 18) | (28 + 2));
        r3d(0x2d00 + ((m & 2) ? 27 : 34) * 4, (3 << 18) | (28 + 2));
        if (m & 2)
            r3d(0x2d00 + 25 * 4, fl(65535.0f));
        quad(d, 0, 0, 64, 64, 0, 0xffffffff, 0xffffffff);
        for (int i = 0; i < 6; i++) {
            d[i * 8 + 6] = fl((d[i * 8] ? 2.0f : 0.0f) + 1.0f / 256);
            d[i * 8 + 7] = fl((d[i * 8 + 1] ? 2.0f : 0.0f) + 1.0f / 256);
            /* the same picture, with a perspective division that cancels out */
            d[i * 8 + 3] = fl(0.125f);
        }
        draw3d(d, 48);
        bad = 0;
        for (int y = 0; y < W3D; y++) {
            for (int x = 0; x < W3D; x++) {
                const int i = ((y >> 3) & 3) * 4 + ((x >> 3) & 3);

                bad += (px3d(x, y) & 0xffffff) != (uint32_t) ((((i << 3) | (i >> 2)) << 16) | (((i << 2) | (i >> 4)) << 8) | (((15 - i) << 3) | ((15 - i) >> 2)));
            }
        }
        CHECK(!bad, "texture (%d): %d pixels wrong", m, bad);
    }

    /* The raster operation is for shaded pixels, too: exclusive or, and invert */
    setup_3d();
    quad(d, 0, 0, 64, 64, 0, 0xff30c050, 0xff30c050);
    draw3d(d, 48);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_TRAP | DWGCTRL_ATYPE_I | (0x6 << 16));
    quad(d, 0, 0, 32, 64, 0, 0xffff00ff, 0xffff00ff);
    draw3d(d, 48);
    CHECK(rgb3d(3, 3) == 0xcfc0af, "exclusive or: %08x", px3d(3, 3));
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_TRAP | DWGCTRL_ATYPE_I | (0x5 << 16));
    draw3d(d, 48);
    CHECK(rgb3d(3, 3) == 0x303f50, "invert: %08x", px3d(3, 3));
    CHECK(rgb3d(40, 3) == 0x30c050, "beside them: %08x", px3d(40, 3));

    /* GL_DECAL: the texture over the colour by its alpha, a quarter here */
    setup_3d();
    for (int i = 0; i < 16; i++) {
        const uint32_t c = 0x40ff00ff;

        memcpy(&sv->vram[T3D + i * 4], &c, 4);
    }
    r3d(REG_TEXORG, T3D);
    r3d(REG_TEXCTL, 0x100 | (4 << 9) | 6);
    r3d(REG_TEXCTL2, 0x35);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_TEXTURE_TRAP | DWGCTRL_ATYPE_I | (0xc << 16));
    r3d(0x2d00 + 24 * 4, (3 << 18) | (28 + 2));
    r3d(0x2d00 + 34 * 4, (3 << 18) | (28 + 2));
    quad(d, 0, 0, 64, 64, 0, 0xff00ff00, 0xff00ff00);
    draw3d(d, 48);
    CHECK(rgb3d(9, 9) == 0x40bf40, "decal: %08x", px3d(9, 9));

    /* Blending, the alpha test and fog */
    setup_3d();
    quad(d, 0, 0, 64, 64, 0, 0xff0000ff, 0xff0000ff);
    draw3d(d, 48);
    r3d(REG_ALPHACTRL, 0x01000154);
    quad(d, 0, 0, 32, 64, 0, 0x80ff0000, 0x80ff0000);
    draw3d(d, 48);
    CHECK((px3d(3, 3) & 0xffffff) == 0x80007f, "blended: %08x", px3d(3, 3));
    r3d(REG_ALPHACTRL, 0x01000101 | (0x80 << 16) | (6 << 13));
    quad(d, 32, 0, 64, 32, 0, 0x80ffffff, 0x80ffffff);
    draw3d(d, 48);
    CHECK((px3d(40, 3) & 0xffffff) == 0x0000ff, "an alpha of 80h is not above 80h: %08x", px3d(40, 3));
    quad(d, 32, 0, 64, 32, 0, 0x81ffffff, 0x81ffffff);
    draw3d(d, 48);
    CHECK((px3d(40, 3) & 0xffffff) == 0xffffff, "81h is: %08x", px3d(40, 3));
    r3d(REG_ALPHACTRL, 0x01000101);
    r3d(REG_MACCESS, 0x04000002);
    r3d(REG_FOGCOL, 0x0000ff00);
    quad(d, 0, 0, 64, 64, 0, 0xffff0000, 0xffff0000);
    for (int i = 0; i < 6; i++)
        d[i * 8 + 5] = 0x40000000;
    draw3d(d, 48);
    CHECK((px3d(3, 3) & 0xffffff) == 0x40bf00, "fog: %08x", px3d(3, 3));

    test_g200_lines();

    /* Rubbish coordinates draw nothing and end. */
    setup_3d();
    quad(d, 0, 0, 64, 64, 0, 0xffffffff, 0xffffffff);
    d[0] = 0x7fc00000;
    d[24] = 0x7f800000;
    draw3d(d, 48);
    CHECK(!wrong(0, 0, 0, 0, 0, 0), "not-a-number drew");

    /* The three ways in give the same picture. */
    for (int route = 0; route < 4; route++) {
        setup_3d();
        quad(d, 3.3f, 2.2f, 50.5f, 61.7f, 0, 0xff10f080, 0xffe02040);
        memcpy(guest, d, sizeof(d));
        if (route == 0) {
            card0->dma.pri_state = 0;
            r3d(REG_OPMODE, DMA_MODE_VERTEX << 2);
            for (int i = 0; i < 48; i++)
                mystique_accel_iload_write_l(0, d[i], card0);
            r3d(REG_OPMODE, 0);
            memcpy(keep, sv->vram, sizeof(keep));
            CHECK((px3d(20, 20) & 0xffffff) != 0, "the window draws nothing");
        } else if (route == 1) {
            for (uint32_t i = 0; i < 6; i++) {
                const uint32_t p = GUEST + i * 32;

                memcpy(&guest[0x400 + i * 4], &p, 4);
            }
            r3d(REG_SETUPADDRESS, GUEST + 0x400);
            r3d(REG_SETUPEND, GUEST + 0x400 + 6 * 4);
        } else {
            /* a primary list whose one block sets SECADDRESS and SECEND */
            /* or, as Matrox's OpenGL driver does, SETUPADDRESS and SETUPEND; either way the
               dword after them is the next block's indexes */
            const uint32_t list[8] = { (route == 2) ? 0x15159190 : 0x1515b5b4, (route == 2) ? (GUEST | DMA_MODE_VERTEX) : (GUEST + 0x400),
                                       (route == 2) ? (GUEST + sizeof(d)) : (GUEST + 0x400 + 6 * 4), 0x15151509, 0x12345678, 0, 0, 0 };

            memcpy(&guest[0x800], list, sizeof(list));
            for (uint32_t i = 0; i < 6; i++) {
                const uint32_t p = GUEST + i * 32;

                memcpy(&guest[0x400 + i * 4], &p, 4);
            }
            card0->dma.primaddress = (GUEST + 0x800) | DMA_MODE_REG;
            card0->dma.primend     = GUEST + 0x800 + sizeof(list);
            card0->dma.state       = MGA_DMA_STATE_PRI;
            card0->dma.pri_state   = 0;
            card0->endprdmasts_pending = 0;
            for (int i = 0; (i < 16) && (card0->dma.state != MGA_DMA_STATE_IDLE); i++)
                run_dma(card0);
            CHECK(card0->dma.state == MGA_DMA_STATE_IDLE, "the DMA does not end");
            CHECK(card0->dwgreg.fcol == 0x12345678, "route %d: the block after the list: FCOL %08x", route, card0->dwgreg.fcol);
        }
        CHECK(!memcmp(keep, sv->vram, sizeof(keep)), "route %d draws another picture", route);
    }

    /* A list stopped by new addresses before it ran has ended, too (driver 5.55 waits for it). */
    card0->status &= ~STATUS_ENDPRDMASTS;
    card0->endprdmasts_pending = 0;
    card0->dma.state           = MGA_DMA_STATE_IDLE;
    mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST, card0);
    mystique_ctrl_write_l(REG_PRIMEND, GUEST + 32, card0);
    CHECK(card0->dma.state == MGA_DMA_STATE_PRI, "PRIMEND starts no list");
    mystique_ctrl_write_l(REG_PRIMADDRESS, 0, card0);
    mystique_ctrl_write_l(REG_PRIMEND, 0, card0);
    atomic_store(&card0->g200.draw_ns, 0); /* what the lists above drew */
    mystique_softrap_pending_timer(card0);
    CHECK(card0->status & STATUS_ENDPRDMASTS, "a stopped list never ends");

    /* The end of a list waits until the chip would have drawn it: 4 x 64 x 64 pixels at 100
       million a second are two ticks of the timer. */
    setup_3d();
    quad(d, 0.0f, 0.0f, 128.0f, 128.0f, 0, 0xffffffff, 0xffffffff);
    for (int i = 0; i < 4; i++)
        draw3d(d, 48);
    CHECK((atomic_load(&card0->g200.draw_ns) >= 160000) && (atomic_load(&card0->g200.draw_ns) < 180000), "the chip's time: %d ns",
          atomic_load(&card0->g200.draw_ns));
    card0->status &= ~STATUS_ENDPRDMASTS;
    card0->endprdmasts_pending = 1;
    mystique_softrap_pending_timer(card0);
    CHECK(!(card0->status & STATUS_ENDPRDMASTS), "a list ends before it is drawn");
    mystique_softrap_pending_timer(card0);
    CHECK(card0->status & STATUS_ENDPRDMASTS, "a list ends too late");

    /* With the speed unlocked it does not wait. */
    card0->g200.unlocked = 1;
    atomic_store(&card0->g200.draw_ns, 0);
    draw3d(d, 48);
    card0->status &= ~STATUS_ENDPRDMASTS;
    card0->endprdmasts_pending = 1;
    mystique_softrap_pending_timer(card0);
    CHECK(card0->status & STATUS_ENDPRDMASTS, "an unlocked list waits");
    card0->g200.unlocked = 0;

    /* A list the host's thread is late to read: the guest's reads of PRIMADDRESS wait for it,
       but only once a millisecond of the guest's time has passed, or 2000 reads. */
    {
        void (*pump)(int) = fifo_pump;
        const uint64_t was = tsc;

        for (int i = 0; i < 5; i++)
            guest[i] = i ? 0 : 0x15151515; /* the shift register, four times */
        fifo_pump = late_reader;
        late_reads = 0;
        mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST, card0);
        mystique_ctrl_write_l(REG_PRIMEND, GUEST + 20, card0);
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST, "a new list is waited for at once");
        CHECK(late_reads == 0, "a new list is waited for at once (%d)", late_reads);
        tsc += ((TIMER_USEC * 1100) >> 32);
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST + 20, "a late list is not waited for");
        CHECK(late_reads == 3, "the wait ends when the list has been read (%d)", late_reads);
        mystique_softrap_pending_timer(card0);

        /* The same after 2000 reads in no time at all. */
        late_reads = 0;
        mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST, card0);
        mystique_ctrl_write_l(REG_PRIMEND, GUEST + 20, card0);
        for (int i = 0; i < 1999; i++)
            mystique_ctrl_read_l(REG_PRIMADDRESS, card0);
        CHECK(late_reads == 0, "the wait comes after fewer than 2000 reads");
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST + 20, "2000 reads do not wait for a late list");
        fifo_pump = pump;
        tsc       = was;
        mystique_softrap_pending_timer(card0);
        mystique_ctrl_write_l(REG_PRIMADDRESS, 0, card0);
        mystique_ctrl_write_l(REG_PRIMEND, 0, card0);
        mystique_softrap_pending_timer(card0);
    }

    /* While a soft trap is pending, PRIMEND with bit 0 set does not restart the list; without
       bit 0, or once the trap has been cleared, it does. */
    mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST, card0);
    card0->status |= STATUS_SOFTRAPEN;
    mystique_ctrl_write_l(REG_PRIMEND, (GUEST + 32) | 1, card0);
    CHECK(card0->dma.state == MGA_DMA_STATE_IDLE, "PRIMEND bit 0 restarts the list at a soft trap");
    mystique_ctrl_write_l(REG_PRIMEND, GUEST + 32, card0);
    CHECK(card0->dma.state == MGA_DMA_STATE_PRI, "PRIMEND without bit 0 does not restart the list");
    mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST, card0);
    mystique_ctrl_write_l(REG_ICLEAR, 1, card0);
    mystique_ctrl_write_l(REG_PRIMEND, (GUEST + 32) | 1, card0);
    CHECK(card0->dma.state == MGA_DMA_STATE_PRI, "PRIMEND bit 0 starts no list without a soft trap");
    mystique_ctrl_write_l(REG_PRIMADDRESS, 0, card0);
    mystique_ctrl_write_l(REG_PRIMEND, 0, card0);
    mystique_softrap_pending_timer(card0);

    /* Until a soft trap's interrupt comes, PRIMADDRESS stays at what the chip is drawing. */
    {
        /* SETUPADDRESS and SETUPEND, then SOFTRAP */
        const uint32_t list[5] = { 0x15159190, GUEST | DMA_MODE_VERTEX, GUEST + sizeof(d), 0x15151592, 0x1234 };

        setup_3d();
        quad(d, 0.0f, 0.0f, 128.0f, 128.0f, 0, 0xffffffff, 0xffffffff);
        memcpy(guest, d, sizeof(d));
        memcpy(&guest[0x800], list, sizeof(list));
        card0->status &= ~STATUS_SOFTRAPEN;
        atomic_store(&card0->g200.draw_ns, 0);
        mystique_ctrl_write_l(REG_PRIMADDRESS, GUEST + 0x800, card0);
        mystique_ctrl_write_l(REG_PRIMEND, GUEST + 0x800 + sizeof(list), card0);
        for (int i = 0; (i < 16) && (card0->dma.state != MGA_DMA_STATE_IDLE); i++)
            run_dma(card0);
        CHECK(card0->softrap_pending == 1, "the list has no soft trap");
        CHECK(card0->dma.primaddress == GUEST + 0x800 + sizeof(list), "the list was not read");
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST + 0x80c, "PRIMADDRESS is ahead of the drawing: %08x",
              mystique_ctrl_read_l(REG_PRIMADDRESS, card0));
        atomic_store(&card0->g200.draw_ns, 0);
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST + 0x80c, "PRIMADDRESS is ahead of the interrupt");
        mystique_softrap_pending_timer(card0);
        CHECK(card0->status & STATUS_SOFTRAPEN, "the soft trap never comes");
        CHECK(mystique_ctrl_read_l(REG_PRIMADDRESS, card0) == GUEST + 0x800 + sizeof(list), "PRIMADDRESS stays behind after the interrupt");
        mystique_ctrl_read_l(REG_STATUS, card0);
        mystique_ctrl_write_l(REG_ICLEAR, 1, card0);
        mystique_ctrl_write_l(REG_PRIMADDRESS, 0, card0);
        mystique_ctrl_write_l(REG_PRIMEND, 0, card0);
        mystique_softrap_pending_timer(card0);
    }

    /* The same row from registers: a trapezoid with blending */
    setup_3d();
    memset(sv->vram, 0x40, W3D * W3D * 4);
    r3d(REG_ALPHACTRL, 0x01000111);
    r3d(REG_DWGCTL, DWGCTRL_OPCODE_TRAP | DWGCTRL_ATYPE_I | (0xc << 16));
    for (int i = 0; i < 3; i++) {
        r3d(REG_DR4 + i * 16, 0x20 << 15);
        r3d(REG_DR6 + i * 16, 0);
        r3d(REG_DR7 + i * 16, 0);
    }
    for (int i = 0; i < 7; i++)
        r3d(REG_AR0 + i * 4, 0);
    r3d(REG_SGN, 0);
    r3d(REG_FXBNDRY, 8 | (24 << 16));
    r3d(REG_YDSTLEN + 0x100, (10 << 16) | 6);
    CHECK(!wrong(8, 10, 24, 16, 0x606060, 0x404040), "trapezoid by register: %d pixels wrong", wrong(8, 10, 24, 16, 0x606060, 0x404040));

    r3d(REG_WIADDR, 0);
    r3d(REG_ALPHACTRL, 1);
    r3d(REG_MACCESS, 0);
    memset(guest, 0xff, sizeof(guest));
    fill_vram();
}
#endif

int
main(int argc, char **argv)
{
    const char *only = getenv("MGA_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("MGA_SHOW"))
        max_shown = atoi(getenv("MGA_SHOW"));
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
#ifndef MGA_TEST_IMPRESSION
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(card0->core == !legacy, "which core");
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_memory();
        if (!mga_is_athena(v))
            test_yuv();
        if (!legacy) {
            fill_vram();
            test_modes();
            test_start();
            test_shape();
            test_split();
            test_dac();
            if (tvp())
                test_cursor_tvp();
            else
                test_cursor_mga();
            test_scaler();
            test_irq();
            test_regs();
            fill_vram();
            if (card0->type == MGA_G200)
                test_g200_3d();
                test_g200_3d_same();
            test_vga();
        }
        mystique_close(card0);
        if (twin)
            mystique_close(twin);
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
#endif
    for (unsigned i = 0; i < sizeof(athena_cards) / sizeof(athena_cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, athena_cards[i].name))
            continue;
        test_athena(&athena_cards[i]);
        if (failures != before)
            printf("card %s: %d failed\n", athena_cards[i].name, failures - before);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
