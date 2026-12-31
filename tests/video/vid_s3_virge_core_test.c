/*
 * Beige: tests of the S3 ViRGE cards (src/video/vid_s3_virge.c: ViRGE, VX, DX, GX, GX2, MX,
 * Trio3D/2X) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real
 * vid_svga.c; a small bus model stands for the machine, and the drawing engines' threads are
 * never started. With "legacy" as the first argument the same cards run on the old code and only
 * the checks that hold for both run (the CPU's window and banks, the linear aperture, the
 * interrupt). On the core, every card also gets a twin on the old code with the same registers:
 * the picture's width, height, line period and line count are compared with what the old code
 * works out, and the picture with the memory as the ViRGE data books lay it out: the enhanced modes
 * (CR3A bit 4, GR05 bit 6) a byte a dot at 256 colours, CR67's pixel formats, CR13 in 8 bytes with
 * CR31 bit 3, the start address with CR31, CR51 and CR69; the streams processor's primary stream
 * (MM8180-MM81FC) before the GX2, from the CRTC on the GX2 and later; the video window (the
 * secondary stream); the pointer (CR45-CR4F); the DACs.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_s3_virge.c"
#include "cpu.h"

static int blits;

static monitor_t test_monitor;
monitor_t       *video_monitor_pending = &test_monitor;
monitor_t       *video_primary_monitor = &test_monitor;
int       disable_doubling;
uint64_t  tsc;
double    cpuclock = 33333333.0;
uint64_t  TIMER_USEC;
int       frames;
int       machine;
int       ibm8514_active;
int       vga_legacy_core;
uint64_t  VGACONST1;
uint64_t  VGACONST2;
cpu_state_t cpu_states[1];
uint8_t   edatlookup[4][4];
int       enable_overscan;
int       suppress_overscan;
double    isa_timing;
double    pci_timing;
dbcs_font_t *fontdatksc5601;
dbcs_font_t *fontdatksc5601_user;
int       xga_active;
int       vid_cga_contrast;
int       video_grayscale;
int       video_graytype;
uint32_t *video_6to8;
uint32_t *video_8togs;
uint32_t *video_8to32;
uint32_t *video_15to32;
uint32_t *video_16to32;
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI | MACHINE_VLB } };
static int dummy_handle;
void *i2c_gpio_init(char *bus_name) { (void) bus_name; return &dummy_handle; }
void i2c_gpio_close(void *dev_handle) { (void) dev_handle; }
void i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda) { (void) dev_handle; (void) scl; (void) sda; }
uint8_t i2c_gpio_get_scl(void *dev_handle) { (void) dev_handle; return 1; }
uint8_t i2c_gpio_get_sda(void *dev_handle) { (void) dev_handle; return 1; }
void *i2c_gpio_get_bus(void *dev_handle) { (void) dev_handle; return NULL; }
void *ddc_init(void *i2c) { (void) i2c; return NULL; }
void ddc_close(void *eeprom) { (void) eeprom; }
void always_log(const char *fmt, ...) { (void) fmt; }
void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }
void pclog(const char *fmt, ...) { (void) fmt; }
void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void fatal(const char *fmt, ...) { (void) fmt; abort(); }

int       timer_cb_active = 0;
uint128_t timer_cb_ts     = 0;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

#define MAX_TIMERS 64

static pc_timer_t *live_timers[MAX_TIMERS];

static void
timer_list_set(pc_timer_t *timer, int on)
{
    int slot = -1;

    for (int i = 0; i < MAX_TIMERS; i++) {
        if (live_timers[i] == timer) {
            if (!on)
                live_timers[i] = NULL;
            return;
        }
        if (!live_timers[i] && (slot < 0))
            slot = i;
    }
    if (on && (slot >= 0))
        live_timers[slot] = timer;
}

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; timer_list_set(timer, 1); }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; timer_list_set(timer, 0); }
void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = 0;
    if (start_timer)
        timer_enable(timer);
}

uint32_t video_timing_generation = 1;
void video_timing_update(video_timing_t *timing) { timing->generation = video_timing_generation; }
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc       = desc;
        timing->generation = video_timing_generation;
    }
    (void) type;
    (void) monitor;
}
void video_wait_for_buffer_monitor(monitor_t *monitor) { (void) monitor; }
void video_blit_memtoscreen_monitor(int x, int y, int w, int h, monitor_t *monitor) { (void) x; (void) y; (void) w; (void) h; (void) monitor; blits++; }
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
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
static uint32_t config_local;
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return config_local; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return config_memory;
    if (!strcmp(name, "render_threads"))
        return 1;
    return !strcmp(name, "colorkey") ? 1 : 0;
}
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }
uint64_t plat_timer_read(void) { return 0; }

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}
const char *device_get_bios_file(const device_t *dev, const char *name, unsigned int n) { (void) dev; (void) name; (void) n; return ""; }
int device_get_config_hex16(const char *name) { (void) name; return 0; }

/* The FIFO and render threads: never started; nothing here queues work for them. */
static int n_events;
event_t *thread_create_event(void) { return (event_t *) (intptr_t) (0x1000 + 16 * ++n_events); }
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

/* What the card reaches outside the display, none of it used here: the LPB's video input and
   decoder, bus mastering, the debug hook, the Bt481's and TVP3026's renderers. */
vinput_t *vinput_init(void) { return NULL; }
void vinput_close(vinput_t *vin) { (void) vin; }
int vinput_width(const vinput_t *vin) { (void) vin; return 0; }
int vinput_field_lines(const vinput_t *vin) { (void) vin; return 0; }
double vinput_field_period(const vinput_t *vin) { (void) vin; return 1.0; }
void vinput_next_field(vinput_t *vin) { (void) vin; }
const uint8_t *vinput_line(const vinput_t *vin, int line) { (void) vin; (void) line; return NULL; }
const uint8_t *vinput_line_hum(const vinput_t *vin, int line, uint8_t *buf) { (void) vin; (void) line; (void) buf; return NULL; }
vinput_t *vinput_init_port(int pal) { (void) pal; return NULL; }
vinput_src_t *vinput_src_open(const char *url, int pal) { (void) url; (void) pal; return NULL; }
void vinput_src_close(vinput_src_t *src) { (void) src; }
void *saa711x_init(void *i2c, int type) { (void) i2c; (void) type; return NULL; }
int saa711x_gpsw(void *priv) { (void) priv; return 0; }
int saa711x_input_svideo(void *priv) { (void) priv; return 0; }
int saa7110_width(void *priv) { (void) priv; return 0; }
void saa7110_line(void *priv, const uint8_t *src, uint8_t *dst) { (void) priv; (void) src; (void) dst; }
tv_module_t *tv_module_init(const char *name, struct vinput_t *vin, int plan, const char *chan_file, int aout) { (void) name; (void) vin; (void) plan; (void) chan_file; (void) aout; return NULL; }
void tv_module_close(tv_module_t *m) { (void) m; }
void tv_module_reset(tv_module_t *m) { (void) m; }
void tv_module_update(tv_module_t *m, int input) { (void) m; (void) input; }
void tv_module_add_tuner(tv_module_t *m, void *i2c, uint8_t addr, int type) { (void) m; (void) i2c; (void) addr; (void) type; }
void tv_module_set_audio_proc(tv_module_t *m, tv_audio_proc_t fn, void *priv) { (void) m; (void) fn; (void) priv; }
void tv_module_set_socket(tv_module_t *m, int input, struct vinput_src_t *src) { (void) m; (void) input; (void) src; }
void *saa711x_init_config(void *i2c) { (void) i2c; return NULL; }
void saa711x_close(void *priv) { (void) priv; }
void saa711x_reset(void *priv) { (void) priv; }
void saa711x_set_source(void *priv, vinput_t *src) { (void) priv; (void) src; }
int saa711x_output_ready(void *priv) { (void) priv; return 0; }
void dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t) { (void) a; (void) t; memset(d, 0, n); }
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void mem_mapping_set_write_l_run(mem_mapping_t *m, uint32_t (*f)(uint32_t addr, const uint32_t *src, uint32_t n, void *priv)) { (void) m; (void) f; }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
uint32_t tvp3026_conv_16to32(svga_t *svga, uint16_t color, uint8_t bpp) { (void) svga; return (bpp == 15) ? video_15to32[color] : video_16to32[color]; }
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}

#define MAX_MAPPINGS 512

static mem_mapping_t *mappings[MAX_MAPPINGS];
static int            n_mappings;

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
#include "vid_io_count.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, 1); (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, -1); (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    uint32_t        local; /* the BIOS option's (the cards that have them) */
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "ViRGE", &s3_virge_pci_device, S3_VIRGE_325, 4 },
    { "ViRGE-325-onboard", &s3_virge_325_onboard_pci_device, 0, 2 },
    { "VX", &s3_virge_vx_pci_device, S3_DIAMOND_STEALTH3D_3000, 4 },
    { "VX-8MB", &s3_virge_vx_pci_device, S3_DIAMOND_STEALTH3D_3000, 8 },
    { "DX", &s3_virge_dx_pci_device, S3_VIRGE_DX, 4 },
    { "DX-375-onboard", &s3_virge_375_onboard_pci_device, 0, 2 },
    { "GX", &s3_virge_gx_pci_device, 0, 4 },
    { "GX2", &s3_virge_gx2_pci_device, 0, 4 },
    { "GX2-AGP", &s3_virge_gx2_agp_device, S3_VIRGE_GX2, 4 },
    { "MX", &s3_virge_mx_pci_device, 0, 4 },
    { "MX-AGP", &s3_virge_mx_agp_device, 0, 4 },
    { "MX+", &s3_virge_mx_plus_agp_device, 0, 4 },
    { "Trio3D2X", &s3_trio3d2x_pci_device, 0, 4 },
    { "Trio3D2X-AGP", &s3_trio3d2x_agp_device, 0, 8 },
};

static const card_t *card;
static int           legacy;
static virge_t      *v;     /* the card the helpers talk to */
static virge_t      *main3; /* the card under test */
static virge_t      *twin;  /* the same board on the old code (core runs only) */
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
use(virge_t *c)
{
    v  = c;
    sv = &c->svga;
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
        return 0xffffffffu >> ((4 - n) * 8);
    if (n == 4)
        return mp->read_l(a, mp->priv);
    return (n == 2) ? mp->read_w(a, mp->priv) : mp->read_b(a, mp->priv);
}

static void     out(uint16_t p, uint8_t val) { s3_virge_out(p, val, v); }
static uint8_t  in(uint16_t p) { return s3_virge_in(p, v); }
static void     crtc(int i, int val) { out(0x3d4, i); out(0x3d5, val); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(0x3da); out(0x3c0, i); out(0x3c0, val); in(0x3da); out(0x3c0, 0x20); }
/* The streams processor's and the other memory-mapped registers (MM8180h and up). */
static void     mm(uint32_t off, uint32_t val) { s3_virge_mmio_write_l(off, val, v); }

static int
gx2core(void)
{
    return v->chip >= S3_VIRGEGX2;
}

/* The palette through 3C8h/3C9h: a scrambled one (6 bits a colour). */
static uint8_t pal_rgb[256][3];

static void
load_pal(int kind)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : (i & 63);
        pal_rgb[i][1] = kind ? i : ((i >> 2) & 63);
        pal_rgb[i][2] = kind ? i : ((i * 5) & 63);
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

/* The board's crystal: 27 MHz on the Spectrah LD-S500 (MX+), 14.318 MHz on the others. */
static double
crystal(void)
{
    return (v->type == S3_SPECTRAH_LD_S500) ? 27000000.0 : 14318184.0;
}

/* The DCLK PLL: (M + 2) / ((N + 2) x 2^R) x the crystal. */
static void
pll(int m, int n, int r)
{
    if (gx2core() || (v->chip == S3_TRIO3D2X)) {
        seq(0x12, n | ((r & 3) << 6));
        seq(0x29, (r >> 2) & 1);
    } else
        seq(0x12, n | (r << 5));
    seq(0x13, m);
    seq(0x15, 0x02); /* load it, and keep doing so */
}

static double
pll_hz(int m, int n, int r)
{
    return ((double) (m + 2) / ((double) (n + 2) * (double) (1 << r))) * crystal();
}

static void
setup_regs(void)
{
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
    unlock();
    load_pal(0);
}

static virge_t *
make_card(const card_t *d, int old)
{
    virge_t *c;

    config_memory   = d->memory;
    config_local    = d->local;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    s3_virge_pci_write(0, 0x04, 1, 3, c);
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
        test_monitor.target_buffer = &bmp;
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
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(sv);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

static void
run_frames(int n)
{
    vgacore_t *c     = (vgacore_t *) sv->vgacore;
    int        guard = 0;

    do
        run_lines(1);
    while ((c->vc != 0) && (guard++ < 10000));
    run_lines(c->vtotal * n);
}

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 4095] & 0xffffff;
}

/* ---- the enhanced modes ---------------------------------------------- */

/* A mode of 640x480 pixels: 100 character clocks a line of 80 shown (each clock k of them, 2 for
   a byte a DCLK at 15/16 bpp), 525 lines; offset in CR13 units (8 bytes), start in dwords.
   cr67: the pixel format (bits 7-4); xcr43: CR43 bit 7 (16 dots a character clock). */
static void
set_mode(int k, int offset, uint32_t start, int cr67, int dbl)
{
    const int ht = 100 * k / (dbl ? 2 : 1) - 5;
    const int hd = 80 * k / (dbl ? 2 : 1) - 1;
    const int hs = 84 * k / (dbl ? 2 : 1);

    out(0x3c2, 0x2f);
    seq(1, 0x01);
    crtc(0x11, 0x00);
    crtc(0x00, ht & 0xff);
    crtc(0x01, hd & 0xff);
    crtc(0x02, hd & 0xff);
    crtc(0x03, 0x80);
    crtc(0x04, hs & 0xff);
    crtc(0x05, 0x00);
    crtc(0x5d, ((ht >> 8) & 1) | (((hd >> 8) & 1) << 1) | (((hd >> 8) & 1) << 2) | (((hs >> 8) & 1) << 4));
    crtc(0x06, 0x0b);
    crtc(0x07, 0x3e);
    crtc(0x08, 0x00);
    crtc(0x09, 0x40);
    crtc(0x10, 0xea);
    crtc(0x11, 0x0c);
    crtc(0x12, 0xdf);
    crtc(0x13, offset & 0xff);
    crtc(0x51, ((offset >> 8) & 3) << 4 | ((start >> 18) & 3));
    crtc(0x14, 0x00);
    crtc(0x15, 0xe7);
    crtc(0x16, 0x04);
    crtc(0x17, 0xe3);
    crtc(0x18, 0xff);
    crtc(0x0c, (start >> 8) & 0xff);
    crtc(0x0d, start & 0xff);
    crtc(0x31, 0x08 | ((start >> 12) & 0x30));
    crtc(0x69, (start >> 16) & 0x1f);
    crtc(0x43, dbl ? 0x80 : 0x00);
    crtc(0x3a, 0x10);
    crtc(0x67, cr67);
    gdc(5, 0x40);
    seq(4, 0x0e);
    attr(0x10, 0x41);
}

static void
compare_old(const char *what, double book)
{
    vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    if (book > 0.0) {
        /* The book's: a character clock of 8 DCLKs (16 with CR43 bit 7). */
        CHECK(fabs(newline - book) <= (book * 0.002 + 2.0), "%s: line period %.0f, the book's %.0f", what, newline, book);
        if (fabs(newline - oldline) > (oldline * 0.002 + 2.0))
            printf("note %s %s: the old code's line period is %.3f of the book's\n", card->name, what, oldline / book);
    } else
        CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline,
              oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    if (getenv("VIRGE_DBG"))
        printf("  [%s] old htotal %d hdisp %d cw %d clock %f; new htotal %d hdispend %d dots %d div %d clk %f hmul %d pix8 %d skip %d\n", what,
               o->htotal, o->hdisp, o->char_width, o->clock, c->htotal, c->hdispend, c->dots, c->dot_div, c->dot_clock, c->ext.hmul,
               c->ext.pix8, c->ext.dot_skip);
}

/* The line period by the book: htotal character clocks of base DCLKs at hz. */
static double
book_line(int htotal, int base, double hz)
{
    return (double) htotal * (double) base * (cpuclock * 4294967296.0 / hz);
}

/* A pixel of the memory by the book. */
static uint32_t
want(int bpp, uint32_t a)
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

static int
bytes_of(int bpp)
{
    return (bpp == 32) ? 4 : ((bpp == 24) ? 3 : ((bpp >= 15) ? 2 : 1));
}

static int
picture(int bpp, uint32_t start, uint32_t pitch, int w, int h, const char *what)
{
    const int b   = bytes_of(bpp);
    int       bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a = start + (uint32_t) y * pitch + (uint32_t) (x * b);
            const uint32_t e = want(bpp, a);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
    return !bad;
}

static const struct {
    int cr67;
    int bpp;
} fmts[] = {
    { 0x00, 8 },
    { 0x30, 15 },
    { 0x50, 16 },
    { 0x70, 24 },
    { 0xd0, 32 },
};

/* A byte a DCLK at 15/16 bpp: the ViRGE and the DX (two character clocks a pixel's bytes). */
static int
byte_dclk(int bpp)
{
    return ((bpp == 15) || (bpp == 16)) && ((v->chip == S3_VIRGE) || (v->chip == S3_VIRGEDX));
}

/* Every pixel format: the raster against the old code and the book, the picture against the
   memory. */
static void
test_formats(void)
{
    char what[64];

    for (unsigned f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
        int       bpp = fmts[f].bpp;
        const int k   = byte_dclk(bpp) ? 2 : 1;
        int       off = (640 * bytes_of(bpp) + 64) / 8; /* a line longer than the display */
        uint32_t  pitch;

        if ((bpp == 32) && (v->chip == S3_VIRGEVX))
            bpp = 24; /* CR67 Dh: 24 bpp on the VX */
        off   = (640 * bytes_of(bpp) + 64) / 8;
        pitch = (uint32_t) off * 8;
        if ((bpp == 24) && ((v->chip == S3_VIRGE) || (v->chip == S3_VIRGEDX))) {
            /* CR13 as for 4 bytes a pixel: the old code takes three quarters of it. */
            off   = (640 * 4 + 64) / 8;
            pitch = ((uint32_t) off * 2 * 3 >> 2) * 4;
        }
        snprintf(what, sizeof(what), "%d bpp", bpp);
        BOTH(pll(40, 3, 1));
        BOTH(set_mode(k, off, 0x100, fmts[f].cr67, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        /* (a byte a DCLK: the byte clock is twice the PLL, so 60 Hz as the cards show it) */
        compare_old(what, book_line(100 * k, 8, pll_hz(40, 3, 1) * k));
        CHECK(main3->svga.bpp == twin->svga.bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, twin->svga.bpp);
        picture(bpp, 0x400, pitch, 640, 480, what);
    }
}

/* CR3A bit 4 selects the enhanced modes by itself: the same pictures whatever GR05 bits 5-6 say, and it
   leaves GR05 alone. */
static void
test_enhanced_gr05(void)
{
    static const uint8_t gr05[] = { 0x00, 0x10, 0x40 };
    char                 what[64];

    BOTH(pll(40, 3, 1));
    for (unsigned g = 0; g < sizeof(gr05); g++) {
        for (unsigned f = 0; f < 3; f += 2) { /* 8 and 16 bpp */
            const int bpp = fmts[f].bpp;
            const int off = (640 * bytes_of(bpp) + 64) / 8;

            snprintf(what, sizeof(what), "%d bpp, GR05 %02x", bpp, gr05[g]);
            BOTH(set_mode(byte_dclk(bpp) ? 2 : 1, off, 0x100, fmts[f].cr67, 0));
            BOTH(crtc(0x3a, 0x00));
            BOTH(gdc(5, gr05[g]));
            BOTH(crtc(0x3a, 0x10));
            CHECK(sv->gdcreg[5] == gr05[g], "GR05 after CR3A: %02x, not %02x", sv->gdcreg[5], gr05[g]);
            run_frames(2);
            compare_old(what, 0.0);
            picture(bpp, 0x400, (uint32_t) off * 8, 640, 480, what);
        }
    }
    BOTH(gdc(5, 0x40));
}

/* CR43 bit 7: a character clock of 16 DCLKs (at 8 bpp: 16 pixels); the GX2's and MX's SR18 bit 7:
   two pixels a DCLK at 8 bpp. */
static void
test_wide_clocks(void)
{
    BOTH(pll(40, 3, 1));
    BOTH(set_mode(1, 80, 0, 0x00, 1));
    run_frames(2);
    compare_old("CR43 bit 7", book_line(50, 16, pll_hz(40, 3, 1)));
    picture(8, 0, 640, 640, 480, "CR43 bit 7");
    BOTH(crtc(0x43, 0));
    if (VIRGE_IS_GX2_CORE(v)) {
        /* The GX2 and the MX: SR18 bit 7 (CLKx2) with SR15 bit 4 (DCLK/2), 2 pixels a VCLK; the PLL
           runs at the pixel rate, a character clock is 16 of them. */
        BOTH(set_mode(1, 80, 0, 0x00, 1)); /* 50 clocks a line */
        BOTH(crtc(0x43, 0));
        BOTH(seq(0x15, 0x10));
        BOTH(seq(0x18, 0x80));
        run_frames(2);
        compare_old("SR18 bit 7", book_line(50, 16, pll_hz(40, 3, 1)));
        picture(8, 0, 640, 640, 480, "SR18 bit 7");
        BOTH(seq(0x18, 0x00));
        BOTH(seq(0x15, 0x00));
    }
    if (v->chip != S3_VIRGEMX) {
        /* CR67 = 0001 with SR15 bit 4 and SR18 bit 7: on the ViRGE to the GX the display sees plain
           8 bpp (characters of 8 pixels, the PLL at the pixel rate: the BIOSes' 107h); on the GX2
           SR18 bit 7 makes characters of 16 pixels whatever CR67 says. */
        const int dbl = VIRGE_IS_GX2_CORE(v);

        BOTH(set_mode(1, 80, 0, 0x10, dbl));
        BOTH(crtc(0x43, 0));
        BOTH(seq(0x15, 0x10));
        BOTH(seq(0x18, 0x80));
        run_frames(2);
        {
            vgacore_t   *c    = (vgacore_t *) main3->svga.vgacore;
            const double line = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
            const double book = dbl ? book_line(50, 16, pll_hz(40, 3, 1)) : book_line(100, 8, pll_hz(40, 3, 1));

            CHECK(c->act_w == 640, "CR67 0001: %d wide", c->act_w);
            CHECK(fabs(line - book) <= (book * 0.002 + 2.0), "CR67 0001: line period %.0f, %.0f expected", line, book);
        }
        compare_old("CR67 0001", dbl ? book_line(50, 16, pll_hz(40, 3, 1)) : book_line(100, 8, pll_hz(40, 3, 1)));
        picture(8, 0, 640, 640, 480, "CR67 0001");
        BOTH(seq(0x18, 0x00));
        BOTH(seq(0x15, 0x00));
        BOTH(crtc(0x67, 0x00));
    }
}

/* SR15 bit 4 without SR18 bit 7: half the pixel rate, so a line takes twice as long. */
static void
test_dclk_div2(void)
{
    const double hz = pll_hz(40, 3, 1);

    BOTH(pll(40, 3, 1));
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    BOTH(seq(0x15, 0x10));
    run_frames(2);
    compare_old("SR15 bit 4", book_line(100, 8, (v->chip == S3_TRIO3D2X) ? hz : (hz / 2.0)));
    BOTH(seq(0x15, 0x00));
    run_frames(1);
    compare_old("SR15 bit 4 off", book_line(100, 8, hz));
}

/* The start address (CR0C, CR0D, CR31 bits 4-5, CR51 bits 0-1, CR69) and the offset's bits 8-9
   (CR51 bits 4-5, CR43 bit 2). */
static void
test_start(void)
{
    const uint32_t start = (sv->vram_max >= (4u << 20)) ? 0x3a123 : 0x1a123; /* dwords */

    BOTH(set_mode(1, 0x150, start, 0x00, 0));
    run_frames(2);
    compare_old("start", 0.0);
    picture(8, start << 2, 0x150 * 8, 640, 480, "start and offset bits 8-9");
    /* CR69 alone (CR31 and CR51 clear) */
    BOTH(crtc(0x31, 0x08));
    BOTH(crtc(0x51, 0x10));
    BOTH(crtc(0x69, (start >> 16) & 0x1f));
    run_frames(2);
    picture(8, start << 2, 0x150 * 8, 640, 480, "start from CR69");
    /* CR43 bit 2: offset bit 8 (but on the GX2 and the MX, where it is reserved). */
    BOTH(crtc(0x51, 0x00));
    BOTH(crtc(0x43, 0x04));
    run_frames(2);
    if (VIRGE_IS_GX2_CORE(v))
        picture(8, start << 2, 0x50 * 8, 640, 480, "CR43 bit 2 ignored");
    else
        picture(8, start << 2, 0x150 * 8, 640, 480, "offset bit 8 from CR43 bit 2");
    BOTH(crtc(0x43, 0x00));
    /* CR31 bit 3: doubleword addressing whatever CR14 and CR17 say (word mode here). */
    BOTH(crtc(0x51, 0x10));
    BOTH(crtc(0x17, 0xa3));
    BOTH(crtc(0x14, 0x20));
    run_frames(2);
    picture(8, start << 2, 0x150 * 8, 640, 480, "CR31 bit 3 in word mode");
    BOTH(crtc(0x17, 0xe3));
    BOTH(crtc(0x14, 0x00));
    BOTH(crtc(0x51, 0x00));
    /* A change of the start in the middle of a frame shows in the next one. */
    run_lines(100);
    BOTH(crtc(0x0c, 0x00));
    BOTH(crtc(0x0d, 0x40));
    BOTH(crtc(0x69, 0));
    run_lines(10);
    picture(8, start << 2, 0x50 * 8, 640, 100, "start changed in the frame (the frame keeps the old one)");
    run_frames(2);
    picture(8, 0x100, 0x50 * 8, 640, 480, "start changed, next frame");
}

/* CR5D and CR5E: bit 8 of the horizontal counts, bit 10 of the vertical ones; CR5D bit 3, end
   blank + 64; CR51 bits 4-5, offset bits 8-9. A raster of 380 x 1250 character clocks and lines,
   2560 x 1200 shown, 4096 bytes a line. */
static void
test_ext_counts(void)
{
    vgacore_t *c;

    BOTH(set_mode(1, 0x200, 0, 0x00, 0));
    BOTH(crtc(0x11, 0x00));
    BOTH(crtc(0x00, 0x77));  /* 375 + 5 */
    BOTH(crtc(0x01, 0x3f));  /* 319 */
    BOTH(crtc(0x02, 0x3f));
    BOTH(crtc(0x04, 0x4a));  /* 330 */
    BOTH(crtc(0x5d, 0x17));
    BOTH(crtc(0x06, 0xe0));  /* 1250 - 2 = 0x4e0 */
    BOTH(crtc(0x07, 0x10));  /* line compare bit 8 */
    BOTH(crtc(0x09, 0x40));
    BOTH(crtc(0x12, 0xaf));  /* 1199 = 0x4af */
    BOTH(crtc(0x10, 0xc8));  /* 1224 = 0x4c8 */
    BOTH(crtc(0x15, 0xb4));  /* 1204 = 0x4b4 */
    BOTH(crtc(0x16, 0xd0));
    BOTH(crtc(0x5e, 0x57));  /* bit 10 of all, line compare too: no split */
    BOTH(crtc(0x11, 0x0c));
    run_frames(2);
    c = (vgacore_t *) main3->svga.vgacore;
    {
        /* (the screen stops at 2048 dots: the emulator's buffer; a ViRGE's modes end at 1600) */
        const double line = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
        const double book = book_line(380, 8, pll_hz(40, 3, 1));

        CHECK(fabs(line - book) <= (book * 0.002 + 2.0), "CR5D: line period %.0f, the book's %.0f", line, book);
        CHECK(c->hdispend == 320, "CR5D bit 1: %d character clocks shown", c->hdispend);
        CHECK(c->act_w == 2048, "CR5D: %d wide", c->act_w);
        CHECK(c->act_h == 1200, "CR5E: %d high", c->act_h);
        CHECK(c->vtotal == 1250, "CR5E: %d lines", c->vtotal);
        CHECK(c->vtotal == twin->svga.vtotal, "CR5E: %d lines, the old code %d", c->vtotal, twin->svga.vtotal);
        CHECK(twin->svga.dispend == 1200, "CR5E: the old code shows %d lines", twin->svga.dispend);
    }
    picture(8, 0, 4096, 2048, 1200, "CR5D/CR5E, CR51 bit 5");
    /* CR5D bit 3 makes the blank 64 DCLKs longer. */
    BOTH(crtc(0x5d, 0x1f));
    run_frames(1);
    CHECK(c->ext.hblank_more == 8, "CR5D bit 3: %d more", c->ext.hblank_more);
    CHECK(c->hblank_start >= 0x100, "CR5D bit 2: blank start %d", c->hblank_start);
    CHECK(c->hsync_start >= 0x100, "CR5D bit 4: sync start %d", c->hsync_start);
    /* The STB Velocity 3D's 120h: 1600 shown of 270 characters, blanking only 4 (CR03 = 8Ch):
       66 characters of border with the picture would pass the 2048-dot output, and border goes
       first (the picture was cut to 1520). */
    BOTH(crtc(0x11, 0x00));
    BOTH(crtc(0x00, 0x09));  /* 265 + 5 */
    BOTH(crtc(0x01, 0xc7));
    BOTH(crtc(0x02, 0xc8));
    BOTH(crtc(0x03, 0x8c));
    BOTH(crtc(0x04, 0xd0));
    BOTH(crtc(0x05, 0x08));
    BOTH(crtc(0x5d, 0x01));
    BOTH(crtc(0x13, 0x00));
    BOTH(crtc(0x51, 0x20));  /* 1600 bytes: offset 200 = 0xc8 */
    BOTH(crtc(0x13, 0xc8));
    BOTH(crtc(0x51, 0x00));
    BOTH(crtc(0x11, 0x0c));
    run_frames(2);
    CHECK(c->act_w == 1600, "a short blank at 1600: %d wide", c->act_w);
    CHECK(c->out_w <= 2048, "a short blank at 1600: %d dots", c->out_w);
    picture(8, 0, 1600, 1600, 1200, "1600 with a short blank");
    BOTH(crtc(0x5d, 0x00));
    BOTH(crtc(0x5e, 0x00));
    BOTH(crtc(0x51, 0x00));
}

/* An offset of 0 is 256 (2048 bytes a line), as the old code has it; SR01 bit 3 halves the dot
   clock in the enhanced modes too (the MX's BIOS shows 320x200 to 512x384 that way). */
static void
test_offset_zero(void)
{
    BOTH(set_mode(1, 0, 0, 0x00, 0));
    BOTH(crtc(0x51, 0x00));
    run_frames(2);
    picture(8, 0, 2048, 640, 480, "offset 0");
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    BOTH(seq(1, 0x09));
    run_frames(2);
    compare_old("SR01 bit 3", 0.0);
    {
        int bad = 0;

        for (int y = 0; y < 480; y += 3)
            for (int x = 0; x < 320; x++)
                if ((pixel(x * 2, y) != want(8, (uint32_t) y * 640 + x)) || (pixel(x * 2 + 1, y) != want(8, (uint32_t) y * 640 + x)))
                    if (!bad++)
                        CHECK(0, "SR01 bit 3 at %d,%d: %06x not %06x", x, y, pixel(x * 2, y), want(8, (uint32_t) y * 640 + x));
        checks++;
    }
    BOTH(seq(1, 0x01));
}

/* Interlace (CR42 bit 5): the raster against the old code. */
static void
test_interlace(void)
{
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    BOTH(crtc(0x42, 0x20));
    run_frames(3);
    compare_old("interlaced", 0.0);
    CHECK(((vgacore_t *) main3->svga.vgacore)->act_h == 960, "interlaced: %d high, not two fields of 480", ((vgacore_t *) main3->svga.vgacore)->act_h);
    BOTH(crtc(0x42, 0x00));
}

/* ---- the streams processor ------------------------------------------- */

static void
streams_on(int fmt, uint32_t fb0, uint32_t fb1, uint32_t stride, int px, int py, int w, int h)
{
    mm(0x8180, (uint32_t) fmt << 24); /* primary stream control */
    mm(0x81c0, fb0);
    mm(0x81c4, fb1);
    mm(0x81c8, stride);
    mm(0x81cc, 0);                    /* buffer 0 */
    mm(0x81a0, 0);                    /* blend: secondary over primary */
    mm(0x81f0, ((uint32_t) px << 16) | (uint32_t) py);
    mm(0x81f4, ((uint32_t) (w - 1) << 16) | (uint32_t) h);
    mm(0x81fc, 0);                    /* no secondary stream */
    mm(0x81f8, 0x07ff07ff);
}

static const struct {
    int pfmt; /* MM8180 bits 26-24 */
    int bpp;
    int cr67;
} sfmts[] = {
    { 0, 8, 0x0c },
    { 3, 15, 0x3c },
    { 5, 16, 0x5c },
    { 6, 24, 0x7c },
    { 7, 32, 0xdc },
};

/* (p x kp + q x kq) / 8 for each colour. */
static uint32_t
mix8(uint32_t p, uint32_t q, int kp, int kq)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        const uint32_t c = (((p >> sh) & 0xff) * kp + ((q >> sh) & 0xff) * kq) >> 3;

        out |= ((c > 255) ? 255 : c) << sh;
    }
    return out;
}

/* The ViRGE, VX and DX: the primary stream is a frame buffer of its own (start, stride and format
   in MM81C0-MM81C8 and MM8180), in its window (MM81F0, MM81F4). */
static void
test_streams(void)
{
    char what[64];

    if (gx2core() || (v->chip == S3_TRIO3D2X))
        return;
    for (unsigned f = 0; f < sizeof(sfmts) / sizeof(sfmts[0]); f++) {
        const int      bpp    = sfmts[f].bpp;
        const int      k      = (((bpp == 15) || (bpp == 16)) && (v->chip != S3_VIRGEVX)) ? 2 : 1;
        const uint32_t stride = 640 * bytes_of(bpp) + 128;

        snprintf(what, sizeof(what), "streams %d bpp", bpp);
        BOTH(pll(40, 3, 1));
        BOTH(set_mode(k, 80, 0, 0x00, 0));
        BOTH(streams_on(sfmts[f].pfmt, 0x1000, 0x80000, stride, 0, 0, 640, 480));
        BOTH(crtc(0x67, sfmts[f].cr67 & 0x0c));
        run_frames(2);
        /* (a byte a DCLK: the byte clock is twice the PLL, so 60 Hz as the cards show it) */
        compare_old(what, book_line(100 * k, 8, pll_hz(40, 3, 1) * k));
        picture(bpp, 0x1000, stride, 640, 480, what);
        {
            const vgacore_t *c = (vgacore_t *) main3->svga.vgacore;

            /* The window's 640 pixels take the CRTC's 80 character clocks (160 at a byte a DCLK). */
            CHECK((c->hdispend * 8) == (640 * k), "%s: %d character clocks shown, not %d", what, c->hdispend, 80 * k);
            CHECK(c->ext.no_border, "%s: a border", what);
        }
    }
    /* The second buffer (MM81CC bit 0). */
    BOTH(mm(0x81cc, 1));
    run_frames(2);
    picture(32, 0x80000, 640 * 4 + 128, 640, 480, "streams, buffer 1");
    BOTH(mm(0x81cc, 0));
    /* Stretched by 2 (MM8180 30-28: 1 repeats the pixels, 2 interpolates them; measured on a ViRGE/VX): every stored line
       twice, in a window of the size after the stretch. */
    for (unsigned f = 0; f < sizeof(sfmts) / sizeof(sfmts[0]); f++) {
        const int      bpp    = sfmts[f].bpp;
        const int      b      = bytes_of(bpp);
        const uint32_t stride = 320 * b + 64;

        for (int psfc = 1; psfc <= 2; psfc++) {
            int bad = 0;

            BOTH(set_mode((((bpp == 15) || (bpp == 16)) && (v->chip != S3_VIRGEVX)) ? 2 : 1, 80, 0, 0x00, 0));
            BOTH(streams_on(sfmts[f].pfmt | (psfc << 4), 0x1000, 0x80000, stride, 0, 0, 640, 480));
            BOTH(crtc(0x67, sfmts[f].cr67 & 0x0c));
            run_frames(2);
            snprintf(what, sizeof(what), "stretch %d, %d bpp", psfc, bpp);
            compare_old(what, 0.0);
            for (int y = 0; y < 480; y++)
                for (int x = 0; x < 640; x++) {
                    const uint32_t at = 0x1000 + (uint32_t) (y >> 1) * stride + (uint32_t) ((x >> 1) * b);
                    uint32_t       e  = want(bpp, at);

                    if ((psfc == 2) && (x & 1))
                        e = mix8(e, want(bpp, at + b), 4, 4);
                    if ((pixel(x, y) != e) && !bad++)
                        CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
                }
            checks++;
        }
    }
    /* A primary stream moved off the screen: black. */
    BOTH(mm(0x8180, 7u << 24));
    BOTH(mm(0x81f0, (2000u << 16) | 0));
    run_frames(2);
    {
        int bad = 0;

        for (int y = 0; y < 480; y += 7)
            for (int x = 0; x < 640; x += 5)
                bad += (pixel(x, y) != 0);
        CHECK(!bad, "primary stream off the screen: %d dots not black", bad);
    }
    BOTH(crtc(0x67, 0x00));
}

/* The GX2 and later: the primary stream from the CRTC (its start and offset), CR67's format. */
static void
test_streams_crtc(void)
{
    if (!gx2core() && (v->chip != S3_TRIO3D2X))
        return;
    for (unsigned f = 0; f < sizeof(sfmts) / sizeof(sfmts[0]); f++) {
        const int bpp = sfmts[f].bpp;
        const int off = (640 * bytes_of(bpp) + 64) / 8;
        char      what[64];

        /* The GX2 and the MX: CR67 bit 2 turns the streams on, bit 3 clear takes the address
           from the CRTC. The Trio3D/2X: bits 3-2 = 11, the CRTC's address (as the old code). */
        const int cr67 = (sfmts[f].cr67 & 0xf0) | (VIRGE_IS_GX2_CORE(v) ? 0x04 : 0x0c);

        snprintf(what, sizeof(what), "streams (CRTC) %d bpp", bpp);
        BOTH(pll(40, 3, 1));
        BOTH(set_mode(1, off, 0x100, cr67, 0));
        BOTH(streams_on(0, 0, 0, 0, 0, 0, 640, 480));
        BOTH(mm(0x81a0, 0x2000)); /* the primary stream on */
        run_frames(2);
        compare_old(what, book_line(100, 8, pll_hz(40, 3, 1)));
        picture(bpp, 0x400, (uint32_t) off * 8, 640, 480, what);
        if (VIRGE_IS_GX2_CORE(v)) {
            /* CR67 bit 3: MM81C0 or MM81C4 by MM81CC bit 0, CR13's stride. */
            snprintf(what, sizeof(what), "streams (MM81C0) %d bpp", bpp);
            BOTH(mm(0x81c0, 0x2000));
            BOTH(mm(0x81c4, 0x90000));
            BOTH(crtc(0x67, cr67 | 0x08));
            run_frames(2);
            picture(bpp, 0x2000, (uint32_t) off * 8, 640, 480, what);
            BOTH(mm(0x81cc, 1));
            run_frames(2);
            picture(bpp, 0x90000, (uint32_t) off * 8, 640, 480, "streams (MM81C4)");
            BOTH(mm(0x81cc, 0));
        }
    }
    BOTH(crtc(0x67, 0x00));
}

/* CR43 bit 7 doubles the horizontal counts in every mode, with CR33 bit 5 (no border) and with the streams
   processor too: the raster and the picture are those of the plain mode with counts twice as large. */
static double
line_period(const virge_t *g)
{
    const vgacore_t *c = (const vgacore_t *) g->svga.vgacore;

    return (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
}

static void
test_double(void)
{
    char what[64];

    for (int b = 0; b < 2; b++) {
        BOTH(crtc(0x33, b ? 0x20 : 0x00));
        /* The enhanced modes. */
        for (unsigned f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
            const int bpp = ((fmts[f].bpp == 32) && (v->chip == S3_VIRGEVX)) ? 24 : fmts[f].bpp;
            const int k   = byte_dclk(bpp) ? 2 : 1;
            const int own = (bpp == 24) && ((v->chip == S3_VIRGE) || (v->chip == S3_VIRGEDX)); /* CR13 x 3/4 */
            const int off = (640 * (own ? 4 : bytes_of(bpp)) + 64) / 8;

            snprintf(what, sizeof(what), "CR43 bit 7, CR33 = %02x, %d bpp", b << 5, bpp);
            BOTH(pll(40, 3, 1));
            BOTH(set_mode(k, off, 0x100, fmts[f].cr67, 1));
            run_frames(2);
            compare_old(what, book_line(50 * k, 16, pll_hz(40, 3, 1) * k));
            CHECK(((vgacore_t *) main3->svga.vgacore)->act_w == 640, "%s: %d wide, not 640", what, ((vgacore_t *) main3->svga.vgacore)->act_w);
            CHECK(twin->svga.hdisp == 640, "%s: the old code %d wide, not 640", what, twin->svga.hdisp);
            picture(bpp, 0x400, own ? (((uint32_t) off * 2 * 3 >> 2) * 4) : ((uint32_t) off * 8), 640, 480, what);
        }
        /* The VGA's own modes: 256 colours at two dots a pixel (as mode 13h, 480 lines), 16 colours, those at half the
           dot clock (SR01 bit 3), and text at 8 and 9 dots. A character clock is 16, 16, 32, 16 and 18 dots. */
        for (int m = 0; m < 5; m++) {
            static const char *const name[5] = { "256 colours", "16 colours", "16 colours, SR01 bit 3", "text, 8 dots", "text, 9 dots" };
            const int                div     = (m == 2) ? 2 : 1;
            const int                dots    = ((m == 4) && !b) ? 9 : 8;
            const int                w       = 80 * dots;
            uint32_t                *ref     = malloc((size_t) w * 480 * 4);
            double                   line    = 0.0;

            for (int dbl = 0; dbl < 2; dbl++) {
                const vgacore_t *c   = (vgacore_t *) main3->svga.vgacore;
                int              bad = 0;

                snprintf(what, sizeof(what), "%s, CR33 = %02x, CR43 = %02x", name[m], b << 5, dbl << 7);
                BOTH(set_mode(1, 80, 0, 0x00, 0));
                BOTH(crtc(0x11, 0x00));
                BOTH(crtc(0x00, 100 / div / (dbl + 1) - 5));
                BOTH(crtc(0x01, 80 / div / (dbl + 1) - 1));
                BOTH(crtc(0x02, 80 / div / (dbl + 1)));
                BOTH(crtc(0x03, 0x80 | ((98 / div / (dbl + 1)) & 0x1f)));
                BOTH(crtc(0x04, 84 / div / (dbl + 1)));
                BOTH(crtc(0x05, ((98 / div / (dbl + 1)) & 0x20) << 2));
                BOTH(crtc(0x13, 40 / div));
                BOTH(crtc(0x3a, 0x00));
                BOTH(crtc(0x31, 0x00));
                BOTH(crtc(0x43, dbl << 7));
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
                CHECK((twin->svga.hdisp == w), "%s: the old code %d wide, not %d", what, twin->svga.hdisp, w);
                if (!dbl)
                    line = line_period(main3);
                CHECK(fabs(line_period(main3) - line) <= (line * 0.002), "%s: line period %.0f, not %.0f", what, line_period(main3), line);
                /* (The old code times CR33 bit 5's characters of 8 dots as 9 when SR01 bit 0 is clear.) */
                CHECK(fabs((double) twin->svga.dispontime + (double) twin->svga.dispofftime - line * ((b && (m == 4)) ? 1.125 : 1.0)) <= (line * 0.002),
                      "%s: the old code's line period is %.3f of it", what, ((double) twin->svga.dispontime + (double) twin->svga.dispofftime) / line);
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
        BOTH(seq(1, 0x01));
        BOTH(gdc(5, 0x40));
        BOTH(gdc(6, 0x05));
        /* The streams processor: the window's size stays its own, the raster doubles. */
        for (unsigned f = 0; f < sizeof(sfmts) / sizeof(sfmts[0]); f++) {
            const int      bpp  = sfmts[f].bpp;
            const int      own  = !gx2core() && (v->chip != S3_TRIO3D2X);
            const int      k    = (own && ((bpp == 15) || (bpp == 16)) && (v->chip != S3_VIRGEVX)) ? 2 : 1;
            const int      off  = (640 * bytes_of(bpp) + 64) / 8;
            const uint32_t from = own ? 0x1000 : 0x400;

            for (int w = 640; w >= 632; w -= 8) { /* (632: an odd number of characters) */
                if (!own && (w != 640))
                    break;
                snprintf(what, sizeof(what), "CR43 bit 7, CR33 = %02x, streams %d bpp, %d wide", b << 5, bpp, w);
                BOTH(pll(40, 3, 1));
                BOTH(set_mode(k, off, 0x100, 0x00, 1));
                BOTH(streams_on(sfmts[f].pfmt, 0x1000, 0x80000, (uint32_t) off * 8, 0, 0, w, 480));
                BOTH(mm(0x81a0, 0x2000));
                BOTH(crtc(0x67, own ? 0x0c : ((sfmts[f].cr67 & 0xf0) | (VIRGE_IS_GX2_CORE(v) ? 0x04 : 0x0c))));
                run_frames(2);
                compare_old(what, book_line(50 * k, 16, pll_hz(40, 3, 1) * k));
                CHECK(((vgacore_t *) main3->svga.vgacore)->act_w == w, "%s: %d wide", what, ((vgacore_t *) main3->svga.vgacore)->act_w);
                picture(bpp, from, (uint32_t) off * 8, w, 480, what);
            }
            BOTH(crtc(0x67, 0x00));
        }
    }
    BOTH(crtc(0x33, 0x00));
    /* CR5D bit 3: the blank 64 DCLKs longer, 8 characters of 8 as shown. */
    BOTH(set_mode(1, 80, 0, 0x00, 1));
    BOTH(crtc(0x5d, crtc_in(0x5d) | 0x08));
    run_frames(1);
    CHECK(((vgacore_t *) main3->svga.vgacore)->ext.hblank_more == 8, "CR5D bit 3 with CR43 bit 7: %d more",
          ((vgacore_t *) main3->svga.vgacore)->ext.hblank_more);
    BOTH(crtc(0x5d, 0x00));
    BOTH(crtc(0x43, 0x00));
}

/* The video window (the secondary stream): RGB555 at 1:1 over the primary stream. */
#define TOL 1.01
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

/* A RGB555 pixel of the video window's source as 24-bit colour. */
static uint32_t
video_src(uint32_t sfb, int w, int x, int y)
{
    const uint32_t a = sfb + (uint32_t) (y * w * 2 + x * 2);
    const uint16_t d = sv->vram[a] | (sv->vram[a + 1] << 8);
    const uint32_t b = d & 31, g = (d >> 5) & 31, r = (d >> 10) & 31;

    return ((b << 3) | (b >> 2)) | (((g << 3) | (g >> 2)) << 8) | (((r << 3) | (r >> 2)) << 16);
}

/* The compose modes of MM81A0 bits 26-24 before the GX2, the key on the secondary stream and the vertical filter, with
   the RGB555 window test_video() left at (fx, fy). */
static void
test_video_compose(int fx, int fy, int w, int h, uint32_t sfb)
{
    static const struct {
        uint32_t    ctrl;
        const char *what;
    } modes[] = {
        { 0u << 24, "opaque" },
        { 1u << 24, "primary on top" },
        { (2u << 24) | (3 << 10), "dissolve" },
        { (3u << 24) | (4 << 10) | (2 << 2), "fade" },
        { 6u << 24, "secondary key" },
    };
    const uint32_t key = video_src(sfb, w, 5, 3);

    /* The key: the colour of one pixel of the window, all 8 bits compared. */
    BOTH(mm(0x8184, (1u << 28) | (7u << 24) | key));
    for (unsigned m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
        int bad = 0;

        BOTH(mm(0x81a0, modes[m].ctrl));
        run_frames(2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint32_t pri = pal(sv->vram[(fy + y) * 640 + fx + x]);
                const uint32_t sec = video_src(sfb, w, x, y);
                const uint32_t got = pixel(fx + x, fy + y);
                const uint32_t e   = (m == 0) ? sec : ((m == 1) ? pri : ((m == 2) ? mix8(pri, sec, 3, 5) :
                                     ((m == 3) ? mix8(pri, sec, 4, 2) : ((sec == key) ? pri : sec))));

                if ((got != e) && !bad++)
                    CHECK(0, "%s at %d,%d: %06x not %06x", modes[m].what, x, y, got, e);
            }
        checks++;
    }
    BOTH(mm(0x81a0, 0));

    /* Twice the height (H0 = 16, H1 = 32), with the vertical filter where the chip has it: every second line is halfway
       between two source lines. */
    if ((v->chip == S3_VIRGEVX) || (v->chip == S3_VIRGEDX)) {
        int bad = 0;

        BOTH(mm(0x81e0, 15));
        BOTH(mm(0x81e4, (uint32_t) (16 - 32) & 0x7ff));
        if (v->chip == S3_VIRGEVX)
            BOTH(mm(0x81e4, (uint32_t) (16 - 32) & 0xfff));
        BOTH(mm(0x81e8, 0x8000 | ((uint32_t) -31 & ((v->chip == S3_VIRGEVX) ? 0x1fff : 0xfff))));
        BOTH(mm(0x81fc, ((uint32_t) (w - 1) << 16) | 32));
        run_frames(2);
        for (int y = 0; y < 30; y++)
            for (int x = 0; x < w; x++) {
                const uint32_t s0  = video_src(sfb, w, x, y >> 1);
                const uint32_t e   = (y & 1) ? mix8(s0, video_src(sfb, w, x, (y >> 1) + 1), 4, 4) : s0;
                const uint32_t got = pixel(fx + x, fy + y);

                if ((got != e) && !bad++)
                    CHECK(0, "vertical filter at %d,%d: %06x not %06x", x, y, got, e);
            }
        checks++;
        BOTH(mm(0x81e0, 0));
        BOTH(mm(0x81e4, 0));
        BOTH(mm(0x81e8, 0));
    }
}

/* The GX2 and later: the window's blend, Kp x primary + Ks x secondary, over 8 (MM81A0 13-10 and 5-2), the
   settings that hide it, and the alpha key (MM8184 30-29 = 01) on the secondary stream's K bit. */
static void
test_video_gx2(int fx, int fy, int w, int h, uint32_t sfb)
{
    static const struct {
        int kp, ks;
    } k[] = { { 0, 8 }, { 4, 4 }, { 2, 6 }, { 8, 8 }, { 5, 0 } };

    BOTH(mm(0x8184, 0));
    for (unsigned m = 0; m < sizeof(k) / sizeof(k[0]); m++) {
        int bad = 0;

        BOTH(mm(0x81a0, ((uint32_t) k[m].kp << 10) | ((uint32_t) k[m].ks << 2)));
        run_frames(2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint32_t p   = pal(sv->vram[(uint32_t) (fy + y) * 640 + (uint32_t) (fx + x)]);
                const uint32_t e   = mix8(p, video_src(sfb, w, x, y), k[m].kp, k[m].ks);
                const uint32_t got = pixel(fx + x, fy + y);

                if ((got != e) && !bad++)
                    CHECK(0, "GX2 blend %d/%d at %d,%d: %06x not %06x", k[m].kp, k[m].ks, x, y, got, e);
            }
        checks++;
    }
    /* Kp = 8 and Ks = 0 show the primary stream alone, as does 0 and 0. */
    for (int m = 0; m < 2; m++) {
        BOTH(mm(0x81a0, m ? 0 : (8u << 10)));
        run_frames(2);
        CHECK(!sv->overlay.ena, "GX2: the window is on with Kp %d, Ks 0", m ? 0 : 8);
        CHECK(!twin->svga.overlay.ena, "GX2: the old code's window is on with Kp %d, Ks 0", m ? 0 : 8);
    }
    /* The secondary stream's K bit against MM8184 bit 0: equal shows it, else the primary stream. */
    BOTH(mm(0x81a0, 8u << 2));
    for (uint32_t key = 0; key < 2; key++) {
        int bad = 0;

        BOTH(mm(0x8184, (1u << 31) | (1u << 29) | (1u << 28) | key));
        run_frames(2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint32_t a   = sfb + (uint32_t) (y * w * 2 + x * 2);
                const uint32_t kb  = sv->vram[a + 1] >> 7;
                const uint32_t p   = pal(sv->vram[(uint32_t) (fy + y) * 640 + (uint32_t) (fx + x)]);
                const uint32_t e   = (kb == key) ? video_src(sfb, w, x, y) : p;
                const uint32_t got = pixel(fx + x, fy + y);

                if ((got != e) && !bad++)
                    CHECK(0, "GX2 alpha key %u at %d,%d: %06x not %06x", key, x, y, got, e);
            }
        checks++;
    }
}

static void
test_video(void)
{
    const int      sx = 100, sy = 50, w = 64, h = 40;
    const uint32_t sfb = 0x200000 - 0x10000;
    int            bad = 0;
    /* Both windows' registers hold X + 1 and Y + 1: with the primary stream at 0,0 before the GX2 the picture's dot is
       the register, on the GX2 and later, with no primary window, one less (the first measured on a ViRGE/VX). */
    const int      late = v->chip >= S3_VIRGEGX2;
    const int      fx  = sx - late;
    const int      fy  = sy - late;

    if (sv->vram_max < (2u << 20))
        return;
    if (gx2core() || (v->chip == S3_TRIO3D2X)) {
        /* (the GX2 and the MX: CR67 bit 2 alone, the CRTC's address) */
        BOTH(set_mode(1, 80, 0, VIRGE_IS_GX2_CORE(v) ? 0x04 : 0x0c, 0));
        BOTH(streams_on(0, 0, 0, 0, 0, 0, 640, 480));
        BOTH(mm(0x81a0, 0x0020)); /* both streams on */
    } else {
        BOTH(set_mode(1, 80, 0, 0x0c, 0));
        BOTH(streams_on(0, 0, 0, 640, 0, 0, 640, 480));
    }
    BOTH(mm(0x8190, 3u << 24));     /* RGB555, the DDA's accumulator 0 */
    BOTH(mm(0x8198, 0));            /* K1 = K2 = 0: 1:1 */
    BOTH(mm(0x81e0, 0));
    BOTH(mm(0x81e4, 0));
    BOTH(mm(0x81e8, 0));
    BOTH(mm(0x8184, 0));            /* no colour key */
    BOTH(mm(0x81d0, sfb));
    BOTH(mm(0x81d4, sfb));
    BOTH(mm(0x81d8, w * 2));
    BOTH(mm(0x81f8, ((uint32_t) sx << 16) | sy));
    BOTH(mm(0x81fc, ((uint32_t) (w - 1) << 16) | h));
    run_frames(2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a   = sfb + (uint32_t) (y * w * 2 + x * 2);
            const uint16_t d   = sv->vram[a] | (sv->vram[a + 1] << 8);
            const int      b5  = d & 31, g5 = (d >> 5) & 31, r5 = (d >> 10) & 31;
            const uint32_t e   = ((b5 << 3) | (b5 >> 2)) | (((g5 << 3) | (g5 >> 2)) << 8) | (((r5 << 3) | (r5 >> 2)) << 16);
            const uint32_t got = pixel(fx + x, fy + y);

            if ((got != e) && !bad++)
                CHECK(0, "video window at %d,%d: %06x not %06x", x, y, got, e);
        }
    checks++;
    /* Beside it, the primary stream. */
    CHECK(pixel(fx - 1, fy) == pal(sv->vram[fy * 640 + fx - 1]), "left of the video window: %06x", pixel(fx - 1, fy));
    CHECK(pixel(fx, fy + h) == pal(sv->vram[(fy + h) * 640 + fx]), "below the video window: %06x", pixel(fx, fy + h));
    /* The YUV formats (MM8190 SDIF 1, 2 and 4; the byte orders measured on real cards): a row of one colour each. */
    for (int f = 1; f <= 4; f++) {
        if (f == 3)
            continue;
        mm(0x8190, (uint32_t) f << 24);
        for (unsigned i = 0; i < YUV_COLOURS; i++)
            for (int x = 0; x < 64; x += 2) {
                uint8_t *p = &sv->vram[sfb + i * w * 2 + x * 2];

                p[0] = p[2] = yuv_in[i][0];
                p[1]        = yuv_in[i][1];
                p[3]        = yuv_in[i][2];
            }
        vgacore_invalidate(sv);
        run_frames(2);
        for (unsigned i = 0; i < YUV_COLOURS; i++) {
            const uint32_t got = pixel(fx + 20, fy + i);

            CHECK(yuv_near(got, yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], f == 1), "YUV window, format %d, Y %d U %d V %d: %06x",
                  f, yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], got);
        }
    }
    BOTH(mm(0x8190, 3u << 24));
    fill_vram();
    /* The colour key (MM8184 bit 28; the GX2 and the MX: bits 30-29 = 10): the video only where
       the primary stream's pixel is the key's colour, black here (index 0). */
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            sv->vram[(uint32_t) (fy + y) * 640 + (uint32_t) (fx + x)] = (x < (w / 2)) ? 0x00 : 0x01;
    if (sv->vgacore)
        vgacore_invalidate(sv);
    /* (the CRTC's start elsewhere: the key reads the primary stream where it is shown from,
       MM81C0 on the chips before the GX2 and on the GX2 and MX with CR67 bit 3) */
    if (v->chip != S3_TRIO3D2X) {
        BOTH(crtc(0x0d, 0x40));
        if (VIRGE_IS_GX2_CORE(v)) {
            BOTH(mm(0x81c0, 0));
            BOTH(crtc(0x67, 0x0c));
        }
    }
    if (!late)
        BOTH(mm(0x81a0, 5u << 24)); /* the key compares the primary stream in this compose mode only */
    BOTH(mm(0x8194, 0));
    BOTH(mm(0x8184, (1u << 28) | (7u << 24) | (VIRGE_IS_GX2_CORE(v) || (v->chip == S3_TRIO3D2X) ? (2u << 29) : 0)));
    run_frames(2);
    bad = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a   = sfb + (uint32_t) (y * w * 2 + x * 2);
            const uint16_t d   = sv->vram[a] | (sv->vram[a + 1] << 8);
            const int      b5  = d & 31, g5 = (d >> 5) & 31, r5 = (d >> 10) & 31;
            const uint32_t vid = ((b5 << 3) | (b5 >> 2)) | (((g5 << 3) | (g5 >> 2)) << 8) | (((r5 << 3) | (r5 >> 2)) << 16);
            const uint32_t e   = (x < (w / 2)) ? vid : pal(0x01);
            const uint32_t got = pixel(fx + x, fy + y);

            if ((got != e) && !bad++)
                CHECK(0, "colour key at %d,%d: %06x not %06x", x, y, got, e);
        }
    checks++;
    if (!late)
        test_video_compose(fx, fy, w, h, sfb);
    else
        test_video_gx2(fx, fy, w, h, sfb);
    BOTH(mm(0x8184, 0));
    BOTH(mm(0x81fc, 0));
    BOTH(crtc(0x67, 0x00));
}

/* ---- the pointer ------------------------------------------------------ */

/* The pointer: 64x64 at CR4C/CR4D x 1 KB, AND and XOR planes in big-endian words. Columns 0-15
   AND 0 XOR 0 (background), 16-31 AND 0 XOR 1 (foreground), 32-47 AND 1 XOR 0 (the screen),
   48-63 AND 1 XOR 1 (its complement), in Windows' logic. */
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
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
cursor_colours(uint32_t fg, uint32_t bg)
{
    (void) crtc_in(0x45); /* resets the colour stacks */
    for (int i = 0; i < 3; i++)
        crtc(0x4a, (fg >> (i * 8)) & 0xff);
    (void) crtc_in(0x45);
    for (int i = 0; i < 3; i++)
        crtc(0x4b, (bg >> (i * 8)) & 0xff);
}

static void
test_cursor(void)
{
    const uint32_t base = (sv->vram_max - 0x10000) & ~0x3ffu;
    const int      x = 100, y = 50;
    uint32_t       fg, bg;
    int            dpp;

    for (int pass = 0; pass < 3; pass++) {
        const int bpp = (pass == 2) ? 16 : 8;
        const int x11 = (pass == 1);
        const int k   = byte_dclk(bpp) ? 2 : 1;
        uint32_t  pitch;

        BOTH(pll(40, 3, 1));
        BOTH(set_mode(k, 640 * bytes_of(bpp) / 8, 0, (bpp == 16) ? 0x50 : 0x00, 0));
        pitch = 640 * bytes_of(bpp);
        cursor_pattern(base);
        BOTH(cursor_colours(0x123456, 0xabcdef));
        BOTH(crtc(0x4c, (base >> 18) & 0x1f));
        BOTH(crtc(0x4d, (base >> 10) & 0xff));
        BOTH(crtc(0x46, x >> 8));
        BOTH(crtc(0x47, x & 0xff));
        BOTH(crtc(0x48, y >> 8));
        BOTH(crtc(0x49, y & 0xff));
        BOTH(crtc(0x4e, 0));
        BOTH(crtc(0x4f, 0));
        BOTH(crtc(0x55, x11 ? 0x10 : 0x00));
        BOTH(crtc(0x45, 0x01));
        run_frames(2);
        if (VIRGE_IS_GX2_CORE(v)) {
            fg = 0x123456;
            bg = 0xabcdef;
        } else if (bpp == 16) {
            fg = t16[0x3456] & 0xffffff;
            bg = t16[0xcdef] & 0xffffff;
        } else {
            fg = pal(0x56);
            bg = pal(0xef);
        }
        (void) dpp;
#define SCREEN(px, py) want(bpp, (uint32_t) (py) * pitch + (uint32_t) (px) * bytes_of(bpp))
        if (!x11) {
            CHECK(pixel(x, y + 3) == bg, "pointer %d bpp: background %06x, not %06x", bpp, pixel(x, y + 3), bg);
            CHECK(pixel(x + 16, y + 3) == fg, "pointer %d bpp: foreground %06x, not %06x", bpp, pixel(x + 16, y + 3), fg);
            CHECK(pixel(x + 32, y + 3) == SCREEN(x + 32, y + 3), "pointer %d bpp: the screen %06x", bpp, pixel(x + 32, y + 3));
            CHECK(pixel(x + 48, y + 3) == (SCREEN(x + 48, y + 3) ^ 0xffffff), "pointer %d bpp: the complement %06x", bpp, pixel(x + 48, y + 3));
            CHECK(pixel(x + 63, y + 63) == (SCREEN(x + 63, y + 63) ^ 0xffffff), "pointer %d bpp: its last dot %06x", bpp, pixel(x + 63, y + 63));
        } else {
            /* X11: AND 1 draws XOR's colour, AND 0 leaves the screen; the GX2 and the MX take the
               AND plane inverted. */
            const int inv = VIRGE_IS_GX2_CORE(v);

            CHECK(pixel(x, y + 3) == (inv ? bg : SCREEN(x, y + 3)), "X11 pointer: AND 0 XOR 0 %06x", pixel(x, y + 3));
            CHECK(pixel(x + 16, y + 3) == (inv ? fg : SCREEN(x + 16, y + 3)), "X11 pointer: AND 0 XOR 1 %06x", pixel(x + 16, y + 3));
            CHECK(pixel(x + 32, y + 3) == (inv ? SCREEN(x + 32, y + 3) : bg), "X11 pointer: AND 1 XOR 0 %06x", pixel(x + 32, y + 3));
            CHECK(pixel(x + 48, y + 3) == (inv ? SCREEN(x + 48, y + 3) : fg), "X11 pointer: AND 1 XOR 1 %06x", pixel(x + 48, y + 3));
        }
        CHECK(pixel(x + 64, y + 3) == SCREEN(x + 64, y + 3), "pointer %d bpp: past its right end %06x", bpp, pixel(x + 64, y + 3));
        CHECK(pixel(x, y + 64) == SCREEN(x, y + 64), "pointer %d bpp: below it %06x", bpp, pixel(x, y + 64));
        CHECK(pixel(x - 1, y + 3) == SCREEN(x - 1, y + 3), "pointer %d bpp: left of it %06x", bpp, pixel(x - 1, y + 3));
        CHECK(pixel(x, y - 1) == SCREEN(x, y - 1), "pointer %d bpp: above it %06x", bpp, pixel(x, y - 1));
    }
    /* CR4E/CR4F: the pattern starts xoff columns and yoff rows in. */
    BOTH(crtc(0x55, 0));
    BOTH(crtc(0x4e, 16));
    BOTH(crtc(0x4f, 8));
    run_frames(2);
    {
        const int bpp = 16;
        const uint32_t pitch = 640 * 2;

        fg = VIRGE_IS_GX2_CORE(v) ? 0x123456 : (t16[0x3456] & 0xffffff);
        CHECK(pixel(x, y) == fg, "pointer with 16 columns skipped: %06x, not the foreground %06x", pixel(x, y), fg);
        CHECK(pixel(x + 47, y + 55) == (SCREEN(x + 47, y + 55) ^ 0xffffff), "pointer offset: its last dot %06x", pixel(x + 47, y + 55));
        CHECK(pixel(x + 48, y) == SCREEN(x + 48, y), "pointer offset: past its end %06x", pixel(x + 48, y));
        for (int i = 1; i <= 16; i++)
            CHECK(pixel(x - i, y) == SCREEN(x - i, y), "pointer offset: left of it, %d: %06x", i, pixel(x - i, y));
        CHECK(pixel(x, y + 56) == SCREEN(x, y + 56), "pointer offset: below its end %06x", pixel(x, y + 56));
    }
    /* Taken once a frame: a move in the middle of the frame shows in the next one. */
    BOTH(crtc(0x4e, 0));
    BOTH(crtc(0x4f, 0));
    run_frames(1);
    run_lines(20);
    BOTH(crtc(0x45, 0x00));
    run_lines(((vgacore_t *) sv->vgacore)->vtotal - 20);
    {
        const int bpp = 16;
        const uint32_t pitch = 640 * 2;

        fg = VIRGE_IS_GX2_CORE(v) ? 0x123456 : (t16[0x3456] & 0xffffff);
        CHECK(pixel(x + 16, y + 3) == fg, "pointer turned off in the frame: %06x, not still there", pixel(x + 16, y + 3));
        run_frames(2);
        CHECK(pixel(x + 16, y + 3) == SCREEN(x + 16, y + 3), "pointer off: %06x", pixel(x + 16, y + 3));
    }
#undef SCREEN
    BOTH(crtc(0x67, 0x00));
}

/* ---- the memory paths ------------------------------------------------- */

/* The banks: CR35 bits 0-3 and CR51 bits 2-3, or CR6A, in 64 KB (chain 4). */
static void
test_banks(void)
{
    const int top = (int) (sv->vram_max >> 16) - 1; /* the last 64 KB bank */
    const int b1  = 0x13 & top;
    const int b2  = 0x21 & top;

    BOTH(seq(4, 0x0e));
    BOTH(gdc(6, 0x05));
    BOTH(crtc(0x31, 0x09));
    BOTH(crtc(0x35, b1 & 0x0f));
    BOTH(crtc(0x51, (b1 >> 2) & 0x0c));
    CHECK(wr(0xa0010, 0x5a, 1), "the A0000h window");
    CHECK(sv->vram[(b1 << 16) + 0x10] == 0x5a, "bank %02xh: %02x", b1, sv->vram[(b1 << 16) + 0x10]);
    CHECK(rd(0xa0010, 1) == 0x5a, "bank %02xh read back", b1);
    BOTH(crtc(0x6a, b2));
    CHECK(wr(0xa0020, 0xa5, 1), "the A0000h window");
    CHECK(sv->vram[(b2 << 16) + 0x20] == 0xa5, "bank %02xh (CR6A): %02x", b2, sv->vram[(b2 << 16) + 0x20]);
    CHECK(rd(0xa0020, 1) == 0xa5, "bank %02xh read back", b2);
    BOTH(crtc(0x6a, 0x00));
    BOTH(crtc(0x35, 0x00));
    BOTH(crtc(0x51, 0x00));
}

/* The linear aperture (CR58 bit 4, CR59/CR5A): a plain array of bytes, whatever SR04 says. */
static void
test_linear(void)
{
    const uint32_t base = 0xe0000000;

    BOTH(crtc(0x59, base >> 24));
    BOTH(crtc(0x5a, (base >> 16) & 0xff));
    BOTH(crtc(0x58, 0x13));
    CHECK(wr(base + 0x12345, 0x77, 1), "the linear aperture is there");
    CHECK(sv->vram[0x12345] == 0x77, "linear byte write: %02x", sv->vram[0x12345]);
    wr(base + 0x2000, 0x11223344, 4);
    CHECK(rd(base + 0x2000, 4) == 0x11223344, "linear dword read back: %08x", rd(base + 0x2000, 4));
    CHECK(sv->vram[0x2000] == 0x44 && sv->vram[0x2003] == 0x11, "linear dword: %02x %02x", sv->vram[0x2000], sv->vram[0x2003]);
    wr(base + 0x3001, 0xbeef, 2);
    CHECK(sv->vram[0x3001] == 0xef && sv->vram[0x3002] == 0xbe, "linear unaligned word: %02x %02x", sv->vram[0x3001], sv->vram[0x3002]);
    /* SR04 chain 4 clear: still a byte a byte. */
    BOTH(seq(4, 0x06));
    wr(base + 0x4005, 0x99, 1);
    CHECK(sv->vram[0x4005] == 0x99, "linear write in planar mode: %02x", sv->vram[0x4005]);
    CHECK(rd(base + 0x4005, 1) == 0x99, "linear read in planar mode: %02x", rd(base + 0x4005, 1));
    BOTH(seq(4, 0x0e));
    /* Past the memory fitted (but inside the decoded 4/8 MB): nothing. */
    if (sv->vram_max < (4u << 20)) {
        wr(base + sv->vram_max + 0x10, 0x42, 1);
        CHECK(sv->vram[0x10] != 0x42, "a write past the memory wrapped");
    }
    BOTH(crtc(0x58, 0x00));
}

/* What the drawing engines write behind the display's back shows once they mark it. */
static void
test_marks(void)
{
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    run_frames(2);
    picture(8, 0, 640, 640, 480, "before");
    for (int i = 0; i < 640 * 20; i++)
        sv->vram[100 * 640 + i] ^= 0x5a;
    s3_virge_mark_range(v, 100 * 640, 640 * 20);
    run_frames(2);
    picture(8, 0, 640, 640, 480, "after the marked write");
    sv->vram[300 * 640 + 7] ^= 0xff;
    s3_virge_mark(v, 300 * 640 + 7);
    run_frames(2);
    picture(8, 0, 640, 640, 480, "after a marked byte");
    /* The UI's "redraw": what changed with no mark shows. */
    for (int i = 0; i < 640 * 8; i++)
        sv->vram[200 * 640 + i] ^= 0x33;
    s3_virge_force_redraw(v);
    run_frames(2);
    picture(8, 0, 640, 640, 480, "after a redraw");
}

/* The vertical retrace interrupt: CR32 bit 4 with CR11 bits 4-5, on INTA, and 3C2h bit 7. */
static void
test_irq(void)
{
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    BOTH(crtc(0x32, 0x10));
    BOTH(crtc(0x11, 0x0c));
    BOTH(crtc(0x11, 0x1c)); /* bit 4 set, bit 5 clear: on */
    if (!legacy)
        run_frames(1);
    else {
        /* The old code's retrace from its own poll. */
        for (int i = 0; i < 2000; i++)
            sv->timer.callback(sv->timer.priv);
    }
    CHECK(v->irq_state, "the retrace interrupt is out");
    CHECK(in(0x3c2) & 0x80, "3C2h bit 7 with the interrupt out");
    crtc(0x11, 0x0c); /* bit 4 clear: cleared */
    CHECK(!v->irq_state, "the retrace interrupt cleared");
    CHECK(!(in(0x3c2) & 0x80), "3C2h bit 7 cleared");
    crtc(0x32, 0x00);
}

/* ---- the DACs, the VGA side, reset ------------------------------------ */

static void
test_dac(void)
{
    /* The VX: CR55 bit 6, the 8-bit DAC; the Trio3D/2X: SR1B bit 4. */
    if ((v->chip == S3_VIRGEVX) || (v->chip == S3_TRIO3D2X)) {
        BOTH(set_mode(1, 80, 0, 0x00, 0));
        if (v->chip == S3_VIRGEVX)
            BOTH(crtc(0x55, 0x40));
        else
            BOTH(seq(0x1b, 0x10));
        CHECK(sv->ramdac_type == RAMDAC_8BIT, "the 8-bit DAC");
        BOTH(load_pal(1));
        run_frames(2);
        picture(8, 0, 640, 640, 480, "8-bit DAC");
        if (v->chip == S3_VIRGEVX)
            BOTH(crtc(0x55, 0x00));
        else
            BOTH(seq(0x1b, 0x00));
        CHECK(sv->ramdac_type == RAMDAC_6BIT, "the 6-bit DAC again");
        BOTH(load_pal(0));
    }
    /* The Trio3D/2X: SR1B bit 3 puts 16 bpp's pixels through the palette. */
    if (v->chip == S3_TRIO3D2X) {
        int bad = 0;

        BOTH(set_mode(1, 160, 0, 0x50, 0));
        BOTH(seq(0x1b, 0x18));
        BOTH(load_pal(0));
        run_frames(2);
        for (int y = 0; y < 480; y += 3)
            for (int x = 0; x < 640; x += 3) {
                const uint32_t a = (uint32_t) y * 1280 + (uint32_t) x * 2;
                const uint16_t w = sv->vram[a] | (sv->vram[a + 1] << 8);
                const uint32_t e = (pal((w >> 8) & 0xf8) & 0xff0000) | (pal((w >> 3) & 0xfc) & 0x00ff00) | (pal((w << 3) & 0xf8) & 0x0000ff);

                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "16 bpp through the palette at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
            }
        checks++;
        BOTH(seq(0x1b, 0x00));
        BOTH(crtc(0x67, 0x00));
    }
}

/* The VGA's own registers through the ViRGE's ports: the core's, with the S3's on top. */
static void
test_vga(void)
{
    /* CR11 bit 7 protects CR00-CR07 (but CR07 bit 4). */
    crtc(0x11, 0x8c);
    crtc(0x00, 0x12);
    CHECK(crtc_in(0x00) != 0x12, "CR00 written under CR11 bit 7");
    crtc(0x11, 0x0c);
    crtc(0x00, 0x5f);
    CHECK(crtc_in(0x00) == 0x5f, "CR00 back: %02x", crtc_in(0x00));
    /* The chip ID and the lock. */
    CHECK(crtc_in(0x2d) == v->virge_id_high, "CR2D: %02x", crtc_in(0x2d));
    CHECK(crtc_in(0x2e) == v->virge_id_low, "CR2E: %02x", crtc_in(0x2e));
    crtc(0x39, 0x00);
    crtc(0x40, 0x5a);
    CHECK(crtc_in(0x40) != 0x5a, "CR40 written while locked");
    crtc(0x39, 0xa5);
    /* The S3's sequencer registers past SR08 with SR08 = 06h. */
    seq(0x14, 0x5a);
    CHECK((in(0x3c5) == 0x5a), "SR14 back");
    /* SR08 kept; SR09 up are locked without its x6h. */
    seq(0x08, 0x00);
    out(0x3c4, 0x08);
    CHECK(in(0x3c5) == 0x00, "SR08 back: %02x", in(0x3c5));
    if (v->chip != S3_TRIO3D2X) {
        seq(0x14, 0xa5);
        CHECK(in(0x3c5) == 0x5a, "SR14 written while locked: %02x", in(0x3c5));
        seq(0x0d, 0x50);
        CHECK(!sv->dpms, "SR0D written while locked");
        seq(0x08, 0x36); /* the high half does not matter */
        seq(0x14, 0xa5);
        CHECK(in(0x3c5) == 0xa5, "SR14 with SR08 = x6h: %02x", in(0x3c5));
    }
    /* BAR 0 asks for 64 MB (bits 31-26). */
    {
        const uint8_t old = s3_virge_pci_read(0, 0x13, 1, v);

        s3_virge_pci_write(0, 0x13, 1, 0xff, v);
        CHECK(s3_virge_pci_read(0, 0x13, 1, v) == ((v->chip == S3_TRIO3D2X) ? 0xfe : 0xfc), "BAR 0 size: %02x",
              s3_virge_pci_read(0, 0x13, 1, v));
        s3_virge_pci_write(0, 0x13, 1, old, v);
    }
    seq(0x08, 0x06);
    out(0x3c4, 0x08);
    CHECK(in(0x3c5) == 0x06, "SR08 back: %02x", in(0x3c5));
    seq(0x14, 0x00);
    /* Mode 13h on the VGA side: the core draws it as the book. */
    BOTH(crtc(0x67, 0x00));
    BOTH(crtc(0x3a, 0x00));
    BOTH(crtc(0x31, 0x00));
    BOTH(out(0x3c2, 0x63));
    BOTH(seq(1, 0x01));
    BOTH(seq(4, 0x0e));
    BOTH(gdc(5, 0x40));
    BOTH(attr(0x10, 0x41));
    BOTH(crtc(0x00, 0x5f));
    BOTH(crtc(0x01, 0x4f));
    BOTH(crtc(0x02, 0x50));
    BOTH(crtc(0x03, 0x82));
    BOTH(crtc(0x04, 0x54));
    BOTH(crtc(0x05, 0x80));
    BOTH(crtc(0x5d, 0x00));
    BOTH(crtc(0x06, 0xbf));
    BOTH(crtc(0x07, 0x1f));
    BOTH(crtc(0x09, 0x41));
    BOTH(crtc(0x10, 0x9c));
    BOTH(crtc(0x11, 0x0e));
    BOTH(crtc(0x12, 0x8f));
    BOTH(crtc(0x13, 0x28));
    BOTH(crtc(0x14, 0x40));
    BOTH(crtc(0x15, 0x96));
    BOTH(crtc(0x16, 0xb9));
    BOTH(crtc(0x17, 0xa3));
    BOTH(crtc(0x0c, 0));
    BOTH(crtc(0x0d, 0));
    run_frames(2);
    compare_old("mode 13h", 0.0);
    {
        int bad = 0;

        for (int y = 0; y < 200; y++)
            for (int x = 0; x < 320; x++) {
                const uint32_t e = pal(sv->vram[(uint32_t) (y * 320 + x)]);

                if ((pixel(x * 2, y * 2) != e) && !bad++)
                    CHECK(0, "mode 13h at %d,%d: %06x not %06x", x, y, pixel(x * 2, y * 2), e);
            }
        checks++;
    }
    /* The second VGA clock (MISC bits 3-2 = 01): 28.322 MHz. */
    BOTH(out(0x3c2, 0x67));
    run_frames(2);
    compare_old("MISC clock 1", book_line(100, 8, 28322000.0) * 0.0);
    {
        const vgacore_t *c    = (vgacore_t *) main3->svga.vgacore;
        const double     line = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
        const double     want = book_line(100, 9, 28322000.0) / 2.0; /* 100 characters of 9 dots, SR01 bit 3 */

        (void) want;
        CHECK(fabs(c->dot_clock - 28322000.0) < 1000.0 || fabs(c->dot_clock - 14161000.0) < 1000.0, "MISC clock 1: %.0f Hz", c->dot_clock);
        (void) line;
    }
    BOTH(out(0x3c2, 0x63));
    /* CR33 bit 5: blanking is the display enable's inverse, no border. */
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    BOTH(crtc(0x33, 0x20));
    run_frames(1);
    CHECK(((vgacore_t *) main3->svga.vgacore)->ext.no_border, "CR33 bit 5: a border");
    BOTH(crtc(0x33, 0x00));
    run_frames(1);
    CHECK(!((vgacore_t *) main3->svga.vgacore)->ext.no_border, "CR33 bit 5 clear: no border");
}

/* The locks of the VGA's registers (CR33 bits 1, 4 and 6, CR35 bits 4 and 5), the bank and display
   start fields that override each other, and the VGA window under GR06, CR31 and 3C3h. All of it on
   the core the card runs on. */
static void
test_vga_side(void)
{
    const int locks = v->chip != S3_TRIO3D2X;
    uint8_t   old[0x19];
    uint8_t   ar3;

    unlock();
    crtc(0x33, 0x00);
    crtc(0x35, 0x00);
    crtc(0x11, 0x00);
    for (int i = 0; i <= 0x18; i++)
        old[i] = crtc_in(i);

    /* CR35 bit 5: the horizontal timing (not CR1 on the GX2 and the MX); bit 4: the vertical one. */
    crtc(0x35, 0x30);
    for (int i = 0; i <= 0x18; i++) {
        static const uint8_t vert[0x19] = { [0x06] = 0xff, [0x07] = 0xad, [0x09] = 0x20, [0x10] = 0xff,
                                            [0x11] = 0x0f, [0x15] = 0xff, [0x16] = 0xff, [0x17] = 0x04 };
        uint8_t              lock = (i <= 5) ? 0xff : vert[i];
        const uint8_t        w    = old[i] ^ ((i == 0x11) ? 0x7f : 0xff);

        if (!locks || ((i == 1) && gx2core()))
            lock = 0x00;
        crtc(i, w);
        CHECK(crtc_in(i) == ((old[i] & lock) | (w & ~lock)), "CR%02X locked: %02x, was %02x, written %02x", i, crtc_in(i), old[i], w);
        crtc(0x35, 0x00);
        crtc(i, old[i]);
        CHECK(crtc_in(i) == old[i], "CR%02X unlocked: %02x", i, crtc_in(i));
        crtc(0x35, 0x30);
    }
    crtc(0x35, 0x00);

    /* CR33 bit 1 frees bits 1 and 6 of CR7 from CR11 bit 7. */
    crtc(0x07, 0x00);
    crtc(0x11, 0x80);
    crtc(0x07, 0xff);
    CHECK(crtc_in(0x07) == 0x10, "CR7 under CR11 bit 7: %02x", crtc_in(0x07));
    crtc(0x33, 0x02);
    crtc(0x07, 0xff);
    CHECK(crtc_in(0x07) == (locks ? 0x52 : 0x10), "CR7 with CR33 bit 1: %02x", crtc_in(0x07));
    crtc(0x33, 0x00);
    crtc(0x07, 0x00);
    CHECK((crtc_in(0x07) & 0x42) == (locks ? 0x42 : 0x00), "CR7 protected again: %02x", crtc_in(0x07));
    crtc(0x11, 0x00);
    crtc(0x07, old[0x07]);
    crtc(0x11, old[0x11]);

    /* CR33 bit 4 locks the DAC, bit 6 the palette: a locked write still turns the flip-flop. */
    out(0x3c6, 0xff);
    crtc(0x33, 0x10);
    out(0x3c6, 0x0f);
    CHECK(in(0x3c6) == (locks ? 0xff : 0x0f), "the DAC mask locked: %02x", in(0x3c6));
    crtc(0x33, 0x00);
    out(0x3c6, 0xff);
    attr(3, 0x15);
    crtc(0x33, 0x40);
    attr(3, 0x2a);
    ar3 = sv->attrregs[3];
    CHECK(ar3 == (locks ? 0x15 : 0x2a), "AR03 locked: %02x", ar3);
    in(0x3da);
    out(0x3c0, 0x03);
    out(0x3c0, 0x2a);
    out(0x3c0, 0x33); /* an index: overscan is AR11, with bit 5 */
    out(0x3c0, 0x00);
    CHECK((sv->attraddr & 0x1f) == 0x13, "the flip-flop after a locked write: index %02x", sv->attraddr);
    crtc(0x33, 0x00);
    attr(3, 3);

    /* CR31 bit 0 at 0: no bank. CR6A over CR35 and CR51. */
    seq(4, 0x0e);
    gdc(6, 0x05);
    crtc(0x31, 0x08);
    crtc(0x35, 0x05);
    CHECK(sv->write_bank == (locks ? 0u : 0x50000u), "the bank with CR31 bit 0 clear: %x", sv->write_bank);
    crtc(0x31, 0x09);
    CHECK(sv->write_bank == 0x50000u, "the bank from CR35: %x", sv->write_bank);
    crtc(0x6a, 0x03);
    CHECK((sv->write_bank == 0x30000u) && (sv->read_bank == 0x30000u), "the bank from CR6A: %x", sv->write_bank);
    crtc(0x6a, 0x00);
    crtc(0x35, 0x00);

    /* The start address: CR69, or with it 0 CR31 bits 4-5 and CR51 bits 0-1. Each keeps what was written. */
    crtc(0x31, 0x18);
    crtc(0x51, 0x02);
#define START_HI() (legacy ? (sv->memaddr_latch >> 16) : (((vgacore_t *) sv->vgacore)->ext.start_hi >> 16))
    crtc(0x67, 0x00);
    svga_recalctimings(sv);
    CHECK(START_HI() == 0x9, "the start from CR31 and CR51: %x", START_HI());
    crtc(0x69, 0x02);
    CHECK(START_HI() == 0x2, "the start from CR69: %x", START_HI());
    CHECK((crtc_in(0x31) == 0x18) && (crtc_in(0x51) == 0x02), "CR31 %02x, CR51 %02x", crtc_in(0x31), crtc_in(0x51));
    crtc(0x31, 0x08);
    crtc(0x51, 0x00);
    CHECK((START_HI() == 0x2) && (crtc_in(0x69) == 0x02), "CR69 kept: %x, %02x", START_HI(), crtc_in(0x69));
    crtc(0x69, 0x00);
    CHECK(START_HI() == 0x0, "the start at 0: %x", START_HI());
#undef START_HI

    /* CR31 bit 3: A0000h, whatever GR06 and the RAM enable's writes say. */
    gdc(6, 0x0e);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xa0000) && (sv->mapping.size == 0x10000), "the window with CR31 bit 3: %x", sv->mapping.base);
    out(0x3c2, 0x2d);
    out(0x3c2, 0x2f);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xa0000), "the window after 3C2h: %x", sv->mapping.base);
    crtc(0x31, 0x00);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xb8000), "the window from GR06: %x", sv->mapping.base);
    /* The old memory-mapped registers at A0000h leave the text window alone, and take the graphics one. */
    crtc(0x53, 0x10);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xb8000), "the text window beside MMIO");
    gdc(6, 0x05);
    CHECK(!sv->mapping.enable && v->mmio_mapping.enable && (v->mmio_mapping.base == 0xa0000), "MMIO over the graphics window");
    crtc(0x53, 0x08);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xa0000), "the graphics window back");

    /* 3C3h: the ViRGE and the VX turn the VGA off with it. */
    out(0x3c3, 0x00);
    if ((v->chip == S3_VIRGE) || (v->chip == S3_VIRGEVX)) {
        CHECK(!(in(0x3c3) & 0x01) && !sv->mapping.enable, "the VGA off");
        gdc(6, 0x0e);
        gdc(6, 0x05);
        CHECK(!sv->mapping.enable, "GR06 with the VGA off");
    } else
        CHECK(sv->mapping.enable, "3C3h on a card without it");
    out(0x3c3, 0x01);
    CHECK(sv->mapping.enable && (sv->mapping.base == 0xa0000), "the VGA back on");
}

/* The clocks of the standard modes as the BIOSes program them: Misc Output 3-2 = 11b, SR12 and SR13, and SR15 bit 1
   held, or a pulse of bit 5 before or after the clock is selected; then back to the two VGA clocks. */
static void
test_mode_clocks(void)
{
    /* 25.2, 28.3, 31.5, 36, 40, 44.9, 50, 65, 75, 78.75, 94.5, 108 and 135 MHz, about: M, N, R */
    static const uint8_t sets[][3] = {
        { 95, 4, 3 }, { 77, 3, 3 }, { 64, 3, 2 }, { 8, 2, 0 }, { 43, 2, 2 }, { 23, 2, 1 }, { 40, 1, 2 },
        { 107, 4, 2 }, { 40, 2, 1 }, { 20, 2, 0 }, { 64, 3, 1 }, { 28, 2, 0 }, { 64, 5, 0 }
    };
    char what[64];

#define DOT(s) ((s)->vgacore ? ((vgacore_t *) (s)->vgacore)->dot_clock : (cpuclock * 4294967296.0 / (double) (s)->clock))
#define DOT_IS(hz)                                                                                                        \
    do {                                                                                                                  \
        CHECK(fabs(DOT(sv) - (hz)) <= ((hz) * 0.001), "%s: the dot clock is %.0f Hz, not %.0f", what, DOT(sv), (hz));       \
        if (twin)                                                                                                         \
            CHECK(fabs(DOT(&twin->svga) - (hz)) <= ((hz) * 0.001), "%s: the old code's is %.0f Hz", what, DOT(&twin->svga)); \
    } while (0)
    BOTH(seq(0x08, 0x06); seq(0x14, 0x00); seq(0x18, 0x00); seq(0x15, 0x00));
    for (int way = 0; way < 3; way++) {
        for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); i++) {
            const int    m  = sets[i][0];
            const int    n  = sets[i][1];
            const int    r  = sets[i][2];
            const double hz = ((double) (m + 2) / ((double) (n + 2) * (double) (1 << r))) * crystal();

            snprintf(what, sizeof(what), "way %d, SR12/13 for %.2f MHz", way, hz / 1000000.0);
            if (way < 2)
                BOTH(out(0x3c2, 0x2f));
            BOTH(seq(0x12, (gx2core() || (v->chip == S3_TRIO3D2X)) ? (n | ((r & 3) << 6)) : (n | (r << 5))); if (gx2core()) seq(0x29, 0); seq(0x13, m));
            if (way == 0)
                BOTH(seq(0x15, 0x02));
            else
                BOTH(seq(0x15, 0x20); seq(0x15, 0x00));
            if (way == 2)
                BOTH(out(0x3c2, 0x2f));
            DOT_IS(hz);
            /* The VGA modes: 28.322 and 25.175 MHz. */
            snprintf(what, sizeof(what), "way %d, the VGA clocks after %.2f MHz", way, hz / 1000000.0);
            BOTH(out(0x3c2, 0x27); if (way) { seq(0x15, 0x20); seq(0x15, 0x00); });
            DOT_IS(28322000.0);
            BOTH(out(0x3c2, 0x23); if (way) { seq(0x15, 0x20); seq(0x15, 0x00); });
            DOT_IS(25175000.0);
        }
        BOTH(seq(0x15, 0x00));
    }
#undef DOT_IS
#undef DOT
}

/* The ViRGE/MX with its flat panel on (SR31 bit 4): the panel's totals (SR60, SR66, SR68, SR6E) at the clock of
   SR12 and SR13 time every mode, a text mode with 3C2h bits 3-2 = 00b too (SR1B bit 7). The values are what S3's
   Windows driver sets for a 1024 x 768 panel: 168 characters by 806 lines at 65 MHz, 60 Hz. */
static double
frame_hz(void)
{
    const vgacore_t *c = (const vgacore_t *) sv->vgacore;

    return (cpuclock * 4294967296.0) / (((double) c->char_ticks * (double) c->htotal + (double) c->line_extra) * (double) c->vtotal);
}

static void
test_panel(void)
{
    static const uint8_t regs[][2] = {
        { 0x60, 0xa3 }, { 0x61, 0x7f }, { 0x66, 0x00 }, { 0x68, 0x24 }, { 0x69, 0xff }, { 0x6e, 0x23 }
    };
    const double hz    = pll_hz(0x6b, 4, 2);
    const double panel = hz / (168.0 * 8.0 * 806.0);
    const int    mx    = v->chip == S3_VIRGEMX;
    double       crt;

    BOTH(pll(0x6b, 4, 2));
    BOTH(set_mode(1, 80, 0, 0x00, 0));
    crt = hz / (100.0 * 8.0 * 525.0);
    CHECK(fabs(frame_hz() - crt) < 0.1, "no panel: %.2f Hz, not %.2f", frame_hz(), crt);
    for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
        BOTH(seq(regs[i][0], regs[i][1]));
    CHECK(fabs(frame_hz() - crt) < 0.1, "the panel off: %.2f Hz, not %.2f", frame_hz(), crt);
    BOTH(seq(0x31, 0x10));
    CHECK(fabs(frame_hz() - (mx ? panel : crt)) < 0.1, "the panel on: %.2f Hz", frame_hz());
    if (v->type == S3_SPECTRAH_LD_S500) {
        /* What this card's BIOS sets: 65.05 MHz from the 27 MHz crystal. */
        BOTH(pll(0x68, 9, 2));
        CHECK(fabs(frame_hz() - 60.05) < 0.1, "the BIOS's panel clock: %.2f Hz, not 60.05", frame_hz());
        BOTH(pll(0x6b, 4, 2));
    }
    if (mx) {
        BOTH(out(0x3c2, 0x23));
        BOTH(seq(0x1b, 0x80));
        CHECK(fabs(frame_hz() - panel) < 0.1, "the panel on, 3C2h = 23h: %.2f Hz, not %.2f", frame_hz(), panel);
        BOTH(seq(0x31, 0x12));
        CHECK(frame_hz() > 100.0, "the panel on Controller 2: %.2f Hz", frame_hz());
        BOTH(seq(0x1b, 0x00));
        BOTH(out(0x3c2, 0x2f));
    }
    BOTH(seq(0x31, 0x00));
    for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
        BOTH(seq(regs[i][0], 0x00));
    CHECK(fabs(frame_hz() - crt) < 0.1, "the panel off again: %.2f Hz, not %.2f", frame_hz(), crt);
    BOTH(pll(40, 3, 1)); /* what the tests before and after this one use */
}

/* A reset puts the registers back; the core draws from them as they are then. */
static void
test_reset(void)
{
    BOTH(set_mode(1, 80, 0, 0x50, 0));
    s3_virge_reset(v);
    CHECK(v->core == !legacy, "the core after a reset");
    CHECK(v->svga.crtc[0x67] == 0, "CR67 after a reset: %02x", v->svga.crtc[0x67]);
    if (!legacy) {
        setup_regs();
        set_mode(1, 80, 0, 0x00, 0);
        run_frames(2);
        picture(8, 0, 640, 640, 480, "after a reset");
    }
}

/* The VGA ports when the PCI Command register maps them anew, and the CRTC behind them in monochrome. */
static void
test_io_map(void)
{
#define IO_CMD(v)  s3_virge_pci_write(0, 0x04, 1, (v), main3)
#define IO_MISC(v) out(0x3c2, (v))
    const uint8_t misc = sv->miscout;
    uint8_t       old;

    IO_COUNT_TEST(main3, IO_CMD, IO_MISC, misc, main3->core, CHECK);
    IO_MISC(misc | 1);
    IO_CMD(3);
    IO_MISC(misc & ~1);
    out(0x3b4, 0x0f);
    old = in(0x3b5);
    out(0x3b5, 0x5a);
    CHECK(in(0x3b5) == 0x5a, "CR0F through 3B5h after a Command write in colour: %02x", in(0x3b5));
    out(0x3b5, old);
    IO_MISC(misc);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("VIRGE_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("VIRGE_SHOW"))
        max_shown = atoi(getenv("VIRGE_SHOW"));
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
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_io_map();
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        test_mode_clocks();
        test_vga_side();
        if (twin) {
            use(main3);
            setup_regs();
        }
        test_banks();
        test_linear();
        if (!legacy) {
            test_formats();
            test_enhanced_gr05();
            fill_vram();
            test_wide_clocks();
            test_dclk_div2();
            test_panel();
            test_start();
            test_interlace();
            test_ext_counts();
            test_offset_zero();
            test_streams();
            test_streams_crtc();
            test_double();
            fill_vram();
            test_video();
            test_cursor();
            test_marks();
            test_irq();
            test_dac();
            test_vga();
        }
        test_reset();
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
