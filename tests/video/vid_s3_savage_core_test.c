/*
 * Beige: tests of the S3 Savage3D and Savage4 (src/video/vid_s3_savage.c with
 * vid_s3_savage_core.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real
 * vid_svga.c; a small bus model stands for the machine, and the 3D engine, the GPU lane, the
 * video input and the I2C buses are stubs the display never reaches. With "legacy" as the first
 * argument the same cards run on the old code and only the checks that hold for both run (the
 * CPU's window and the linear aperture). On the core, every card also gets a twin on the old code
 * with the same registers, whose picture width, height, line period and line count the core's must
 * match, and the picture is checked against the memory as the chips lay it out: the BIOS's enhanced
 * modes (CR3A bit 4, GR05 bit 6, CR67's depths), the Savage3D's two clocks a pixel at 15/16 bpp,
 * the start address (CR31, CR51, CR69), the offset's bits 8-9 (CR51 5:4), the overflow registers
 * CR5D/CR5E/CR5F, the DCLK PLL (SR29 bit 4 = N bit 6, bit 1 on the Savage2000), the primary stream from
 * MM81C0-81C8 linear and tiled with its buffer select (PBS: MM81C0 bit 23 on the Savage3D, 25 on
 * the Savage4), the pointer (CR45-CR4F, CR55 bit 4), the secondary stream (only with CR67 3:2 set),
 * the engines' change marks, the VGA retrace interrupt (INTA with CR32 bit 4), status word 2, the
 * mono ports, the window and the linear aperture with their bus time.
 */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_s3_savage.c"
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

/* The device layer: the Savage3D's Nitro 3200, the Savage4 as the Manli board, 16 MB. */
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
const char *device_get_config_bios(const char *name) { (void) name; return "savage4_manli_agp"; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return SAVAGE4_MANLI; }
const char *device_get_bios_file(const device_t *dev, const char *name, unsigned int n) { (void) dev; (void) name; (void) n; return ""; }
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? 16 : 0; }
int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}
FILE *nvr_fopen(const char *str, const char *mode) { (void) str; (void) mode; return NULL; }
FILE *plat_fopen(const char *path, const char *mode) { (void) path; (void) mode; return NULL; }

/* PCI: INTA as the card raises and clears it. */
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }

/* Bus mastering (the BCI's shadow status, image transfers): not reached. */
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint16_t mem_readw_phys(uint32_t addr) { (void) addr; return 0xffff; }
/* 64 KB of the PC's memory at 1 MB, for the shadow status and command DMA. */
static uint32_t pc_ram[0x4000];
uint32_t mem_readl_phys(uint32_t addr) { return ((addr >> 16) == 0x10) ? pc_ram[(addr & 0xffff) >> 2] : 0xffffffff; }
void mem_writel_phys(uint32_t addr, uint32_t val) { if ((addr >> 16) == 0x10) pc_ram[(addr & 0xffff) >> 2] = val; }

/* The engines' threads: never started. test_savage2000_threads() has their work done when they are waited for. */
static void (*on_wait)(void);
event_t *thread_create_event(void) { return (event_t *) &dummy_handle; }
thread_t *thread_create_named(void (*f)(void *param), void *param, const char *name) { (void) f; (void) param; (void) name; return (thread_t *) &dummy_handle; }
void thread_destroy_event(event_t *e) { (void) e; }
int thread_wait(thread_t *t) { (void) t; return 0; }
void thread_reset_event(event_t *e) { (void) e; }
int thread_wait_event(event_t *e, int timeout) { (void) e; (void) timeout; if (on_wait) on_wait(); return 0; }
void thread_set_event(event_t *e) { (void) e; }
mutex_t *thread_create_mutex(void) { return (mutex_t *) &dummy_handle; }
void thread_close_mutex(mutex_t *m) { (void) m; }
int thread_wait_mutex(mutex_t *m) { (void) m; return 1; }
int thread_release_mutex(mutex_t *m) { (void) m; return 1; }

/* DDC and the I2C buses, the LPB's video input and decoder, the debug hook. */
void *i2c_gpio_init(char *bus_name) { (void) bus_name; return &dummy_handle; }
void i2c_gpio_close(void *dev_handle) { (void) dev_handle; }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { (void) dev_handle; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { (void) dev_handle; return 1; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { (void) dev_handle; return 1; }
void *i2c_gpio_get_bus(void *dev_handle) { (void) dev_handle; return NULL; }
void *ddc_init(void *i2c) { (void) i2c; return NULL; }
void ddc_close(void *eeprom) { (void) eeprom; }
vinput_t *vinput_init(void) { return NULL; }
void vinput_close(vinput_t *vin) { (void) vin; }
int vinput_width(const vinput_t *vin) { (void) vin; return 0; }
int vinput_field(const vinput_t *vin) { (void) vin; return 0; }
int vinput_field_lines(const vinput_t *vin) { (void) vin; return 0; }
double vinput_field_period(const vinput_t *vin) { (void) vin; return 1.0; }
void vinput_next_field(vinput_t *vin) { (void) vin; }
const uint8_t *vinput_line(const vinput_t *vin, int line) { (void) vin; (void) line; return NULL; }
void *saa711x_init_config(void *i2c) { (void) i2c; return NULL; }
void saa711x_close(void *priv) { (void) priv; }
void saa711x_reset(void *priv) { (void) priv; }
void saa711x_set_source(void *priv, vinput_t *src) { (void) priv; (void) src; }
int saa711x_output_ready(void *priv) { (void) priv; return 0; }
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }

/* The GPU lane: never opened ("gpu_raster" is 0). */
savage_gpu_t *savage_gpu_open(uint32_t vram_size, int kind, const uint8_t *vram) { (void) vram_size; (void) kind; (void) vram; return NULL; }
void savage_gpu_close(savage_gpu_t *g) { (void) g; }
uint8_t *savage_gpu_pool(savage_gpu_t *g, uint32_t *size) { (void) g; (void) size; return NULL; }
void savage_gpu_pool_reset(savage_gpu_t *g) { (void) g; }
const uint8_t *agpgart_bus_ptr(uint32_t addr, uint32_t len) { (void) addr; (void) len; return NULL; }
uint32_t savage_gpu_pool_at(const savage_gpu_t *g) { (void) g; return 0; }
int savage_gpu_pending(const savage_gpu_t *g) { (void) g; return 0; }
int savage_gpu_writes(const savage_gpu_t *g, uint32_t lo, uint32_t hi) { (void) g; (void) lo; (void) hi; return 0; }
int savage_gpu_add(savage_gpu_t *g, const void *st, const void *t, const savage_gpu_use_t *u) { (void) g; (void) st; (void) t; (void) u; return 0; }
void savage_gpu_kick(UNUSED(savage_gpu_t *g)) { }
int savage_gpu_flush(savage_gpu_t *g, const uint8_t *vram, uint8_t *out) { (void) g; (void) vram; (void) out; return 0; }
int savage_gpu_done(const savage_gpu_t *g, int i, uint32_t *lo, uint32_t *hi) { (void) g; (void) i; (void) lo; (void) hi; return 0; }
void savage_gpu_drop(savage_gpu_t *g) { (void) g; }
void savage_gpu_fallback(savage_gpu_t *g, int why) { (void) g; (void) why; }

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
void
io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *),
              void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) iw; (void) il; (void) ow; (void) ol; (void) p;
    if ((ib == s3_savage_in) && (ob == s3_savage_out)) {
        io_base = b;
        io_size = s;
    }
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- harness ------------------------------------------------------------ */

typedef struct {
    const char     *name;
    const device_t *dev;
} card_t;

static const card_t cards[] = {
    { "Savage3D", &s3_savage3d_stb_nitro3200_agp_device },
    { "Savage4", &s3_savage4_agp_device },
    { "Savage2000", &s3_savage2000_agp_device },
};

static const card_t *card;
static int           legacy;
static savage_t     *v;     /* the card the helpers talk to */
static savage_t     *main3; /* the card under test */
static savage_t     *twin;  /* the same board on the old code (core runs only) */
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

#define LFB 0xe0000000u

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
use(savage_t *c)
{
    v  = c;
    sv = &c->svga;
}

static vgacore_t *
core(void)
{
    return (vgacore_t *) main3->svga.vgacore;
}

static int
s4(void)
{
    return v->chip >= SAVAGE_4;
}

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
    else if (n == 2)
        mp->write_w(a, val, mp->priv);
    else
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

static void     out(uint16_t p, uint8_t val) { s3_savage_out(p, val, v); }
static uint8_t  in(uint16_t p) { return s3_savage_in(p, v); }
static void     crtc(int i, int val) { out(0x3d4, i); out(0x3d5, val); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(0x3da); out(0x3c0, i); out(0x3c0, val); in(0x3da); out(0x3c0, 0x20); }
/* The memory-mapped registers (MM8180h and up), as the CPU writes them. */
static void     mm(uint32_t off, uint32_t val) { s3_savage_mmio_writel_off(v, off, val); }
static uint32_t mm_in(uint32_t off) { return s3_savage_mmio_readl_off(v, off); }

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

static void
unlock(void)
{
    crtc(0x38, 0x48);
    crtc(0x39, 0xa5);
    seq(0x08, 0x06);
}

/* The DCLK PLL: (M + 2) / ((N + 2) x 2^R) x 14.318 MHz; SR12 = R[1:0] N[5:0], SR13 = M[7:0],
   SR29 bit 2 R[2], bit 3 M[8], bit 4 N[6]. */
static void
pll(int m, int n, int r)
{
    seq(0x12, (n & 0x3f) | ((r & 3) << 6));
    seq(0x13, m & 0xff);
    if (v->chip == SAVAGE_2000)
        seq(0x29, ((r >> 2) & 1) | ((n >> 6) & 1) << 1 | ((m >> 8) & 1) << 2);
    else
        seq(0x29, ((r >> 2) & 1) << 2 | ((m >> 8) & 1) << 3 | ((n >> 6) & 1) << 4);
}

static double
pll_hz(int m, int n, int r)
{
    return ((double) (m + 2) / ((double) (n + 2) * (double) (1 << r))) * 14318184.0;
}

/* The PLL setting nearest a frequency (N of 6 bits, R up to 3). */
static void
pll_for(double hz, int *pm, int *pn, int *pr)
{
    double best = 1e30;

    for (int r = 0; r < 4; r++)
        for (int n = 1; n < 64; n++)
            for (int m = 1; m < 256; m++) {
                const double e = fabs(pll_hz(m, n, r) - hz);

                if (e < best) {
                    best = e;
                    *pm  = m;
                    *pn  = n;
                    *pr  = r;
                }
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
    unlock();
    load_pal();
}

static savage_t *
make_card(const card_t *d, int old)
{
    savage_t *c;

    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    s3_savage_pci_write(0, PCI_REG_COMMAND, 1, 3, c);
    if (c->chip >= SAVAGE_4)
        s3_savage_pci_write(0, 0x17, 1, LFB >> 24, c);
    else
        s3_savage_pci_write(0, 0x13, 1, LFB >> 24, c);
    setup_regs();
    return c;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < sv->vram_max; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
start_card(const card_t *d)
{
    card = d;
    if (!bmp.dat) {
        bmp.w   = 4096;
        bmp.h   = 2048;
        bmp.dat = calloc(4096 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 4096];
        test_monitor.target_buffer        = &bmp;
        test_monitor.mon_changeframecount = 2;
    }
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1);
    main3      = make_card(d, legacy);
    use(main3);
    fill_vram();
}

/* Run the same register writes on the twin and the card. */
#define BOTH(stmt)                \
    do {                          \
        if (twin) {               \
            use(twin);            \
            stmt;                 \
        }                         \
        use(main3);               \
        stmt;                     \
    } while (0)

static void
run_lines(int n)
{
    vgacore_t *c = core();

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(&main3->svga);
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

/* Program a mode as a BIOS would: the CRTC with its S3 overflow bits (CR5D, CR5E), the offset
   (CR13, CR51 5:4) in 8-byte units, the start in dwords (CR0C/0D, CR31 5:4, CR51 1:0, then CR69
   when it needs more), the depth in CR67, CR3A bit 4 and GR05 bit 6. k doubles the horizontal
   counts (the Savage3D's two clocks a pixel at 15/16 bpp). */
static void
set_mode(const tm_t *t, int k, int cr67, int offset, uint32_t start)
{
    const int ht  = t->ht * k - 5;
    const int hd  = t->hd * k - 1;
    const int hs  = t->hs * k;
    const int he  = t->he * k;
    const int hbe = (t->ht * k - 1) & 0x7f;
    const int vt  = t->vt - 2;
    const int vd  = t->vd - 1;
    const int vs  = t->vs - 1;
    const int vbs = t->vd - 1;
    const int vbe = (t->vt - 1) & 0xff;
    int       m = 0, n = 0, r = 0;

    pll_for(t->hz, &m, &n, &r);
    pll(m, n, r);
    out(0x3c2, 0x2f);
    seq(1, 0x01);
    crtc(0x11, 0x00);
    crtc(0x00, ht & 0xff);
    crtc(0x01, hd & 0xff);
    crtc(0x02, hd & 0xff);
    crtc(0x03, 0x80 | (hbe & 0x1f));
    crtc(0x04, hs & 0xff);
    crtc(0x05, ((hbe & 0x20) << 2) | (he & 0x1f));
    crtc(0x5d, ((ht >> 8) & 1) | (((hd >> 8) & 1) << 1) | (((hd >> 8) & 1) << 2) | (((hbe >> 6) & 1) << 3) | (((hs >> 8) & 1) << 4));
    crtc(0x06, vt & 0xff);
    crtc(0x07, ((vt >> 8) & 1) | (((vd >> 8) & 1) << 1) | (((vs >> 8) & 1) << 2) | (((vbs >> 8) & 1) << 3) | 0x10 | (((vt >> 9) & 1) << 5) |
                   (((vd >> 9) & 1) << 6) | (((vs >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, 0x40 | (((vbs >> 9) & 1) << 5));
    crtc(0x10, vs & 0xff);
    crtc(0x11, 0x0c | ((t->ve - 1) & 0x0f));
    crtc(0x12, vd & 0xff);
    crtc(0x13, offset & 0xff);
    crtc(0x14, 0x00);
    crtc(0x15, vbs & 0xff);
    crtc(0x16, vbe);
    crtc(0x17, 0xe3);
    crtc(0x18, 0xff);
    crtc(0x5e, ((vt >> 10) & 1) | (((vd >> 10) & 1) << 1) | (((vbs >> 10) & 1) << 2) | (((vs >> 10) & 1) << 4) | 0x40);
    crtc(0x0c, (start >> 8) & 0xff);
    crtc(0x0d, start & 0xff);
    crtc(0x69, 0x00);
    crtc(0x31, 0x08 | ((start >> 12) & 0x30));
    crtc(0x51, (((offset >> 8) & 3) << 4) | ((start >> 18) & 3));
    if (start >> 20)
        crtc(0x69, (start >> 16) & 0x7f);
    crtc(0x3a, 0x10);
    crtc(0x67, cr67);
    gdc(5, 0x40);
    seq(4, 0x0e);
    attr(0x10, 0x41);
}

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
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline, oldline,
          c->dot_clock);
    if (book > 0.0)
        CHECK(fabs(newline - book) <= (book * 0.002 + 2.0), "%s: line period %.0f, expected %.0f", what, newline, book);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    if (getenv("SAVAGE_DBG"))
        printf("  [%s] old htotal %d hdisp %d cw %d clock %f; new htotal %d hdispend %d dots %d div %d clk %f pix8 %d skip %d\n", what,
               o->htotal, o->hdisp, o->dots_per_clock, o->clock, c->htotal, c->hdispend, c->dots, c->dot_div, c->dot_clock, c->ext.pix8,
               c->ext.dot_skip);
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

/* The picture against a tiled surface (2 KB tiles of 8x8 blocks), by savage_tiled_addr(). */
static uint32_t s2k_tiled(uint32_t base, int tiles, int x, int y, int b);

static int
picture_tiled(int bpp, uint32_t start, int tiles, int w, int h, int step, const char *what)
{
    const int b   = bytes_of(bpp);
    int       bad = 0;

    for (int y = 0; y < h; y += step)
        for (int x = 0; x < w; x += step) {
            const uint32_t e = want_at(bpp, savage_tiled_addr(start, tiles, (uint32_t) (x * b), (uint32_t) y, b));

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
    return !bad;
}

/* ---- the enhanced modes ------------------------------------------------- */

/* The BIOS's 640x480x8, 800x600x16 and 1024x768x32 (CR67 00h, 50h, D0h; the Savage3D's 800x600x16
   with one clock a pixel), against the old code and the expected line period. */
static void
test_bios_modes(void)
{
    static const struct {
        const tm_t *t;
        int         cr67;
        int         bpp;
    } modes[] = {
        { &m640, 0x00, 8 },
        { &m800, 0x50, 16 },
        { &m1024, 0xd0, 32 },
        { &m800, 0x30, 15 },
    };

    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const tm_t *t   = modes[i].t;
        const int   bpp = modes[i].bpp;
        const int   off = t->hd * 8 * bytes_of(bpp) / 8;
        char        what[64];
        int         m = 0, n = 0, r = 0;

        snprintf(what, sizeof(what), "%s x %d", t->name, bpp);
        BOTH(set_mode(t, 1, modes[i].cr67, off, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        pll_for(t->hz, &m, &n, &r);
        compare_old(what, book_line(t->ht * 8, pll_hz(m, n, r)));
        CHECK(core()->act_w == t->hd * 8, "%s: %d wide", what, core()->act_w);
        CHECK(core()->act_h == t->vd, "%s: %d high", what, core()->act_h);
        CHECK(core()->vtotal == t->vt, "%s: %d lines a frame", what, core()->vtotal);
        CHECK(main3->svga.bpp == bpp, "%s: bpp %d", what, main3->svga.bpp);
        CHECK(main3->core_bpp == twin->svga.bpp, "%s: core depth %d, the old code %d", what, main3->core_bpp, twin->svga.bpp);
        {
            /* The refresh: the PLL over the line and the frame. */
            const double hz  = (cpuclock * 4294967296.0) / (line_ticks() * (double) core()->vtotal);
            const double ref = pll_hz(m, n, r) / ((double) t->ht * 8.0 * (double) t->vt);

            CHECK(fabs(hz - ref) < ref * 0.002, "%s: %.3f Hz, %.3f expected", what, hz, ref);
        }
        picture(bpp, 0, (uint32_t) off * 8, t->hd * 8, t->vd, 3, what);
    }
}

/* The Savage3D's CR67 20h/40h: the CRTC counts two clocks a pixel at 15/16 bpp (the BIOS doubles
   the horizontal timings for 640x480x16): the same picture width and refresh as the old code,
   and the expected ones (the pixel clock is the PLL's). The Savage4 has no such mode. */
static void
test_two_clocks(void)
{
    static const int cr67s[2] = { 0x20, 0x40 };

    if (s4()) {
        /* CR67 40h on the Savage4: one clock a pixel, as 50h. */
        BOTH(set_mode(&m640, 1, 0x40, 160, 0));
        run_frames(2);
        compare_old("Savage4 CR67 40h", 0.0);
        CHECK(!main3->core_two_clk, "Savage4 CR67 40h: two clocks a pixel");
        CHECK(core()->act_w == 640, "Savage4 CR67 40h: %d wide", core()->act_w);
        return;
    }
    for (int i = 0; i < 2; i++) {
        const int bpp = (i == 0) ? 15 : 16;
        char      what[48];
        int       m = 0, n = 0, r = 0;

        snprintf(what, sizeof(what), "CR67 %02xh", cr67s[i]);
        BOTH(set_mode(&m640, 2, cr67s[i], 160, 0));
        run_frames(2);
        pll_for(m640.hz, &m, &n, &r);
        compare_old(what, book_line(m640.ht * 8, pll_hz(m, n, r)));
        CHECK(main3->core_two_clk, "%s: one clock a pixel", what);
        CHECK(core()->act_w == 640, "%s: %d wide", what, core()->act_w);
        CHECK(core()->act_h == 480, "%s: %d high", what, core()->act_h);
        picture(bpp, 0, 1280, 640, 480, 3, what);
    }
    /* 30h/50h: one clock a pixel. */
    BOTH(set_mode(&m640, 1, 0x50, 160, 0));
    run_frames(2);
    compare_old("CR67 50h", 0.0);
    CHECK(!main3->core_two_clk, "CR67 50h: two clocks a pixel");
    picture(16, 0, 1280, 640, 480, 3, "CR67 50h");
}

/* ---- the start address and the offset ----------------------------------- */

/* MM8180 26:24 (PSIDF) gives the format once a driver wrote it: on the Savage4 with CR67 bit 2,
   on the Savage3D only with CR67 3:2 = 11. */
static void
test_psidf(void)
{
    if (v->chip == SAVAGE_2000) /* no primary format of its own */
        return;
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    BOTH(mm(0x8180, 5u << 24));
    BOTH(crtc(0x67, 0x04));
    CHECK(main3->core_bpp == (s4() ? 16 : 8), "CR67 04h, PSIDF 5: %d bpp", main3->core_bpp);
    BOTH(crtc(0x67, 0x0c));
    CHECK(main3->core_bpp == 16, "CR67 0Ch, PSIDF 5: %d bpp", main3->core_bpp);
    BOTH(crtc(0x67, 0x00));
    BOTH(mm(0x8180, 0));
    BOTH(v->ps_ctrl_set = 0);
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
}

static void
test_start(void)
{
    /* CR31 5:4 and CR51 1:0 (bits 16-19 of the dword address), against the old code. */
    const uint32_t start = 0x9a120; /* dwords */

    BOTH(set_mode(&m640, 1, 0x00, 0x50, start));
    run_frames(2);
    compare_old("CR31/CR51 start", 0.0);
    picture(8, start << 2, 640, 640, 480, 3, "start from CR31 and CR51");
    {
        uint8_t r69 = crtc_in(0x69);

        CHECK((r69 & 0x7f) == ((start >> 16) & 0x7f), "CR69 reads the start's bits 16 up: %02x", r69);
    }
    /* CR69: 5 bits on the Savage3D (8 MB), 7 on the Savage4 (32 MB). Bit 5 set: on the Savage3D
       it is not there. */
    BOTH(set_mode(&m640, 1, 0x00, 0x50, 0x0120));
    BOTH(crtc(0x69, 0x21));
    run_frames(2);
    if (s4())
        picture(8, (0x210120u << 2), 640, 640, 480, 3, "CR69 bit 5 on the Savage4");
    else
        picture(8, (0x010120u << 2), 640, 640, 480, 3, "CR69 bit 5 ignored on the Savage3D");
    CHECK(core()->ext.start_hi == ((s4() ? 0x21u : 0x01u) << 16), "CR69 start bits: %x", core()->ext.start_hi);
    if (s4()) {
        BOTH(crtc(0x69, 0x41));
        run_frames(2);
        picture(8, (0x410120u << 2) & sv->vram_mask, 640, 640, 480, 3, "CR69 bit 6 on the Savage4");
        CHECK(core()->ext.start_hi == (0x41u << 16), "CR69 bit 6: %x", core()->ext.start_hi);
    }
    BOTH(crtc(0x69, 0x00));

    /* The offset's bits 8-9: CR51 5:4 (bit 6 ignored, the old code took it). */
    BOTH(set_mode(&m640, 1, 0x00, 0x150, 0));
    run_frames(2);
    compare_old("CR51 offset", 0.0);
    picture(8, 0, 0x150 * 8, 640, 480, 3, "offset bits 8-9 from CR51");
    BOTH(set_mode(&m640, 1, 0x00, 0x250, 0));
    run_frames(2);
    picture(8, 0, 0x250 * 8, 640, 480, 3, "offset bit 9 from CR51");
    BOTH(crtc(0x51, 0x40));
    run_frames(2);
    picture(8, 0, 0x50 * 8, 640, 480, 3, "CR51 bit 6 ignored");
    BOTH(crtc(0x51, 0x00));
    /* CR43 bit 2 (the ViRGE's offset bit 8) is reserved. */
    BOTH(crtc(0x43, 0x04));
    run_frames(2);
    picture(8, 0, 0x50 * 8, 640, 480, 3, "CR43 bit 2 ignored");
    BOTH(crtc(0x43, 0x00));
    /* CR13 = 0 with CR51 5:4 clear: 256 units. */
    BOTH(crtc(0x13, 0x00));
    run_frames(2);
    picture(8, 0, 0x100 * 8, 640, 480, 3, "offset 0 is 256");
    /* CR31 bit 3 clear: the VGA's own word/byte addressing (CR14 bit 6 dword here). */
    BOTH(set_mode(&m640, 1, 0x00, 0x50, 0));
    BOTH(crtc(0x31, 0x00));
    BOTH(crtc(0x14, 0x40));
    run_frames(2);
    CHECK(!core()->ext.dword, "CR31 bit 3 clear: ext.dword");
    picture(8, 0, 0x50 * 8, 640, 480, 3, "CR31 bit 3 clear, CR14 dword");
    BOTH(crtc(0x14, 0x00));
    BOTH(crtc(0x31, 0x08));
    run_frames(1);
    CHECK(core()->ext.dword, "CR31 bit 3: ext.dword");
}

/* ---- the overflow registers ---------------------------------------------- */

static void
test_overflow(void)
{
    /* A mode past 2048 pixels and 1024 lines: CR5D bits 0, 1, 2, 4 and CR5E bits 0, 1, 2, 4, 6,
       against the old code. */
    static const tm_t big = { "2560x1200", 320, 330, 340, 360, 1200, 1203, 1206, 1250, 220000000.0 };

    BOTH(set_mode(&big, 1, 0x00, 320, 0));
    BOTH(crtc(0x5e, crtc_in(0x5e) & ~0x40));
    run_frames(1);
    /* (the core's output holds 2048 dots: the picture is cut there, not the counts) */
    CHECK(core()->hdispend * 8 == twin->svga.hdisp, "CR5D: %d characters shown, the old code %d dots", core()->hdispend, twin->svga.hdisp);
    CHECK(core()->act_h == twin->svga.dispend, "CR5E: %d high, the old code %d", core()->act_h, twin->svga.dispend);
    CHECK(core()->vtotal == twin->svga.vtotal, "CR5E: %d lines, the old code %d", core()->vtotal, twin->svga.vtotal);
    CHECK(fabs(line_ticks() - (double) (twin->svga.dispontime + twin->svga.dispofftime)) < line_ticks() * 0.002, "CR5D: the line period");
    CHECK(core()->act_h == 1200, "CR5E: %d high", core()->act_h);
    {
        vgacore_t *c   = core();
        const int  ht  = c->htotal;
        const int  hd  = c->hdispend;
        const int  hbs = c->hblank_start;
        const int  hss = c->hsync_start;
        const int  vbs = c->vblank_start;
        const int  vss = c->vsync_start;
        const int  lc  = c->line_compare;
        const int  hbe = c->hblank_end;

        CHECK((ht >= 0x100) && (hd >= 0x100) && (hss >= 0x100), "CR5D bits 0/1/4: htotal %x hdispend %x hsync %x", ht, hd, hss);
        CHECK((vbs >= 0x400) && (vss >= 0x400), "CR5E bits 2/4: vblank %x vsync %x", vbs, vss);
        CHECK(lc < 0x400, "CR5E bit 6 clear: line compare %x", lc);
        /* CR5E bit 6: bit 10 of the line compare. */
        BOTH(crtc(0x5e, crtc_in(0x5e) | 0x40));
        CHECK(core()->line_compare == lc + 0x400, "CR5E bit 6: line compare %x, was %x", core()->line_compare, lc);
        /* CR5D bit 3: bit 6 of the horizontal blanking's end. */
        BOTH(crtc(0x5d, crtc_in(0x5d) ^ 0x08));
        CHECK((core()->hblank_end ^ hbe) == 0x40, "CR5D bit 3: hblank end %x, was %x", core()->hblank_end, hbe);
        BOTH(crtc(0x5d, crtc_in(0x5d) ^ 0x08));
        CHECK(core()->hblank_end_mask == 0x7f, "hblank end mask %x", core()->hblank_end_mask);
        /* CR5F: bits 10:9 of the horizontal total (1:0), display end (3:2), blank start (5:4),
           sync start (7:6), each by itself. */
        crtc(0x5f, 0x01);
        CHECK(core()->htotal == (ht + 0x200), "CR5F 1:0: htotal %x, was %x", core()->htotal, ht);
        CHECK(core()->hdispend == hd, "CR5F 1:0: hdispend %x", core()->hdispend);
        crtc(0x5f, 0x02);
        CHECK(core()->htotal == (ht + 0x400), "CR5F 1:0 = 2: htotal %x, was %x", core()->htotal, ht);
        crtc(0x5f, 0x04);
        CHECK(core()->hdispend == hd + 0x200, "CR5F 3:2: hdispend %x, was %x", core()->hdispend, hd);
        CHECK(core()->htotal == ht, "CR5F 3:2: htotal %x", core()->htotal);
        crtc(0x5f, 0x10);
        CHECK(core()->hblank_start == hbs - 1 + 0x200, "CR5F 5:4: hblank start %x, was %x", core()->hblank_start, hbs); /* (CR02 = CR01: one on, but no longer) */
        crtc(0x5f, 0x40);
        CHECK(core()->hsync_start == hss + 0x200, "CR5F 7:6: hsync start %x, was %x", core()->hsync_start, hss);
        crtc(0x5f, 0x80);
        CHECK(core()->hsync_start == hss + 0x400, "CR5F 7:6 = 2: hsync start %x, was %x", core()->hsync_start, hss);
        crtc(0x5f, 0x00);
        CHECK(core()->htotal == ht && core()->hsync_start == hss, "CR5F cleared");
    }
    /* CR5E bit 0 and 1 counted as lines (CR17 bit 2 doubles them). */
    BOTH(set_mode(&m640, 1, 0x00, 0x50, 0));
    {
        const int vt = core()->vtotal;
        const int vd = core()->vdispend;

        crtc(0x5e, 0x41);
        CHECK(core()->vtotal == vt + 0x400, "CR5E bit 0: vtotal %d, was %d", core()->vtotal, vt);
        crtc(0x5e, 0x42);
        CHECK(core()->vdispend == vd + 0x400, "CR5E bit 1: vdispend %d, was %d", core()->vdispend, vd);
        crtc(0x5e, 0x40);
    }
}

/* ---- the clock ------------------------------------------------------------ */

/* The DCLK PLL: SR29 bit 4 is N's bit 6 on both chips (the old code took it on the Savage4 only);
   bit 2 R's bit 2, bit 3 M's bit 8. */
static void
test_shape(void)
{
    static const tm_t m320 = { "320x400", 40, 41, 47, 50, 400, 412, 414, 449, 12587500.0 };

    /* CR42 bit 5: interlaced, as the old code. */
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    BOTH(crtc(0x42, 0x20));
    CHECK(core()->ext.ilace && twin->svga.interlace, "CR42 bit 5: interlace %d, the old code %d", core()->ext.ilace, twin->svga.interlace);
    BOTH(crtc(0x42, 0x00));
    CHECK(!core()->ext.ilace, "CR42 bit 5 clear: interlaced");
    /* Blanking that starts inside the display (CR02 < CR01) blanks none of it. */
    BOTH(crtc(0x02, 0x40));
    BOTH(crtc(0x15, 0x80));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 3, "CR02 and CR15 inside the display");
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    /* 320 pixels on 400 lines: each pixel shown twice, as the old code. */
    BOTH(set_mode(&m320, 1, 0x00, 40, 0));
    run_frames(2);
    /* (the old code keeps 320 and has the blit double it: the line and frame times compare) */
    CHECK(core()->act_w == 640 && core()->act_h == 400, "320x400: shown %dx%d", core()->act_w, core()->act_h);
    CHECK(fabs(line_ticks() - (double) (twin->svga.dispontime + twin->svga.dispofftime)) <= line_ticks() * 0.002 + 2.0, "320x400: the line period");
    CHECK(core()->vtotal == twin->svga.vtotal, "320x400: %d lines, the old code %d", core()->vtotal, twin->svga.vtotal);
    CHECK(core()->dot_div == 2, "320x400: dot_div %d", core()->dot_div);
    CHECK(pixel(2, 5) == pal(sv->vram[5 * 320 + 1]) && pixel(3, 5) == pal(sv->vram[5 * 320 + 1]), "320x400: pixel 1 shown at 2 and 3");
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
}

static void
test_pll(void)
{
    static const int set[][3] = { { 0x48, 0x41, 0 }, { 0x150, 0x30, 2 }, { 0x30, 0x05, 4 }, { 0x1a0, 0x48, 2 } };

    BOTH(set_mode(&m640, 1, 0x00, 0x50, 0));
    for (unsigned i = 0; i < sizeof(set) / sizeof(set[0]); i++) {
        const double hz = pll_hz(set[i][0], set[i][1], set[i][2]);
        char         what[48];

        snprintf(what, sizeof(what), "PLL M %d N %d R %d", set[i][0], set[i][1], set[i][2]);
        BOTH(pll(set[i][0], set[i][1], set[i][2]));
        run_frames(1);
        CHECK(fabs(core()->dot_clock - hz) < 1.0, "%s: %.0f Hz, %.0f expected", what, core()->dot_clock, hz);
        CHECK(main3->clock.n == set[i][1] && main3->clock.m == set[i][0] && main3->clock.r == set[i][2], "%s: N %d M %d R %d", what,
              main3->clock.n, main3->clock.m, main3->clock.r);
        compare_old(what, book_line(m640.ht * 8, hz));
    }
    /* MISC 3:2 = 0/1: the VGA's 25.175 and 28.322 MHz. */
    BOTH(out(0x3c2, 0x23));
    run_frames(1);
    CHECK(fabs(core()->dot_clock - 25175000.0) < 1.0, "MISC clock 0: %.0f Hz", core()->dot_clock);
    BOTH(out(0x3c2, 0x27));
    run_frames(1);
    CHECK(fabs(core()->dot_clock - 28322000.0) < 1.0, "MISC clock 1: %.0f Hz", core()->dot_clock);
    BOTH(out(0x3c2, 0x2f));
}

/* ---- the primary stream from MM81C0-81C8 ------------------------------------ */

/* MM81C0/81C4 with the buffer select (PBS): the Savage3D's bit 23, the Savage4's bit 25 (taken at
   VSYNC on the Savage4, at once with bit 26). */
static void
pri_start(uint32_t s0, uint32_t s1, int sel)
{
    const uint32_t pbs = s4() ? 0x02000000 : 0x00800000;

    mm(0x81c4, s1);
    mm(0x81c0, s0 | (sel ? pbs : 0) | (s4() ? 0x04000000 : 0));
}

static void
test_primary(void)
{
    const uint32_t s0 = 0x200000;
    const uint32_t s1 = 0x400000;

    if (v->chip == SAVAGE_2000) /* test_savage2000_streams() */
        return;
    /* Linear, 16 bpp, a stride of its own (CR13 says something else). */
    BOTH(set_mode(&m640, 1, 0x50, 0x50, 0));
    BOTH(crtc(0x69, 0x80));
    BOTH(pri_start(s0, s1, 0));
    BOTH(mm(0x81c8, 1536));
    run_frames(2);
    compare_old("MM81C0 linear", 0.0);
    CHECK(main3->core_fb && !main3->core_tiled, "MM81C0: core_fb %d tiled %d", main3->core_fb, main3->core_tiled);
    picture(16, s0, 1536, 640, 480, 3, "MM81C0 linear, buffer 0");
    /* The buffer select. */
    BOTH(pri_start(s0, s1, 1));
    run_frames(2);
    picture(16, s1, 1536, 640, 480, 3, s4() ? "MM81C0 bit 25: buffer 1" : "MM81C0 bit 23: buffer 1");
    if (s4()) {
        /* The Savage3D's bit (23) is an address bit on the Savage4: buffer 0, at s0 + 8 MB. */
        BOTH(mm(0x81c0, s0 | 0x00800000 | 0x04000000));
        run_frames(2);
        picture(16, s0 | 0x00800000, 1536, 640, 480, 3, "Savage4: MM81C0 bit 23 an address bit");
    } else {
        /* The Savage4's bit (25) and MM81CC bit 0 select nothing on the Savage3D. */
        BOTH(mm(0x81c0, s0 | 0x02000000));
        BOTH(mm(0x81cc, 0x01));
        run_frames(2);
        picture(16, s0, 1536, 640, 480, 3, "Savage3D: MM81C0 bit 25 and MM81CC bit 0 select nothing");
        BOTH(mm(0x81cc, 0x00));
    }
    /* A flip without bit 26 on the Savage4 waits for VSYNC; the frame takes it. */
    BOTH(pri_start(s0, s1, 0));
    run_frames(1);
    if (s4())
        BOTH(mm(0x81c0, s1));
    else
        BOTH(mm(0x81c0, s0 | 0x00800000));
    run_frames(2);
    picture(16, s1, 1536, 640, 480, 3, "a flip at the next frame");

    /* Tiled (MM81C8 bit 31, the width in tiles 29:24), 16 and 32 bpp, against savage_tiled_addr(). */
    BOTH(pri_start(s0, s1, 0));
    BOTH(mm(0x81c8, 0x80000000u | (10u << 24) | 1280));
    run_frames(2);
    CHECK(main3->core_tiled && core()->ext.fb_mapped, "MM81C8 bit 31: tiled %d mapped %d", main3->core_tiled, core()->ext.fb_mapped);
    picture_tiled(16, s0, 10, 640, 480, 1, "tiled 16 bpp");
    /* The Savage4's BCI page flip (S3's Direct3D driver) is taken at once, as the old code
       takes it: the driver clears the old front buffer right after it. */
    if (s4()) {
        int bad = 0;

        mm(0x81c0, s1);
        run_to_line(240);
        s3_savage_bci_write(v, 0xa0000000u);
        run_lines(core()->vtotal - 240);
        for (int y = 0; y < 480; y += 3)
            for (int x = 0; x < 640; x += 7) {
                const uint32_t e = want_at(16, savage_tiled_addr((y <= 240) ? s0 : s1, 10, (uint32_t) (x * 2), (uint32_t) y, 2));

                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "BCI flip at line 240: %d,%d %06x not %06x", x, y, pixel(x, y), e);
            }
        checks++;
        /* Flips part way through a line near the top (where the driver's flips land, after its
           vblank wait): that line ends from the buffer it began with, the next shows the new. */
        for (int k = 1; k <= 39 + 41; k++) {
            const int      fl = 4 + (k % 9);
            const uint32_t to = (k & 1) ? s0 : s1;
            const uint32_t fr = (k & 1) ? s1 : s0;

            run_frames(1);
            mm(0x81c0, to);
            run_to_line(fl);
            /* As while Direct3D draws: the engine has marked the buffers' pages (drawn, not skipped). */
            if (k > 9)
                memset(sv->changedvram, 2, (sv->vram_mask >> 12) + 1);
            tsc = (uint64_t) ((core()->line_start_full + (uint128_t) (line_ticks() * ((k <= 9) ? (k / 10.0) : ((k <= 39) ? ((k - 9) / 31.0) : ((520.0 + k) / 800.0))))) >> 32);
            s3_savage_bci_write(v, 0xa0000000u);
            run_lines(core()->vtotal - fl);
            bad = 0;
            for (int y = 0; y < 40; y++)
                for (int x = 0; x < 640; x++) {
                    const uint32_t e = want_at(16, savage_tiled_addr((y <= fl) ? fr : to, 10, (uint32_t) (x * 2), (uint32_t) y, 2));

                    if ((pixel(x, y) != e) && !bad++)
                        CHECK(0, "BCI flip, case %d, line %d: %d,%d %06x not %06x", k, fl, x, y, pixel(x, y), e);
                }
            checks++;
        }
        mm(0x81c0, s1);
        s3_savage_bci_write(v, 0xa0000000u);
        run_frames(1);
        picture_tiled(16, s1, 10, 640, 480, 3, "after the BCI flip");
        BOTH(pri_start(s0, s1, 0));
        run_frames(2);
    }
    /* Width 0 in tiles: the stride rounded up to whole tiles (1300 bytes: 11 tiles). */
    BOTH(mm(0x81c8, 0x80000000u | 1300));
    run_frames(2);
    picture_tiled(16, s0, 11, 640, 480, 3, "tiled 16 bpp, tiles from the stride");
    BOTH(crtc(0x67, 0xd0));
    BOTH(mm(0x81c8, 0x80000000u | (20u << 24) | 2560));
    run_frames(2);
    picture_tiled(32, s0, 20, 640, 480, 1, "tiled 32 bpp");
    /* Tiled at 8 bpp: not a tiled scan-out, linear. */
    BOTH(crtc(0x67, 0x00));
    BOTH(mm(0x81c8, 0x80000000u | (10u << 24) | 640));
    run_frames(2);
    CHECK(!main3->core_tiled, "8 bpp taken as tiled");
    picture(8, s0, 640, 640, 480, 3, "8 bpp from MM81C0, linear");
    /* No stride in MM81C8 and CR13 = 0: the line is 256 x 8 bytes. */
    BOTH(crtc(0x13, 0x00));
    BOTH(mm(0x81c8, 0));
    run_frames(2);
    picture(8, s0, 2048, 640, 480, 3, "MM81C8 stride 0, CR13 0: 2048 bytes a line");
    BOTH(crtc(0x13, 80));
    /* CR69 bit 7 clear: back to the CRTC's start. */
    BOTH(crtc(0x69, 0x00));
    run_frames(2);
    CHECK(!main3->core_fb, "CR69 bit 7 clear: core_fb");
    picture(8, 0, 640, 640, 480, 3, "CR69 bit 7 clear");
    BOTH(mm(0x81c8, 0));
    BOTH(pri_start(0, 0, 0));
}

/* ---- the pointer ------------------------------------------------------------- */

/* 64x64 at CR4C/CR4D x 1 KB, AND and XOR planes in big-endian words. Columns 0-15 AND 0 XOR 0,
   16-31 AND 0 XOR 1, 32-47 AND 1 XOR 0, 48-63 AND 1 XOR 1. */
static void
cursor_pattern(uint32_t base)
{
    for (int row = 0; row < 64; row++)
        for (int g = 0; g < 4; g++) {
            const uint32_t q   = base + row * 16 + g * 4;
            const uint16_t and = (g >= 2) ? 0xffff : 0;
            const uint16_t xor = (g & 1) ? 0xffff : 0;

            sv->vram[q]     = and >> 8;
            sv->vram[q + 1] = and & 0xff;
            sv->vram[q + 2] = xor >> 8;
            sv->vram[q + 3] = xor & 0xff;
        }
    /* Row 5 different: only its first pixel AND 0 XOR 1 (a row counts). */
    sv->vram[base + 5 * 16 + 2] = 0x80;
    sv->vram[base + 5 * 16 + 3] = 0x00;
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
cursor_colours(uint32_t fg, uint32_t bg)
{
    (void) crtc_in(0x45);
    for (int i = 0; i < 3; i++)
        crtc(0x4a, (fg >> (i * 8)) & 0xff);
    (void) crtc_in(0x45);
    for (int i = 0; i < 3; i++)
        crtc(0x4b, (bg >> (i * 8)) & 0xff);
}

static void
test_cursor(void)
{
    /* High in memory: past 8 MB on the Savage4 (its 15-bit start), the top KB pages on the 3D. */
    const uint32_t base = s4() ? 0xc12400 : 0x712400;
    const uint32_t fg = 0x123456, bg = 0xa5c3e1;
    const int      x = 200, y = 100;
    int            bad = 0;

    BOTH(set_mode(&m640, 1, 0xd0, 320, 0));
    cursor_pattern(base);
    BOTH(cursor_colours(fg, bg));
    BOTH(crtc(0x4c, (base >> 18) & 0x7f));
    BOTH(crtc(0x4d, (base >> 10) & 0xff));
    BOTH(crtc(0x46, x >> 8));
    BOTH(crtc(0x47, x & 0xff));
    BOTH(crtc(0x48, y >> 8));
    BOTH(crtc(0x49, y & 0xff));
    BOTH(crtc(0x4e, 0));
    BOTH(crtc(0x4f, 0));
    BOTH(crtc(0x55, 0x00));
    BOTH(crtc(0x45, 0x01));
    run_frames(2);
    for (int row = 0; row < 64; row++)
        for (int col = 0; col < 64; col++) {
            const uint32_t scr = want_at(32, (uint32_t) (y + row) * 2560 + (uint32_t) (x + col) * 4);
            uint32_t       e;

            if (col < 16)
                e = ((row == 5) && (col == 0)) ? fg : bg;
            else if (col < 32)
                e = fg;
            else if (col < 48)
                e = scr;
            else
                e = scr ^ 0xffffff;
            if ((pixel(x + col, y + row) != e) && !bad++)
                CHECK(0, "pointer at %d,%d: %06x not %06x", col, row, pixel(x + col, y + row), e);
        }
    checks++;
    CHECK(pixel(x - 1, y) == want_at(32, (uint32_t) y * 2560 + (uint32_t) (x - 1) * 4), "left of the pointer");
    CHECK(pixel(x, y + 64) == want_at(32, (uint32_t) (y + 64) * 2560 + (uint32_t) x * 4), "below the pointer");
    CHECK(pixel(x + 64, y) == want_at(32, (uint32_t) y * 2560 + (uint32_t) (x + 64) * 4), "right of the pointer");
    CHECK(pixel(x, y - 1) == want_at(32, (uint32_t) (y - 1) * 2560 + (uint32_t) x * 4), "above the pointer");

    /* X11 (CR55 bit 4): where AND is 1, XOR picks the colour; elsewhere the screen. */
    BOTH(crtc(0x55, 0x10));
    run_frames(2);
    bad = 0;
    for (int row = 0; row < 64; row += 3)
        for (int col = 0; col < 64; col++) {
            const uint32_t scr = want_at(32, (uint32_t) (y + row) * 2560 + (uint32_t) (x + col) * 4);
            uint32_t       e;

            if (col < 32)
                e = scr;
            else if (col < 48)
                e = bg;
            else
                e = fg;
            if ((pixel(x + col, y + row) != e) && !bad++)
                CHECK(0, "X11 pointer at %d,%d: %06x not %06x", col, row, pixel(x + col, y + row), e);
        }
    checks++;
    BOTH(crtc(0x55, 0x00));

    /* The offsets: CR4E skips columns, CR4F rows. */
    BOTH(crtc(0x4e, 20));
    BOTH(crtc(0x4f, 3));
    run_frames(2);
    CHECK(pixel(x, y) == fg, "CR4E 20: column 20 (foreground) at x: %06x", pixel(x, y));
    CHECK(pixel(x + 12, y) == want_at(32, (uint32_t) y * 2560 + (uint32_t) (x + 12) * 4), "CR4E 20: column 32 (screen) at x + 12");
    CHECK(pixel(x + 44, y) == want_at(32, (uint32_t) y * 2560 + (uint32_t) (x + 44) * 4), "CR4E 20: nothing past column 63");
    BOTH(crtc(0x4e, 0));
    run_frames(2);
    CHECK(pixel(x, y + 2) == fg && pixel(x + 1, y + 2) == bg, "CR4F 3: row 5 at y + 2: %06x %06x", pixel(x, y + 2), pixel(x + 1, y + 2));
    CHECK(pixel(x, y + 1) == bg, "CR4F 3: row 4 at y + 1: %06x", pixel(x, y + 1));
    CHECK(pixel(x, y + 60) == bg, "CR4F 3: row 63 at y + 60: %06x", pixel(x, y + 60));
    CHECK(pixel(x, y + 61) == want_at(32, (uint32_t) (y + 61) * 2560 + (uint32_t) x * 4), "CR4F 3: 61 rows");
    BOTH(crtc(0x4f, 0));

    /* Off. */
    BOTH(crtc(0x45, 0x00));
    run_frames(2);
    CHECK(pixel(x, y) == want_at(32, (uint32_t) y * 2560 + (uint32_t) x * 4), "pointer off: %06x", pixel(x, y));

    /* 16 bpp: the colours are pixels of the display's format; 8 bpp palette indices. */
    BOTH(set_mode(&m640, 1, 0x50, 160, 0));
    BOTH(cursor_colours(0xf81f, 0x07e0));
    BOTH(crtc(0x45, 0x01));
    run_frames(2);
    CHECK(pixel(x + 16, y) == (t16[0xf81f] & 0xffffff), "16 bpp foreground: %06x", pixel(x + 16, y));
    CHECK(pixel(x + 1, y) == (t16[0x07e0] & 0xffffff), "16 bpp background: %06x", pixel(x + 1, y));
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    BOTH(cursor_colours(0x33, 0x44));
    run_frames(2);
    CHECK(pixel(x + 16, y) == pal(0x33), "8 bpp foreground: %06x", pixel(x + 16, y));
    CHECK(pixel(x + 1, y) == pal(0x44), "8 bpp background: %06x", pixel(x + 1, y));
    /* 15 bpp. */
    BOTH(set_mode(&m640, 1, 0x30, 160, 0));
    BOTH(cursor_colours(0x7c1f, 0x03e0));
    run_frames(2);
    CHECK(pixel(x + 16, y) == (t15[0x7c1f] & 0xffffff), "15 bpp foreground: %06x", pixel(x + 16, y));
    /* Two clocks a pixel (the Savage3D's CR67 40h): still one pointer pixel a pixel. */
    if (!s4()) {
        BOTH(set_mode(&m640, 2, 0x40, 160, 0));
        BOTH(cursor_colours(0xf81f, 0x07e0));
        run_frames(2);
        CHECK(pixel(x + 16, y) == (t16[0xf81f] & 0xffffff) && pixel(x + 15, y) == (t16[0x07e0] & 0xffffff) &&
                  pixel(x + 31, y) == (t16[0xf81f] & 0xffffff) && pixel(x + 32, y) == want_at(16, (uint32_t) y * 1280 + (uint32_t) (x + 32) * 2),
              "two clocks a pixel: %06x %06x %06x %06x", pixel(x + 16, y), pixel(x + 15, y), pixel(x + 31, y), pixel(x + 32, y));
    }
    BOTH(crtc(0x45, 0x00));
}

/* ---- the secondary stream ------------------------------------------------------- */

static uint32_t
rgb565(uint16_t d)
{
    const int r = (d >> 11) & 31, g = (d >> 5) & 63, b = d & 31;

    return (uint32_t) (((r << 3) | (r >> 2)) << 16) | (uint32_t) (((g << 2) | (g >> 4)) << 8) | (uint32_t) ((b << 3) | (b >> 2));
}

static int
video_shown(int sx, int sy, int w, int h, uint32_t sfb)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a = sfb + (uint32_t) (y * w * 2 + x * 2);
            const uint32_t e = rgb565(sv->vram[a] | (sv->vram[a + 1] << 8));

            if (pixel(sx + x, sy + y) != e)
                bad++;
        }
    return bad;
}

static void
test_video(void)
{
    const int      sx = 100, sy = 50, w = 64, h = 40;
    const uint32_t sfb = 0x300000;
    int            bad;

    if (v->chip == SAVAGE_2000) /* test_savage2000_overlay() */
        return;
    BOTH(set_mode(&m640, 1, 0x04, 80, 0));
    BOTH(mm(0x8190, (5u << 24) | (uint32_t) w)); /* RGB 565, w pixels a line */
    BOTH(mm(0x8198, 0));
    BOTH(mm(0x81e0, 0));
    BOTH(mm(0x81e4, 0));
    BOTH(mm(0x81e8, (uint32_t) h));
    BOTH(mm(0x8184, 0));
    BOTH(mm(0x81a0, 0)); /* compose mode 0: the secondary stream over the primary */
    BOTH(mm(0x81cc, 0));
    BOTH(mm(0x81d0, sfb));
    BOTH(mm(0x81d4, sfb));
    BOTH(mm(0x81d8, (uint32_t) w * 2));
    BOTH(mm(0x81f8, ((uint32_t) (sx + 1) << 16) | (uint32_t) (sy + 1)));
    BOTH(mm(0x81fc, ((uint32_t) (w - 1) << 16) | (uint32_t) h));
    run_frames(3);
    bad = video_shown(sx, sy, w, h, sfb);
    CHECK(!bad, "CR67 3:2 = 01: the secondary stream not shown (%d pixels differ)", bad);
    CHECK(pixel(sx - 1, sy) == pal(sv->vram[sy * 640 + sx - 1]), "left of the video window: %06x", pixel(sx - 1, sy));
    CHECK(pixel(sx + w, sy) == pal(sv->vram[sy * 640 + sx + w]), "right of the video window: %06x", pixel(sx + w, sy));
    CHECK(pixel(sx, sy + h) == pal(sv->vram[(sy + h) * 640 + sx]), "below the video window: %06x", pixel(sx, sy + h));
    CHECK(pixel(sx, sy - 1) == pal(sv->vram[(sy - 1) * 640 + sx]), "above the video window: %06x", pixel(sx, sy - 1));
    /* The streams processor off (CR67 3:2 = 00): no secondary stream. */
    BOTH(crtc(0x67, 0x00));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 1, "CR67 3:2 = 00: the primary stream alone");
    /* 3:2 = 11 (full streams), at 16 bpp: shown again, over a 16 bpp primary. */
    BOTH(crtc(0x67, 0x5c));
    BOTH(crtc(0x13, 160));
    BOTH(mm(0x81f4, ((640u - 1) << 16) | 480));
    run_frames(3);
    bad = video_shown(sx, sy, w, h, sfb);
    CHECK(!bad, "CR67 3:2 = 11: the secondary stream not shown (%d pixels differ)", bad);
    CHECK(pixel(sx - 1, sy) == want_at(16, (uint32_t) sy * 1280 + (uint32_t) (sx - 1) * 2), "beside the window at 16 bpp");
    /* A moved window shows at its new place the next frame. */
    BOTH(mm(0x81f8, ((uint32_t) (sx + 41) << 16) | (uint32_t) (sy + 11)));
    run_frames(2);
    bad = video_shown(sx + 40, sy + 10, w, h, sfb);
    CHECK(!bad, "moved video window: %d pixels differ", bad);
    CHECK(core()->ext.no_border, "CR67 3:2 = 11: a border beside the streams");
    /* The primary stream's window (MM81F4) narrower and shorter than the CRTC's display. */
    BOTH(mm(0x81f4, ((512u - 1) << 16) | 400));
    run_frames(2);
    CHECK(core()->act_w == 512 && core()->act_h == 400, "MM81F4: %dx%d shown, want 512x400", core()->act_w, core()->act_h);
    BOTH(mm(0x81f4, ((640u - 1) << 16) | 480));
    run_frames(2);
    CHECK(core()->act_w == 640 && core()->act_h == 480, "MM81F4 640x480: %dx%d", core()->act_w, core()->act_h);
    {
        /* The key on the primary's index (MM8184 bit 29, 8 bpp, compose mode 5): the
           video only where the primary's own byte is the key. */
        const uint8_t key = sv->vram[(sy + 3) * 640 + sx + 5];
        int           shown = 0;

        BOTH(crtc(0x67, 0x04));
        BOTH(crtc(0x13, 80));
        BOTH(mm(0x81f8, ((uint32_t) (sx + 1) << 16) | (uint32_t) (sy + 1)));
        BOTH(mm(0x8184, 0x20000000u | key));
        BOTH(mm(0x81a0, 5u << 24));
        run_frames(3);
        bad = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t  pr = sv->vram[(sy + y) * 640 + sx + x];
                const uint32_t a  = sfb + (uint32_t) (y * w * 2 + x * 2);
                const uint32_t e  = (pr == key) ? rgb565(sv->vram[a] | (sv->vram[a + 1] << 8)) : pal(pr);

                shown += (pr == key);
                bad += (pixel(sx + x, sy + y) != e);
            }
        CHECK(shown && !bad, "MM8184 bit 29: the index key, %d pixels differ (%d keyed)", bad, shown);
        BOTH(mm(0x81a0, 0));
        BOTH(mm(0x8184, 0));
    }
    BOTH(mm(0x81fc, 0));
    BOTH(mm(0x81f4, 0));
    BOTH(crtc(0x67, 0x00));
    run_frames(2);
    CHECK(!core()->ext.no_border, "CR67 3:2 = 00 and CR33 bit 5 clear: no border");
}

/* The Savage3D's video scaling engine: a 4:2:2 picture shrunk as S3's Win9x driver has it done,
   against the mean of the area each pixel covers, in floating point. */
static double
area(uint32_t base, uint32_t stride, int step, double x, double y, double w, double h, int mx, int my)
{
    double sum = 0;

    for (int j = (int) y; j < y + h; j++)
        for (int i = (int) x; i < x + w; i++) {
            const double wx = MIN(x + w, i + 1.0) - MAX(x, (double) i);
            const double wy = MIN(y + h, j + 1.0) - MAX(y, (double) j);

            sum += wx * wy * sv->vram[base + (uint32_t) MIN(j, my) * stride + (uint32_t) (MIN(i, mx) * step)];
        }
    return sum / (w * h);
}

static void
test_scaler(void)
{
    static const struct {
        int sw, sh, dw, dh;
    } t[] = {
        { 320, 240, 200, 150 }, { 352, 240, 176, 120 }, { 320, 240, 320, 240 }, { 320, 240, 97, 31 }
    };
    const uint32_t src = 0x190000, dst = 0x1b5800;

    if (s4())
        return;
    fill_vram();
    for (unsigned n = 0; n < sizeof(t) / sizeof(t[0]); n++) {
        const int      sw = t[n].sw, sh = t[n].sh, dw = t[n].dw, dh = t[n].dh;
        const uint32_t stride = (uint32_t) sw * 2;
        const uint32_t xs = (uint32_t) ((sw * 4096 + dw - 1) / dw), ys = (uint32_t) ((sh * 4096 + dh - 1) / dh);
        const double   xr = xs / 4096.0, yr = ys / 4096.0;
        int            bad = 0;

        memset(&sv->vram[dst], 0xa5, 320 * 2 * 241);
        BOTH(v->pbd.offset = dst; v->pbd.hi = 0x00100140);
        BOTH(mm(0x48a0c, ((uint32_t) (sh - 1) << 16) | (uint32_t) (sw - 2)));
        BOTH(mm(0x48a18, src));
        BOTH(mm(0x48a28, ((uint32_t) (dw * 256 / sw) << 16) | xs));
        BOTH(mm(0x48a2c, ((uint32_t) (dh * 256 / sh) << 16) | ys));
        BOTH(mm(0x48a30, ((uint32_t) (dh - 1) << 16) | (uint32_t) (dw - 1)));
        BOTH(mm(0x48a34, stride));
        BOTH(mm(0x48a3c, 0x02800000));
        for (int y = 0; y < dh; y++)
            for (int x = 0; x < dw; x++) {
                const uint32_t d  = dst + (uint32_t) (y * 640 + x * 2);
                const double   ly = area(src, stride, 2, x * xr, y * yr, xr, yr, sw - 1, sh - 1);
                const double   lc = area(src + ((x & 1) ? 3 : 1), stride, 4, (x >> 1) * xr, y * yr, xr, yr, sw / 2 - 1, sh - 1);

                bad += (fabs(sv->vram[d] - ly) > 0.51) || (fabs(sv->vram[d + 1] - lc) > 0.51);
            }
        CHECK(!bad, "scaler %dx%d to %dx%d: %d pixels differ", sw, sh, dw, dh, bad);
        if (dw < 320)
            CHECK(sv->vram[dst + (uint32_t) dw * 2] == 0xa5, "scaler to %dx%d: wrote past the line", dw, dh);
        CHECK(sv->vram[dst + (uint32_t) dh * 640] == 0xa5, "scaler to %dx%d: wrote past the end", dw, dh);
    }
    fill_vram();
}

/* ---- what the engines write behind the core's back ------------------------------ */

/* A sum of every pixel of the 640x480 picture. */
static uint32_t
frame_sum(void)
{
    uint32_t h = 0;

    for (int y = 0; y < 480; y++)
        for (int x = 0; x < 640; x++)
            h = (h * 31u) ^ pixel(x, y);
    return h;
}

static void
test_marks(void)
{
    const uint32_t a = 20 * 640 + 200;

    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    run_frames(3);
    picture(8, 0, 640, 640, 480, 3, "before");
    /* Unmarked: the line is not drawn again (the engines always mark). */
    sv->vram[a] ^= 0x5a;
    run_frames(1);
    CHECK(pixel(200, 20) == pal(sv->vram[a] ^ 0x5a), "unmarked write drawn: %06x", pixel(200, 20));
    /* Marked: drawn. */
    sv->changedvram[a >> 12] = sv->monitor->mon_changeframecount;
    run_frames(1);
    CHECK(pixel(200, 20) == pal(sv->vram[a]), "marked write not drawn: %06x, want %06x", pixel(200, 20), pal(sv->vram[a]));
    /* The marks age a frame at a time and are gone after mon_changeframecount frames. */
    sv->changedvram[a >> 12] = 2;
    run_lines(core()->vtotal);
    CHECK(sv->changedvram[a >> 12] == 1, "change mark after a frame: %d", sv->changedvram[a >> 12]);
    run_frames(3);
    CHECK(!sv->changedvram[a >> 12], "change mark aged: %d", sv->changedvram[a >> 12]);
    /* A mark on a page past the line's own: nothing drawn there. */
    sv->vram[a + 640] ^= 0x33;
    sv->changedvram[(a + 640 + 0x10000) >> 12] = 2;
    run_frames(1);
    CHECK(pixel(200, 21) == pal(sv->vram[a + 640] ^ 0x33), "a far mark redrew a line: %06x", pixel(200, 21));
    sv->vram[a + 640] ^= 0x33;
    vgacore_invalidate(sv);
    run_frames(4);
    /* A mark on a page holding only the end of a line draws it (800x600x32: line 6 is bytes
       19200-22399, pages 4 and 5). */
    BOTH(set_mode(&m800, 1, 0xd0, 400, 0));
    run_frames(3);
    {
        const uint32_t e = 6 * 3200 + 790 * 4;
        const uint32_t was = pixel(790, 6);

        sv->vram[e] ^= 0xff;
        run_frames(1);
        CHECK(pixel(790, 6) == was, "unmarked line end drawn");
        sv->changedvram[e >> 12] = 2;
        run_frames(1);
        CHECK(pixel(790, 6) == want_at(32, e), "a mark on the line's last page: %06x, want %06x", pixel(790, 6), want_at(32, e));
    }
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    run_frames(2);
    /* Tiled: a mark anywhere in the line's tile row draws it. */
    BOTH(set_mode(&m640, 1, 0x50, 160, 0));
    BOTH(crtc(0x69, 0x80));
    BOTH(pri_start(0x200000, 0x200000, 0));
    BOTH(mm(0x81c8, 0x80000000u | (10u << 24) | 1280));
    if (v->chip == SAVAGE_2000) {
        BOTH(crtc(0x67, 0x58));
        BOTH(mm(0x81c8, 0x80000000u | (10u << 4)));
    }
    run_frames(3);
    {
        /* Line 40, pixel 300: tile row 2 (16 lines each; the Savage2000's row 1 of 32), tile 4. */
        const int      s2k  = v->chip == SAVAGE_2000;
        const uint32_t last = s2k ? ((1 * 10 + 9) * 4096) : ((2 * 10 + 9) * 2048);
        const uint32_t t    = s2k ? s2k_tiled(0x200000, 10, 300, 40, 2) : savage_tiled_addr(0x200000, 10, 300 * 2, 40, 2);
        const uint32_t e0 = want_at(16, t);

        sv->vram[t] ^= 0xff;
        run_frames(1);
        CHECK(pixel(300, 40) == e0, "unmarked tiled write drawn");
        /* The mark on the tile row's last page. */
        sv->changedvram[(0x200000 + last) >> 12] = 2;
        run_frames(1);
        CHECK(pixel(300, 40) == want_at(16, t), "marked tiled row not drawn: %06x, want %06x", pixel(300, 40), want_at(16, t));
        sv->vram[t] ^= 0xff;
        sv->changedvram[t >> 12] = 2;
        run_frames(1);
    }
    BOTH(crtc(0x69, 0x00));
    BOTH(mm(0x81c8, 0));
    /* In VGA (not enhanced) modes a mark makes the core draw the whole frame again. */
    BOTH(crtc(0x3a, 0x00));
    BOTH(gdc(5, 0x40));
    run_frames(3);
    sv->vram[0x10] ^= 0x77;
    sv->changedvram[0] = 2;
    run_frames(2);
    CHECK(!main3->core_enh, "CR3A bit 4 clear: enhanced");
    {
        const uint32_t marked = frame_sum();

        vgacore_invalidate(sv);
        run_frames(2);
        CHECK(frame_sum() == marked, "VGA mode: a marked change not drawn with the frame");
    }
    BOTH(crtc(0x3a, 0x10));
    sv->vram[0x10] ^= 0x77;
    sv->changedvram[0] = 2;
    run_frames(3);
    /* GR05 bit 6 clear (CR3A bit 4 set): not enhanced either. */
    BOTH(gdc(5, 0x00));
    CHECK(!main3->core_enh, "GR05 bit 6 clear: enhanced");
    BOTH(gdc(5, 0x40));
    CHECK(main3->core_enh, "GR05 bit 6 and CR3A bit 4: not enhanced");
}

/* ---- the interrupt, status word 2 ---------------------------------------------- */

static void
test_irq(void)
{
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    /* CR32 bit 4 clear: the retrace interrupt is not on INTA. */
    crtc(0x32, 0x00);
    crtc(0x11, 0x0c);
    crtc(0x11, 0x1c);
    run_frames(1);
    CHECK(main3->core_vint, "the core's retrace interrupt is not out");
    CHECK(!main3->irq_state, "INTA without CR32 bit 4");
    /* CR32 bit 4: on INTA. */
    crtc(0x32, 0x10);
    CHECK(main3->irq_state, "INTA with CR32 bit 4");
    CHECK(in(0x3c2) & 0x80, "3C2h bit 7 with the interrupt out");
    /* CR11 bit 4 clear: cleared. */
    crtc(0x11, 0x0c);
    CHECK(!main3->core_vint, "the retrace interrupt cleared");
    CHECK(!main3->irq_state, "INTA cleared");
    /* CR11 bit 5 set: not raised. */
    crtc(0x11, 0x3c);
    run_frames(1);
    CHECK(!main3->irq_state, "INTA with CR11 bit 5 (disabled)");
    crtc(0x11, 0x0c);
    /* MM8504's vertical sync interrupt still raises INTA, and its acknowledge clears it. */
    mm(0x8504, 0x0100);
    run_frames(1);
    CHECK(main3->irq_state, "MM8504 bit 8: INTA");
    mm(0x8504, 0x0001);
    CHECK(!main3->irq_state, "MM8504 acknowledged");
    mm(0x8504, 0);
    crtc(0x32, 0x00);
}

static void
test_status2(void)
{
    uint32_t w0, w1, w2;
    int      hc, vc;

    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    run_frames(1);
    run_to_line(100);
    w0 = mm_in(0x48c08);
    vgacore_beam(sv, &hc, &vc);
    CHECK((int) (w0 & 0x7ff) == vc, "status word 2 at line 100: %u, the beam %d", w0 & 0x7ff, vc);
    run_to_line(300);
    w1 = mm_in(0x48c08);
    CHECK((w1 & 0x7ff) == ((w0 & 0x7ff) + 200), "status word 2 at line 300: %u, was %u", w1 & 0x7ff, w0 & 0x7ff);
    CHECK((w1 >> 11) == (w0 >> 11), "the retrace count moved inside a frame");
    run_lines(core()->vtotal);
    w2 = mm_in(0x48c08);
    CHECK((w2 & 0x7ff) == (w1 & 0x7ff), "status word 2 a frame later: %u, was %u", w2 & 0x7ff, w1 & 0x7ff);
    CHECK((w2 >> 11) == (w1 >> 11) + 1, "the retrace count: %u, was %u", w2 >> 11, w1 >> 11);
}

/* ---- the ports ------------------------------------------------------------------- */

static void
test_mono(void)
{
    CHECK(io_base == 0x3b0 && io_size == 0x30, "the ports: %03xh, %d", io_base, io_size);
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    run_frames(1);
    /* Misc bit 0 clear: the CRTC at 3B4h/3B5h. */
    BOTH(out(0x3c2, 0x2e));
    out(0x3b4, 0x0a);
    out(0x3b5, 0x0b);
    CHECK(in(0x3b5) == 0x0b, "3B5h reads CR0A back: %02x", in(0x3b5));
    out(0x3d4, 0x0a);
    out(0x3d5, 0x3f);
    out(0x3b4, 0x0a);
    CHECK(in(0x3b5) == 0x0b, "3D5h written with Misc bit 0 clear: %02x", in(0x3b5));
    /* A VGA timing register through 3B5h reaches the core. */
    BOTH(out(0x3b4, 0x12); out(0x3b5, 0x8f));
    run_frames(2);
    CHECK(core()->act_h == 400, "CR12 through 3B5h: %d high", core()->act_h);
    compare_old("mono CR12", 0.0);
    /* An S3 register through 3B5h: CR69. */
    BOTH(out(0x3b4, 0x69); out(0x3b5, 0x01));
    CHECK(core()->ext.start_hi == 0x10000, "CR69 through 3B5h: %x", core()->ext.start_hi);
    BOTH(out(0x3b4, 0x69); out(0x3b5, 0x00));
    /* Input status 1 at 3BAh. */
    run_to_line(core()->vsync_start + 1);
    CHECK(in(0x3ba) & 0x08, "3BAh: no retrace in the sync");
    run_to_line(100);
    CHECK(!(in(0x3ba) & 0x08), "3BAh: retrace in the picture");
    BOTH(out(0x3c2, 0x2f));
    out(0x3d4, 0x0a);
    CHECK(in(0x3d5) == 0x0b, "3D5h reads CR0A with Misc bit 0 set: %02x", in(0x3d5));
}

/* SR1B bit 4: the DAC's 8-bit mode. */
static void
test_dac(void)
{
    seq(0x1b, 0x10);
    CHECK(sv->ramdac_type == RAMDAC_8BIT, "SR1B bit 4: the 8-bit DAC");
    seq(0x1b, 0x00);
    CHECK(sv->ramdac_type == RAMDAC_6BIT, "SR1B bit 4 clear: the 6-bit DAC");
    /* The S3's sequencer registers: SR08 unlocks them; the index takes all its bits. */
    seq(0x14, 0x5a);
    out(0x3c4, 0x14);
    CHECK(in(0x3c5) == 0x5a, "SR14 back: %02x", in(0x3c5));
    seq(0x14, 0x00);
}

/* SR1B bit 3 (gamma): 15/16 bpp fields index the palette widened by repeating their top bits
   (S3's driver loads an identity ramp and shows white as 255), 24/32 bpp bytes as they are. A
   palette unlike any ramp tells the index apart. */
static uint8_t gam[256][3];

static uint32_t
gamma_want(int bpp, uint32_t a)
{
    const uint8_t *m = sv->vram;
    int            ri, gi, bi;

    if (bpp == 16) {
        const unsigned w = m[a] | (m[a + 1] << 8);
        const unsigned r = w >> 11, g = (w >> 5) & 63, bl = w & 31;

        ri = (r << 3) | (r >> 2);
        gi = (g << 2) | (g >> 4);
        bi = (bl << 3) | (bl >> 2);
    } else {
        bi = m[a];
        gi = m[a + 1];
        ri = m[a + 2];
    }
    return makecol32(gam[ri][0], gam[gi][1], gam[bi][2]) & 0xffffff;
}

static void
test_gamma(void)
{
    static const struct {
        const tm_t *t;
        int         cr67, bpp;
    } modes[] = { { &m800, 0x50, 16 }, { &m1024, 0xd0, 32 } };

    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const tm_t *t   = modes[i].t;
        const int   bpp = modes[i].bpp;
        const int   b   = bytes_of(bpp);
        const int   off = t->hd * 8 * b / 8;
        int         bad = 0;
        char        what[64];

        snprintf(what, sizeof(what), "gamma %s x %d", t->name, bpp);
        set_mode(t, 1, modes[i].cr67, off, 0);
        seq(0x1b, 0x18);
        out(0x3c6, 0xff);
        out(0x3c8, 0);
        for (int k = 0; k < 256; k++) {
            gam[k][0] = 255 - k;
            gam[k][1] = (k * 7 + 3) & 255;
            gam[k][2] = k ^ 0x5a;
            for (int j = 0; j < 3; j++)
                out(0x3c9, gam[k][j]);
        }
        run_frames(2);
        CHECK(core()->ext.hicolor_lut == 2, "%s: hicolor_lut %d", what, core()->ext.hicolor_lut);
        for (int y = 0; y < t->vd; y += 7)
            for (int x = 0; x < t->hd * 8; x += 5) {
                const uint32_t a = (uint32_t) y * off * 8 + (uint32_t) (x * b);
                const uint32_t e = gamma_want(bpp, a);

                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
            }
        checks++;
        /* Gamma off: the plain colours again. */
        seq(0x1b, 0x10);
        run_frames(1);
        CHECK(core()->ext.hicolor_lut == 0, "%s off: hicolor_lut %d", what, core()->ext.hicolor_lut);
    }
    seq(0x1b, 0x00);
    load_pal();
}

/* ---- the CPU's window and the linear aperture ------------------------------------- */

static void
test_memory(void)
{
    const video_timing_t *t = video_timing_get(&sv->timing);
    int                   c0;
    int                   d;

    /* The linear aperture: a byte a byte, whatever the sequencer says. */
    CHECK(wr(LFB + 0x12345, 0x77, 1), "the linear aperture is there");
    CHECK(sv->vram[0x12345] == 0x77, "linear byte write: %02x", sv->vram[0x12345]);
    CHECK(rd(LFB + 0x12345, 1) == 0x77, "linear byte read");
    wr(LFB + 0x2000, 0x11223344, 4);
    CHECK(rd(LFB + 0x2000, 4) == 0x11223344, "linear dword read back: %08x", rd(LFB + 0x2000, 4));
    CHECK(sv->vram[0x2000] == 0x44 && sv->vram[0x2003] == 0x11, "linear dword: %02x %02x", sv->vram[0x2000], sv->vram[0x2003]);
    wr(LFB + 0x3001, 0xbeef, 2);
    CHECK(sv->vram[0x3001] == 0xef && sv->vram[0x3002] == 0xbe, "linear word: %02x %02x", sv->vram[0x3001], sv->vram[0x3002]);
    CHECK(rd(LFB + 0x3001, 2) == 0xbeef, "linear word read: %04x", rd(LFB + 0x3001, 2));
    wr(LFB + sv->vram_max - 4, 0xcafef00d, 4);
    CHECK(rd(LFB + sv->vram_max - 4, 4) == 0xcafef00d, "the aperture's last dword: %08x", rd(LFB + sv->vram_max - 4, 4));
    /* Chain 4 off: through the VGA's data path, as the old code (the window's path); with CR58
       bit 4 (the aperture alone) a byte a byte whatever the sequencer says. */
    BOTH(seq(4, 0x06));
    BOTH(gdc(5, 0x00));
    if (twin)
        memcpy(twin->svga.vram, sv->vram, 0x40000);
    BOTH(wr(LFB + 0x4005, 0x99, 1));
    if (twin) {
        CHECK(!memcmp(sv->vram, twin->svga.vram, 0x40000), "linear write in planar mode: not where the old code puts it");
        CHECK(rd(LFB + 0x4005, 1) == 0x99, "linear read in planar mode: %02x", rd(LFB + 0x4005, 1));
    }
    BOTH(crtc(0x58, 0x10));
    BOTH(s3_savage_updatemapping(v));
    wr(LFB + 0x4105, 0x98, 1);
    CHECK(sv->vram[0x4105] == 0x98, "CR58 bit 4, planar: linear byte write %02x", sv->vram[0x4105]);
    CHECK(rd(LFB + 0x4105, 1) == 0x98, "CR58 bit 4, planar: linear byte read");
    wr(LFB + 0x4200, 0x8899aabb, 4);
    CHECK(sv->vram[0x4200] == 0xbb && sv->vram[0x4203] == 0x88, "CR58 bit 4, planar: linear dword write");
    BOTH(crtc(0x58, 0x00));
    BOTH(s3_savage_updatemapping(v));
    BOTH(seq(4, 0x0e));
    BOTH(gdc(5, 0x40));
    /* Past the memory fitted, inside the aperture: nothing written, FFh read. */
    {
        const uint32_t past = sv->vram_max + 0x10;
        const uint8_t  b    = sv->vram[0x10];

        wr(LFB + past, 0x42, 1);
        wr(LFB + past, 0x4243, 2);
        wr(LFB + past, 0x42434445, 4);
        CHECK(sv->vram[0x10] == b, "a write past the memory wrapped");
        CHECK(rd(LFB + past, 1) == 0xff, "a byte past the memory: %02x", rd(LFB + past, 1));
        CHECK(rd(LFB + past, 2) == 0xffff, "a word past the memory: %04x", rd(LFB + past, 2));
        CHECK(rd(LFB + past, 4) == 0xffffffff, "a dword past the memory: %08x", rd(LFB + past, 4));
    }
    /* The window (CR31 bit 3: 64 KB at A0000h), banked by CR6A. */
    BOTH(crtc(0x31, 0x09));
    BOTH(s3_savage_updatemapping(v));
    CHECK(wr(0xa0010, 0x5a, 1), "the A0000h window");
    CHECK(sv->vram[0x10] == 0x5a, "window byte write: %02x", sv->vram[0x10]);
    CHECK(rd(0xa0010, 1) == 0x5a, "window byte read");
    wr(0xa0020, 0x01020304, 4);
    CHECK(sv->vram[0x20] == 0x04 && sv->vram[0x23] == 0x01, "window dword write");
    CHECK(rd(0xa0020, 4) == 0x01020304, "window dword read: %08x", rd(0xa0020, 4));
    wr(0xa0031, 0xa1b2, 2);
    CHECK(rd(0xa0031, 2) == 0xa1b2 && sv->vram[0x31] == 0xb2, "window word");
    BOTH(crtc(0x6a, 0x05));
    wr(0xa0040, 0xc3, 1);
    CHECK(sv->vram[0x50040] == 0xc3, "bank 5: %02x", sv->vram[0x50040]);
    CHECK(rd(0xa0040, 1) == 0xc3, "bank 5 read back");
    BOTH(crtc(0x6a, 0x00));

    /* The bus time: what the card's timing says, on the core as on the old code. */
    {
        static const struct {
            uint32_t a;
            int      n;
        } acc[] = { { LFB + 0x5000, 1 }, { LFB + 0x5000, 2 }, { LFB + 0x5000, 4 }, { 0xa0100, 1 }, { 0xa0100, 2 }, { 0xa0100, 4 } };

        for (unsigned i = 0; i < sizeof(acc) / sizeof(acc[0]); i++) {
            const int n  = acc[i].n;
            const int ew = (n == 4) ? t->write_l : ((n == 2) ? t->write_w : t->write_b);
            const int er = (n == 4) ? t->read_l : ((n == 2) ? t->read_w : t->read_b);
            int       dw[2], dr[2];

            for (int k = 0; k < (twin ? 2 : 1); k++) {
                use(k ? twin : main3);
                c0 = cycles;
                wr(acc[i].a, 0x5a5a5a5a, n);
                dw[k] = c0 - cycles;
                c0    = cycles;
                (void) rd(acc[i].a, n);
                dr[k] = c0 - cycles;
            }
            use(main3);
            CHECK(dw[0] == ew && dr[0] == er, "%s %d bytes: write %d read %d cycles, want %d %d", (acc[i].a >= LFB) ? "aperture" : "window",
                  n, dw[0], dr[0], ew, er);
            if (twin)
                CHECK(dw[0] == dw[1] && dr[0] == dr[1], "%s %d bytes: write %d read %d cycles, the old code %d %d",
                      (acc[i].a >= LFB) ? "aperture" : "window", n, dw[0], dr[0], dw[1], dr[1]);
        }
    }
    (void) d;

    /* The window's writes show on the core (its own marks); the aperture's through the
       write path's. */
    if (!legacy) {
        BOTH(set_mode(&m640, 1, 0x00, 80, 0));
        BOTH(crtc(0x31, 0x09));
        BOTH(s3_savage_updatemapping(v));
        run_frames(2);
        wr(0xa0000 + 30 * 640 + 7, 0x42, 1);
        wr(LFB + 31 * 640 + 9, 0x43, 1);
        wr(LFB + 32 * 640 + 8, 0x44454647, 4);
        run_frames(1);
        CHECK(pixel(7, 30) == pal(0x42), "window write shown: %06x", pixel(7, 30));
        CHECK(pixel(9, 31) == pal(0x43), "aperture write shown: %06x", pixel(9, 31));
        CHECK(pixel(8, 32) == pal(0x47) && pixel(11, 32) == pal(0x44), "aperture dword shown");
    }
}

/* ---- reset ----------------------------------------------------------------------- */

/* The S3's sequencer registers past SR04 read back what was written, as on the old code. */
static void
test_seq_kept(void)
{
    static const int idx[] = { 0x05, 0x06, 0x07, 0x0a, 0x0d, 0x14, 0x1a, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70 };
    int              bad   = 0;

    for (unsigned i = 0; i < sizeof(idx) / sizeof(idx[0]); i++) {
        uint8_t was, got, old;

        out(0x3c4, idx[i]);
        was = in(0x3c5);
        BOTH(seq(idx[i], was ^ 0x21));
        out(0x3c4, idx[i]);
        got = in(0x3c5);
        use(twin);
        out(0x3c4, idx[i]);
        old = in(0x3c5);
        use(main3);
        if ((got != old) && !bad++)
            CHECK(0, "SR%02X: %02x read back, the old code %02x", idx[i], got, old);
        BOTH(seq(idx[i], was));
    }
    checks++;
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
}

/* The window's and the aperture's reads load the VGA latches its writes use (write mode 1, planar). */
static void
test_latches(void)
{
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
    BOTH(seq(4, 0x06));
    BOTH(gdc(5, 0x00));
    BOTH(crtc(0x31, 0x09));
    BOTH(s3_savage_updatemapping(v));
    for (int p = 0; p < 4; p++)
        sv->vram[(0x700 << 2) + p] = (uint8_t) (0x10 + p);
    memset(&sv->vram[0x701 << 2], 0, 8);
    (void) rd(0xa0700, 1);
    BOTH(gdc(5, 0x01));
    wr(0xa0701, 0, 1);
    CHECK(!memcmp(&sv->vram[0x700 << 2], &sv->vram[0x701 << 2], 4), "window: write mode 1 after a window read: %02x %02x %02x %02x",
          sv->vram[(0x701 << 2)], sv->vram[(0x701 << 2) + 1], sv->vram[(0x701 << 2) + 2], sv->vram[(0x701 << 2) + 3]);
    BOTH(gdc(5, 0x00));
    (void) rd(LFB + 0x700, 1);
    BOTH(gdc(5, 0x01));
    wr(0xa0702, 0, 1);
    CHECK(!memcmp(&sv->vram[0x700 << 2], &sv->vram[0x702 << 2], 4), "window: write mode 1 after an aperture read: %02x %02x %02x %02x",
          sv->vram[(0x702 << 2)], sv->vram[(0x702 << 2) + 1], sv->vram[(0x702 << 2) + 2], sv->vram[(0x702 << 2) + 3]);
    BOTH(gdc(5, 0x40));
    BOTH(seq(4, 0x0e));
    BOTH(set_mode(&m640, 1, 0x00, 80, 0));
}

static void
test_reset(void)
{
    BOTH(set_mode(&m640, 1, 0x50, 160, 0));
    BOTH(crtc(0x69, 0x80));
    s3_savage_reset(v);
    CHECK(v->core == !legacy, "the core after a reset");
    CHECK(v->ma_ext == 0, "the start's bits after a reset: %02x", v->ma_ext);
    if (!legacy) {
        setup_regs();
        set_mode(&m640, 1, 0x00, 80, 0);
        run_frames(2);
        picture(8, 0, 640, 640, 480, 3, "after a reset");
    }
}

/* CR43 bit 7 doubles the horizontal counts in every mode: the raster and the picture are those of the plain mode with
   counts twice as large. */
static void
test_double(void)
{
    static const tm_t half = { "640x480 halved", 40, 41, 47, 50, 480, 490, 492, 525, 25175000.0 };
    static const tm_t low  = { "320x480 halved", 20, 21, 23, 25, 480, 490, 492, 525, 25175000.0 };
    static const tm_t low1 = { "320x480", 40, 42, 46, 50, 480, 490, 492, 525, 25175000.0 };
    vgacore_t        *c    = core();
    int               m = 0, n = 0, r = 0;
    char              what[96];

#define LINE    line_ticks()
#define OLDLINE ((double) twin->svga.dispontime + (double) twin->svga.dispofftime)
    pll_for(m640.hz, &m, &n, &r);
    for (int b = 0; b < 2; b++) {
        BOTH(crtc(0x33, b << 5));
        /* The enhanced modes; the last with the streams processor on and a window as wide as the screen. */
        for (int i = 0; i < 5; i++) {
            static const int cr67[5] = { 0x00, 0x50, 0xd0, 0x20, 0xdc };
            static const int bpps[5] = { 8, 16, 32, 15, 32 };
            const int        k       = (i == 3) ? 2 : 1;
            const int        off     = 640 * bytes_of(bpps[i]) / 8;

            if ((i == 3) && s4())
                continue;
            snprintf(what, sizeof(what), "CR43 bit 7, CR33 = %02x, CR67 = %02x", b << 5, cr67[i]);
            BOTH(set_mode(&half, k, cr67[i], off, 0));
            BOTH(crtc(0x43, 0x80));
            if (i == 4)
                BOTH(mm(0x81f4, (639u << 16) | 480));
            run_frames(2);
            compare_old(what, book_line(800, pll_hz(m, n, r)));
            CHECK(c->act_w == 640, "%s: %d wide", what, c->act_w);
            picture(bpps[i], 0, (uint32_t) off * 8, 640, 480, 1, what);
            BOTH(crtc(0x67, 0x00));
        }
        /* The VGA's own modes: 256 colours at two dots a pixel (as mode 13h), 16 colours, those at half the dot clock
           (SR01 bit 3), and text at 8 and 9 dots. A character clock is 16, 16, 32, 16 and 18 dots. */
        for (int m = 0; m < 5; m++) {
            static const char *const name[5] = { "256 colours", "16 colours", "16 colours, SR01 bit 3", "text, 8 dots", "text, 9 dots" };
            const int                div     = (m == 2) ? 2 : 1;
            const int                dots    = (m == 4) ? 9 : 8;
            const int                w       = 80 * dots;
            uint32_t                *ref     = malloc((size_t) w * 480 * 4);
            double                   line    = 0.0;

            for (int dbl = 0; dbl < 2; dbl++) {
                int bad = 0;

                snprintf(what, sizeof(what), "%s, CR33 = %02x, CR43 = %02x", name[m], b << 5, dbl << 7);
                BOTH(set_mode((m == 2) ? (dbl ? &low : &low1) : (dbl ? &half : &m640), 1, 0x00, 40 / div, 0));
                BOTH(crtc(0x43, dbl << 7));
                BOTH(crtc(0x3a, 0x00));
                BOTH(crtc(0x31, 0x00));
                BOTH(seq(1, ((m == 4) ? 0x00 : 0x01) | ((m == 2) ? 0x08 : 0x00)));
                BOTH(gdc(5, (m == 0) ? 0x40 : ((m >= 3) ? 0x10 : 0x00)));
                BOTH(gdc(6, (m >= 3) ? 0x0e : 0x05));
                BOTH(attr(0x10, (m == 0) ? 0x41 : ((m >= 3) ? 0x00 : 0x01)));
                BOTH(crtc(0x09, (m >= 3) ? 0x4f : 0x40));
                BOTH(crtc(0x14, (m == 0) ? 0x40 : 0x00));
                BOTH(crtc(0x17, (m >= 3) ? 0xa3 : 0xe3));
                BOTH(crtc(0x0a, 0x20));
                run_frames(2);
                CHECK(c->act_w == w, "%s: %d wide, not %d", what, c->act_w, w);
                CHECK(twin->svga.hdisp == w, "%s: the old code %d wide, not %d", what, twin->svga.hdisp, w);
                if (!dbl)
                    line = LINE;
                CHECK(fabs(LINE - line) <= (line * 0.002), "%s: line period %.0f, not %.0f", what, LINE, line);
                CHECK(fabs(OLDLINE - line) <= (line * 0.002), "%s: the old code's line period is %.3f of it", what, OLDLINE / line);
                for (int y = 0; y < 480; y++)
                    for (int x = 0; x < w; x++) {
                        if (!dbl)
                            ref[y * w + x] = pixel(x, y);
                        else if ((pixel(x, y) != ref[y * w + x]) && !bad++)
                            CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), ref[y * w + x]);
                    }
                checks++;
            }
            free(ref);
        }
        BOTH(seq(1, 0x01); gdc(5, 0x40); gdc(6, 0x05); attr(0x10, 0x41); crtc(0x0a, 0x00));
    }
#undef LINE
#undef OLDLINE
    BOTH(crtc(0x33, 0x00); crtc(0x43, 0x00));
}

/* The Savage2000's own: the PCI IDs, five BARs (512 KB, then 64 MB each), the subsystem IDs in
   CR95-CR98, the ten-bit bank (CR6A and CR42 bits 1:0) and the memory size code in CR36. */
static void
test_savage2000(void)
{
    static const uint8_t bar_hi[5] = { 0x13, 0x17, 0x1b, 0x1f, 0x23 };
    const uint32_t       lfb       = LFB;

    if (v->chip != SAVAGE_2000)
        return;
    CHECK(s3_savage_pci_read(0, 0x02, 1, v) == 0x02 && s3_savage_pci_read(0, 0x03, 1, v) == 0x91, "device ID");
    for (int i = 0; i < 5; i++) {
        const int was = s3_savage_pci_read(0, bar_hi[i], 1, v);

        for (int b = 3; b >= 0; b--)
            s3_savage_pci_write(0, bar_hi[i] - b, 1, 0xff, v);
        CHECK(s3_savage_pci_read(0, bar_hi[i], 1, v) == (i ? 0xfc : 0xff), "BAR %d bits 31:24: %02x", i, s3_savage_pci_read(0, bar_hi[i], 1, v));
        CHECK(s3_savage_pci_read(0, bar_hi[i] - 1, 1, v) == (i ? 0x00 : 0xf8), "BAR %d bits 23:16: %02x", i, s3_savage_pci_read(0, bar_hi[i] - 1, 1, v));
        for (int b = 3; b > 0; b--)
            s3_savage_pci_write(0, bar_hi[i] - b, 1, 0x00, v);
        s3_savage_pci_write(0, bar_hi[i], 1, was, v);
    }
    CHECK(s3_savage_pci_read(0, 0x24, 1, v) == 0, "no BAR 5");
    CHECK(v->bar1 == lfb, "BAR 1 back at %08x", v->bar1);
    crtc(0x95, 0x92);
    crtc(0x98, 0x59);
    CHECK(s3_savage_pci_read(0, 0x2c, 1, v) == 0x92 && s3_savage_pci_read(0, 0x2f, 1, v) == 0x59, "subsystem IDs from CR95 and CR98");
    crtc(0x6a, 0x5a);
    crtc(0x42, 0x02);
    CHECK(v->bank == 0x25a, "bank %x: CR42 after CR6A", v->bank);
    crtc(0x6a, 0x01);
    CHECK(v->bank == 0x201, "bank %x: CR6A keeps CR42's bits", v->bank);
    crtc(0x42, 0x00);
    crtc(0x6a, 0x00);
    CHECK(v->bank == 0, "bank %x: back to 0", v->bank);
}

/* A byte of a Savage2000 tiled surface: 4 KB tiles, 128 bytes by 32 lines, of 8x8-pixel blocks in
   rows; with an even number of tiles a row, the odd rows' tiles are swapped in pairs. */
static uint32_t
s2k_tiled(uint32_t base, int tiles, int x, int y, int b)
{
    const int tw = 128 / b;
    uint32_t  a  = base + (uint32_t) (((y / 32) * tiles + x / tw) ^ ((tiles % 2) ? 0 : ((y / 32) % 2))) * 4096;

    x %= tw;
    y %= 32;
    a += (uint32_t) (((y / 8) * (tw / 8) + x / 8) * 64 * b);
    return a + (uint32_t) (((y % 8) * 8 + (x % 8)) * b);
}

static void
s2k_picture(int bpp, uint32_t base, int tiles, int w, int h, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t e = want_at(bpp, s2k_tiled(base, tiles, x, y, bpp / 8));

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
}

static void
test_savage2000_streams(void)
{
    const uint32_t s0 = 0x200000, s1 = 0x400000;

    if (v->chip != SAVAGE_2000)
        return;
    BOTH(set_mode(&m640, 1, 0x50, 160, 0));
    BOTH(crtc(0x69, 0x80)); /* the Savage4's switch: nothing here */
    BOTH(mm(0x81c0, s0));
    BOTH(mm(0x81c8, 1280 << 4));
    run_frames(2);
    picture(16, 0, 1280, 640, 480, 3, "CR69 bit 7 selects nothing");
    BOTH(crtc(0x69, 0x00));
    BOTH(crtc(0x67, 0x58));
    run_frames(2);
    picture(16, s0, 1280, 640, 480, 1, "CR67 bit 3, linear");
    BOTH(mm(0x81c0, s1 | 0x04000000)); /* bit 26 is no address bit */
    run_frames(2);
    picture(16, s1, 1280, 640, 480, 3, "a flip at the next frame");
    BOTH(mm(0x81c0, s0));
    BOTH(mm(0x81c8, 1536 << 4)); /* a linear picture has the CRTC's offset */
    run_frames(2);
    picture(16, s0, 1280, 640, 480, 3, "MM81C8 is no linear stride");
    BOTH(mm(0x81c8, 0x800));
    run_frames(2);
    picture(16, s0, 1280, 640, 480, 3, "MM81C8 is no linear stride, as the Windows 9x driver has it");
    /* A longer line: what S3's NT driver writes is 11 bits of 2560 bytes. */
    BOTH(crtc(0x67, 0xd8));
    BOTH(crtc(0x13, 320 & 0xff));
    BOTH(crtc(0x51, 0x10));
    BOTH(mm(0x81c8, (2560 & 0x7ff) << 4));
    run_frames(2);
    picture(32, s0, 2560, 640, 480, 3, "a 2560-byte line");
    BOTH(crtc(0x51, 0x00));
    /* Tiled. */
    BOTH(mm(0x81c8, 0x80000000u | (20 << 4)));
    run_frames(2);
    s2k_picture(32, s0, 20, 640, 480, "tiled 32 bpp");
    BOTH(crtc(0x67, 0x58));
    BOTH(mm(0x81c8, 0x80000000u | (10 << 4)));
    run_frames(2);
    s2k_picture(16, s0, 10, 640, 480, "tiled 16 bpp");
    BOTH(mm(0x81c8, 0x80000000u)); /* 0: 64 tiles */
    run_frames(2);
    s2k_picture(16, s0, 64, 640, 480, "tiled 16 bpp, 64 tiles a row");
    if (!legacy) {
        /* A pixel drawn in a tiled picture shows: the dirty pages are the tile's. */
        const uint32_t a = s2k_tiled(s0, 64, 333, 222, 2);

        BOTH(v->svga.vram[a] ^= 0xff; v->svga.changedvram[a >> 12] = v->svga.monitor->mon_changeframecount);
        run_frames(2);
        CHECK(pixel(333, 222) == want_at(16, a), "a changed pixel of a tiled picture");
    }
    /* Bits 2 and 3 together: no Savage4 primary window (MM81F4). */
    BOTH(crtc(0x67, 0x5c));
    BOTH(mm(0x81f4, ((512u - 1) << 16) | 400));
    BOTH(mm(0x81fc, 0));
    run_frames(2);
    CHECK(core()->act_w == 640 && core()->act_h == 480, "MM81F4 taken as a window: %dx%d", core()->act_w, core()->act_h);
    BOTH(mm(0x81f4, 0));
    BOTH(mm(0x81c0, 0));
    BOTH(mm(0x81c8, 0));
    BOTH(crtc(0x67, 0x00));
}

/* BARs 2 to 4: 32 MB for each of the six tiled surfaces. */
static void
test_savage2000_aperture(void)
{
    const uint32_t ap = 0xd0000000u, s0 = 0x200000;

    if (v->chip != SAVAGE_2000)
        return;
    s3_savage_pci_write(0, 0x1b, 1, ap >> 24, v);
    CHECK(v->aperture_base == ap, "BAR 2 at %08x", v->aperture_base);
    mm(0x48c40, (1u << 29) | (16u << 23) | (s0 >> 4));                   /* 16 bpp, pitch 1024 pixels */
    mm(0x48c44, 0x80000000u | (2u << 29) | (0u << 23) | (0x400000 >> 4)); /* 32 bpp, pitch 2048, 64 tiles */
    for (int i = 0; i < 400; i++) {
        const int      x = (i * 37) % 1024, y = (i * 91) % 700, x2 = (i * 53) % 2048, y2 = (i * 17) % 300;
        const uint32_t a = s2k_tiled(s0, 16, x, y, 2), a2 = s2k_tiled(0x400000, 64, x2, y2, 4);

        wr(ap + (uint32_t) y * 2048 + (uint32_t) x * 2, 0x1234u + (uint32_t) i, 2);
        CHECK(*(uint16_t *) &sv->vram[a] == 0x1234 + i, "surface 0 at %d,%d", x, y);
        wr(ap + 0x2000000u + (uint32_t) y2 * 8192 + (uint32_t) x2 * 4, 0xabcd0000u + (uint32_t) i, 4);
        CHECK(*(uint32_t *) &sv->vram[a2] == 0xabcd0000u + (uint32_t) i, "surface 1 at %d,%d", x2, y2);
        CHECK(rd(ap + 0x2000000u + (uint32_t) y2 * 8192 + (uint32_t) x2 * 4, 4) == 0xabcd0000u + (uint32_t) i, "surface 1 read back");
    }
    /* Surfaces 2 (BAR 3) and 5 (the second half of BAR 4). */
    s3_savage_pci_write(0, 0x1f, 1, 0xd8, v);
    s3_savage_pci_write(0, 0x23, 1, 0xc0, v);
    mm(0x48c48, (1u << 29) | (16u << 23) | (s0 >> 4));
    mm(0x48c54, (1u << 29) | (16u << 23) | (0x500000 >> 4));
    wr(0xd8000000u + 70 * 2048 + 300 * 2, 0x5a5a, 2);
    wr(0xc2000000u + 70 * 2048 + 300 * 2, 0xa5a5, 2);
    CHECK(*(uint16_t *) &sv->vram[s2k_tiled(s0, 16, 300, 70, 2)] == 0x5a5a, "surface 2 in BAR 3");
    CHECK(*(uint16_t *) &sv->vram[s2k_tiled(0x500000, 16, 300, 70, 2)] == 0xa5a5, "surface 5 in BAR 4");
    s3_savage_pci_write(0, 0x1f, 1, 0, v);
    s3_savage_pci_write(0, 0x23, 1, 0, v);
    CHECK(!find(0xd8000000u) && !find(0xc0000000u), "BARs 3 and 4 off");
    mm(0x48c48, 0);
    mm(0x48c54, 0);
    mm(0x48c40, 0);
    mm(0x48c44, 0);
    s3_savage_pci_write(0, 0x1b, 1, 0, v);
    CHECK(!find(ap), "BAR 2 off");
}

/* Savage3D and Savage4: a line with its clip rectangle, as S3's Windows 98 driver sends it: 8 pixels
   from (0, 40) in a bitmap 64 pixels wide, the first 4 inside; then a rectangle, which must not have
   lost its place among the words. */
static void
test_line_clip(void)
{
    if (v->chip == SAVAGE_2000) /* test_savage2000_bci() */
        return;
    uint16_t             *px     = (uint16_t *) &sv->vram[0x310000];
    const int             s4     = v->chip == SAVAGE_4;
    static const uint32_t line[] = { 0x58f0f400u, 0x00310000u, 0x10100040u, 0x00000000u, (100u << 16) | 3u,
                                     0x12341234u, 40u << 16, 0x00000000u, 0xffffc008u };
    static const uint32_t rect[] = { 0x4bf0f400u, 0x00310000u, 0x10100040u, 0x00000000u, (100u << 16) | 3u,
                                     0x56785678u, (41u << 16) | 2u, 0x00010004u };

    memset(px, 0, 64 * 64 * 2);
    for (int i = 0; i < 9; i++)
        s3_savage_bci_write(v, line[i]);
    for (int i = 0; i < 8; i++)
        s3_savage_bci_write(v, rect[i]);
    CHECK((px[40 * 64] == 0x1234) && (px[40 * 64 + 3] == 0x1234) && (px[40 * 64 + 4] == 0), "a clipped line: %04x %04x %04x",
          px[40 * 64], px[40 * 64 + 3], px[40 * 64 + 4]);
    CHECK((px[41 * 64 + 1] == 0) && (px[41 * 64 + 2] == 0x5678) && (px[41 * 64 + 3] == 0x5678) && (px[41 * 64 + 4] == 0),
          "a clipped rectangle after it: %04x %04x %04x %04x", px[41 * 64 + 1], px[41 * 64 + 2], px[41 * 64 + 3], px[41 * 64 + 4]);
    /* The same line with NOT: the Savage4 has no colour word, though the command has the flag; the
       rectangle again. */
    s3_savage_bci_write(v, 0x5855f400u);
    for (int i = 1; i < 9; i++) {
        if ((i != 5) || !s4)
            s3_savage_bci_write(v, line[i]);
    }
    px[41 * 64 + 2] = 0;
    for (int i = 0; i < 8; i++)
        s3_savage_bci_write(v, rect[i]);
    CHECK((px[40 * 64] == 0xedcb) && (px[40 * 64 + 3] == 0xedcb) && (px[40 * 64 + 4] == 0), "a line with NOT: %04x %04x %04x",
          px[40 * 64], px[40 * 64 + 3], px[40 * 64 + 4]);
    CHECK(px[41 * 64 + 2] == 0x5678, "a rectangle after it: %04x", px[41 * 64 + 2]);

    /* The count: 3 draws three pixels, and four with bit 26 (the last pixel). */
    for (int last = 0; last < 2; last++) {
        px[43 * 64 + 3] = 0;
        for (int i = 0; i < 9; i++)
            s3_savage_bci_write(v, (i == 4) ? ((100u << 16) | 63u) : (i == 0) ? (line[0] | ((uint32_t) last << 26)) : (i == 6) ? (43u << 16) : (i == 8) ? 0xffffc003u : line[i]);
        CHECK((px[43 * 64 + 2] == 0x1234) && (px[43 * 64 + 3] == (last ? 0x1234 : 0)), "a line of 3, last %d: %04x %04x", last,
              px[43 * 64 + 2], px[43 * 64 + 3]);
    }
}

/* The command port: set registers, the event tags, the shadow status, a fill, command DMA. */
static void
test_savage2000_bci(void)
{
    if (v->chip != SAVAGE_2000)
        return;
    CHECK(mm_in(0x48c60) == 0, "MM48C60 idle: %08x", mm_in(0x48c60));
    /* Two registers of unit 5: MM81D0, 81D4. The count is one less. */
    s3_savage_bci_write(v, 0x96015074u);
    s3_savage_bci_write(v, 0x00123450u);
    s3_savage_bci_write(v, 0x00234560u);
    CHECK(SREG(v, 0x81d0) == 0x123450 && SREG(v, 0x81d4) == 0x234560, "5074h, 5075h: %08x %08x", SREG(v, 0x81d0), SREG(v, 0x81d4));
    s3_savage_bci_write(v, 0x9600304au); /* the 2D engine's write mask, MM8128 */
    s3_savage_bci_write(v, 0x00ffffffu);
    CHECK(mm_in(0x8128) == 0x00ffffff, "304Ah: %08x", mm_in(0x8128));
    s3_savage_bci_write(v, 0x9600304au);
    s3_savage_bci_write(v, 0xffffffffu);
    {
        uint16_t *px = (uint16_t *) &sv->vram[0x310000];

        /* A line with its clip rectangle: 8 pixels from (0, 40), the first 4 inside. */
        s3_savage_bci_write(v, 0x4bcc0c00u); /* the primary bitmap: 64 pixels a line at 310000h */
        s3_savage_bci_write(v, 0x00310000u);
        s3_savage_bci_write(v, 0x10100040u);
        s3_savage_bci_write(v, 0x00000000u);
        s3_savage_bci_write(v, 0x00000000u);
        s3_savage_bci_write(v, 0x58f0e800u);
        s3_savage_bci_write(v, 0x00000000u);
        s3_savage_bci_write(v, (100u << 16) | 3u);
        s3_savage_bci_write(v, 0x12341234u);
        s3_savage_bci_write(v, 40u << 16);
        s3_savage_bci_write(v, 0x00000000u);
        s3_savage_bci_write(v, 0xffffc007u);
        CHECK((px[40 * 64 + 3] == 0x1234) && (px[40 * 64 + 4] != 0x1234), "a clipped line: %04x %04x",
              px[40 * 64 + 3], px[40 * 64 + 4]);
        /* A pattern in the primary bitmap (its first 8 pixels): its own word, then rectangles. */
        for (int i = 0; i < 64; i++)
            px[i] = 0x4000 + i;
        s3_savage_bci_write(v, 0x4bf00804u);
        s3_savage_bci_write(v, 0x00000000u);
        s3_savage_bci_write(v, (48u << 16) | 1u);
        s3_savage_bci_write(v, 0x00010002u);
        s3_savage_bci_write(v, (48u << 16) | 5u);
        s3_savage_bci_write(v, 0x00010002u);
        CHECK((px[48 * 64 + 1] == 0x4001) && (px[48 * 64 + 6] == 0x4006), "a bitmap pattern: %04x %04x",
              px[48 * 64 + 1], px[48 * 64 + 6]);
    }
    s3_savage_bci_write(v, 0x98000123u);
    s3_savage_bci_write(v, 0x99000456u);
    CHECK(mm_in(0x48c68) == 0x04560123u, "event tags: %08x", mm_in(0x48c68));
    s3_savage_bci_write(v, 0x98400001u);
    CHECK(mm_in(0x48c68) == 0x00010123u, "event tag 1 by bit 22: %08x", mm_in(0x48c68));
    /* 3D draws: exactly their vertices are passed over, even when these look like commands. */
    static const uint32_t draws[][2] = {
        { 0x840407f4u, 4 * 5 },        /* a fan: X Y Z W, diffuse */
        { 0x80030664u, 3 * 10 },       /* a list: with specular and two coordinate pairs */
        { 0x82140772u, 20 * 9 },       /* a strip: X Y Z, normal, diffuse, a coordinate pair */
        { 0x84ff0764u, 255 * 8 },      /* the longest */
        { 0x880307f4u, 2 },            /* three indices */
        { 0x840007f4u, 0 }             /* no vertices */
    };
    for (int i = 0; i < 6; i++) {
        s3_savage_bci_write(v, draws[i][0]);
        for (uint32_t j = 0; j < draws[i][1]; j++)
            s3_savage_bci_write(v, 0x98000fffu);
        const uint32_t during = mm_in(0x48c68);
        s3_savage_bci_write(v, 0x98000300u + i);
        CHECK((during != 0x00010fffu) && (mm_in(0x48c68) == 0x00010300u + i), "after draw %08x: %08x, %08x", draws[i][0], during,
              mm_in(0x48c68));
    }
    /* The shadow status. */
    memset(pc_ram, 0xee, sizeof(pc_ram));
    mm(0x48a30, 0x00100000u);
    s3_savage_bci_write(v, 0x98000200u);
    CHECK(pc_ram[0] == 0xeeeeeeeeu, "shadow status written while off");
    mm(0x48c18, 0x00380000u);
    s3_savage_bci_write(v, 0x98000201u);
    CHECK(pc_ram[0] == 0 && pc_ram[2] == 0x00010201u, "shadow: %08x %08x %08x", pc_ram[0], pc_ram[1], pc_ram[2]);
    CHECK(mm_in(0x48c18) == 0x00380000u && mm_in(0x48a30) == 0x00100000u, "MM48C18, 48A30 read back");
    /* Solid fills through the global bitmap, linear and tiled, at 8, 16 and 32 bpp, from command DMA. */
    for (int k = 0; k < 6; k++) {
        const int      b    = 1 << (k >> 1), tiled = k & 1, st = 1024;
        const uint32_t base = 0x300000, col = 0xa5c3b796u & (0xffffffffu >> (32 - 8 * b));
        uint32_t      *p    = &pc_ram[0x1000 / 4];
        int            bad  = 0;

        memset(&sv->vram[base], 0, 0x400000);
        mm(0x8168, base);
        mm(0x816c, ((uint32_t) (8 * b) << 16) | (uint32_t) st | (tiled ? 0x01000000u : 0) | 0x9u);
        for (int i = 0; i < 8; i++)
            p[i] = 0xc0000000u;
        p[0] = 0x4bcc8000u; /* rectangle, left to right and down, solid source, ROP CCh, a colour */
        p[1] = col;
        p[2] = (45u << 16) | 71u;
        p[3] = (90u << 16) | 333u;
        s3_savage_bci_write(v, 0xa8000000u | (0x00101000u >> 5) | 0);
        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 600; x++) {
                const uint32_t a = tiled ? s2k_tiled(base, st * b / 128, x, y, b) : (base + (uint32_t) ((y * st + x) * b));
                uint32_t       g = 0;

                memcpy(&g, &sv->vram[a], (size_t) b);
                bad += g != (((x >= 71) && (x < 71 + 333) && (y >= 45) && (y < 45 + 90)) ? col : 0);
            }
        CHECK(!bad, "fill at %d bpp, %s: %d pixels wrong", 8 * b, tiled ? "tiled" : "linear", bad);
    }
    /* DMA of whole pages (E8h), then the rest: a host picture of 64x40 at 32 bpp, 2.5 pages. */
    {
        uint32_t *p   = &pc_ram[0x4000 / 4];
        int       bad = 0;

        mm(0x8168, 0x300000);
        mm(0x816c, (32u << 16) | 1024u | 9u);
        p[0] = 0x4bcc0040u; /* the source from the command port, in colour */
        p[1] = (10u << 16) | 20u;
        p[2] = (40u << 16) | 64u;
        for (int i = 0; i < 64 * 40; i++)
            p[3 + i] = 0x01000000u + (uint32_t) i;
        for (int i = 3 + 64 * 40; i < 2568; i++)
            p[i] = 0xc0000000u;
        s3_savage_bci_write(v, 0xe8000000u | (0x00104000u >> 5) | 1);
        s3_savage_bci_write(v, 0xa8000000u | (0x00106000u >> 5) | 0x40);
        for (int i = 0; i < 64 * 40; i++)
            bad += *(uint32_t *) &sv->vram[0x300000 + ((10 + i / 64) * 1024 + 20 + i % 64) * 4] != 0x01000000u + (uint32_t) i;
        CHECK(!bad, "DMA of pages: %d pixels wrong", bad);
    }
    /* Text goes on after a register write: an 8x1 glyph before and after it. */
    {
        const uint8_t *q = &sv->vram[0x300000 + 200 * 1024];

        mm(0x816c, (8u << 16) | 1024u | 9u);
        memset(&sv->vram[0x300000 + 200 * 1024], 0, 1024);
        s3_savage_bci_write(v, 0x6bcc8260u);
        s3_savage_bci_write(v, 0x00000055u);
        s3_savage_bci_write(v, (200u << 16) | 30u);
        s3_savage_bci_write(v, 0x01080000u); /* no offset, 8 wide, 1 high */
        s3_savage_bci_write(v, 0x000000ffu);
        s3_savage_bci_write(v, 0x9000304au);
        s3_savage_bci_write(v, 0xffffffffu);
        s3_savage_bci_write(v, (200u << 16) | 60u);
        s3_savage_bci_write(v, 0x01080000u); /* no offset, 8 wide, 1 high */
        s3_savage_bci_write(v, 0x000000ffu);
        CHECK(q[30] == 0x55 && q[37] == 0x55 && q[38] == 0, "a glyph: %02x %02x %02x", q[30], q[37], q[38]);
        CHECK(q[60] == 0x55 && q[67] == 0x55 && q[68] == 0, "a glyph after a register write: %02x %02x %02x", q[60], q[67], q[68]);
    }
    /* A 3D command and its data are passed over; the next command runs. */
    s3_savage_bci_write(v, 0x800107ffu); /* one vertex, X and Y */
    s3_savage_bci_write(v, 0x3f800000u);
    s3_savage_bci_write(v, 0x3f800000u);
    s3_savage_bci_write(v, 0x98000777u);
    CHECK((mm_in(0x48c68) & 0xffff) == 0x777, "after a 3D command: tag %08x", mm_in(0x48c68));
    mm(0x48c18, 0);
    mm(0x48a30, 0);
}

static uint32_t
s2k_yuv(int y, int u, int w)
{
    /* The drivers' values, in floating point. */
    const double l = y * 146.0 / 128 - 1846.0 / 128;
    const double r = l + (w - 128) * 100.0 / 64;
    const double g = l + (w - 128) * -102.0 / 128 + (u - 128) * -49.0 / 128;
    const double b = l + (u - 128) * 126.0 / 64;
    const double c[3] = { r, g, b };
    uint32_t     o = 0;

    for (int i = 0; i < 3; i++)
        o = (o << 8) | (uint32_t) (c[i] < 0 ? 0 : c[i] > 255 ? 255 : floor(c[i] + 0.5));
    return o;
}

static int
s2k_near(uint32_t a, uint32_t b)
{
    for (int i = 0; i < 24; i += 8)
        if (abs((int) ((a >> i) & 255) - (int) ((b >> i) & 255)) > 1)
            return 0;
    return 1;
}

static void
test_savage2000_overlay(void)
{
    const int      sx = 100, sy = 50, w = 64, h = 40;
    const uint32_t sfb = 0x300000, cb = 0x310000, cr = 0x320000;
    int            bad;

    if (v->chip != SAVAGE_2000)
        return;
    BOTH(set_mode(&m640, 1, 0x04, 80, 0));
    BOTH(mm(0x8190, 5u << 24)); /* 565 */
    BOTH(mm(0x8184, 0));
    BOTH(mm(0x8194, 0));
    BOTH(mm(0x81a8, ((uint32_t) w << 16) | (uint32_t) h));
    BOTH(mm(0x81a0, 0x10000));
    BOTH(mm(0x81e8, 0x10000));
    BOTH(mm(0x81d0, sfb));
    BOTH(mm(0x81d4, cb));
    BOTH(mm(0x81ec, cr));
    BOTH(mm(0x81d8, (uint32_t) w * 2));
    BOTH(mm(0x81f8, ((uint32_t) sx << 16) | (uint32_t) sy));
    BOTH(mm(0x81fc, ((uint32_t) w << 16) | (uint32_t) h));
    BOTH(mm(0x8198, 0x00640092));
    BOTH(mm(0x819c, 0x019a0000));
    BOTH(mm(0x81e0, 0x000001cf));
    BOTH(mm(0x81e4, 0xf8ca007e));
    run_frames(3);
    bad = video_shown(sx, sy, w, h, sfb);
    CHECK(!bad, "565 overlay: %d pixels differ", bad);
    CHECK(pixel(sx - 1, sy) == pal(sv->vram[sy * 640 + sx - 1]), "left of the window: %06x", pixel(sx - 1, sy));
    CHECK(pixel(sx + w, sy) == pal(sv->vram[sy * 640 + sx + w]), "right of the window: %06x", pixel(sx + w, sy));
    CHECK(pixel(sx, sy + h) == pal(sv->vram[(sy + h) * 640 + sx]), "below the window: %06x", pixel(sx, sy + h));
    CHECK(pixel(sx, sy - 1) == pal(sv->vram[(sy - 1) * 640 + sx]), "above the window: %06x", pixel(sx, sy - 1));
    /* Doubled: every other pixel is a source pixel. */
    BOTH(mm(0x81a0, 0x8000));
    BOTH(mm(0x81e8, 0x8000));
    BOTH(mm(0x81fc, ((uint32_t) (2 * w) << 16) | (uint32_t) (2 * h)));
    run_frames(3);
    bad = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a = sfb + (uint32_t) (y * w * 2 + x * 2);

            bad += pixel(sx + 2 * x, sy + 2 * y) != rgb565(sv->vram[a] | (sv->vram[a + 1] << 8));
        }
    CHECK(!bad, "565 overlay doubled: %d source pixels differ", bad);
    BOTH(mm(0x81a0, 0x10000));
    BOTH(mm(0x81e8, 0x10000));
    BOTH(mm(0x81fc, ((uint32_t) w << 16) | (uint32_t) h));
    /* YUY2, UYVY, YV12: at even pixels, where the chroma is the sample's own. */
    for (int k = 0; k < 3; k++) {
        static const uint32_t ctl[3] = { 1u << 24, 9u << 24, 4u << 24 };

        BOTH(mm(0x8190, ctl[k]));
        BOTH(mm(0x81d8, (k == 2) ? ((uint32_t) (w / 2) << 16 | (uint32_t) w) : (uint32_t) (w * 2)));
        run_frames(3);
        bad = 0;
        for (int y = 0; y < h; y += (k == 2) ? 2 : 1)
            for (int x = 0; x < w; x += 2) {
                const uint8_t *q = &sv->vram[sfb + (uint32_t) (y * w * 2 + x * 2)];
                uint32_t       e;

                if (k == 0)
                    e = s2k_yuv(q[0], q[1], q[3]);
                else if (k == 1)
                    e = s2k_yuv(q[1], q[0], q[2]);
                else
                    e = s2k_yuv(sv->vram[sfb + (uint32_t) (y * w + x)], sv->vram[cb + (uint32_t) (y / 2 * w / 2 + x / 2)],
                                sv->vram[cr + (uint32_t) (y / 2 * w / 2 + x / 2)]);
                if (!s2k_near(pixel(sx + x, sy + y), e) && !bad++)
                    CHECK(0, "YUV format %d at %d,%d: %06x not %06x", k, x, y, pixel(sx + x, sy + y), e);
            }
        checks++;
    }
    /* YUY2 and UYVY stretched with both filters: the same picture from lines, which are read directly, and from tiles. */
    for (int k = 0; k < 2; k++) {
        static uint32_t was[90][150];
        const uint32_t  tfb = 0x330000;

        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                memcpy(&sv->vram[s2k_tiled(tfb, 4, x, y, 2)], &sv->vram[sfb + (uint32_t) (y * w * 2 + x * 2)], 2);
        BOTH(mm(0x818c, 0));
        BOTH(mm(0x81a0, 0x10000 * w / 150));
        BOTH(mm(0x81e8, 0x10000 * h / 90));
        BOTH(mm(0x81fc, (150u << 16) | 90u));
        bad = 0;
        for (int tiled = 0; tiled < 2; tiled++) {
            BOTH(mm(0x8190, (tiled ? 0x20000000u : 0) | (k ? 9u : 1u) << 24));
            BOTH(mm(0x81d0, tiled ? tfb : sfb));
            BOTH(mm(0x81d8, tiled ? (4u << 4) : (uint32_t) (w * 2)));
            run_frames(3);
            for (int y = 0; y < 90; y++)
                for (int x = 0; x < 150; x++) {
                    if (tiled)
                        bad += pixel(sx + x, sy + y) != was[y][x];
                    was[y][x] = pixel(sx + x, sy + y);
                }
        }
        CHECK(!bad, "%s stretched: %d pixels differ between lines and tiles", k ? "UYVY" : "YUY2", bad);
        BOTH(mm(0x81d0, sfb));
        BOTH(mm(0x81a0, 0x10000));
        BOTH(mm(0x81e8, 0x10000));
        BOTH(mm(0x81fc, ((uint32_t) w << 16) | (uint32_t) h));
    }
    /* A tiled 16 bpp source, from 32,8 in it. */
    BOTH(mm(0x8190, 0x20000000u | (5u << 24)));
    BOTH(mm(0x81d8, 4u << 4));
    BOTH(mm(0x818c, (32u << 16) | 8u));
    run_frames(3);
    bad = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a = s2k_tiled(sfb, 4, x + 32, y + 8, 2);

            bad += pixel(sx + x, sy + y) != rgb565(sv->vram[a] | (sv->vram[a + 1] << 8));
        }
    CHECK(!bad, "tiled overlay: %d pixels differ", bad);
    BOTH(mm(0x8190, 5u << 24));
    BOTH(mm(0x81d8, (uint32_t) w * 2));
    BOTH(mm(0x818c, 0));
    /* The destination key: the video only where the desktop has the key's index. */
    {
        const uint8_t key   = sv->vram[(sy + 3) * 640 + sx + 5];
        int           shown = 0;

        BOTH(mm(0x8184, 0x47000000u | key));
        BOTH(mm(0x8194, key));
        run_frames(3);
        bad = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t  pr = sv->vram[(sy + y) * 640 + sx + x];
                const uint32_t a  = sfb + (uint32_t) (y * w * 2 + x * 2);
                const uint32_t e  = (pr == key) ? rgb565(sv->vram[a] | (sv->vram[a + 1] << 8)) : pal(pr);

                shown += (pr == key);
                bad += (pixel(sx + x, sy + y) != e);
            }
        CHECK(shown && !bad, "destination key: %d pixels differ (%d keyed)", bad, shown);
        BOTH(mm(0x8184, 0));
        BOTH(mm(0x8194, 0));
    }
    BOTH(crtc(0x67, 0x00));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 1, "CR67 bit 2 off: no overlay");
    BOTH(mm(0x81fc, 0));
}

/* ---- the Savage2000's 3D engine ---- */

#define S3D_FB 0x100000u /* the target, 4 tiles of 32 lines a row: 256 x 256 at 16 bpp, 128 at 32 */
#define S3D_ZB 0x140000u
#define S3D_TX 0x180000u
#define S3D_PL 0x1f0000u

static int s3d_32; /* target and depth buffer of 32 bits a pixel */

typedef struct {
    float    x, y, z, w;
    uint32_t c, s;
    float    u, v, u1, v1;
} s3d_vtx_t;

static void
s3d_reg(uint32_t r, uint32_t val)
{
    s3_savage_bci_write(v, 0x96000000u | r);
    s3_savage_bci_write(v, val);
}

static uint32_t
s3d_f(float f)
{
    uint32_t u;

    memcpy(&u, &f, 4);
    return u;
}

/* Vertices with everything but the normal: X Y Z W, diffuse, specular, two coordinate pairs. */
static void
s3d_draw(int type, const s3d_vtx_t *p, int n)
{
    s3_savage_bci_write(v, 0x80000664u | ((uint32_t) (type & 3) << 25) | ((uint32_t) (type & 0x100) << 16) | ((uint32_t) n << 16));
    for (int i = 0; i < n; i++) {
        const uint32_t d[10] = { s3d_f(p[i].x), s3d_f(p[i].y), s3d_f(p[i].z), s3d_f(p[i].w), p[i].c, p[i].s,
                                 s3d_f(p[i].u), s3d_f(p[i].v), s3d_f(p[i].u1), s3d_f(p[i].v1) };

        for (int k = 0; k < 10; k++)
            s3_savage_bci_write(v, d[k]);
    }
}

static uint32_t
s3d_get(int x, int y)
{
    if (s3d_32)
        return *(uint32_t *) &sv->vram[s2k_tiled(S3D_FB, 4, x, y, 4)];
    return *(uint16_t *) &sv->vram[s2k_tiled(S3D_FB, 4, x, y, 2)];
}

static uint32_t
s3d_getz(int x, int y)
{
    if (s3d_32)
        return *(uint32_t *) &sv->vram[s2k_tiled(S3D_ZB, 4, x, y, 4)];
    return *(uint16_t *) &sv->vram[s2k_tiled(S3D_ZB, 4, x, y, 2)];
}

static void
s3d_clear(uint32_t c, uint32_t z)
{
    for (uint32_t a = 0; a < 0x20000; a += s3d_32 ? 4 : 2) {
        if (s3d_32) {
            *(uint32_t *) &sv->vram[S3D_FB + a] = c;
            *(uint32_t *) &sv->vram[S3D_ZB + a] = z;
        } else {
            *(uint16_t *) &sv->vram[S3D_FB + a] = c;
            *(uint16_t *) &sv->vram[S3D_ZB + a] = z;
        }
    }
}

/* Plain drawing: diffuse only, no depth test, clipped to 128 x 128. */
static void
s3d_init(int bits32)
{
    s3d_32 = bits32;
    for (uint32_t r = 0x4140; r <= 0x41b6; r++)
        s3d_reg(r, 0);
    s3d_reg(0x413c, 0xd682959fu);
    s3d_reg(0x413d, 0x959fa607u);
    s3d_reg(0x413e, 0xa607d682u);
    s3d_reg(0x413f, 0x88778877u);
    s3d_reg(0x4164, 0xe40048c0u);
    s3d_reg(0x4166, ((S3D_FB >> 4) & 0x7fffffc0u) | (bits32 ? 0x80000004u : 4));
    s3d_reg(0x416a, 0x04000000u);
    s3d_reg(0x416b, 0x08000000u | (127u << 11) | 127u);
    s3d_reg(0x416c, 0x02010000u | (S3D_ZB >> 12) | (bits32 ? 0x80000000u : 0));
    s3d_reg(0x416d, 0x00000fa7u);
    s3d_reg(0x4180, 0x0380ff10u);
    s3d_reg(0x4181, 0x1001u);
    s3d_reg(0x4182, S3D_PL | 3);
    s3d_reg(0x41b3, 0x40600002u); /* diffuse */
    s3d_reg(0x41b4, 0x00206002u);
    s3d_reg(0x41b5, 0x40600002u);
    s3d_reg(0x41b6, 0x00206002u);
}

/* A square fan with one colour, 16 to 48 both ways, coordinates 0 to 1. */
static void
s3d_square(uint32_t c, uint32_t s, float z)
{
    const s3d_vtx_t q[4] = {
        { 16, 16, z, 1, c, s, 0, 0, 0, 0 }, { 48, 16, z, 1, c, s, 1, 0, 1, 0 },
        { 48, 48, z, 1, c, s, 1, 1, 1, 1 }, { 16, 48, z, 1, c, s, 0, 1, 0, 1 }
    };

    s3d_draw(2, q, 4);
}

static uint32_t
s3d_565(uint32_t c)
{
    return ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
}

static int
s3d_near(uint32_t a, uint32_t b, int tol)
{
    for (int sh = 0; sh < 32; sh += 8) {
        if (abs((int) ((a >> sh) & 0xff) - (int) ((b >> sh) & 0xff)) > tol)
            return 0;
    }
    return 1;
}

/* Texture unit n: a texture of 2^wl x 2^hl, format f, one level. */
static void
s3d_tex(int n, uint32_t ctrl, int wl, int hl, int f, uint32_t addr)
{
    const uint32_t r = 0x4183u + (uint32_t) n * 12;

    s3d_reg(r, 0x00800000u | ctrl | ((uint32_t) MAX(wl, hl) << 6));
    s3d_reg(r + 1, (uint32_t) (wl | (hl << 4) | (f << 8)));
    for (uint32_t i = 0; i < 10; i++)
        s3d_reg(r + 2 + i, addr);
}

/* Where a texel is, from the bits S3's drivers put it at: field widths and positions by texel size. */
static uint32_t
s3d_texel_at(int bits, int w, int h, int x, int y)
{
    const int tw = (bits == 32) ? 32 : ((bits == 4) ? 128 : 64);
    const int th = (bits == 32 || bits == 16) ? 32 : 64;
    const int bw = (bits == 8) ? 16 : 8; /* the unit that goes line by line */
    const int cw = MAX(MIN(w, tw), ((bits <= 8) || (bits == 88)) ? 16 : 8), ch = MAX(MIN(h, th), (bits == 4) ? 16 : 8);
    const int nt = MAX(w / cw, 1);
    const int tx = x % cw, ty = y % ch;
    uint32_t  a, tile;

    if (bits == 4) { /* 16 x 16 texels are 4 x 4 blocks of 8 bytes */
        a = (uint32_t) (((ty / 16) * (cw / 16) + tx / 16) * 128 + ((ty % 16) / 4) * 32 + ((tx % 16) / 4) * 8);
        tile = (uint32_t) (cw * ch / 2);
    } else if (bits == 88) { /* 16 x 8 texels are 4 x 2 blocks of 16 bytes */
        a = (uint32_t) (((ty / 8) * (cw / 16) + tx / 16) * 128 + ((ty % 8) / 4) * 64 + ((tx % 16) / 4) * 16);
        tile = (uint32_t) (cw * ch);
    } else {
        a = (uint32_t) (((ty / 8) * (cw / bw) + tx / bw) * bw * 8 + (ty % 8) * bw + tx % bw) * (uint32_t) (bits / 8);
        tile = (uint32_t) (cw * ch * bits / 8);
    }
    a += (uint32_t) ((y / ch) * nt + x / cw) * tile;
    if ((w > tw) && (h > th) && ((y / ch) & 1))
        a ^= 4096;
    return a;
}

static void
test_savage2000_3d(void)
{
    if (v->chip != SAVAGE_2000)
        return;

    for (int b32 = 0; b32 < 2; b32++) {
        const uint32_t bg = b32 ? 0x00102030u : 0x1234u;
        int            in = 0, out = 0;

        /* Which pixels a square covers: 16 to 47, both triangles once (added on black). */
        s3d_init(b32);
        s3d_clear(bg, 0);
        s3d_square(0xff40c080u, 0, 0.5f);
        for (int y = 0; y < 128; y++) {
            for (int x = 0; x < 128; x++) {
                const int is = (x >= 16) && (x < 48) && (y >= 16) && (y < 48);
                const uint32_t want = is ? (b32 ? 0xff40c080u : s3d_565(0xff40c080u)) : bg;

                if (s3d_get(x, y) != want)
                    is ? in++ : out++;
            }
        }
        CHECK(!in && !out, "a square at %d bpp: %d pixels wrong inside, %d outside", b32 ? 32 : 16, in, out);
        s3d_clear(0, 0);
        s3d_reg(0x4180, 0x0390ff11u); /* one, one */
        s3d_square(0xff080808u, 0, 0.5f);
        in = 0;
        for (int i = 0; i < 32; i++)
            in += (s3d_get(16 + i, 16 + i) != (b32 ? 0xff080808u : s3d_565(0x080808u))) + (s3d_get(16 + i, 47 - i) != (b32 ? 0xff080808u : s3d_565(0x080808u)));
        CHECK(!in, "the diagonals drawn once: %d wrong", in);

        /* The clip rectangle, both corners inside it. */
        s3d_init(b32);
        s3d_clear(bg, 0);
        s3d_reg(0x416a, 0x04000000u | (20u << 11) | 18u);
        s3d_reg(0x416b, 0x08000000u | (40u << 11) | 30u);
        s3d_square(0xffffffffu, 0, 0.5f);
        CHECK(s3d_get(18, 20) != bg && s3d_get(30, 40) != bg && s3d_get(17, 20) == bg && s3d_get(18, 19) == bg &&
                  s3d_get(31, 40) == bg && s3d_get(30, 41) == bg, "clip rectangle");
        /* The Direct3D drivers' bottom is the row after the last. */
        s3d_reg(0x416a, 0x05000000u);
        s3d_reg(0x416b, 0x08000000u | (40u << 11) | 127u);
        for (int d3d = 0; d3d < 2; d3d++) {
            s3d_reg(0x4167, d3d ? 0x00249249u : 0);
            s3d_clear(0, 0xffff);
            s3d_square(0xffffffffu, 0, 0.25f);
            CHECK(s3d_get(20, 39) != 0, "the last row is not drawn (%d)", d3d);
            CHECK((s3d_get(20, 40) != 0) == !d3d, "the row at the bottom value: %x (%d)", s3d_get(20, 40), d3d);
        }
        s3d_reg(0x4167, 0);
        s3d_reg(0x416b, 0xf8000000u | (127u << 11) | 127u);
        s3d_clear(bg, 0);
        s3d_square(0xffffffffu, 0, 0.5f);
        CHECK(s3d_get(30, 30) == bg, "colour writes off");

        /* The depth tests, less one in 2:0; the write is 416Ch bit 17. */
        for (int f = 0; f < 8; f++) {
            for (int k = 0; k < 3; k++) {
                static const int pass[8][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 0, 0, 1 }, { 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } };
                const float    z   = 0.25f * (float) (k + 1);
                const uint32_t mid = (uint32_t) (0.5 * (b32 ? 16777215.0 : 65535.0)), zw = (uint32_t) (z * (b32 ? 16777215.0 : 65535.0));

                s3d_init(b32);
                s3d_clear(bg, mid | (b32 ? 0x77000000u : 0));
                s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
                s3d_reg(0x416d, 0x00000fa0u | (uint32_t) f);
                s3d_square(0xffffffffu, 0, z);
                CHECK((s3d_get(20, 20) != bg) == pass[f][k], "depth test %d with %d", f, k);
                CHECK(s3d_getz(20, 20) == ((pass[f][k] ? zw : mid) | (b32 ? 0x77000000u : 0)), "depth written, test %d with %d: %x", f, k, s3d_getz(20, 20));
            }
        }
        s3d_init(b32);
        s3d_clear(bg, 0x1111);
        s3d_reg(0x416d, 0x00000fa4u);
        s3d_square(0xffffffffu, 0, 0.75f);
        CHECK(s3d_get(20, 20) != bg && s3d_getz(20, 20) == 0x1111, "the depth is not written with bit 17 clear");
        /* The bias brings it nearer. */
        s3d_clear(bg, (uint32_t) (0.5 * (b32 ? 16777215.0 : 65535.0)));
        s3d_reg(0x416d, 0x00000fa1u);
        s3d_square(0xffffffffu, 0, 0.5f);
        CHECK(s3d_get(20, 20) == bg, "less with the same depth");
        s3d_reg(0x417b, 1);
        s3d_square(0xffffffffu, 0, 0.5f);
        CHECK(s3d_get(20, 20) != bg, "less with the same depth and a bias");
        /* W: 1/64 in the vertices against a farthest W of 100 (7 bits) is a half. */
        s3d_init(b32);
        s3d_clear(bg, 0);
        s3d_reg(0x4164, 0xe4004880u);
        s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
        s3d_reg(0x416d, 0x27u | (((uint32_t) (7 - (b32 ? 31 : 29)) & 0xff) << 7));
        {
            const s3d_vtx_t t[3] = { { 16, 16, 0, 1.0f / 64, 0xffffffffu, 0 }, { 48, 16, 0, 1.0f / 64, 0xffffffffu, 0 }, { 16, 48, 0, 1.0f / 64, 0xffffffffu, 0 } };

            s3d_draw(0, t, 3);
            CHECK(s3d_getz(20, 20) == (uint32_t) (0.5 * (b32 ? 16777215.0 : 65535.0)), "W buffer: %x", s3d_getz(20, 20));
        }
    }

    /* Stencil: the three outcomes, the masks, the operations. */
    s3d_init(1);
    for (int op = 0; op < 8; op++) {
        static const uint32_t want[8] = { 0x80, 0, 0x5a, 0x81, 0x7f, 0x7f, 0x81, 0x7f };

        for (int k = 0; k < 3; k++) { /* fails, depth fails, passes */
            s3d_clear(0, 0x80400000u);
            s3d_reg(0x416d, 0x005a0fa3u);
            s3d_reg(0x4174, (uint32_t) ((k ? 7 : 0) | 8 | (0xff << 4) | (0xff << 12) | (op << (20 + 3 * k))));
            s3d_square(0xffffffffu, 0, (k == 2) ? 0.1f : 0.9f);
            CHECK((s3d_getz(20, 20) >> 24) == want[op], "stencil op %d, outcome %d: %02x", op, k, s3d_getz(20, 20) >> 24);
            CHECK((s3d_get(20, 20) != 0) == (k == 2), "stencil outcome %d drawn", k);
        }
    }
    s3d_clear(0, 0x80400000u);
    s3d_reg(0x4174, 7 | 8 | (0xffu << 4) | (0x0fu << 12) | (2u << 26));
    s3d_reg(0x416d, 0x005a0fa7u);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK((s3d_getz(20, 20) >> 24) == 0x8a, "stencil write mask: %02x", s3d_getz(20, 20) >> 24);
    s3d_reg(0x4174, 2 | 8 | (0x0fu << 4));
    s3d_clear(0, 0x3a400000u);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK(s3d_get(20, 20) != 0, "stencil compare mask");

    /* Lists, strips and fans; flat shading; culling. */
    {
        const s3d_vtx_t q[4] = { { 16, 16, 0, 1, 0xffff0000u, 0 }, { 48, 16, 0, 1, 0xff00ff00u, 0 }, { 16, 48, 0, 1, 0xff0000ffu, 0 }, { 48, 48, 0, 1, 0xffffffffu, 0 } };
        const s3d_vtx_t f[4] = { q[0], q[1], q[3], q[2] };

        s3d_init(1);
        s3d_reg(0x4164, 0xe40068c0u);
        s3d_clear(0, 0);
        s3d_draw(1, q, 4);
        CHECK(s3d_get(20, 20) == 0xff0000ffu && s3d_get(44, 44) == 0xffffffffu, "flat strip: %08x %08x", s3d_get(20, 20), s3d_get(44, 44));
        s3d_clear(0, 0);
        s3d_draw(2, f, 4);
        CHECK(s3d_get(44, 20) == 0xffffffffu && s3d_get(20, 44) == 0xff0000ffu, "flat fan: %08x %08x", s3d_get(44, 20), s3d_get(20, 44));
        /* A strip and a fan in two pieces, the first marked; what follows the last piece starts anew. */
        for (int type = 1; type < 3; type++) {
            const s3d_vtx_t *p = (type == 1) ? q : f;

            for (int cut = 1; cut < 4; cut++) {
                s3d_clear(0, 0);
                s3d_draw(type | 0x100, p, cut);
                s3d_draw(type, p + cut, 4 - cut);
                CHECK(s3d_get(20, 20) && s3d_get(44, 44) && s3d_get(44, 20) && s3d_get(20, 44), "type %d in two pieces, %d first", type, cut);
                s3d_clear(0, 0);
                s3d_draw(type, p, 2);
                CHECK(!s3d_get(20, 20) && !s3d_get(44, 44), "type %d goes on after its last piece", type);
            }
        }
        /* OpenGL's pixel centres: the square goes from half a pixel further left and up. */
        s3d_reg(0x4164, 0xe40008c0u);
        s3d_clear(0, 0);
        {
            const s3d_vtx_t h[4] = { { 16.3f, 16.3f, 0, 1, 0xffffffffu, 0 }, { 48.3f, 16.3f, 0, 1, 0xffffffffu, 0 },
                                     { 16.3f, 48.3f, 0, 1, 0xffffffffu, 0 }, { 48.3f, 48.3f, 0, 1, 0xffffffffu, 0 } };

            s3d_draw(1, h, 4);
            CHECK(!s3d_get(15, 20) && s3d_get(16, 16) && s3d_get(47, 47) && !s3d_get(48, 20), "pixel centres at the halves");
            s3d_reg(0x4164, 0xe40048c0u);
            s3d_clear(0, 0);
            s3d_draw(1, h, 4);
            CHECK(!s3d_get(16, 20) && s3d_get(17, 17) && s3d_get(48, 48) && !s3d_get(49, 20), "pixel centres at whole numbers");
        }
        s3d_reg(0x4164, 0xe40068c0u);
        for (int cull = 0; cull < 4; cull++) {
            s3d_reg(0x416a, (uint32_t) cull << 26);
            s3d_clear(0, 0);
            s3d_draw(1, q, 4); /* clockwise */
            CHECK((s3d_get(20, 20) != 0) == (cull != 2) && (s3d_get(44, 44) != 0) == (cull != 2), "culling %d, a clockwise strip", cull);
            s3d_clear(0, 0);
            const s3d_vtx_t r[3] = { q[0], q[2], q[1] };
            s3d_draw(0, r, 3);
            CHECK((s3d_get(20, 20) != 0) == (cull != 3), "culling %d, a counter-clockwise triangle", cull);
        }
        /* A strip that goes on in a second command, its vertices without depth. */
        s3d_init(1);
        s3d_clear(0, 0);
        s3d_draw(1 | 0x100, q, 2);
        CHECK(s3d_get(20, 20) == 0, "two vertices draw nothing");
        s3_savage_bci_write(v, 0x82020000u | 0x7f7u); /* X, Y and the diffuse colour are bits 3 clear */
        for (int i = 2; i < 4; i++) {
            s3_savage_bci_write(v, s3d_f(q[i].x));
            s3_savage_bci_write(v, s3d_f(q[i].y));
            s3_savage_bci_write(v, 0);
        }
        CHECK(s3d_get(20, 20) != 0, "a strip going on");
    }
    /* Gouraud shading. */
    {
        const s3d_vtx_t g[3] = { { 0, 0, 0, 1, 0xff000000u, 0 }, { 100, 0, 0, 1, 0xff0000c8u, 0 }, { 0, 100, 0, 1, 0xff00c800u, 0 } };

        s3d_init(1);
        s3d_clear(0, 0);
        s3d_draw(0, g, 3);
        CHECK(s3d_near(s3d_get(50, 25), 0xff003264u, 1), "Gouraud: %08x", s3d_get(50, 25));
    }

    /* Vertices for matrices of zeros draw nothing. */
    s3d_init(1);
    s3d_clear(0, 0);
    s3d_reg(0x4164, 0xe40048c1u);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK(s3d_get(20, 20) == 0, "an untransformed square drawn");

    /* Blending: each factor against Direct3D's formula. */
    for (int m = 0; m < 22; m++) {
        const uint32_t sc = 0x60c04020u, dc = 0xa0306090u;
        const int      f  = m % 11, s = m < 11;
        uint32_t       want = 0;

        s3d_init(1);
        s3d_clear(dc, 0);
        s3d_reg(0x4180, 0x0390ff00u | (uint32_t) (s ? (f << 4) : f));
        s3d_square(sc, 0, 0.5f);
        for (int k = 0; k < 4; k++) {
            const double a = ((sc >> (k * 8)) & 0xff) / 255.0, d = ((dc >> (k * 8)) & 0xff) / 255.0;
            const double sa = 0x60 / 255.0, da = 0xa0 / 255.0;
            const double fac[11] = { 0, 1, a, 1 - a, sa, 1 - sa, da, 1 - da, d, 1 - d, (k == 3) ? 1 : MIN(sa, 1 - da) };
            want |= (uint32_t) (MIN((s ? a : d) * fac[f], 1.0) * 255.0 + 0.5) << (k * 8);
        }
        CHECK(s3d_near(s3d_get(20, 20), want, 1), "blend %s factor %d: %08x, want %08x", s ? "source" : "target", f, s3d_get(20, 20), want);
    }
    s3d_init(1);
    s3d_clear(0xff404040u, 0);
    s3d_reg(0x4180, 0x0390ff45u);
    s3d_square(0x80c0c0c0u, 0, 0.5f);
    CHECK(s3d_near(s3d_get(20, 20) | 0xff000000u, 0xff808080u, 1), "source alpha blending: %08x", s3d_get(20, 20));

    /* The alpha test. */
    for (int f = 0; f < 8; f++) {
        for (uint32_t a = 0x7f; a <= 0x81; a++) {
            const int pass[8] = { 0, a < 0x80, a == 0x80, a <= 0x80, a > 0x80, a != 0x80, a >= 0x80, 1 };

            s3d_init(1);
            s3d_clear(0, 0);
            s3d_reg(0x4180, 0x00408010u | ((uint32_t) f << 23));
            s3d_square((a << 24) | 0xffffffu, 0, 0.5f);
            CHECK((s3d_get(20, 20) != 0) == pass[f], "alpha test %d with %02x", f, a);
        }
    }

    /* Texture formats, sizes and the texels' places. */
    {
        static const struct { int f, bits; const char *name; } fmt[] = { { 1, 8, "palette, 565" }, { 2, 8, "palette, 1555" }, { 3, 32, "8888" }, { 4, 16, "1555" }, { 5, 16, "4444" }, { 6, 16, "565" }, { 12, 8, "L8" }, { 13, 8, "A4L4" }, { 0, 4, "DXT1" }, { 8, 88, "DXT3" }, { 9, 88, "DXT5" } };
        static const int size[][2] = { { 3, 3 }, { 2, 4 }, { 4, 2 }, { 5, 5 }, { 6, 6 }, { 7, 5 }, { 5, 7 }, { 7, 7 }, { 8, 7 } };

        for (uint32_t i = 0; i < 256; i++)
            *(uint16_t *) &sv->vram[S3D_PL + i * 2] = (uint16_t) (i * 0x0123u + 0x4321u);
        for (unsigned k = 0; k < sizeof(fmt) / sizeof(fmt[0]); k++) {
            for (unsigned z = 0; z < sizeof(size) / sizeof(size[0]); z++) {
                const int w = 1 << size[z][0], h = 1 << size[z][1], bits = fmt[k].bits, blocks = (bits == 4) || (bits == 88);
                int       bad = 0;

                /* Every texel (or block) has its own value, at the place the drivers give it. */
                memset(&sv->vram[S3D_TX], 0, 0x40000);
                for (int y = 0; y < h; y += blocks ? 4 : 1) {
                    for (int x = 0; x < w; x += blocks ? 4 : 1) {
                        uint8_t       *d = &sv->vram[S3D_TX + s3d_texel_at(bits, w, h, x, y)];
                        const uint32_t n = (uint32_t) (y * 167 + x * 13 + 5);

                        if (blocks) {
                            if (bits == 88) {
                                memset(d, (int) ((n & 15) * 0x11), 2); /* DXT5: both ends alike */
                                memset(d + 2, (fmt[k].f == 8) ? (int) ((n & 15) * 0x11) : 0, 6);
                                d += 8;
                            }
                            *(uint16_t *) d       = (uint16_t) (n * 31);
                            *(uint16_t *) (d + 2) = (uint16_t) (n * 31);
                        } else if (bits == 32)
                            *(uint32_t *) d = n * 0x01030507u;
                        else if (bits == 16)
                            *(uint16_t *) d = (uint16_t) (n * 257u);
                        else
                            *d = (uint8_t) n;
                    }
                }
                s3d_init(1);
                s3d_reg(0x416b, 0x08000000u | (255u << 11) | 127u);
                s3d_tex(0, 0, size[z][0], size[z][1], fmt[k].f, S3D_TX);
                s3d_reg(0x41b3, 0x40600000u);
                s3d_reg(0x41b4, 0x00206000u);
                /* One texel a pixel, 128 columns at a time. */
                for (int x0 = 0; x0 < w; x0 += 128) {
                    const float     fw = (float) MIN(w, 128), u0 = (float) x0 / (float) w, u1 = u0 + fw / (float) w, o = 0.5f;
                    const s3d_vtx_t q[4] = {
                        { 0, 0, 0, 1, 0, 0, u0 + o / (float) w, o / (float) h }, { fw, 0, 0, 1, 0, 0, u1 + o / (float) w, o / (float) h },
                        { fw, (float) h, 0, 1, 0, 0, u1 + o / (float) w, 1 + o / (float) h }, { 0, (float) h, 0, 1, 0, 0, u0 + o / (float) w, 1 + o / (float) h }
                    };

                    s3d_draw(2, q, 4);
                    for (int y = 0; y < h; y++) {
                        for (int x = x0; x < MIN(w, x0 + 128); x++) {
                            const uint32_t n = (uint32_t) ((blocks ? (y & ~3) : y) * 167 + (blocks ? (x & ~3) : x) * 13 + 5);
                            uint32_t       p = 0, e;

                            switch (fmt[k].f) {
                                case 1:
                                    p = (uint16_t) ((n & 0xff) * 0x0123u + 0x4321u);
                                    e = savage_565_to_argb(p);
                                    break;
                                case 2:
                                    p = (uint16_t) ((n & 0xff) * 0x0123u + 0x4321u);
                                    e = savage_1555_to_argb(p);
                                    break;
                                case 3:
                                    e = n * 0x01030507u;
                                    break;
                                case 4:
                                    e = savage_1555_to_argb((uint16_t) (n * 257u));
                                    break;
                                case 5:
                                    e = savage_4444_to_argb((uint16_t) (n * 257u));
                                    break;
                                case 6:
                                    e = savage_565_to_argb((uint16_t) (n * 257u));
                                    break;
                                case 12:
                                    e = 0xff000000u | ((n & 0xff) * 0x010101u);
                                    break;
                                case 13:
                                    e = ((((n >> 4) & 15) * 0x11u) << 24) | ((n & 15) * 0x111111u);
                                    break;
                                case 0:
                                    e = savage_565_to_argb((uint16_t) (n * 31));
                                    break;
                                default:
                                    e = (savage_565_to_argb((uint16_t) (n * 31)) & 0xffffffu) | (((n & 15) * 0x11u) << 24);
                                    break;
                            }
                            bad += s3d_get(x - x0, y) != e;
                        }
                    }
                }
                CHECK(!bad, "%s, %d x %d: %d texels wrong", fmt[k].name, w, h, bad);
            }
        }
        /* DXT1's in-between colours and its transparent one. */
        *(uint32_t *) &sv->vram[S3D_TX]     = 0x001ff800u; /* red, blue */
        *(uint32_t *) &sv->vram[S3D_TX + 4] = 0x000000e4u;
        s3d_init(1);
        s3d_tex(0, 0, 2, 2, 0, S3D_TX);
        s3d_reg(0x41b3, 0x40600000u);
        s3d_reg(0x41b4, 0x00206000u);
        s3d_square(0, 0, 0.5f);
        CHECK(s3d_get(18, 18) == 0xffff0000u && s3d_get(26, 18) == 0xff0000ffu && s3d_get(34, 18) == 0xffaa0055u && s3d_get(42, 18) == 0xff5500aau,
              "DXT1, four colours: %08x %08x %08x %08x", s3d_get(18, 18), s3d_get(26, 18), s3d_get(34, 18), s3d_get(42, 18));
        *(uint32_t *) &sv->vram[S3D_TX] = 0xf800001fu;
        s3d_square(0, 0, 0.5f);
        CHECK(s3d_get(34, 18) == 0xff7f007fu && s3d_get(42, 18) == 0, "DXT1, three colours: %08x %08x", s3d_get(34, 18), s3d_get(42, 18));
    }

    /* Filtering, addressing, the colour key. */
    s3d_init(1);
    memset(&sv->vram[S3D_TX], 0, 0x1000);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++)
            *(uint16_t *) &sv->vram[S3D_TX + (uint32_t) (y * 8 + x) * 2] = (x < 4) ? 0 : 0xffff;
    }
    s3d_tex(0, 4, 3, 3, 6, S3D_TX);
    s3d_reg(0x41b3, 0x40600000u);
    s3d_square(0, 0, 0.5f);
    CHECK(s3d_near(s3d_get(32, 30) | 0xff000000u, 0xff808080u, 2), "enlarged linear, halfway: %08x", s3d_get(32, 30));
    s3d_tex(0, 0, 3, 3, 6, S3D_TX);
    s3d_square(0, 0, 0.5f);
    CHECK((s3d_get(31, 30) & 0xffffff) == 0 && (s3d_get(32, 30) & 0xffffff) == 0xffffff, "enlarged by points");
    for (uint32_t m = 0; m < 3; m++) {
        static const uint32_t want[3][2] = { { 0, 0xffffff }, { 0xffffff, 0xffffff }, { 0xffffff, 0 } }; /* at 1.25 and 1.75 */
        const s3d_vtx_t q[4] = { { 16, 16, 0, 1, 0, 0, 1, 0 }, { 48, 16, 0, 1, 0, 0, 2, 0 }, { 48, 48, 0, 1, 0, 0, 2, 1 }, { 16, 48, 0, 1, 0, 0, 1, 1 } };

        s3d_tex(0, m << 19, 3, 3, 6, S3D_TX);
        s3d_draw(2, q, 4);
        CHECK((s3d_get(24, 30) & 0xffffff) == want[m][0] && (s3d_get(40, 30) & 0xffffff) == want[m][1], "address mode U %d", m);
    }
    s3d_init(1);
    s3d_clear(0x123456u, 0);
    s3d_tex(0, 0x4000, 3, 3, 6, S3D_TX);
    s3d_reg(0x4184, 0xffff0633u);
    s3d_reg(0x41b3, 0x40600000u);
    s3d_reg(0x41b4, 0x00206000u);
    s3d_reg(0x4180, 0x02500010u);
    s3d_square(0, 0, 0.5f);
    CHECK(s3d_get(20, 30) == 0xff000000u && s3d_get(40, 30) == 0x123456u, "colour key: %08x %08x", s3d_get(20, 30), s3d_get(40, 30));

    /* Mipmaps: 32 x 32 with a grey for each level, drawn smaller and smaller. */
    for (uint32_t l = 0; l < 6; l++) {
        /* The 2x2 and 1x1 ones are in the 4x4 one's block, at texels 4 and 6 of its first two lines. */
        for (uint32_t i = 0; i < 0x1000; i += 4) {
            const uint32_t at = (l == 3) ? MAX((i >> 2) & 7, 3) - 3 : 0; /* 32 x 32: level 3 is the 4x4 one */

            *(uint32_t *) &sv->vram[S3D_TX + l * 0x1000 + i] = (l > 3) ? 0xffff0000u : (0xff000000u | (((l + ((at + 1) >> 1)) * 40 + 20) * 0x010101u));
        }
    }
    for (int tri = 0; tri < 2; tri++) {
        for (int k = 0; k < 9; k++) {
            const float     sz = 32.0f / powf(2.0f, (float) k / 2.0f), lod = MIN((float) k / 2.0f, 5.0f);
            const s3d_vtx_t q[4] = { { 0, 0, 0, 1, 0, 0, 0, 0 }, { 64, 0, 0, 1, 0, 0, 64 / sz, 0 }, { 64, 64, 0, 1, 0, 0, 64 / sz, 64 / sz }, { 0, 64, 0, 1, 0, 0, 0, 64 / sz } };
            const float     want = (tri ? lod : floorf(lod + 0.5f)) * 40.0f + 20.0f;

            s3d_init(1);
            for (int n = 0; n < 1 + tri; n++) {
                s3d_tex(n, (tri ? 2 : 0) | 8 | (5u << 15), 5, 5, 3, S3D_TX);
                for (uint32_t l = 0; l < 6; l++)
                    s3d_reg(0x4185u + (uint32_t) n * 12 + l, S3D_TX + l * 0x1000);
            }
            s3d_reg(0x4164, 0xe00048c0u | 0u);
            s3d_reg(0x41b3, tri ? 0x7ab01606u : 0x40600000u);
            s3d_draw(2, q, 4);
            if (tri || (k % 2 == 0))
                CHECK(fabsf((float) (s3d_get(30, 30) & 0xff) - want) <= 2.0f, "%s, level %.1f: %d, want %.0f", tri ? "trilinear" : "nearest level", (double) lod, s3d_get(30, 30) & 0xff, (double) want);
        }
    }

    /* Two textures as S3's drivers set them: each on a pair of units, the last one with a coordinate
       pair that the vertices do not have. */
    {
        const s3d_vtx_t q[4] = { { 16, 16, 0, 1, 0xffffffffu, 0, 0, 0, 0, 0 }, { 48, 16, 0, 1, 0xffffffffu, 0, 0, 0, 1, 0 },
                                 { 48, 48, 0, 1, 0xffffffffu, 0, 0, 0, 1, 1 }, { 16, 48, 0, 1, 0xffffffffu, 0, 0, 0, 0, 1 } };

        for (uint32_t i = 0; i < 0x400; i += 4) {
            *(uint32_t *) &sv->vram[S3D_TX + i]          = 0xff80ff40u;
            *(uint32_t *) &sv->vram[S3D_TX + 0x1000 + i] = (((i >> 2) & 7) < 4) ? 0xffff0000u : 0xff00ff00u;
        }
        s3d_init(1);
        s3d_clear(0, 0);
        s3d_reg(0x4164, 0xd4004e40u);
        s3d_tex(0, 0x00000000u, 3, 3, 3, S3D_TX);
        s3d_tex(1, 0x04000000u, 3, 3, 3, S3D_TX);
        s3d_tex(2, 0x21000000u, 3, 3, 3, S3D_TX + 0x1000);
        s3d_tex(3, 0x27000000u, 3, 3, 3, S3D_TX + 0x1000);
        s3d_reg(0x4181, 0x401001u);
        s3d_reg(0x41b3, 0x40a00020u);
        s3d_reg(0x41b4, 0x00206012u);
        s3d_reg(0x41b5, 0x40a00151u);
        s3d_reg(0x41b6, 0x00206045u);
        s3d_draw(2, q, 4);
        CHECK((s3d_get(20, 30) & 0xffffff) == 0x800000u && (s3d_get(44, 30) & 0xffffff) == 0x00ff00u, "two textures: %08x %08x",
              s3d_get(20, 30), s3d_get(44, 30));
        /* One texture on both units, the second at coordinates of its own that the vertices do have
           (embossing): each is looked up at its own. */
        s3d_clear(0, 0);
        s3d_reg(0x4164, 0xe4004e40u);
        s3d_tex(0, 0x00000000u, 3, 3, 3, S3D_TX + 0x1000);
        s3d_tex(1, 0x01000000u, 3, 3, 3, S3D_TX + 0x1000);
        s3d_reg(0x4181, 0x1001u);
        s3d_reg(0x41b3, 0x40600001u);
        s3d_reg(0x41b4, 0x00206001u);
        s3d_draw(2, q, 4);
        CHECK((s3d_get(20, 30) & 0xffffff) == 0xff0000u && (s3d_get(44, 30) & 0xffffff) == 0x00ff00u, "a texture twice: %08x %08x",
              s3d_get(20, 30), s3d_get(44, 30));
    }

    /* The combiners, as S3's drivers set them for Direct3D's operations. */
    {
        static const struct { const char *name; uint32_t word, last; int op; } ops[] = {
            { "select texture", 0x40600000u, 0x1001u, 0 }, { "modulate", 0x40a00020u, 0x1001u, 1 }, { "modulate x2", 0x40a00020u, 0x1401u, 2 },
            { "modulate x4", 0x40a00020u, 0x1801u, 3 }, { "add", 0x42900020u, 0x1001u, 4 }, { "add signed", 0x4e903020u, 0x1001u, 5 },
            { "add signed x2", 0x4e903020u, 0x1401u, 6 }, { "subtract", 0x42d00020u, 0x1001u, 7 }, { "add smooth", 0x42b00020u, 0x1001u, 8 },
            { "blend by diffuse alpha", 0x7ab92022u, 0x1001u, 9 }, { "blend by texture alpha", 0x7ab90020u, 0x1001u, 10 },
            { "blend by factor alpha", 0x7ab93023u, 0x1001u, 11 }, { "blend, premultiplied", 0x76b90020u, 0x1001u, 12 }, { "dot product", 0x42f2c025u, 0x1c01u, 13 }
        };
        const uint32_t t = 0x5090c040u, d = 0xb0807030u, fc = 0x30ffffffu;

        for (uint32_t i = 0; i < 64; i++)
            *(uint32_t *) &sv->vram[S3D_TX + i * 4] = t;
        for (unsigned i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
            uint32_t want = 0;
            double   dot = 0;

            for (int k = 0; k < 3; k++)
                dot += 4.0 * (((t >> (k * 8)) & 0xff) / 255.0 - 0.5) * (((d >> (k * 8)) & 0xff) / 255.0 - 0.5);
            for (int k = 0; k < 3; k++) {
                const double a = ((t >> (k * 8)) & 0xff) / 255.0, b = ((d >> (k * 8)) & 0xff) / 255.0;
                const double da = 0xb0 / 255.0, ta = 0x50 / 255.0, fa = 0x30 / 255.0;
                /* The signed ones are scaled after the combiner has held them at 0 to 1. */
                const double r[14] = { a, a * b, a * b * 2, a * b * 4, a + b, a + b - 0.5, 2 * MIN(MAX(a + b - 0.5, 0.0), 1.0), a - b, a + b - a * b,
                                       a * da + b * (1 - da), a * ta + b * (1 - ta), a * fa + b * (1 - fa), a + b * (1 - ta), dot };

                want |= (uint32_t) (MIN(MAX(r[ops[i].op], 0.0), 1.0) * 255.0 + 0.5) << (k * 8);
            }
            s3d_init(1);
            s3d_tex(0, 0, 3, 3, 3, S3D_TX);
            s3d_reg(0x417a, fc);
            s3d_reg(0x41b3, ops[i].word);
            s3d_reg(0x4181, ops[i].last);
            s3d_square(d, 0, 0.5f);
            CHECK(s3d_near(s3d_get(20, 20) & 0xffffff, want, 3), "%s: %06x, want %06x", ops[i].name, s3d_get(20, 20) & 0xffffff, want);
        }
        /* The alpha words: bit 21 is always set and says nothing of D, bit 20 does. */
        {
            static const struct { const char *name; uint32_t word, want; } aops[] = {
                { "texture alone, as OpenGL's replace", 0x00220412u, 0x50 }, { "diffuse alone", 0x00206002u, 0xb0 }, { "modulate", 0x0020a002u, 0x37 },
                { "modulate, MeTaL's", 0x0000a010u, 0x37 }, { "add", 0x00229010u, 0xff }, { "add signed", 0x002e9010u, 0x80 }
            };

            for (unsigned i = 0; i < sizeof(aops) / sizeof(aops[0]); i++) {
                s3d_init(1);
                s3d_tex(0, 0, 3, 3, 3, S3D_TX);
                s3d_reg(0x41b4, aops[i].word);
                s3d_square(d, 0, 0.5f);
                CHECK(s3d_near(s3d_get(20, 20), (aops[i].want << 24) | (d & 0xffffff), 1), "alpha, %s: %08x", aops[i].name, s3d_get(20, 20));
            }
        }
        /* The second combiner takes units 2 and 3 and the first's result; the last step a third source; specular. */
        for (uint32_t i = 0; i < 64; i++)
            *(uint32_t *) &sv->vram[S3D_TX + 0x1000 + i * 4] = 0xff408020u;
        s3d_init(1);
        s3d_tex(0, 0, 3, 3, 3, S3D_TX);
        s3d_tex(2, 0, 3, 3, 3, S3D_TX + 0x1000);
        s3d_reg(0x41b3, 0x40a00020u);
        s3d_reg(0x41b5, 0x42900050u);
        s3d_reg(0x4181, 0x401001u);
        s3d_square(d, 0, 0.5f);
        CHECK(s3d_near(s3d_get(20, 20) & 0xffffff, 0x88d52cu, 2), "the second combiner: %06x", s3d_get(20, 20) & 0xffffff);
        s3d_reg(0x4181, 0x1001u);
        s3d_square(d, 0, 0.5f);
        CHECK(s3d_near(s3d_get(20, 20) & 0xffffff, 0x48550cu, 2), "the second combiner off: %06x", s3d_get(20, 20) & 0xffffff);
        s3d_reg(0x41b3, 0x40600000u);
        s3d_reg(0x4181, 0x1208u);
        s3d_square(d, 0, 0.5f);
        CHECK(s3d_near(s3d_get(20, 20) & 0xffffff, 0x48550cu, 2), "the last step times diffuse: %06x", s3d_get(20, 20) & 0xffffff);
        s3d_reg(0x4181, 0x1288u);
        s3d_square(d, 0x00102030u, 0.5f);
        CHECK(s3d_near(s3d_get(20, 20) & 0xffffff, 0x58753cu, 2), "with specular: %06x", s3d_get(20, 20) & 0xffffff);
    }

    /* Fog from the specular alpha, and from the table. */
    s3d_init(1);
    s3d_reg(0x4172, 0x280000ffu);
    s3d_square(0xffff0000u, 0x40000000u, 0.5f);
    CHECK(s3d_near(s3d_get(20, 20), 0xff4000bfu, 1), "vertex fog: %08x", s3d_get(20, 20));
    for (uint32_t i = 0; i < 16; i++)
        s3d_reg(0x4140u + i, (0xffu - i * 16) * 0x01010101u);
    for (uint32_t s = 0; s < 3; s++) {
        s3d_reg(0x4172, 0x080000ffu | (s << 24));
        s3d_square(0xffff0000u, 0, 1.0f - 0.5f / (float) (1 << s) + 0.001f); /* the table's middle */
        CHECK(s3d_near(s3d_get(20, 20), 0xff7f0080u, 1), "table fog, shift %d: %08x", s, s3d_get(20, 20));
    }

    /* Dither: 4 x 4 pixels have the colour as their mean. */
    s3d_init(0);
    s3d_reg(0x416a, 0x05000000u);
    s3d_square(0xff888888u, 0, 0.5f);
    {
        int r = 0, g = 0, kinds = 0;

        for (int i = 0; i < 16; i++) {
            const uint32_t p = s3d_get(20 + i % 4, 20 + i / 4);

            r += (int) (p >> 11);
            g += (int) ((p >> 5) & 63);
            kinds |= 1 << ((p >> 11) & 1);
        }
        CHECK(kinds == 3 && abs(r - 16 * 0x88 * 31 / 255) <= 3 && abs(g - 16 * 0x88 * 63 / 255) <= 5, "dither: red %d, green %d", r, g);
    }
    s3d_init(0);
}

/* The scaled copy S3's Windows 9x driver shrinks a video with: YUY2 and planar to YUY2, and to RGB. */
/* The render threads. They do not run here: when the card waits for them, the queue is drawn as three
   workers could, the last one first, each its own bands of everything queued. */
static savage4_rt_t walk_rt;

static void
walk_queue(void)
{
    const uint32_t from = atomic_load(&walk_rt.w[0].head), to = atomic_load(&walk_rt.tail);

    for (int w = 2; w >= 0; w--) {
        for (uint32_t j = from; j != to; j++) {
            const savage2000_job_t *job = &walk_rt.jobs2k[j & (S2KRT_RING - 1)];

            savage2000_job(v, job, job->t, w, 3);
        }
    }
    atomic_store(&walk_rt.w[0].head, to);
}

static void
walk_open(void)
{
    memset(&walk_rt, 0, sizeof(walk_rt));
    walk_rt.dev      = v;
    walk_rt.n        = 1;
    walk_rt.ring     = S2KRT_RING;
    walk_rt.jobs2k   = (savage2000_job_t *) calloc(S2KRT_RING, sizeof(savage2000_job_t));
    walk_rt.states   = (savage2000_tri_t *) calloc(S2KRT_STATES, sizeof(savage2000_tri_t));
    v->s2k_state_new = 1;
    v->rt            = &walk_rt;
    on_wait          = walk_queue;
}

static void
walk_close(void)
{
    savage4_rt_sync(v);
    free(walk_rt.jobs2k);
    free(walk_rt.states);
    v->rt   = NULL;
    on_wait = NULL;
}

/* A 2D rectangle to a tiled bitmap of 128 (32 bpp) or 256 pixels: a colour, or a copy. */
static void
s3d_rect(uint32_t dst, uint32_t src, uint32_t colour, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t hi = s3d_32 ? 0x11200080u : 0x11100100u;

    s3_savage_bci_write(v, src ? 0x4bcc0d40u : 0x4bcc8c00u);
    if (src) {
        s3_savage_bci_write(v, src);
        s3_savage_bci_write(v, hi);
    }
    s3_savage_bci_write(v, dst);
    s3_savage_bci_write(v, hi);
    s3_savage_bci_write(v, src ? (((uint32_t) sy << 16) | (uint32_t) sx) : colour);
    s3_savage_bci_write(v, ((uint32_t) dy << 16) | (uint32_t) dx);
    s3_savage_bci_write(v, ((uint32_t) h << 16) | (uint32_t) w);
}

#define S3D_FR 0x1c0000u /* a front buffer */

/* Some frames: clears, triangles, a copy to the front, now and then a picture drawn into the texture or a
   surface of another width. */
static void
s3d_frames(int b32)
{
    uint32_t seed = 7;

    s3d_init(b32);
    for (uint32_t a = 0; a < 0x40000; a++)
        sv->vram[S3D_TX + a] = (uint8_t) ((a * 2654435761u) >> 23);
    s3d_reg(0x304a, 0xffffffffu);
    for (int f = 0; f < 12; f++) {
        s3d_rect(S3D_FB, 0, 0x12345678u * (uint32_t) f, 0, 0, 0, 0, 128, 128);
        s3d_rect(S3D_ZB, 0, 0x00ffffffu, 0, 0, 0, (f & 1) ? 5 : 0, 128, 100);
        s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
        s3d_reg(0x416d, 0x00000fa3u);
        s3d_reg(0x4180, 0x0380ff54u); /* source alpha, 1 less it */
        s3d_reg(0x41b3, 0x00a00020u); /* texture x diffuse */
        for (int i = 0; i < 40; i++) {
            s3d_vtx_t p[3];

            if (!(i % 10))
                s3d_tex(0, 0x5, 6, 6, (i == 20) ? 6 : 0, S3D_TX + (uint32_t) (i % 20) * 0x400);
            for (int k = 0; k < 3; k++) {
                float g[6];

                for (int j = 0; j < 6; j++) {
                    seed = seed * 1103515245u + 12345u;
                    g[j] = (float) ((seed >> 8) & 0xffff) / 65536.0f;
                }
                p[k] = (s3d_vtx_t) { g[0] * 150 - 10, g[1] * 150 - 10, g[2], g[3] + 0.1f, seed * 77u, 0, g[4] * 3, g[5] * 3, 0, 0 };
            }
            if ((f % 4) == 3 && (i == 30)) /* render to the texture, 2 tiles wide */
                s3d_reg(0x4166, ((S3D_TX >> 4) & 0x7fffffc0u) | (b32 ? 0x80000004u : 2));
            if (i == 33)
                s3d_reg(0x4166, ((S3D_FB >> 4) & 0x7fffffc0u) | (b32 ? 0x80000004u : 4));
            s3d_draw(0, p, 3);
        }
        s3d_rect(S3D_FR, S3D_FB, 0, 0, 0, 0, 0, 128, 128);       /* whole */
        s3d_rect(S3D_FR, S3D_FB, 0, 3, 40, 10, 40, 70, 20);      /* sideways */
        if (f == 6)
            s3d_rect(S3D_FR, S3D_FB, 0, 0, 10, 0, 30, 100, 60);  /* other rows: not in the queue */
    }
}

/* ---- its transform and lighting ---- */

typedef struct {
    float    x, y, z, n[3];
    uint32_t c;
    float    u, v;
} tl_vtx_t;

static float tl_mv[4][4], tl_proj[4][4]; /* by rows: X' = m[0] . (x, y, z, 1) */

static void
tl_send(void)
{
    for (uint32_t i = 0; i < 16; i++) {
        s3d_reg(0x4100 + i, s3d_f(tl_mv[i / 4][i % 4]));
        s3d_reg(0x411c + i, s3d_f(tl_proj[i / 4][i % 4]));
    }
}

/* The near and the far plane, as Z in eye space. */
static void
tl_planes(float n, float f)
{
    s3d_reg(0x416e, s3d_f(n));
    s3d_reg(0x416f, s3d_f(f));
}

/* Unit matrices, a viewport over 128 x 128, no lights. */
static void
tl_init(int bits32, uint32_t stages)
{
    static const float vp[5] = { 64.0f, 64.0f, -64.0f, 64.0f, 2147483648.0f };

    s3d_init(bits32);
    for (uint32_t r = 0x4000; r < 0x4100; r++)
        s3d_reg(r, 0);
    memset(tl_mv, 0, sizeof(tl_mv));
    memset(tl_proj, 0, sizeof(tl_proj));
    for (int i = 0; i < 4; i++)
        tl_mv[i][i] = tl_proj[i][i] = 1.0f;
    tl_send();
    tl_planes(0.0f, 1.0f);
    for (uint32_t i = 0; i < 9; i++)
        s3d_reg(0x4110 + i, (i % 4) ? 0 : s3d_f(1.0f));
    for (uint32_t i = 0; i < 5; i++)
        s3d_reg(0x412c + i, s3d_f(vp[i]));
    s3d_reg(0x4164, 0xe40048c0u | stages);
}

/* Direct3D's perspective, 90 degrees, depth 0 at 1 and 1 at 9. */
static void
tl_perspective(void)
{
    tl_proj[2][2] = 9.0f / 8.0f;
    tl_proj[2][3] = -9.0f / 8.0f;
    tl_proj[3][2] = 1.0f;
    tl_proj[3][3] = 0.0f;
    tl_send();
    tl_planes(1.0f, 9.0f);
}

/* X, Y, Z, normal, diffuse, one coordinate pair, as S3's Direct3D driver sends them. */
static void
tl_draw(int type, const tl_vtx_t *p, int n)
{
    s3_savage_bci_write(v, 0x80000772u | ((uint32_t) type << 25) | ((uint32_t) n << 16));
    for (int i = 0; i < n; i++) {
        const uint32_t d[9] = { s3d_f(p[i].x), s3d_f(p[i].y), s3d_f(p[i].z), s3d_f(p[i].n[0]), s3d_f(p[i].n[1]), s3d_f(p[i].n[2]),
                                p[i].c, s3d_f(p[i].u), s3d_f(p[i].v) };

        for (int k = 0; k < 9; k++)
            s3_savage_bci_write(v, d[k]);
    }
}

/* What the processor would have made of a vertex. */
static s3d_vtx_t
tl_cpu(const tl_vtx_t *p)
{
    const double in[4] = { p->x, p->y, p->z, 1.0 };
    double       e[4], c[4];
    s3d_vtx_t    o = { 0 };

    for (int i = 0; i < 4; i++) {
        e[i] = 0.0;
        for (int k = 0; k < 4; k++)
            e[i] += in[k] * tl_mv[i][k];
    }
    for (int i = 0; i < 4; i++) {
        c[i] = 0.0;
        for (int k = 0; k < 4; k++)
            c[i] += e[k] * tl_proj[i][k];
    }
    o.x = (float) (c[0] / c[3] * 64.0 + 64.0);
    o.y = (float) (c[1] / c[3] * -64.0 + 64.0);
    o.z = (float) (c[2] / c[3]);
    o.w = (float) (1.0 / c[3]);
    o.c = p->c;
    o.u = p->u;
    o.v = p->v;
    return o;
}

/* Pixels of the two pictures, colour and depth, that differ by more than tol. */
static uint32_t tl_shot[2][128 * 128];

static void
tl_keep(void)
{
    for (int i = 0; i < 128 * 128; i++) {
        tl_shot[0][i] = s3d_get(i & 127, i >> 7);
        tl_shot[1][i] = s3d_getz(i & 127, i >> 7);
    }
}

static int
tl_differ(int tol, int ztol, int *drawn)
{
    int bad = 0;

    *drawn = 0;
    for (int i = 0; i < 128 * 128; i++) {
        const uint32_t c = s3d_get(i & 127, i >> 7), z = s3d_getz(i & 127, i >> 7);

        *drawn += (c != 0);
        bad += !s3d_near(c, tl_shot[0][i], tol) || (abs((int) z - (int) tl_shot[1][i]) > ztol);
    }
    return bad;
}

/* The colour of a vertex at p with normal n, seen on a triangle over the whole screen. */
static uint32_t
tl_lit(float x, float y, float z, float nx, float ny, float nz)
{
    const tl_vtx_t q[3] = { { x, y, z, { nx, ny, nz }, 0x12345678u, 0, 0 }, { x + 4000.0f, y, z, { nx, ny, nz }, 0x12345678u, 0, 0 },
                            { x, y - 4000.0f, z, { nx, ny, nz }, 0x12345678u, 0, 0 } };

    s3d_clear(0, 0);
    s3d_reg(0x412d, s3d_f(-64.0f * x + 1.0f)); /* the first corner at pixel 1, 1 */
    s3d_reg(0x412f, s3d_f(64.0f * y + 1.0f));
    tl_draw(0, q, 3);
    return s3d_get(1, 1);
}

static uint32_t
tl_13(float f)
{
    return (uint32_t) (int32_t) (f * 1024.0f) & 0x1fff;
}

static void
tl_light(uint32_t n, uint32_t type, const float *pos, const float *dir, const float *att, float amb, float diff, float spec)
{
    const uint32_t r = 0x4000u + n * 0x20;

    for (uint32_t i = 0; i < 3; i++) {
        s3d_reg(r + i, s3d_f(pos[i]));
        s3d_reg(r + 3 + i, s3d_f(dir[i]));
        s3d_reg(r + 6 + i, s3d_f(att[i]));
    }
    for (uint32_t i = 0; i < 3; i++) { /* red whole, green half, blue a quarter */
        const float f = (i == 0) ? amb : ((i == 1) ? diff : spec);

        s3d_reg(r + 9 + i * 2, tl_13(f));
        s3d_reg(r + 10 + i * 2, (tl_13(f / 2.0f) << 16) | tl_13(f / 4.0f));
    }
    s3d_reg(r + 15, type | (2u << 20)); /* falloff 2 */
    s3d_reg(r + 16, s3d_f(0.9f));
    s3d_reg(r + 17, s3d_f(0.5f));
    s3d_reg(r + 19, s3d_f(100.0f));
}

static void
test_savage2000_tl(void)
{
    int bad, drawn;

    if (v->chip != SAVAGE_2000)
        return;

    for (int b32 = 0; b32 < 2; b32++) {
        /* Turned and moved, in perspective, textured coordinates and colours: as the processor's. */
        static const tl_vtx_t q[4] = { { -1, 1, 0, { 0 }, 0xffff0000u, 0, 0 }, { 1, 1, 0, { 0 }, 0xff00ff00u, 1, 0 },
                                       { -1, -1, 0, { 0 }, 0xff0000ffu, 0, 1 }, { 1, -1, 0, { 0 }, 0xffffffffu, 1, 1 } };
        s3d_vtx_t             c[4];

        tl_init(b32, 0x1f);
        tl_perspective();
        tl_mv[0][0] = 0.6f;
        tl_mv[0][2] = 0.8f;
        tl_mv[2][0] = -0.8f;
        tl_mv[2][2] = 0.6f;
        tl_mv[0][3] = 0.25f;
        tl_mv[2][3] = 3.0f;
        tl_send();
        s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
        for (int bit14 = 0; bit14 < 2; bit14++) {
            s3d_reg(0x4164, (bit14 ? 0xe40048c0u : 0xe40008c0u) | 0x1f);
            s3d_clear(0, 0);
            tl_draw(1, q, 4);
            tl_keep();
            for (int i = 0; i < 4; i++)
                c[i] = tl_cpu(&q[i]);
            s3d_reg(0x4164, bit14 ? 0xe40048c0u : 0xe40008c0u);
            s3d_clear(0, 0);
            s3d_draw(1, c, 4);
            bad = tl_differ(b32 ? 1 : 0x21, 256, &drawn);
            CHECK(bad <= 4 && drawn > 1000, "a turned square in perspective: %d pixels of %d differ", bad, drawn);
        }

        /* The same square sent in eye space, then in clip space. */
        for (uint32_t st = 0x1e; st >= 0x16; st -= 8) {
            tl_vtx_t e[4];

            s3d_clear(0, 0);
            s3d_reg(0x4164, 0xe40048dfu);
            tl_draw(1, q, 4);
            tl_keep();
            memcpy(e, q, sizeof(e));
            for (int i = 0; i < 4; i++) {
                e[i].x = q[i].x * tl_mv[0][0] + tl_mv[0][3];
                e[i].z = q[i].x * tl_mv[2][0] + tl_mv[2][3];
            }
            s3d_reg(0x4164, 0xe40048c0u | st);
            s3d_clear(0, 0);
            if (st & 8)
                tl_draw(1, e, 4);
            else {
                s3d_vtx_t k[4];

                for (int i = 0; i < 4; i++)
                    k[i] = (s3d_vtx_t) { e[i].x, e[i].y, e[i].z * 1.125f - 1.125f, e[i].z, e[i].c, 0, e[i].u, e[i].v, 0, 0 };
                s3d_draw(1, k, 4);
            }
            bad = tl_differ(b32 ? 1 : 0x21, 256, &drawn);
            CHECK(bad <= 4 && drawn > 1000, "stages %02x: %d pixels of %d differ", st, bad, drawn);
        }

        /* A floor from behind the eye to past the far plane: the depths 1 to 9 of it are left. */
        {
            static const tl_vtx_t f[4] = { { -40, -2, -10, { 0 }, 0xff808080u, 0, 0 }, { -40, -2, 40, { 0 }, 0xff808080u, 0, 0 },
                                           { 40, -2, -10, { 0 }, 0xff808080u, 0, 0 }, { 40, -2, 40, { 0 }, 0xff808080u, 0, 0 } };

            tl_init(b32, 0x1f);
            tl_perspective();
            s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
            s3d_clear(0, 0);
            tl_draw(1, f, 4);
            /* Row y shows depth 128 / (y - 64): 9 at row 78.2; the row below the screen is at 2. */
            CHECK(!s3d_get(64, 70) && !s3d_get(64, 78) && s3d_get(64, 79) && s3d_get(5, 100) && s3d_get(120, 127), "a floor cut at the far plane");
            bad = 0;
            for (int y = 79; y < 128; y++) {
                const double z = 128.0 / (y - 64), want = (1.125 - 1.125 / z) * (b32 ? 16777215.0 : 65535.0);

                bad += fabs((double) s3d_getz(64, y) - want) > (b32 ? 400.0 : 2.0);
            }
            CHECK(!bad, "the floor's depths: %d rows wrong", bad);
            s3d_reg(0x4164, 0xe40048d9u); /* no clipping: to the horizon, and nothing from behind the eye */
            s3d_clear(0, 0);
            tl_draw(1, f, 4);
            CHECK(s3d_get(64, 78) && !s3d_get(64, 60) && !s3d_get(64, 20), "without the clip bits");
            /* The near plane, with the eye at the floor's height it would show at 1. */
            tl_mv[1][3] = 1.5f; /* the floor half a unit below: depth 32 / (y - 64), 1 at row 96 */
            tl_send();
            s3d_reg(0x4164, 0xe40048dfu);
            s3d_clear(0, 0);
            tl_draw(1, f, 4);
            CHECK(s3d_get(64, 95) && !s3d_get(64, 97) && !s3d_get(64, 120), "a floor cut at the near plane");
        }

        /* OpenGL's: depth -W to W, the offsets folded into the matrix, half the Z scale. */
        {
            static const tl_vtx_t g[4] = { { -1, 1, -2, { 0 }, 0xffff0000u, 0, 0 }, { 1, 1, -2, { 0 }, 0xff00ff00u, 0, 0 },
                                           { -1, -1, -4, { 0 }, 0xff0000ffu, 0, 0 }, { 1, -1, -4, { 0 }, 0xffffffffu, 0, 0 } };

            tl_init(b32, 0x1f);
            tl_proj[3][2] = -1.0f;
            tl_proj[3][3] = 0.0f;
            tl_proj[2][2] = -10.0f / 8.0f - 1.0f; /* near 1, far 9, plus W */
            tl_proj[2][3] = -18.0f / 8.0f;
            tl_proj[1][1] = 1.0f;
            tl_proj[1][2] = 1.0f; /* 64 / -64 times W */
            tl_send();
            tl_planes(-1.0f, -9.0f);
            s3d_reg(0x412f, 0);
            s3d_reg(0x4130, 0x4e800000u);
            s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
            s3d_clear(0, 0);
            tl_draw(1, g, 4);
            tl_keep();
            tl_init(b32, 0x00);
            s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
            {
                static const s3d_vtx_t k[4] = { { 32, 32, 0.5625f, 0.5f, 0xffff0000u, 0 }, { 96, 32, 0.5625f, 0.5f, 0xff00ff00u, 0 },
                                                { 48, 80, 0.84375f, 0.25f, 0xff0000ffu, 0 }, { 80, 80, 0.84375f, 0.25f, 0xffffffffu, 0 } };

                s3d_clear(0, 0);
                s3d_draw(1, k, 4);
            }
            bad = tl_differ(b32 ? 1 : 0x21, 256, &drawn);
            CHECK(bad <= 4 && drawn > 1000, "OpenGL's matrices: %d pixels of %d differ", bad, drawn);
            /* The same, all of the projection scaled down, as S3's driver for Windows 98 sends it. */
            tl_init(b32, 0x1f);
            tl_proj[3][2] = -0x1p-30f;
            tl_proj[3][3] = 0.0f;
            tl_proj[2][2] = (-10.0f / 8.0f - 1.0f) * 0x1p-30f;
            tl_proj[2][3] = -18.0f / 8.0f * 0x1p-30f;
            tl_proj[0][0] = tl_proj[1][1] = tl_proj[1][2] = 0x1p-30f;
            tl_send();
            tl_planes(-1.0f, -9.0f);
            s3d_reg(0x412f, 0);
            s3d_reg(0x4130, 0x4e800000u);
            s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12) | (b32 ? 0x80000000u : 0));
            s3d_clear(0, 0);
            tl_draw(1, g, 4);
            bad = tl_differ(b32 ? 1 : 0x21, 256, &drawn);
            CHECK(bad <= 4 && drawn > 1000, "a projection scaled down: %d pixels of %d differ", bad, drawn);
            /* A depth range of 1 to 1, as S3's OpenGL drivers send it for a sky: Z the far plane's distance
               at every vertex. All of it is drawn, at a depth of 1.0. */
            tl_proj[3][2] = -1.0f;
            tl_proj[2][2] = 0.0f;
            tl_proj[2][3] = 9.0f;
            tl_proj[0][0] = tl_proj[1][1] = tl_proj[1][2] = 1.0f;
            tl_send();
            s3d_reg(0x4130, 0x4f000000u);
            s3d_clear(0, 0);
            tl_draw(1, g, 4);
            bad = 0;
            for (int i = 0; i < 128 * 128; i++) {
                const uint32_t c = s3d_get(i & 127, i >> 7);

                bad += !s3d_near(c, tl_shot[0][i], b32 ? 1 : 0x21) || (c && (s3d_getz(i & 127, i >> 7) != (b32 ? 0xffffffu : 0xffffu)));
            }
            CHECK(bad <= 4, "a sky at the far plane: %d pixels differ", bad);
            /* The planes cut it where they say, whatever its depth: Z -3 is at row 64. */
            tl_planes(-1.0f, -3.0f);
            s3d_clear(0, 0);
            tl_draw(1, g, 4);
            CHECK(s3d_get(64, 40) && s3d_get(64, 62) && !s3d_get(64, 66) && !s3d_get(64, 78), "a sky cut at the far plane");
            tl_planes(-3.0f, -9.0f);
            s3d_clear(0, 0);
            tl_draw(1, g, 4);
            CHECK(!s3d_get(64, 40) && !s3d_get(64, 62) && s3d_get(64, 66) && s3d_get(64, 78), "a sky cut at the near plane");
        }
    }

    /* Culling and flat shading follow the triangle, cut or whole. */
    tl_init(1, 0x1f);
    tl_perspective();
    for (int cull = 0; cull < 4; cull++) {
        static const tl_vtx_t f[4] = { { -40, -2, 42, { 0 }, 0xffff0000u, 0, 0 }, { 40, -2, 42, { 0 }, 0xff00ff00u, 0, 0 },
                                       { -40, -2, -38, { 0 }, 0xff0000ffu, 0, 0 }, { 40, -2, -38, { 0 }, 0xffffffffu, 0, 0 } };

        s3d_reg(0x4164, 0xe40068dfu);
        s3d_reg(0x416a, (uint32_t) cull << 26);
        s3d_clear(0, 0);
        tl_draw(1, f, 4);
        CHECK((s3d_get(20, 120) != 0) == (cull != 2) && (s3d_get(110, 120) != 0) == (cull != 2), "culling %d of cut triangles", cull);
        if (cull != 2)
            CHECK(s3d_get(20, 120) == 0xff0000ffu && s3d_get(110, 120) == 0xffffffffu, "flat: %08x %08x", s3d_get(20, 120), s3d_get(110, 120));
    }

    /* Lighting. The vertex's own colour is not looked at; its alpha comes from 40F8h. */
    {
        static const float zero[3] = { 0, 0, 0 }, one[3] = { 1, 0, 0 }, half[3] = { 0, 0.5f, 0 }, back[3] = { 0, 0, -1 }, at[3] = { 0, 0, -2 };
        static const float side[3] = { 0.6f, 0, -0.8f };
        uint32_t           c;

        tl_init(1, 0x19);
        s3d_reg(0x40f8, 0x00800000u | tl_13(0.2f));
        s3d_reg(0x40f9, (tl_13(0.4f) << 16) | tl_13(2.0f));
        CHECK(tl_lit(0, 0, 0.5f, 0, 0, -1) == 0x12345678u, "lighting off");
        s3d_reg(0x40fc, 0x08000000u);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(s3d_near(c, 0x803366ffu, 1), "ambient alone: %08x", c);
        s3d_reg(0x40f8, 0xff0000u);
        s3d_reg(0x40f9, 0);
        tl_light(0, 2, back, zero, one, 0.0f, 0.8f, 0.0f);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(s3d_near(c, 0xffcc6633u, 1), "a directional light: %08x", c);
        c = tl_lit(0, 0, 0.5f, 0.8f, 0, -0.6f);
        CHECK(s3d_near(c, 0xff7a3d1fu, 1), "at an angle: %08x", c);
        c = tl_lit(0, 0, 0.5f, 0, 0, 1);
        CHECK(c == 0xff000000u, "from behind: %08x", c);
        s3d_reg(0x4110, 0);
        s3d_reg(0x4112, s3d_f(-1.0f)); /* X' = -Z */
        s3d_reg(0x4116, s3d_f(1.0f));  /* Z' = X */
        s3d_reg(0x4118, 0);
        c = tl_lit(0, 0, 0.5f, -1, 0, 0);
        CHECK(s3d_near(c, 0xffcc6633u, 1), "the normal's matrix: %08x", c);
        s3d_reg(0x4110, s3d_f(1.0f));
        s3d_reg(0x4112, 0);
        s3d_reg(0x4116, 0);
        s3d_reg(0x4118, s3d_f(1.0f));
        tl_light(0, 2, back, zero, one, 0.2f, 0.4f, 0.0f);
        tl_light(1, 2, back, zero, one, 0.0f, -0.2f, 0.0f);
        s3d_reg(0x40fc, 0x09000000u);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(s3d_near(c, 0xff66331au, 1), "two lights, one that takes away: %08x", c);

        /* A point light 2.5 from the vertex, attenuated by distance alone: 1 / (0.5 x 2.5). */
        s3d_reg(0x40fc, 0x08000000u);
        tl_light(0, 0, at, zero, half, 0.0f, 1.0f, 0.0f);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(s3d_near(c, 0xffcc6633u, 1), "a point light: %08x", c);
        s3d_reg(0x4013, s3d_f(2.4f));
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(c == 0xff000000u, "out of its range: %08x", c);
        /* A spot, the vertex on its axis, in the ring (cosine 0.7: half way, squared), and outside. */
        tl_light(0, 1, at, back, one, 0.0f, 1.0f, 0.0f);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(s3d_near(c, 0xffff8040u, 1), "a spot: %08x", c);
        c = tl_lit(2.5f * 1.0202041f, 0, 0.5f, -0.7141428f, 0, -0.7f);
        CHECK(s3d_near(c, 0xff402010u, 2), "in the spot's ring: %08x", c);
        c = tl_lit(2.5f * 2.0f, 0, 0.5f, -0.8944272f, 0, -0.4472136f);
        CHECK(c == 0xff000000u, "outside the spot: %08x", c);

        /* The highlight, only when the last step adds the specular colour. */
        tl_light(0, 2, side, zero, one, 0.0f, 0.0f, 1.0f);
        s3d_reg(0x40fc, 0x08000000u | (0x20u << 12)); /* power 2 */
        s3d_reg(0x40f8, 0xff0000u);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1);
        CHECK(c == 0xff000000u, "no specular colour: %08x", c);
        s3d_reg(0x4181, 0x1081u);
        c = tl_lit(0, 0, 0.5f, 0, 0, -1); /* N.H squared = 0.9 */
        CHECK(s3d_near(c & 0xffffffu, 0xe67339u, 1), "a highlight: %08x", c);
        s3d_reg(0x40fc, 0x28000000u | (0x20u << 12));
        c = tl_lit(1.0f, 0, 1.0f, 0, 0, -1); /* seen from (-1, 0, -1) / sqrt 2 */
        CHECK(s3d_near(c & 0xffffffu, 0xfd7e3fu, 2), "a highlight from the origin: %08x", c);
    }
    tl_init(1, 0);
}

static int
s2k_rnd(uint32_t *seed, int n)
{
    *seed = *seed * 1103515245u + 12345u;
    return (int) ((*seed >> 8) % (uint32_t) n);
}

/* Plain fills and copies eight pixels at a time, against the same rectangle one pixel at a time: every
   depth, linear and tiled, all four directions, clipped, off the edges and over their own source. */
static void
test_savage2000_rects(void)
{
    static uint8_t was[0x100000], one[0x100000];
    const uint32_t base = 0x300000;
    uint32_t       seed = 12345;
    int            fast = 0, bad = 0, unmarked = 0;

    if (v->chip != SAVAGE_2000)
        return;
#define RND(n) s2k_rnd(&seed, n)
    for (uint32_t i = 0; i < sizeof(was); i++)
        was[i] = (uint8_t) ((i * 2654435761u) >> 21);
    for (int k = 0; k < 4000; k++) {
        const int    b = 1 << RND(3), copy = RND(3) != 0, clip = RND(4), dir = RND(4);
        savage_bd_t *d = savage_bd(v, BD_PBD), *f = savage_bd(v, BD_SBD);
        const int    w = 1 + RND(150), h = 1 + RND(60), sx = RND(300) - 8, sy = RND(130) - 8, dx = RND(300) - 20, dy = RND(130) - 20;
        int          marked = 1;

        d->offset = base + (uint32_t) (RND(3) * 16);
        d->hi     = ((uint32_t) (8 * b) << 16) | (RND(2) ? 0x01000000u : 0) | (uint32_t) (512 + 128 * RND(3));
        f->offset = RND(4) ? base + 0x80000 : base;
        f->hi     = ((uint32_t) (8 * b) << 16) | (RND(2) ? 0x01000000u : 0) | (uint32_t) (512 + 128 * RND(3));
        if ((f->offset == base) && RND(2))
            *f = *d;
        /* the target the primary bitmap, the source the secondary one or a colour */
        v->bci.cmd = 0x48cc0800u | (copy ? 0x100u : 0x8000u) | ((uint32_t) clip << 13) | ((uint32_t) dir << 24);
        v->bci.p[P_COLOR0] = 0xa5c3b796u;
        v->bci.p[P_SRC_XY] = ((uint32_t) (sy & 0xffff) << 16) | (uint32_t) (sx & 0xffff);
        v->bci.p[P_DST_XY] = ((uint32_t) (dy & 0xffff) << 16) | (uint32_t) (dx & 0xffff);
        v->bci.p[P_WH]     = ((uint32_t) h << 16) | (uint32_t) w;
        v->bci.clip_l = RND(200);
        v->bci.clip_r = RND(400);
        v->bci.clip_t = RND(60);
        v->bci.clip_b = RND(150);
        memcpy(&sv->vram[base], was, sizeof(was));
        memset(&sv->changedvram[base >> 12], 0, sizeof(was) >> 12);
        if (!savage2000_rt_rect(v))
            continue;
        fast++;
        for (uint32_t pg = 0; pg < sizeof(was) >> 12; pg++)
            if (memcmp(&sv->vram[base + (pg << 12)], &was[pg << 12], 4096) && !sv->changedvram[(base >> 12) + pg])
                marked = 0;
        unmarked += !marked;
        memcpy(one, &sv->vram[base], sizeof(one));
        memcpy(&sv->vram[base], was, sizeof(was));
        savage_rect(v);
        if (memcmp(one, &sv->vram[base], sizeof(one)) && !bad++)
            CHECK(0, "rectangle %d: %08x, %dx%d from %d,%d to %d,%d at %d bpp differs", k, v->bci.cmd, w, h, sx, sy, dx, dy, 8 * b);
    }
#undef RND
    CHECK(fast > 2000, "%d of 4000 rectangles drawn eight pixels at a time", fast);
    CHECK(!bad, "%d of %d rectangles differ", bad, fast);
    CHECK(!unmarked, "%d rectangles left a changed page unmarked", unmarked);
    v->bci.state = BCI_IDLE;
}

static void
test_savage2000_threads(void)
{
    static uint8_t one[0x100000];

    if (v->chip != SAVAGE_2000)
        return;

    for (int b32 = 0; b32 < 2; b32++) {
        fill_vram();
        s3d_frames(b32);
        memcpy(one, &sv->vram[S3D_FB], sizeof(one));
        fill_vram();
        walk_open();
        s3d_frames(b32);
        CHECK(walk_rt.tris > 400, "%d jobs queued", (int) walk_rt.tris);
        CHECK(walk_rt.waits <= 24, "waited %d times", (int) walk_rt.waits);
        walk_close();
        CHECK(!memcmp(one, &sv->vram[S3D_FB], 0x20000), "three workers draw what one draws, %d bpp", b32 ? 32 : 16);
        CHECK(!memcmp(one + S3D_TX - S3D_FB, &sv->vram[S3D_TX], 0x20000), "... in the texture");
        CHECK(!memcmp(one + S3D_FR - S3D_FB, &sv->vram[S3D_FR], 0x10000), "... and on the screen");
    }

    /* What waits and what does not. */
#define WAITS(n, stmt, what)                                                             \
    do {                                                                                 \
        const int before_ = (int) walk_rt.waits;                                         \
                                                                                         \
        stmt;                                                                            \
        CHECK(((int) walk_rt.waits - before_) == (n), what ": %d waits", (int) walk_rt.waits - before_); \
    } while (0)
    s3d_init(0);
    walk_open();
    s3d_reg(0x416c, 0x02030000u | (S3D_ZB >> 12));
    s3d_reg(0x416d, 0x00000fa3u);
    WAITS(0, s3d_square(0xffffffffu, 0, 0.5f), "the target and the depth buffer");
    CHECK(walk_rt.nsurf == 2 && walk_rt.tris == 2, "two surfaces: %d", walk_rt.nsurf);
    WAITS(0, s3d_rect(S3D_ZB, 0, 0xffff, 0, 0, 0, 0, 128, 128), "the depth buffer's clear");
    WAITS(0, s3d_rect(S3D_FR, S3D_FB, 0, 0, 0, 0, 0, 128, 128), "the copy to the screen");
    CHECK(walk_rt.tris == 4, "both queued");
    WAITS(1, s3d_rect(S3D_FR, S3D_FB, 0, 0, 0, 0, 1, 128, 100), "a copy to other rows");
    s3d_square(0xffffffffu, 0, 0.5f);
    s3d_reg(0x4166, ((S3D_ZB >> 4) & 0x7fffffc0u) | 8); /* the depth buffer as a target of another width */
    s3d_reg(0x416c, 0x04010000u | (0x300000 >> 12));
    s3d_reg(0x416d, 0x00000fa7u);
    WAITS(1, s3d_square(0xffffffffu, 0, 0.5f), "memory drawn as another surface");
    s3d_reg(0x4166, ((S3D_FB >> 4) & 0x7fffffc0u) | 4);
    s3d_tex(0, 0, 6, 6, 6, S3D_ZB);
    WAITS(1, s3d_square(0xffffffffu, 0, 0.5f), "a texture that queued triangles draw");
    s3d_tex(0, 0, 6, 6, 6, S3D_TX);
    s3d_reg(0x4166, ((S3D_ZB >> 4) & 0x7fffffc0u) | 4);
    WAITS(1, s3d_square(0xffffffffu, 0, 0.5f), "drawing where queued triangles read a texture");
    CHECK(!walk_rt.inline_tris, "so far all queued");
    s3d_reg(0x4166, ((S3D_FB >> 4) & 0x7fffffc0u) | 4);
    s3d_tex(0, 0, 6, 6, 6, S3D_FB);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK(walk_rt.why[2] == 2, "its own target as the texture");
    s3d_tex(0, 0, 6, 6, 6, 0x100001);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK(!walk_rt.why[0], "a texture in system memory is copied for the threads");
    s3d_tex(0, 0, 15, 15, 6, 0x100001);
    s3d_square(0xffffffffu, 0, 0.5f);
    CHECK(walk_rt.why[0] == 2, "one too big for that is drawn in order");
    s3d_init(0);
    s3d_reg(0x4166, ((S3D_FB >> 4) & 0x7fffffc0u) | 1);
    s3d_reg(0x416b, 0x08000000u | (127u << 11) | 255u);
    {
        const s3d_vtx_t p[3] = { { 0, 0, 0, 1, 0, 0, 0, 0, 0, 0 }, { 100, 0, 0, 1, 0, 0, 0, 0, 0, 0 }, { 0, 50, 0, 1, 0, 0, 0, 0, 0, 0 } };

        s3d_draw(0, p, 3);
    }
    CHECK(walk_rt.why[1] == 1, "a target narrower than the triangle");
#undef WAITS
    walk_close();
    s3d_init(0);
}

/* Textures in system memory, which the guest rewrites between two draws, with and without a word to
   the chip: the threads draw what one core draws. */
static void
s3d_system_frames(void)
{
    for (int i = 0; i < 4096; i++)
        pc_ram[i] = (uint32_t) i * 0x01234567u;
    s3d_init(0);
    s3d_tex(0, 0, 6, 6, 6, 0x100001);
    s3d_square(0xffffffffu, 0, 0.5f);
    s3d_rect(S3D_FR, S3D_FB, 0, 0, 0, 0, 0, 128, 128);
    for (int i = 0; i < 2048; i++)
        pc_ram[i] ^= 0xffffffffu;
    s3d_square(0xffffffffu, 0, 0.5f);
    s3d_rect(S3D_TX, S3D_FB, 0, 0, 0, 0, 0, 128, 128);
    pc_ram[77] ^= 0x7fff7fffu;
    s3d_tex(0, 0, 6, 6, 6, 0x100001);
    s3d_square(0xffffffffu, 0, 0.5f);
}

static void
test_savage2000_system(void)
{
    static uint8_t one[3][0x10000];

    if (v->chip != SAVAGE_2000)
        return;
    fill_vram();
    s3d_system_frames();
    memcpy(one[0], &sv->vram[S3D_FR], 0x10000);
    memcpy(one[1], &sv->vram[S3D_TX], 0x10000);
    memcpy(one[2], &sv->vram[S3D_FB], 0x10000);
    CHECK(memcmp(one[0], one[1], 0x8000), "the texture shows");
    CHECK(memcmp(one[1], one[2], 0x8000), "one word of it too");
    fill_vram();
    walk_open();
    s3d_system_frames();
    CHECK(!walk_rt.inline_tris, "%d in order", (int) walk_rt.inline_tris);
    CHECK(v->s2k_npool == 3, "%d copies", v->s2k_npool);
    walk_close();
    CHECK(!memcmp(one[0], &sv->vram[S3D_FR], 0x10000), "first picture");
    CHECK(!memcmp(one[1], &sv->vram[S3D_TX], 0x10000), "after the guest rewrote the texture");
    CHECK(!memcmp(one[2], &sv->vram[S3D_FB], 0x10000), "after it changed a word");
    s3d_init(0);
}

/* The Savage2000's page flip: MeTaL's (bits 22:21) shows the new start at once, the plain one leaves
   it to the retrace; the command behind it is taken either way. */
static void
test_savage2000_flip(void)
{
    if (v->chip != SAVAGE_2000)
        return;
    for (int i = 0; i < 2; i++) {
        const uint32_t start = i ? 0x142000 : 0x0a0000;
        const uint32_t shown = v->disp_base;

        s3d_reg(0x5070, start);
        s3_savage_bci_write(v, i ? 0xb0600000u : 0xb0000000u);
        s3_savage_bci_write(v, 0xc0000000u);
        CHECK(v->bci.state == BCI_IDLE, "the command after a flip, state %d", v->bci.state);
        if (i) {
            CHECK(v->disp_base == savage_primary_start(v), "a flip to %06x shows %06x", start, v->disp_base);
            CHECK(!v->pri_dirty, "a flip leaves its address waiting");
        } else {
            CHECK(v->disp_base == shown, "a plain flip to %06x shows %06x before the retrace", start, v->disp_base);
            CHECK(v->pri_dirty, "a plain flip loses its address");
        }
        s3d_reg(0x3040, 0x00010002u + (uint32_t) i);
    }
    /* The flip's own tag: shown once the start address before it is, at the retrace or by a flip
       at once; right away with none waiting; the other tags are left alone. */
    s3d_reg(0x5070, 0);
    s3_savage_bci_write(v, 0xb0600000u);
    s3_savage_bci_write(v, 0x98000042u);
    s3_savage_bci_write(v, 0x9a000010u);
    CHECK(mm_in(0x48c6c) == 0x10, "a flip's tag with none waiting: %08x", mm_in(0x48c6c));
    s3d_reg(0x5070, 0x0a0000);
    s3_savage_bci_write(v, 0x9a000011u);
    s3_savage_bci_write(v, 0x9a000011u);
    CHECK(mm_in(0x48c6c) == 0x10, "a flip's tag before the retrace: %08x", mm_in(0x48c6c));
    s3_savage_vblank_start(&v->svga);
    CHECK(mm_in(0x48c6c) == 0x11, "a flip's tag after the retrace: %08x", mm_in(0x48c6c));
    s3d_reg(0x5070, 0x142000);
    s3_savage_bci_write(v, 0x9a000012u);
    s3_savage_bci_write(v, 0xb0600000u);
    CHECK(mm_in(0x48c6c) == 0x12, "a flip's tag after a flip at once: %08x", mm_in(0x48c6c));
    CHECK((mm_in(0x48c68) & 0xffff) == 0x42, "event tag 0 after a flip's tag: %08x", mm_in(0x48c68));
    /* Three buffers, numbered in 5071h: a start address waits until the one before it is shown, and
       everything behind it too, from the CPU or in the middle of a command DMA. */
    for (int dma = 0; dma < 2; dma++) {
        s3d_reg(0x5071, 0x10096000);
        s3d_reg(0x5070, 0x0a0000);
        s3_savage_bci_write(v, 0x98000050u);
        CHECK(!mm_in(0x48c60) && ((mm_in(0x48c68) & 0xffff) == 0x50), "the first of three buffers waits: %08x", mm_in(0x48c60));
        if (dma) {
            uint32_t *p = &pc_ram[0x1000 / 4];

            for (int i = 0; i < 8; i++)
                p[i] = 0xc0000000u;
            p[0] = 0x96005070u;
            p[1] = 0x142000;
            p[2] = 0x98000051u;
            s3_savage_bci_write(v, 0xa8000000u | (0x00101000u >> 5));
        } else {
            s3d_reg(0x5070, 0x142000);
            s3_savage_bci_write(v, 0x98000051u);
        }
        s3_savage_bci_write(v, 0x99000052u);
        CHECK((mm_in(0x48c68) & 0xffff) == 0x50, "a tag behind a held flip shows: %08x (%d)", mm_in(0x48c68), dma);
        CHECK(mm_in(0x48c60) & 0xfffff, "idle behind a held flip (%d)", dma);
        s3_savage_vblank_start(&v->svga);
        CHECK(savage_primary_start(v) == 0x0a0000, "the first of three buffers is skipped: %06x (%d)", savage_primary_start(v), dma);
        CHECK(!mm_in(0x48c60) && (mm_in(0x48c68) == 0x00520051), "after the retrace: %08x, tags %08x (%d)", mm_in(0x48c60), mm_in(0x48c68), dma);
        s3_savage_vblank_start(&v->svga);
        CHECK(savage_primary_start(v) == 0x142000, "the second of three buffers: %06x (%d)", savage_primary_start(v), dma);
    }
    s3d_reg(0x5071, 0);
    s3d_reg(0x5070, 0);
    s3_savage_bci_write(v, 0xb0600000u);
}

static void
test_savage2000_scale(void)
{
    const uint32_t src = 0x190000, dst = 0x1b5800;

    if (v->chip != SAVAGE_2000)
        return;
    for (int planar = 0; planar < 2; planar++) {
        /* 320 x 240: the brightness rises by the pixel, U and V are the same all over. */
        for (uint32_t y = 0; y < 240; y++) {
            for (uint32_t x = 0; x < 320; x++) {
                if (planar) {
                    sv->vram[src + y * 320 + x] = (uint8_t) (x / 2 + y / 4);
                    sv->vram[src + 320 * 240 + (y / 2) * 160 + x / 2] = 0x60;
                    sv->vram[src + 320 * 240 * 5 / 4 + (y / 2) * 160 + x / 2] = 0xa0;
                } else {
                    sv->vram[src + y * 640 + x * 2]     = (uint8_t) (x / 2 + y / 4);
                    sv->vram[src + y * 640 + x * 2 + 1] = (x & 1) ? 0xa0 : 0x60;
                }
            }
        }
        for (int out = 1; out < 4; out++) {
            int bad = 0;

            memset(&sv->vram[dst], 0xee, 0x40000);
            s3d_reg(0x305c, dst);
            s3d_reg(0x305d, (out == 3) ? 0x00200140u : 0x00100140u);
            s3d_reg(0x3040, (10u << 16) | 5u);
            s3d_reg(0x1280, planar ? 0x00000141u : 0x00200281u);
            s3d_reg(0x1281, src);
            s3d_reg(0x1282, src + 320 * 240);
            s3d_reg(0x1283, src + 320 * 240 * 5 / 4);
            s3d_reg(0x128a, 160);
            s3d_reg(0x62c9, 0);
            s3d_reg(0x62ca, 0x00a01999u); /* 320 to 200, 240 to 150 */
            s3d_reg(0x62cb, 0x00a01999u);
            s3d_reg(0x62cc, (149u << 16) | 199u);
            s3d_reg(0x62cf, ((uint32_t) !planar << 25) | ((uint32_t) out << 23));
            s3_savage_bci_write(v, 0xc8000000u);
            for (int y = 0; y < 150; y += 7) {
                for (int x = 0; x < 200; x++) {
                    const uint32_t a = dst + (uint32_t) (((y + 5) * 320 + x + 10) * ((out == 3) ? 4 : 2));
                    const double   l = x * 1.6 / 2 + y * 1.6 / 4;

                    if (out == 1)
                        bad += (fabs(sv->vram[a] - l) > 1.5) || (sv->vram[a + 1] != ((x & 1) ? 0xa0 : 0x60));
                    else {
                        const uint32_t c = (out == 3) ? *(uint32_t *) &sv->vram[a] : savage_565_to_argb(*(uint16_t *) &sv->vram[a]);
                        const double   g = MIN(MAX(1.164 * (l - 16) - 0.392 * -32 - 0.813 * 32, 0.0), 255.0);

                        bad += fabs((double) ((c >> 8) & 0xff) - g) > 5.0;
                    }
                }
            }
            CHECK(!bad, "scaled copy, %s to format %d: %d pixels wrong", planar ? "planar" : "YUY2", out, bad);
            CHECK(sv->vram[dst + (5 * 320 + 9) * ((out == 3) ? 4 : 2)] == 0xee && sv->vram[dst + (5 * 320 + 210) * ((out == 3) ? 4 : 2)] == 0xee,
                  "scaled copy: only its rectangle");
        }
    }
    s3d_reg(0x3040, 0);
}

/* ---- its motion compensation ---- */

#define MC_MB 4 /* the pictures' macroblocks a side */
static uint8_t  mc_pic[3][3][64][64]; /* two references and the picture made, by plane (Y, Cb, Cr), line, pixel */
static uint32_t mc_seed = 1;

static uint32_t
mc_rnd(void)
{
    mc_seed = mc_seed * 1664525u + 1013904223u;
    return mc_seed >> 8;
}

/* Where a pixel is: 4 KB a plane, Y, Cr, Cb, each in 16x16 tiles. */
static uint32_t
mc_at(int pic, int k, int x, int y)
{
    static const int order[3] = { 0, 2, 1 };

    return 0x200000u + (uint32_t) pic * 0x3000u + (uint32_t) order[k] * 0x1000u
        + (uint32_t) ((y / 16) * (k ? MC_MB / 2 : MC_MB) + x / 16) * 256u + (uint32_t) (y % 16) * 16u + (uint32_t) (x % 16);
}

/* A pixel of a reference in half pixels, by the MPEG-2 rules; f: its field, or -1. */
static int
mc_ref(int pic, int k, int hx, int hy, int f)
{
    const int w = k ? 32 : 64, h = (f < 0) ? w : w / 2;
    int       x0 = (int) floor(hx / 2.0), y0 = (int) floor(hy / 2.0), sum = 0;

    for (int i = 0; i < 4; i++) {
        int x = x0 + ((i & 1) ? (hx & 1) : 0), y = y0 + ((i & 2) ? (hy & 1) : 0);

        x = (x < 0) ? 0 : ((x >= w) ? w - 1 : x);
        y = (y < 0) ? 0 : ((y >= h) ? h - 1 : y);
        sum += mc_pic[pic][k][(f < 0) ? y : (2 * y + f)][x];
    }
    return (sum + 2) / 4;
}

static uint32_t mc_pal[16];
static uint8_t  mc_sub[30][48]; /* at 5,9 of the picture, 46 of each line shown */

/* A picture's sample k with the sub-picture over it. */
static int
mc_over(int c, int k, int x, int y, int on)
{
    int b, a;

    if (!on || (x < 5) || (x > 50) || (y < 9) || (y > 38))
        return c;
    b = mc_sub[y - 9][x - 5];
    a = (b > 15) ? b / 16 + 1 : 0;
    return (c * (16 - a) + (int) ((mc_pal[b % 16] >> (k ? 8 * (k - 1) : 16)) & 0xff) * a + 8) / 16;
}

static void
test_savage2000_mocomp(void)
{
    int bad = 0, kinds[4] = { 0 };

    if (v->chip != SAVAGE_2000)
        return;
    for (int p = 0; p < 3; p++)
        for (int k = 0; k < 3; k++)
            for (int y = 0; y < (k ? 32 : 64); y++)
                for (int x = 0; x < (k ? 32 : 64); x++)
                    sv->vram[mc_at(p, k, x, y)] = mc_pic[p][k][y][x] = (uint8_t) mc_rnd();

    for (int n = 0; (n < 6000) && (bad < 5); n++) {
        const int      pict  = 1 + (int) (mc_rnd() % 3);              /* top field, bottom field, frame */
        const int      field = pict - 1;
        const int      dir   = (int) (mc_rnd() % 4);                  /* 1 forward, 2 backward */
        const int      mt    = 1 + (int) (mc_rnd() % 3);
        const int      dual  = (mt == 3); /* dual prime: the average of both fields */
        const int      split = (pict == 3) ? (mt == 1) : (mt == 2);
        const int      fdct  = (pict == 3) && (mc_rnd() & 1);
        const int      second = (pict != 3) && (mc_rnd() & 1);
        const int      ptype = (dir == 0) ? 1 : ((dir == 1) ? 2 : 3);
        const int      mbx   = (int) (mc_rnd() % MC_MB), mby = (int) (mc_rnd() % ((pict == 3) ? MC_MB : (MC_MB / 2)));
        const uint32_t cbp   = mc_rnd() & 63, used = mc_rnd() & 15, dbl = (mc_rnd() & 1) ? (mc_rnd() & 63) : 0;
        const int      sys   = (int) (mc_rnd() & 1);
        const uint32_t from  = sys ? 0x100000u : 0x240000u;
        int            vx[4], vy[4], vf[4], at = 0;
        int            res[3][16][16] = { { { 0 } } };
        uint8_t        was[3][64][64];

        memcpy(was, mc_pic[2], sizeof(was)); /* a second field may move from the first */
        kinds[pict]++;
        for (int i = 0; i < 4; i++) {
            vx[i] = (int) (mc_rnd() % 81) - 40;
            vy[i] = (int) (mc_rnd() % 81) - 40;
            vf[i] = (int) (mc_rnd() & 1);
            s3d_reg(0x2246u + (uint32_t) i, ((uint32_t) vx[i] & 0x1fff) | (((uint32_t) vy[i] & 0x3ff) << 16) | ((uint32_t) vf[i] << 28));
            if (!(used & (8u >> i)))
                vx[i] = vy[i] = vf[i] = 0;
        }
        for (int b = 0; b < 6; b++) {
            if (!(cbp & (32u >> b)))
                continue;
            for (int i = 0; i < 64; i++, at++) {
                const uint8_t d  = (uint8_t) mc_rnd();
                const int     bx = (b < 4) ? ((b & 1) * 8 + i % 8) : (i % 8);
                const int     by = (b >= 4) ? (i / 8) : (fdct ? ((i / 8) * 2 + b / 2) : ((b / 2) * 8 + i / 8));

                if (sys)
                    ((uint8_t *) pc_ram)[at] = d;
                else
                    sv->vram[from + (uint32_t) at] = d;
                res[(b < 4) ? 0 : (b - 3)][by][bx] = (dir ? (int8_t) d : d) * ((dbl & (32u >> b)) ? 2 : 1);
            }
        }
        s3d_reg(0x2240, 0x201u << 16 | 0x200u);
        s3d_reg(0x2241, 0x203u << 16 | 0x202u);
        s3d_reg(0x2242, 0x205u << 16 | 0x204u);
        s3d_reg(0x2243, 0x207u << 16 | 0x206u);
        s3d_reg(0x2244, 0x208u | ((uint32_t) MC_MB << 14) | ((uint32_t) MC_MB << 20) | ((uint32_t) ptype << 27) | ((uint32_t) pict << 29)
                    | ((uint32_t) second << 31));
        s3d_reg(0x2245, dbl);
        s3d_reg(0x1281, from | (sys ? 3u : 0u));
        s3d_reg(0x1280, 0x2u);
        s3d_reg(0x224a, cbp | ((uint32_t) fdct << 6) | ((uint32_t) dir << 7) | ((uint32_t) mt << 9) | ((uint32_t) mby << 11)
                    | ((uint32_t) mbx << 17) | (used << 24) | (1u << 28));

        for (int k = 0; k < 3; k++) {
            const int s = k ? 8 : 16;

            for (int y = 0; y < s; y++) {
                for (int x = 0; x < s; x++) {
                    int line = mby * s + y, sum = 0, cnt = 0, e;

                    for (int d = 0; d < 2; d++) {
                        int part = split ? ((pict == 3) ? (y & 1) : (y >= s / 2)) : 0;
                        int q    = d * 2 + part, mx, my, r = d;

                        if (!(dir & (1 << d)))
                            continue;
                        mx = k ? (vx[q] / 2) : vx[q];
                        my = k ? (vy[q] / 2) : vy[q];
                        if (dual) {
                            const int fr = (pict == 3), own = fr ? (line & 1) : field, l2 = fr ? (line / 2) : line;
                            int       m = 0;

                            for (int i = 0; i < 2; i++) {
                                const int u = i ? ((fr && own) ? 2 : (d * 2 + 1)) : (d * 2);

                                m += mc_ref((i && second && (ptype == 2)) ? 2 : d, k, (mbx * s + x) * 2 + (k ? (vx[u] / 2) : vx[u]),
                                            l2 * 2 + (k ? (vy[u] / 2) : vy[u]), i ? !own : own);
                            }
                            sum += (m + 1) / 2;
                            cnt++;
                            continue;
                        }
                        if (second && (ptype == 2) && (vf[q] != field))
                            r = 2; /* the frame's first field */
                        if ((pict == 3) && !split)
                            sum += mc_ref(r, k, (mbx * s + x) * 2 + mx, line * 2 + my, -1);
                        else
                            sum += mc_ref(r, k, (mbx * s + x) * 2 + mx, ((pict == 3) ? (line / 2) : line) * 2 + my, vf[q]);
                        cnt++;
                    }
                    e = (cnt ? ((sum + cnt - 1) / cnt) : 0) + res[k][y][x];
                    was[k][(pict == 3) ? line : (line * 2 + field)][mbx * s + x] = (uint8_t) ((e < 0) ? 0 : ((e > 255) ? 255 : e));
                }
            }
        }
        memcpy(mc_pic[2], was, sizeof(was));
        for (int k = 0; k < 3; k++) {
            int wrong = 0;

            for (int y = 0; y < (k ? 32 : 64); y++)
                for (int x = 0; x < (k ? 32 : 64); x++)
                    wrong += sv->vram[mc_at(2, k, x, y)] != mc_pic[2][k][y][x];
            CHECK(!wrong, "macroblock %d (picture %d, directions %d, motion %d, field DCT %d, second %d): plane %d, %d pixels wrong", n, pict, dir,
                  mt, fdct, second, k, wrong);
            bad += !!wrong;
        }
    }
    CHECK(kinds[1] && kinds[2] && kinds[3], "pictures of every kind");

    /* The picture made, to YUY2: as large as it is, then half as large; each without and with a sub-picture over it. */
    for (int k = 0; k < 6; k++) {
        const int half = k & 1, subp = k >> 1; /* 1 its pixels in system memory, 2 in the card's */
        const uint32_t dst = 0x250000;
        const int      w   = half ? 32 : 64;

        bad = 0;
        memset(&sv->vram[dst], 0xee, 0x4000);
        s3d_reg(0x305c, dst);
        s3d_reg(0x305d, 0x00100000u | 80u);
        s3d_reg(0x3040, 0);
        s3d_reg(0x1280, 0x10000001u | (MC_MB << 8) | (subp ? 4u : 0));
        for (int i = 0; i < 16; i++)
            s3d_reg(0x62e0u + (uint32_t) i, mc_pal[i] = mc_rnd() & 0xffffff);
        for (int i = 0; i < 48 * 30; i++)
            *((subp == 1) ? &((uint8_t *) pc_ram)[0x1000 + i] : &sv->vram[0x248000 + i]) = mc_sub[i / 48][i % 48] = (uint8_t) mc_rnd();
        s3d_reg(0x1284, (subp == 1) ? 0x101003u : 0x248000u);
        s3d_reg(0x128b, 48);
        s3d_reg(0x1286, (9u << 16) | 5u);
        s3d_reg(0x1287, (38u << 16) | 50u);
        s3d_reg(0x1281, 0x206000);
        s3d_reg(0x1282, 0x208000);
        s3d_reg(0x1283, 0x207000);
        s3d_reg(0x128a, (MC_MB / 2 * 256) * 0x10001u);
        s3d_reg(0x62ca, half ? 0x00802000u : 0x01001000u);
        s3d_reg(0x62cb, half ? 0x00802000u : 0x01001000u);
        s3d_reg(0x62cc, (uint32_t) (w - 1) * 0x10001u);
        s3d_reg(0x62cf, 0x00800000u);
        s3_savage_bci_write(v, 0xc8000000u);
        for (int y = 0; y < w; y++) {
            for (int x = 0; x < w; x++) {
                const uint8_t *q = &sv->vram[dst + (uint32_t) (y * 80 + x) * 2];
                const int      yy = y << half, xx = x << half; /* its (first) source pixel */
                int            l = 0, c = 0;

                for (int i = 0; i < 4; i++) {
                    const int py = yy + ((i & 2) ? half : 0), px = xx + ((i & 1) ? half : 0);

                    l += mc_over(mc_pic[2][0][py][px], 0, px, py, subp);
                    c += mc_over(mc_pic[2][(x & 1) ? 2 : 1][py / 2][px / 2], (x & 1) ? 2 : 1, px, py, subp);
                }
                bad += (q[0] != (l + 2) / 4) || (q[1] != (c + 2) / 4);
            }
        }
        CHECK(!bad, "a decoded picture %s, sub-picture %d: %d pixels wrong", half ? "halved" : "copied", subp, bad);
        CHECK(sv->vram[dst + (uint32_t) w * 2] == 0xee && sv->vram[dst + (uint32_t) w * 160] == 0xee, "only its rectangle");
    }
}

int
main(int argc, char **argv)
{
    const char *only = getenv("SAVAGE_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("SAVAGE_SHOW"))
        max_shown = atoi(getenv("SAVAGE_SHOW"));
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
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(main3->core == !legacy, "which core");
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_memory();
        if (!legacy) {
            fill_vram();
            test_bios_modes();
            test_two_clocks();
            test_double();
            test_psidf();
            test_start();
            test_overflow();
            test_shape();
            test_pll();
            fill_vram();
            test_primary();
            fill_vram();
            test_cursor();
            fill_vram();
            test_video();
            test_scaler();
            test_marks();
            test_irq();
            test_status2();
            test_mono();
            test_dac();
            fill_vram();
            test_gamma();
            test_seq_kept();
            test_latches();
        }
        test_savage2000();
        test_savage2000_aperture();
        test_line_clip();
        test_savage2000_bci();
        test_savage2000_3d();
        test_savage2000_tl();
        test_savage2000_rects();
        test_savage2000_threads();
    test_savage2000_system();
        test_savage2000_flip();
    test_savage2000_scale();
    test_savage2000_mocomp();
        if (!legacy) {
            fill_vram();
            test_savage2000_streams();
            fill_vram();
            test_savage2000_overlay();
        }
        test_reset();
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
