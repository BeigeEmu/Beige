/*
 * Beige: tests of the 3dfx Voodoo Banshee and Voodoo3 (src/video/vid_voodoo_banshee.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c; its 2D/3D
 * engine (vid_voodoo_*.c), TV parts and video input are stubbed. With "legacy" as the first argument the
 * card runs on the old code and only the checks that hold for both run (the registers, the banks). On the
 * core, the card also gets a twin on the old code with the same registers: width, height, line period and
 * line count are compared with what the old code works out, and the picture with the memory as
 * the chip's registers lay it out: the desktop (vgaInit0 bit 12) at 8/16/24/32 bpp, the CLUT (bypass,
 * select), tiled scan-out, half mode, 2X mode, the low-resolution doubling, the extended CRTC bits
 * (CR1A/CR1B), the PLL, the hardware cursor (Windows and X11 modes), vidCurrentLine and the vertical
 * retrace interrupt.
 */
#include <math.h>
#include <stdarg.h>
#define HAVE_STDARG_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_voodoo_banshee.c"
#include "cpu.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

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
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
static int pci_irq_level;
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; pci_irq_level = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? config_memory : 0; }
/* No video input in these tests. */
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

int cpu_pci_speed = 33333333;
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void dma_bm_read(uint32_t a, uint8_t *d, uint32_t n, int t) { (void) a; (void) t; memset(d, 0, n); }
void dma_bm_write(uint32_t a, const uint8_t *d, uint32_t n, int t) { (void) a; (void) d; (void) n; (void) t; }
void i2c_sethandler(void *bus_handle, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                    uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                    void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{ (void) bus_handle; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv; }
void i2c_removehandler(void *bus_handle, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                       uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                       void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{ (void) bus_handle; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv; }
uint8_t i2c_start(void *bus_handle, uint8_t addr, uint8_t read) { (void) bus_handle; (void) addr; (void) read; return 0; }
uint8_t i2c_read(void *bus_handle, uint8_t addr) { (void) bus_handle; (void) addr; return 0xff; }
uint8_t i2c_write(void *bus_handle, uint8_t addr, uint8_t data) { (void) bus_handle; (void) addr; (void) data; return 0; }
void i2c_stop(void *bus_handle, uint8_t addr) { (void) bus_handle; (void) addr; }
uint8_t log2i(uint32_t i) { uint8_t r = 0; while (i >>= 1) r++; return r; }
FILE *nvr_fopen(const char *str, const char *mode) { (void) str; (void) mode; return NULL; }
uint8_t rom_read(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
uint64_t timer_freq = 1000000;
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
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }


/* The Banshee's own outside world. */
uint8_t  *_mem_exec[MEM_MAPPINGS_NO];
uint8_t  *ram;
uint32_t  rammask;
int       pci_burst_time    = 1;
int       agp_burst_time    = 1;
int       pci_nonburst_time = 1;
int       agp_nonburst_time = 1;
void      addreadlookup_remapped(uint32_t virt, uint32_t phys, uint32_t ram_addr) { (void) virt; (void) phys; (void) ram_addr; }
int       mem_addr_is_ram(uint32_t addr) { (void) addr; return 0; }
uintptr_t mem_held_read(uint32_t addr) { (void) addr; return 0; }
uint64_t  mmutranslatereal(uint32_t addr, int rw) { (void) rw; return addr; }
uint16_t  rom_readw(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xffff; }
uint32_t  rom_readl(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xffffffff; }
int       thread_wait_mutex(mutex_t *arg) { (void) arg; return 1; }
int       thread_release_mutex(mutex_t *arg) { (void) arg; return 1; }
void      thread_set_event(event_t *arg) { (void) arg; }
void     *bt868_init(void *i2c, uint8_t addr, uint8_t id) { (void) i2c; (void) addr; (void) id; return NULL; }
void      bt868_close(void *priv) { (void) priv; }
tv_module_t *tv_module_init(const char *name, struct vinput_t *vin, int plan, const char *chan_file, int aout)
{ (void) name; (void) vin; (void) plan; (void) chan_file; (void) aout; return NULL; }
void tv_module_add_tuner(tv_module_t *t, void *i2c, uint8_t addr, int type) { (void) t; (void) i2c; (void) addr; (void) type; }
void tv_module_add_msp(tv_module_t *t, void *i2c, uint8_t addr, int type) { (void) t; (void) i2c; (void) addr; (void) type; }
void tv_module_set_socket(tv_module_t *t, int input, struct vinput_src_t *src) { (void) t; (void) input; (void) src; }
void tv_module_update(tv_module_t *t, int input) { (void) t; (void) input; }
void tv_module_close(tv_module_t *t) { (void) t; }
vinput_t     *vinput_init_port(int is_pal) { (void) is_pal; return NULL; }
void          vinput_close(vinput_t *vin) { (void) vin; }
int           vinput_is_pal(const vinput_t *vin) { (void) vin; return 0; }
double        vinput_field_period(const vinput_t *vin) { (void) vin; return 16683.0; }
vinput_src_t *vinput_src_open(const char *url, int is_pal) { (void) url; (void) is_pal; return NULL; }
void          vinput_src_close(vinput_src_t *src) { (void) src; }
vpx3225_t    *vpx3225_init(void *i2c, uint8_t addr, vinput_t *src) { (void) i2c; (void) addr; (void) src; return NULL; }
void          vpx3225_close(vpx3225_t *dev) { (void) dev; }
int           vpx3225_field(const vpx3225_t *dev) { (void) dev; return 0; }
int           vpx3225_field_lines(vpx3225_t *dev) { (void) dev; return 0; }
int           vpx3225_input(const vpx3225_t *dev, int *svhs) { (void) dev; if (svhs) *svhs = 0; return 0; }
int           vpx3225_line(vpx3225_t *dev, int line, uint8_t *dst) { (void) dev; (void) line; (void) dst; return 0; }
void          vpx3225_next_field(vpx3225_t *dev) { (void) dev; }
int           vpx3225_port_active(const vpx3225_t *dev) { (void) dev; return 0; }
uint32_t      mem_readl_phys(uint32_t addr) { (void) addr; return 0; }
void          video_clamp_vram(uint64_t bios_flags, int *vram) { (void) bios_flags; (void) vram; }
void *
voodoo_2d3d_card_init(int type, struct monitor_t *monitor)
{
    voodoo_t *v = calloc(1, sizeof(voodoo_t));

    v->type             = type;
    v->monitor          = monitor;
    v->swap_mutex       = (mutex_t *) &dummy_handle;
    v->wake_fifo_thread = (event_t *) &dummy_handle;
    v->tile_base        = 0xffffffff;
    return v;
}
void voodoo_card_close(voodoo_t *v) { free(v); }
void voodoo_fb_writel(uint32_t addr, uint32_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void voodoo_tex_writel(uint32_t addr, uint32_t val, void *priv) { (void) addr; (void) val; (void) priv; }
void voodoo_flush(voodoo_t *v) { (void) v; }
void voodoo_generate_filter_v1(voodoo_t *v) { (void) v; }
void voodoo_gpu_init(voodoo_t *v) { (void) v; }
void voodoo_queue_command(voodoo_t *v, uint32_t addr_type, uint32_t val) { (void) v; (void) addr_type; (void) val; }
void voodoo_threshold_check(voodoo_t *v) { (void) v; }
void voodoo_wake_fifo_thread(voodoo_t *v) { (void) v; }
void voodoo_cmdfifo_publish(voodoo_t *v) { v->cmdfifo_depth_wr += v->cmdfifo_pending; v->cmdfifo_pending = 0; }
static int fifo_waits;
void voodoo_wait_for_fifo_idle(voodoo_t *v) { v->fifo_read_idx = v->fifo_write_idx; v->cmdfifo_depth_rd = v->cmdfifo_depth_wr; fifo_waits++; }
void voodoo_wake_fifo_threads(voodoo_set_t *set, voodoo_t *v) { (void) set; (void) v; }
void flush_texture_cache(voodoo_t *v, uint32_t dirty_addr, int tmu) { (void) v; (void) dirty_addr; (void) tmu; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
} card_t;

static const card_t cards[] = {
    { "Banshee", &voodoo_banshee_pci_device },
    { "V3-2000", &voodoo_3_2000_device },
    { "V3-3000", &voodoo_3_3000_device },
};

static const card_t *card;
static int           legacy;
static banshee_t    *m;     /* the card the helpers talk to */
static banshee_t    *main3; /* the card under test */
static banshee_t    *twin;  /* the same board on the old code (core runs only) */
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

#define IOBASE 0xd000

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
use(banshee_t *c)
{
    m  = c;
    sv = &c->svga;
}

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == m) || (mappings[i]->priv == sv)))
            return mappings[i];
    return NULL;
}

static int
wrb(uint32_t a, uint8_t v)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    mp->write_b(a, v, mp->priv);
    return 1;
}

static uint8_t
rdb(uint32_t a)
{
    mem_mapping_t *mp = find(a);

    return mp ? mp->read_b(a, mp->priv) : 0xff;
}

static void     out(uint16_t p, uint8_t v) { banshee_out(p, v, m); }
static uint8_t  in(uint16_t p) { return banshee_in(p, m); }
static void     crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void     seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void     attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void     ext(int r, uint32_t v) { banshee_ext_outl(IOBASE + r, v, m); }
static uint32_t ext_in(int r) { return banshee_ext_inl(IOBASE + r, m); }

/* The palette (512 entries through dacAddr/dacData): a scramble, different in both halves. */
static uint32_t pal_set[512];

static void
load_pal(void)
{
    for (int i = 0; i < 512; i++) {
        pal_set[i] = ((uint32_t) (i * 2654435761u) >> 8) & 0xffffff;
        ext(0x50, i);
        ext(0x54, pal_set[i]);
    }
}

static void
pci_on(void)
{
    banshee_pci_write(0, 0x13, 1, 0xe0, m);
    banshee_pci_write(0, 0x17, 1, 0xd0, m);
    banshee_pci_write(0, 0x18, 1, 0x01, m);
    banshee_pci_write(0, 0x19, 1, IOBASE >> 8, m);
    banshee_pci_write(0, 0x04, 1, 0x03, m);
}

static void
setup_regs(void)
{
    pci_on();
    out(0x3c2, 0xef);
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
    out(0x3c6, 0xff);
    ext(0x40, 0x0000a828); /* n 0xa8, m 10, k 0: (170/12) x 14.318 = 202.8 MHz */
    load_pal();
}

static banshee_t *
make_card(const card_t *d, int old)
{
    banshee_t *c;

    config_memory   = 16;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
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
        bmp.w = bmp.h = 2048;
        bmp.dat = calloc(2048 * 2048, 4);
        for (int y = 0; y < 2048; y++)
            bmp.line[y] = &bmp.dat[y * 2048];
        test_monitor.target_buffer = &bmp;
    }
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1);
    main3      = make_card(d, legacy);
    use(main3);
    fill_vram();
}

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

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

static void
compare_old(const char *what)
{
    vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    /* The old code lengthens a display or blanking time under 1 us to 1 us (vid_svga.c). */
    CHECK((o->dispofftime <= TIMER_USEC) || (o->dispontime <= TIMER_USEC) ||
          (fabs(newline - oldline) <= (oldline * 0.002 + 2.0)), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what,
          newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    if (getenv("VB_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

/* A CRTC for w x h (characters of 8): blanking and sync placed as a VESA mode would place them. */
static void
crtc_mode(int w, int h)
{
    const int hd  = w / 8;
    const int ht  = hd + hd / 4 + 8;
    const int vt  = h + 45;
    const int vde = h - 1;
    const int vrs = h + 10;
    const int vbs = h;
    const int t0  = ht - 5;
    const int hbe = ht - 1;
    const int hrs = hd + 2;

    crtc(0x11, 0x00);
    crtc(0x00, t0 & 0xff);
    crtc(0x01, (hd - 1) & 0xff);
    crtc(0x02, hd & 0xff);
    crtc(0x03, 0x80 | (hbe & 0x1f));
    crtc(0x04, hrs & 0xff);
    crtc(0x05, (((hbe >> 5) & 1) << 7) | ((hrs + 4) & 0x1f));
    crtc(0x06, (vt - 2) & 0xff);
    crtc(0x07, (((vt - 2) >> 8) & 1) | (((vde >> 8) & 1) << 1) | (((vrs >> 8) & 1) << 2) | (((vbs >> 8) & 1) << 3) | 0x10 |
                   (((vt - 2) >> 9 & 1) << 5) | (((vde >> 9) & 1) << 6) | (((vrs >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, 0x40 | (((vbs >> 9) & 1) << 5));
    crtc(0x10, vrs & 0xff);
    crtc(0x11, 0x8c);
    crtc(0x12, vde & 0xff);
    crtc(0x13, (w / 8) & 0xff);
    crtc(0x14, 0x00);
    crtc(0x15, vbs & 0xff);
    crtc(0x16, (vt - 1) & 0xff);
    crtc(0x17, 0xc3);
    crtc(0x18, 0xff);
    crtc(0x1a, ((t0 >> 8) & 1) | ((((hd - 1) >> 8) & 1) << 2) | (((hd >> 8) & 1) << 4) | (((hrs >> 8) & 1) << 6));
    crtc(0x1b, (((vt - 2) >> 10) & 1) | (((vde >> 10) & 1) << 2) | (((vbs >> 10) & 1) << 4) | (((vrs >> 10) & 1) << 6));
}

static int      mode_bpp;
static uint32_t mode_start;
static uint32_t mode_stride; /* bytes, or tiles (128 bytes) when tiled */
static int      mode_tiled;

/* The desktop at w x h, bpp, through the video processor (as every 3dfx driver sets it). */
static void
desk_mode(int w, int h, int bpp, uint32_t cfg_extra, uint32_t start, uint32_t stride)
{
    const int      fmt = (bpp == 8) ? 0 : ((bpp == 16) ? 1 : ((bpp == 24) ? 2 : 3));
    const uint32_t cfg = VIDPROCCFG_VIDPROC_ENABLE | (fmt << 18) | cfg_extra;

    mode_bpp    = bpp;
    mode_start  = start;
    mode_stride = stride;
    mode_tiled  = !!(cfg & VIDPROCCFG_DESKTOP_TILE);
    crtc_mode(w, h);
    ext(0x28, 0x1044 | VGAINIT0_RAMDAC_8BIT);
    ext(0xe4, start);
    ext(0xe8, stride);
    ext(0x5c, cfg);
    /* A DAC width change rebuilds CLUT 0-255 from the VGA palette (both cores), so the test's
       palette goes in after the mode. */
    load_pal();
}

/* The byte address of desktop pixel x on line y. */
static uint32_t
desk_addr(int x, int y)
{
    const uint32_t off = (uint32_t) x * (uint32_t) (mode_bpp / 8);

    if (mode_tiled) {
        const uint32_t row = (uint32_t) y;
        const uint32_t col = off;

        return mode_start + ((row & 31) << 7) + (row >> 5) * (mode_stride << 12) + ((col >> 7) << 12) + (col & 127);
    }
    return mode_start + (uint32_t) y * mode_stride + off;
}

/* What pixel x of line y must show. */
static uint32_t
expect(int x, int y, uint32_t cfg)
{
    const uint8_t *b   = &sv->vram[desk_addr(x, y) & sv->vram_mask];
    const int      lut = (cfg & VIDPROCCFG_DESKTOP_CLUT_SEL) ? 256 : 0;

    switch (mode_bpp) {
        case 8:
            return pal_set[lut + b[0]];
        case 16: {
            const uint16_t v = b[0] | (b[1] << 8);

            if (cfg & VIDPROCCFG_DESKTOP_CLUT_BYPASS)
                return t16[v] & 0xffffff;
            return (pal_set[lut + ((v >> 8) & 0xf8)] & 0xff0000) | (pal_set[lut + ((v >> 3) & 0xfc)] & 0x00ff00) |
                   (pal_set[lut + ((v << 3) & 0xf8)] & 0x0000ff);
        }
        default:
            return ((uint32_t) b[2] << 16) | ((uint32_t) b[1] << 8) | b[0];
    }
}

static void
check_picture(const char *what, int w, int h, uint32_t cfg, int xdiv, int ydiv)
{
    static const int xs[] = { 0, 1, 2, 3, 7, 8, 9, 63, 100, 255, 256, 319 };
    static const int ys[] = { 0, 1, 2, 17, 100, 199 };
    int              bad  = 0;

    for (unsigned j = 0; j < sizeof(ys) / sizeof(ys[0]); j++)
        for (unsigned i = 0; i < sizeof(xs) / sizeof(xs[0]); i++) {
            const int      x = xs[i] * w / 320;
            const int      y = ys[j] * h / 200;
            const uint32_t e = expect(x / xdiv, y / ydiv, cfg);
            const uint32_t g = pixel(x, y);

            if ((g != e) && (bad++ < 4))
                CHECK(0, "%s: pixel %d,%d is %06x, the memory says %06x", what, x, y, g, e);
        }
    CHECK(!bad, "%s: %d pixels wrong", what, bad);
}

/* ---- tests ------------------------------------------------------------- */

static void
test_regs(void)
{
    /* CR19-CR3F are the card's own: they hold what is written, once vgaInit0 bit 6 turns them on. */
    ext(0x28, 0x40);
    for (int i = 0x19; i < 0x40; i++) {
        if ((i == 0x22) || (i == 0x24) || (i == 0x26))
            continue;
        crtc(i, (i * 37) & 0xff);
        CHECK(crtc_in(i) == ((i * 37) & 0xff), "CR%02X reads %02x, written %02x", i, crtc_in(i), (i * 37) & 0xff);
        crtc(i, 0);
    }
    /* The ext registers read back. */
    ext(0xe4, 0x00123450);
    CHECK(ext_in(0xe4) == 0x00123450, "vidDesktopStartAddr reads %08x", ext_in(0xe4));
    ext(0x2c, 0x00000c01);
    CHECK(ext_in(0x2c) == 0x00000c01, "vgaInit1 reads %08x", ext_in(0x2c));
    ext(0x2c, 0);
    /* The palette through dacAddr/dacData. */
    for (int i = 0; i < 512; i += 37) {
        ext(0x50, i);
        CHECK((ext_in(0x54) & 0xffffff) == pal_set[i], "dacData %d reads %06x, written %06x", i, ext_in(0x54) & 0xffffff, pal_set[i]);
    }
    /* 3C2 bit 7: the vertical retrace interrupt pending. */
    m->vblank_irq = 1;
    CHECK(in(0x3c2) & 0x80, "3C2 bit 7 clear with the retrace interrupt pending");
    crtc(0x11, 0x0c); /* bit 4 clear: cleared */
    CHECK(!(in(0x3c2) & 0x80), "3C2 bit 7 set after CR11 bit 4 cleared it");
    m->vblank_irq = 0;
    crtc(0x11, 0x8c);
}

static void
test_banks(void)
{
    /* vgaInit1: the write bank in bits 9:0, the read bank in 19:10, 32 KB units; packed chain 4. */
    ext(0x28, 0x1040 | VGAINIT0_RAMDAC_8BIT);
    ext(0x5c, 0);
    seq(4, 0x0e);
    gdc(6, 0x05);
    ext(0x2c, 0x00100000 | (5 << 10) | 3);
    CHECK(wrb(0xa0010, 0x5a), "no A0000h window");
    CHECK(sv->vram[3 * 32768 + 0x10] == 0x5a, "a write at A0010h went to %02x, not the write bank's byte",
          sv->vram[3 * 32768 + 0x10]);
    sv->vram[5 * 32768 + 0x20] = 0xa5;
    CHECK(rdb(0xa0020) == 0xa5, "a read at A0020h gives %02x, not the read bank's byte", rdb(0xa0020));
    ext(0x2c, 0);
    fill_vram();
}

static void
test_clock(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    static const uint32_t plls[] = { 0x0000a828, 0x00004004, 0x0000ff07, 0x00007f2d };

    BOTH(desk_mode(640, 480, 8, 0, 0, 640));
    for (unsigned i = 0; i < sizeof(plls) / sizeof(plls[0]); i++) {
        const uint32_t p = plls[i];
        const double   f = ((double) ((p >> 8) & 0xff) + 2.0) / (((double) ((p >> 2) & 0x3f) + 2.0) * (double) (1 << (p & 3))) *
                         14318184.0;

        BOTH(ext(0x40, p));
        CHECK(fabs(c->dot_clock - f) < f * 1e-6, "pllCtrl0 %08x: dot clock %.0f, the PLL makes %.0f", p, c->dot_clock, f);
        /* The old code takes a new PLL only at its next recalculation. */
        BOTH(ext(0x5c, ((banshee_t *) sv->priv)->vidProcCfg));
        compare_old("pll");
    }
    BOTH(out(0x3c2, 0xe7));
    CHECK(fabs(c->dot_clock - 28322000.0) < 1000.0, "clock select 1: %.0f", c->dot_clock);
    BOTH(out(0x3c2, 0xe3));
    CHECK(fabs(c->dot_clock - 25175000.0) < 1000.0, "clock select 0: %.0f", c->dot_clock);
    BOTH(out(0x3c2, 0xef));
    BOTH(ext(0x40, 0x0000a828));
}

static void
test_depths(void)
{
    static const int      bpps[] = { 8, 16, 24, 32 };
    static const uint32_t cfgs[] = { 0, VIDPROCCFG_DESKTOP_CLUT_BYPASS, VIDPROCCFG_DESKTOP_CLUT_SEL };
    char                  what[64];

    for (unsigned b = 0; b < 4; b++)
        for (unsigned k = 0; k < 3; k++) {
            const int      w      = (b & 1) ? 800 : 640;
            const int      h      = (b & 1) ? 600 : 480;
            const uint32_t stride = w * bpps[b] / 8 + 64 * k;
            const uint32_t start  = 0x10000 * (b + 1) + 0x340 * k;

            snprintf(what, sizeof(what), "%dx%dx%d cfg %x", w, h, bpps[b], cfgs[k]);
            BOTH(desk_mode(w, h, bpps[b], cfgs[k], start, stride));
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            compare_old(what);
            check_picture(what, w, h, cfgs[k], 1, 1);
        }
}

static void
test_tiled(void)
{
    /* 16 bpp at 640x480 with tiles of 128 bytes by 32 lines, 10 tiles a row. */
    BOTH(desk_mode(640, 480, 16, VIDPROCCFG_DESKTOP_TILE, 0x40000, 10));
    run_frames(2);
    compare_old("tiled");
    check_picture("tiled 16 bpp", 640, 480, VIDPROCCFG_DESKTOP_TILE, 1, 1);
    BOTH(desk_mode(640, 480, 32, VIDPROCCFG_DESKTOP_TILE, 0x80000, 20));
    run_frames(2);
    check_picture("tiled 32 bpp", 640, 480, VIDPROCCFG_DESKTOP_TILE, 1, 1);
}

static void
test_half(void)
{
    /* Half mode: the stride is added every other line. */
    BOTH(desk_mode(640, 480, 16, VIDPROCCFG_HALF_MODE, 0x20000, 1280));
    run_frames(2);
    compare_old("half");
    check_picture("half mode", 640, 480, 0, 1, 2);
    /* Half mode with CR09's double scan, as the BIOS's 320x200 high colour modes and tdfxfb set them: the
       lines are shown twice, not four times. */
    BOTH(desk_mode(640, 480, 16, VIDPROCCFG_HALF_MODE, 0x20000, 1280));
    BOTH(crtc(0x09, 0xc0));
    run_frames(2);
    compare_old("half + double scan");
    check_picture("half mode + double scan", 640, 480, 0, 1, 2);
}

static void
test_2x(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    /* 2X mode: the horizontal counts are half the pixels. */
    BOTH(desk_mode(1280, 480, 16, VIDPROCCFG_2X_MODE, 0, 2048 * 2));
    BOTH(crtc_mode(640, 480));
    run_frames(2);
    CHECK(c->act_w == 1280, "2X mode: %d wide, the CRTC's 640 doubled is 1280", c->act_w);
    compare_old("2x");
    check_picture("2X mode", 1280, 480, 0, 1, 1);
    {
        /* Two pixels a video clock: the line takes as long as the CRTC's 640 without 2X. */
        const double l2x = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
        const double d2x = c->dot_clock;
        double       l1x;

        BOTH(desk_mode(640, 480, 16, 0, 0, 2048 * 2));
        run_frames(1);
        l1x = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
        CHECK(fabs(l2x - l1x) <= l1x * 0.002 + 2.0, "2X mode: line period %.0f, without 2X %.0f", l2x, l1x);
        CHECK(fabs(d2x - 2.0 * c->dot_clock) < 1.0, "2X mode: dot clock %.0f, without 2X %.0f", d2x, c->dot_clock);
    }
}

static void
test_doubling(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    /* 320 pixels on 480 lines in half mode: each pixel shown twice, each line twice. */
    BOTH(desk_mode(320, 480, 8, VIDPROCCFG_HALF_MODE, 0x30000, 320));
    run_frames(2);
    CHECK(c->dot_div == 2, "320x240 doubled: dot_div %d", c->dot_div);
    CHECK(c->act_w == 640, "320x240 doubled: %d wide", c->act_w);
    check_picture("320x240", 640, 480, 0, 2, 2);
    disable_doubling = 1;
    BOTH(desk_mode(320, 480, 8, VIDPROCCFG_HALF_MODE, 0x30000, 320));
    run_frames(1);
    CHECK(c->dot_div == 1, "doubling turned off: dot_div %d", c->dot_div);
    CHECK(c->act_w == 320, "doubling turned off: %d wide", c->act_w);
    disable_doubling = 0;
}

static void
test_crtc_ext(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    /* 1600x1200 needs CR1A/CR1B's bits 8 and 10. */
    BOTH(desk_mode(1600, 1200, 8, 0, 0, 1600));
    run_frames(1);
    CHECK(c->act_w == 1600, "1600x1200: %d wide", c->act_w);
    CHECK(c->act_h == 1200, "1600x1200: %d high", c->act_h);
    CHECK(c->vtotal == 1245, "1600x1200: %d lines", c->vtotal);
    compare_old("1600x1200");
    check_picture("1600x1200", 1600, 1200, 0, 1, 1);
    CHECK(c->ext.no_border, "the video processor shows a border");
    /* Blanking is the display enable's inverse: no border character either side. */
    CHECK(c->vis_hchars == c->hdispend, "1600x1200: %d characters shown, %d displayed", c->vis_hchars, c->hdispend);

    /* 2056 wide: the total's and the display end's bit 8 (CR1A bits 0 and 2). */
    BOTH(desk_mode(2056, 100, 8, 0, 0, 2056));
    run_frames(1);
    CHECK(c->hdispend == 257, "2056 wide: display end %d characters", c->hdispend);
    CHECK(c->htotal == 257 + 64 + 8, "2056 wide: total %d characters", c->htotal);
}

static void
test_cursor(void)
{
    const uint32_t pat = 0x200000;
    const uint32_t c0  = 0x123456;
    const uint32_t c1  = 0xfedcba;

    BOTH(desk_mode(640, 480, 32, 0, 0, 2560));
    /* 64 rows: plane 0 (16 bytes in) at +0, plane 1 at +8. */
    for (int r = 0; r < 64; r++)
        for (int i = 0; i < 8; i++) {
            sv->vram[pat + r * 16 + i]     = (uint8_t) ((r * 31 + i * 17) ^ 0x5a);
            sv->vram[pat + r * 16 + 8 + i] = (uint8_t) ((r * 13 + i * 71) ^ 0xc3);
        }
    vgacore_invalidate(sv);
    for (int x11 = 0; x11 < 2; x11++) {
        const int cx = 100;
        const int cy = 50;
        int       bad = 0;

        ext(0x60, pat);
        ext(0x64, ((cy + 63) << 16) | (cx + 63));
        ext(0x68, c0);
        ext(0x6c, c1);
        ext(0x5c, VIDPROCCFG_VIDPROC_ENABLE | (3 << 18) | VIDPROCCFG_HWCURSOR_ENA | (x11 ? VIDPROCCFG_CURSOR_MODE : 0));
        run_frames(2);
        for (int r = 0; r < 64; r += 3)
            for (int x = 0; x < 64; x += 5) {
                const int      p0 = (sv->vram[pat + r * 16 + (x >> 3)] >> (7 - (x & 7))) & 1;
                const int      p1 = (sv->vram[pat + r * 16 + 8 + (x >> 3)] >> (7 - (x & 7))) & 1;
                const uint32_t d  = expect(cx + x, cy + r, 0);
                uint32_t       e;

                if (x11)
                    e = p0 ? (p1 ? c1 : c0) : d;
                else if (!p0)
                    e = p1 ? c1 : c0;
                else
                    e = p1 ? (d ^ 0xffffff) : d;
                if ((pixel(cx + x, cy + r) != e) && (bad++ < 4))
                    CHECK(0, "%s cursor at %d,%d: %06x, expected %06x (p0 %d p1 %d)", x11 ? "X11" : "Windows", x, r,
                          pixel(cx + x, cy + r), e, p0, p1);
            }
        CHECK(!bad, "%s cursor: %d pixels wrong", x11 ? "X11" : "Windows", bad);
        /* Off: the desktop alone. */
        CHECK(pixel(cx - 1, cy) == expect(cx - 1, cy, 0), "the pixel left of the cursor is not the desktop's");
    }
    ext(0x5c, VIDPROCCFG_VIDPROC_ENABLE | (3 << 18));
    run_frames(1);
    CHECK(pixel(100, 50) == expect(100, 50, 0), "the cursor still shows once turned off");
}

static void
test_status(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        hc;
    int        vc;

    BOTH(desk_mode(640, 480, 8, 0, 0, 640));
    run_frames(1);
    for (int i = 0; i < 7; i++) {
        run_lines(71);
        vgacore_beam(sv, &hc, &vc);
        CHECK((ext_in(0x94) & 0x7ff) == ((uint32_t) vc & 0x7ff), "vidCurrentLine %u, the beam is on line %d", ext_in(0x94) & 0x7ff,
              vc);
    }
    /* The status register's bit 6 (clear in the vertical retrace), with nobody reading 3DAh: Windows 2000's driver
       waits for it. */
    {
        int in_vs = 0;
        int bad   = 0;

        for (int i = 0; i < c->vtotal; i++) {
            const int vs = vgacore_vretrace(sv);

            in_vs += vs;
            bad += !(banshee_status(m) & 0x40) != vs;
            run_lines(1);
        }
        CHECK((in_vs > 0) && !bad, "status bit 6 wrong on %d of %d lines (%d in the retrace)", bad, c->vtotal, in_vs);
    }
    /* The vertical retrace interrupt: pciInit0 bit 18 with CR11 bit 5 clear; CR11 bit 4 clear acknowledges. */
    ext(0x04, ext_in(0x04) | (1 << 18));
    crtc(0x11, 0x1c);
    pci_irq_level = 0;
    run_frames(1);
    CHECK(m->vblank_irq > 0, "no vertical retrace interrupt pending after a frame");
    CHECK(in(0x3c2) & 0x80, "3C2 bit 7 clear after a frame");
    crtc(0x11, 0x0c);
    CHECK(!(in(0x3c2) & 0x80), "3C2 bit 7 still set after the acknowledge");
    crtc(0x11, 0x8c);
    (void) c;

    /* What waits in the register FIFO is work to do, also before its thread wakes up. */
    m->voodoo->fifo_write_idx++;
    CHECK((banshee_status(m) & 0x780) == 0x780, "status with a 2D command queued: %08X", banshee_status(m));
    m->voodoo->fifo_read_idx++;
    CHECK(!(banshee_status(m) & 0x780), "status with the FIFO empty: %08X", banshee_status(m));

    /* A triangle that waits for its render thread is work to do as well, and so are the commands of either
       command FIFO; a linear read waits for the triangle. */
    m->voodoo->render_threads = 1;
    m->voodoo->params_write_idx.value++;
    CHECK((banshee_status(m) & 0x380) == 0x380, "status with a triangle waiting: %08X", banshee_status(m));
    fifo_waits = 0;
    (void) banshee_read_linear_l(0x20010, m);
    CHECK(fifo_waits == 1, "a linear read with a triangle waiting: %d waits", fifo_waits);
    m->voodoo->params_read_idx[0].value++;
    CHECK(!(banshee_status(m) & 0x780), "status with the triangle drawn: %08X", banshee_status(m));
    m->voodoo->cmd_written_fifo_2++;
    CHECK((banshee_status(m) & 0x380) == 0x380, "status with a command of the second FIFO not done: %08X", banshee_status(m));
    m->voodoo->cmd_read++;
    CHECK(!(banshee_status(m) & 0x780), "status with the second FIFO's command done: %08X", banshee_status(m));

    /* Command FIFO writes are counted in batches of 32; the status register, the depth register and a
       frame buffer read hand over what is left first. */
    m->voodoo->cmdfifo_enabled = 1;
    m->voodoo->cmdfifo_base    = 0x40000;
    m->voodoo->cmdfifo_end     = 0x50000;
    for (int kind = 0; kind < 3; kind++) {
        const int from = m->voodoo->cmdfifo_depth_wr;

        m->voodoo->cmdfifo_amin = m->voodoo->cmdfifo_amax = 0x3fffc;
        for (int i = 0; i < 40; i++) {
            banshee_write_linear_l(0x40000 + i * 4, 0x11110000 + i, m);
            CHECK(m->voodoo->cmdfifo_depth_wr - from == ((i >= 31) ? 32 : 0), "command FIFO: %d dwords handed over after %d writes",
                  m->voodoo->cmdfifo_depth_wr - from, i + 1);
        }
        if (kind == 0)
            CHECK((banshee_status(m) & 0xf80) == 0xf80, "status with dwords not handed over: %08X", banshee_status(m));
        else if (kind == 1)
            CHECK(banshee_reg_readl(0x80044, m) == 40, "the command FIFO's depth: %u", banshee_reg_readl(0x80044, m));
        else {
            fifo_waits = 0;
            (void) banshee_read_linear_l(0x20010, m);
            CHECK(fifo_waits == 1, "a linear read with dwords not handed over: %d waits", fifo_waits);
        }
        CHECK((m->voodoo->cmdfifo_depth_wr - from == 40) && !m->voodoo->cmdfifo_pending, "command FIFO, case %d: %d of 40 dwords", kind,
              m->voodoo->cmdfifo_depth_wr - from);
        m->voodoo->cmdfifo_depth_rd = m->voodoo->cmdfifo_depth_wr;
    }
    m->voodoo->cmdfifo_enabled = 0;

    /* A linear frame buffer read blocks until the card is done, whatever its size; nothing to
       wait for, or a read of the command FIFO's own memory: it doesn't. */
    for (int size = 1; size <= 4; size <<= 1) {
        for (int kind = 0; kind < 4; kind++) {
            fifo_waits = 0;
            m->voodoo->cmdfifo_enabled = 1;
            m->voodoo->cmdfifo_base    = 0x40000;
            m->voodoo->cmdfifo_end     = 0x50000;
            if (kind == 1)
                m->voodoo->fifo_write_idx++;
            else if (kind >= 2)
                m->voodoo->cmdfifo_depth_wr++;
            const uint32_t addr = (kind == 3) ? 0x40010 : 0x20010;
            if (size == 1)
                (void) banshee_read_linear(addr, m);
            else if (size == 2)
                (void) banshee_read_linear_w(addr, m);
            else
                (void) banshee_read_linear_l(addr, m);
            CHECK(fifo_waits == ((kind == 1) || (kind == 2)), "a linear read of %d bytes, case %d: %d waits", size, kind, fifo_waits);
            m->voodoo->cmdfifo_depth_rd = m->voodoo->cmdfifo_depth_wr;
            m->voodoo->cmdfifo_enabled  = 0;
        }
    }
}

/* The overlay scaled with the bilinear filter: a dot exactly on a source pixel has all the weight on it, and
   the window is as large whichever of its two corners is written last. */
static void
test_overlay_scaled(void)
{
    const int cx = 40, cy = 30, w = 64, h = 32;

    desk_mode(640, 480, 16, 0, 0, 1280);
    for (int i = 0; i < 0x10000; i += 2) {
        sv->vram[0x200000 + i]     = 0x34;
        sv->vram[0x200000 + i + 1] = 0xa6;
    }
    for (int last = 0; last < 2; last++) {
        int bad = 0;

        ext(last ? 0xa0 : 0x9c, last ? (((cy + h - 1) << 12) | (cx + w - 1)) : ((cy << 12) | cx));
        ext(last ? 0x9c : 0xa0, last ? ((cy << 12) | cx) : (((cy + h - 1) << 12) | (cx + w - 1)));
        ext(0xa4, 0x80000); /* twice as wide */
        ext(0xa8, (w * 2) << 19);
        ext(0xac, 0x80000);
        ext(0xe0, 0);
        ext(0xe8, 1280 | (1024 << 16));
        ext(0x5c, VIDPROCCFG_VIDPROC_ENABLE | (1 << 18) | VIDPROCCFG_OVERLAY_ENABLE | (1 << 21) | VIDPROCCFG_H_SCALE_ENABLE |
                  VIDPROCCFG_V_SCALE_ENABLE | VIDPROCCFG_FILTER_MODE_BILINEAR | VIDPROCCFG_OVERLAY_CLUT_BYPASS);
        sv->overlay.addr = 0x200000;
        run_frames(2);
        CHECK((sv->overlay.cur_xsize == w) && (sv->overlay.cur_ysize == h), "overlay, corner %d last: %dx%d, want %dx%d", last,
              sv->overlay.cur_xsize, sv->overlay.cur_ysize, w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint32_t p  = pixel(cx + x, cy + y);
                const int      dr = abs((int) ((p >> 16) & 0xff) - 0xa0);
                const int      dg = abs((int) ((p >> 8) & 0xff) - 0xc4);
                const int      db = abs((int) (p & 0xff) - 0xa0);

                bad += (dr > 9) || (dg > 9) || (db > 9);
            }
        CHECK(bad == 0, "overlay scaled by 2, one colour A634h: %d of %d dots differ (the first %06X)", bad, w * h, pixel(cx, cy));
    }
    ext(0x5c, VIDPROCCFG_VIDPROC_ENABLE | (1 << 18));
    fill_vram();
}

/* Whether p shows the 565 value v (the low bits may be filled in or not). */
static int
near565(uint32_t p, uint16_t v)
{
    return (abs((int) ((p >> 16) & 0xff) - ((v >> 8) & 0xf8)) < 9) && (abs((int) ((p >> 8) & 0xff) - ((v >> 3) & 0xfc)) < 9) &&
           (abs((int) (p & 0xff) - ((v << 3) & 0xf8)) < 9);
}

/* Overlays at their own width: every dot its own (point sampled and bilinear), the chroma key asked for every
   dot, nothing past the source line's end. Then windows past the picture's right edge and a source that runs
   past the memory's end. */
static void
test_overlay_unscaled(void)
{
    const int      cx = 40, cy = 30, w = 64, h = 16;
    const uint32_t base = VIDPROCCFG_VIDPROC_ENABLE | (1 << 18) | VIDPROCCFG_OVERLAY_ENABLE | (1 << 21) | VIDPROCCFG_OVERLAY_CLUT_BYPASS |
                          VIDPROCCFG_DESKTOP_CLUT_BYPASS;

    desk_mode(640, 480, 16, VIDPROCCFG_DESKTOP_CLUT_BYPASS, 0, 1280);
    m->chroma_key_enabled = 1;
    /* The key, F81Fh, in every other dot; 0 in the rest. */
    for (uint32_t i = 0; i < 1280 * 480; i += 4) {
        *(uint16_t *) &sv->vram[i]     = 0xf81f;
        *(uint16_t *) &sv->vram[i + 2] = 0;
    }
    for (int y = 0; y < h + 2; y++)
        for (int x = 0; x < 512; x++)
            *(uint16_t *) &sv->vram[0x200000 + y * 1024 + x * 2] = (uint16_t) ((x * 0x0841) ^ (y << 5));
    for (int kind = 0; kind < 8; kind++) {
        const int keyed = kind & 2;
        const int src_w = (kind & 4) ? 40 : w;
        int       bad   = 0;

        ext(0x9c, (cy << 12) | cx);
        ext(0xa0, ((cy + h - 1) << 12) | (cx + w - 1));
        ext(0xa4, 0x100000);
        ext(0xa8, (uint32_t) (src_w * 2) << 19);
        ext(0xac, 0x100000);
        ext(0xe0, 0);
        ext(0xe8, 1280 | (1024 << 16));
        ext(0x8c, 0xf81f);
        ext(0x90, 0xf81f);
        ext(0x5c, base | ((kind & 1) ? VIDPROCCFG_FILTER_MODE_BILINEAR : 0) | (keyed ? (1 << 5) : 0));
        sv->overlay.addr = 0x200000;
        run_frames(2);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w + 4; x++) {
                const int      shown = (x < src_w) && (!keyed || !(x & 1));
                const uint16_t v     = shown ? (uint16_t) ((x * 0x0841) ^ (y << 5)) : ((x & 1) ? 0 : 0xf81f);

                if (!near565(pixel(cx + x, cy + y), v) && !bad++)
                    CHECK(0, "overlay unscaled, case %d: dot %d,%d is %06X, want %04X", kind, x, y, pixel(cx + x, cy + y), v);
            }
        CHECK(!bad, "overlay unscaled, case %d: %d dots wrong", kind, bad);
    }
    for (int kind = 0; kind < 6; kind++) {
        static const uint32_t filters[3] = { 0, VIDPROCCFG_FILTER_MODE_BILINEAR, VIDPROCCFG_FILTER_MODE_DITHER_2X2 };

        ext(0x9c, (cy << 12) | 600);
        ext(0xa0, ((cy + h - 1) << 12) | 4095);
        ext(0xa4, 0x20000);
        ext(0xa8, 6000u << 19);
        ext(0xe0, 0);
        ext(0x5c, base | filters[kind % 3] | ((kind >= 3) ? VIDPROCCFG_H_SCALE_ENABLE : 0));
        sv->overlay.addr = (kind & 1) ? (sv->vram_mask + 1 - 4096) : 0x200000;
        run_frames(2);
        CHECK(near565(pixel(10, cy + 1), 0xf81f) && near565(pixel(11, cy + 1), 0), "a window past the edge, case %d: %06X %06X at the left",
              kind, pixel(10, cy + 1), pixel(11, cy + 1));
    }
    /* A line across the memory's end goes on at its start (the desktop's first line: the key in every other dot). */
    for (int x = 0; x < 20; x++)
        *(uint16_t *) &sv->vram[sv->vram_mask + 1 - 40 + x * 2] = 0x07e0;
    memset(&sv->vram[sv->vram_mask + 1], 0x5a, 4096);
    for (int kind = 0; kind < 2; kind++) {
        int bad = 0;

        ext(0x9c, (cy << 12) | cx);
        ext(0xa0, ((cy + h - 1) << 12) | (cx + w - 1));
        ext(0xa4, 0x100000);
        ext(0xa8, (uint32_t) (w * 2) << 19);
        ext(0xe0, 0);
        ext(0x5c, base | (kind ? VIDPROCCFG_FILTER_MODE_BILINEAR : 0));
        sv->overlay.addr = sv->vram_mask + 1 - 40;
        run_frames(2);
        for (int x = 0; x < w; x++) {
            const uint16_t v = (x < 20) ? 0x07e0 : ((x & 1) ? 0 : 0xf81f);

            if (!near565(pixel(cx + x, cy), v) && !bad++)
                CHECK(0, "overlay across the memory's end, case %d: dot %d is %06X, want %04X", kind, x, pixel(cx + x, cy), v);
        }
        CHECK(!bad, "overlay across the memory's end, case %d: %d dots wrong", kind, bad);
    }
    ext(0x5c, VIDPROCCFG_VIDPROC_ENABLE | (1 << 18));
    fill_vram();
}

/* ---- vgaInit0 and vgaInit1 -------- */

/* A VGA mode of 640x400 dots: 0 text, 1 16 colours in planes, 2 256 colours in chain 4. */
static void
vga_mode(int kind)
{
    ext(0x28, 0x40);
    ext(0x5c, 0);
    ext(0x2c, 0);
    crtc_mode(640, 400);
    crtc(0x13, 40);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    seq(4, (kind == 2) ? 0x0e : ((kind == 1) ? 0x06 : 0x02));
    gdc(5, (kind == 2) ? 0x40 : ((kind == 1) ? 0x00 : 0x10));
    gdc(6, (kind == 2) ? 0x05 : ((kind == 1) ? 0x05 : 0x0e));
    attr(0x10, (kind == 2) ? 0x41 : ((kind == 1) ? 0x01 : 0x04));
    attr(0x12, 0x0f);
    seq(3, 0x00);
    if (kind == 2)
        crtc(0x14, 0x40);
    else if (kind == 0) {
        crtc(0x09, 0x4f);
        crtc(0x17, 0xa3);
        crtc(0x0a, 0x20);
    }
    load_pal();
}

static uint32_t
picture_sum(void)
{
    uint32_t h = 2166136261u;

    for (int y = 0; y < 400; y++)
        for (int x = 0; x < 640; x++)
            h = (h ^ pixel(x, y)) * 16777619u;
    return h;
}

static void
test_vga_base(void)
{
    static const char *const names[] = { "text", "planar", "chain 4" };
    static const uint32_t    bases[] = { 0x01, 0x40, 0xfc };

    for (int kind = 0; kind < 3; kind++) {
        const uint32_t win = kind ? 0xa0000 : 0xb8000;
        uint32_t       at0;
        uint32_t       plain;

        fill_vram();
        vga_mode(kind);
        run_frames(2);
        plain = picture_sum();
        /* Where a write goes at base 0. */
        memset(sv->vram, 0, 0x40000);
        seq(2, 0x0f);
        CHECK(wrb(win + 0x124, 0xa7), "%s: no window", names[kind]);
        for (at0 = 0; (at0 < 0x40000) && !sv->vram[at0]; at0++) { }
        CHECK(at0 < 0x40000, "%s: the write at base 0 went nowhere", names[kind]);
        for (unsigned b = 0; b < sizeof(bases) / sizeof(bases[0]); b++) {
            const uint32_t to = bases[b] << 16;

            /* The same memory at the base, something else at 0. */
            fill_vram();
            memmove(&sv->vram[to], sv->vram, 0x40000);
            memset(sv->vram, 0x11, (to < 0x40000) ? to : 0x40000);
            vgacore_invalidate(sv);
            ext(0x28, 0x40 | (bases[b] << 14));
            CHECK(ext_in(0x28) == (0x40 | (bases[b] << 14)), "vgaInit0 reads %08x", ext_in(0x28));
            run_frames(2);
            CHECK(picture_sum() == plain, "%s, VGA base %02x: not the picture of base 0", names[kind], bases[b]);
            sv->vram[to + at0] = 0;
            wrb(win + 0x124, 0xa7);
            CHECK(sv->vram[to + at0] == 0xa7, "%s, VGA base %02x: the write is not at %06x", names[kind], bases[b], to + at0);
            CHECK(rdb(win + 0x124) == 0xa7, "%s, VGA base %02x: reads back %02x", names[kind], bases[b], rdb(win + 0x124));
            /* A write shows at once. */
            {
                const uint32_t before = picture_sum();

                for (int i = 0; i < 64; i++)
                    wrb(win + 0x140 + i, 0x5a ^ i);
                run_frames(1);
                CHECK(picture_sum() != before, "%s, VGA base %02x: a write does not show", names[kind], bases[b]);
            }
        }
        ext(0x28, 0x40);
    }
    fill_vram();
}

static void
test_vga_locks(void)
{
    /* The lock bit, the register (CRTC index, 100h Misc Output, 101h SR01) and the bits it keeps. */
    static const struct {
        int     bit;
        int     reg;
        uint8_t keep;
    } locks[] = {
        { 21, 0x00, 0xff }, { 21, 0x01, 0xff }, { 21, 0x02, 0xff }, { 21, 0x03, 0xff }, { 21, 0x04, 0xff },
        { 21, 0x05, 0xff }, { 21, 0x1a, 0xff }, { 22, 0x06, 0xff }, { 22, 0x07, 0xad }, { 22, 0x09, 0xff },
        { 22, 0x10, 0xff }, { 22, 0x11, 0x0f }, { 22, 0x15, 0xff }, { 22, 0x16, 0xff }, { 22, 0x1b, 0xff },
        { 23, 0x17, 0x04 }, { 24, 0x100, 0x80 }, { 25, 0x100, 0x40 }, { 26, 0x100, 0x0c }, { 27, 0x100, 0x02 },
        { 28, 0x101, 0x01 },
        /* not locked by anything */
        { 0, 0x08, 0 }, { 0, 0x0a, 0 }, { 0, 0x0c, 0 }, { 0, 0x0e, 0 }, { 0, 0x12, 0 }, { 0, 0x13, 0 }, { 0, 0x14, 0 },
        { 0, 0x18, 0 }, { 0, 0x1d, 0 }
    };

    for (unsigned i = 0; i < sizeof(locks) / sizeof(locks[0]); i++)
        for (int bit = 21; bit <= 28; bit++) {
            const int reg = locks[i].reg;
            uint8_t   keep = 0;
            uint8_t   old;
            uint8_t   want;
            uint8_t   got;

            for (unsigned j = 0; j < sizeof(locks) / sizeof(locks[0]); j++)
                if ((locks[j].reg == reg) && (locks[j].bit == bit))
                    keep |= locks[j].keep;
            vga_mode(1);
            crtc(0x11, 0x0c); /* CR00-CR07 open */
            ext(0x2c, 1u << bit);
            if (reg == 0x100) {
                old = in(0x3cc);
                out(0x3c2, old ^ 0xce);
                got  = in(0x3cc);
                want = old ^ (0xce & ~keep);
            } else if (reg == 0x101) {
                out(0x3c4, 1);
                old = in(0x3c5);
                out(0x3c5, old ^ 0x0d);
                got  = in(0x3c5);
                want = old ^ (0x0d & ~keep);
            } else {
                old = crtc_in(reg);
                crtc(reg, (uint8_t) ~old);
                got  = crtc_in(reg);
                want = (uint8_t) (~old & ~keep) | (old & keep);
            }
            CHECK(got == want, "lock bit %d, register %03x: %02x became %02x, expected %02x", bit, reg, old, got, want);
            ext(0x2c, 0);
            out(0x3c2, 0xef);
        }
    vga_mode(1);
}

static void
test_vga_decode(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    vga_mode(1);
    /* Bit 9: nothing at the PC's addresses; the ports at the I/O base stay. */
    banshee_legacy_out(0x3ce, 0x08, m);
    CHECK(banshee_legacy_in(0x3ce, m) == 0x08, "3CE reads %02x", banshee_legacy_in(0x3ce, m));
    CHECK(find(0xa0000) != NULL, "no window at A0000h");
    ext(0x28, 0x240);
    CHECK(find(0xa0000) == NULL, "legacy decode off: the window is still there");
    CHECK(banshee_legacy_in(0x3ce, m) == 0xff, "legacy decode off: 3CE reads %02x", banshee_legacy_in(0x3ce, m));
    banshee_legacy_out(0x3ce, 0x05, m);
    CHECK(banshee_ext_in(IOBASE + 0xce, m) == 0x08, "legacy decode off: a write to 3CE went through");
    banshee_ext_out(IOBASE + 0xce, 0x06, m);
    banshee_ext_out(IOBASE + 0xcf, 0x01, m);
    CHECK(banshee_ext_in(IOBASE + 0xcf, m) == 0x01, "legacy decode off: GR06 through the I/O base reads %02x",
          banshee_ext_in(IOBASE + 0xcf, m));
    CHECK(find(0xa0000) == NULL, "legacy decode off: a GR06 write brought the window back");
    ext(0x28, 0x40);
    CHECK(find(0xa0000) != NULL, "legacy decode on again: no window");
    gdc(6, 0x05);
    /* Bit 0: the VGA is off everywhere. */
    ext(0x28, 0x41);
    CHECK(find(0xa0000) == NULL, "VGA disabled: the window is still there");
    CHECK(banshee_ext_in(IOBASE + 0xcf, m) == 0xff, "VGA disabled: GR06 reads %02x", banshee_ext_in(IOBASE + 0xcf, m));
    banshee_ext_out(IOBASE + 0xcf, 0x0d, m);
    ext(0x28, 0x40);
    CHECK(in(0x3cf) == 0x05, "VGA disabled: a write went through, GR06 reads %02x", in(0x3cf));
    /* Bit 8: 3C3h bit 0 puts the VGA to sleep and wakes it. */
    out(0x3c3, 0);
    CHECK(find(0xa0000) != NULL, "3C3 without vgaInit0 bit 8 took the window away");
    ext(0x28, 0x140);
    out(0x3c3, 0);
    CHECK(find(0xa0000) == NULL, "asleep: the window is still there");
    CHECK(in(0x3cf) == 0xff, "asleep: GR06 reads %02x", in(0x3cf));
    out(0x3cf, 0x0d);
    out(0x3c3, 1);
    CHECK(find(0xa0000) != NULL, "awake: no window");
    CHECK(in(0x3cf) == 0x05, "awake: GR06 reads %02x", in(0x3cf));
    /* Bits 6 and 10: CR1C reads the PCI configuration with both clear. */
    ext(0x28, 0);
    crtc(0x1c, 0x00);
    CHECK(crtc_in(0x1c) == 0x1a, "CR1C, configuration byte 0: %02x", crtc_in(0x1c));
    crtc(0x1c, 0x19);
    CHECK(crtc_in(0x1c) == (IOBASE >> 8), "CR1C, configuration byte 19h: %02x", crtc_in(0x1c));
    ext(0x28, 0x40);
    CHECK(crtc_in(0x1c) == 0x19, "CR1C with the extensions on: %02x", crtc_in(0x1c));
    ext(0x28, 0x400);
    CHECK(crtc_in(0x1c) == 0x19, "CR1C with the read-back off: %02x", crtc_in(0x1c));
    /* Bit 6: CR1A and CR1B count only with the extensions on. */
    ext(0x28, 0x40);
    crtc(0x1a, 0x01);
    crtc(0x1b, 0x01);
    {
        const int ht = c->htotal;
        const int vt = c->vtotal;

        ext(0x28, 0x00);
        CHECK(c->htotal == (ht - 0x100), "extensions off: total %d characters, %d with them", c->htotal, ht);
        CHECK(c->vtotal == (vt - 0x400), "extensions off: total %d lines, %d with them", c->vtotal, vt);
    }
    /* PCI reset: both registers 0, the VGA answers. */
    ext(0x28, 0x301);
    ext(0x2c, 0x1fe00000);
    banshee_reset(m);
    CHECK(!ext_in(0x28) && !ext_in(0x2c), "after a reset vgaInit0 %08x, vgaInit1 %08x", ext_in(0x28), ext_in(0x2c));
    CHECK(find(0xa0000) != NULL, "after a reset: no window");
    ext(0x28, 0x40);
    crtc(0x1a, 0);
    crtc(0x1b, 0);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("VB_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("VB_SHOW"))
        max_shown = atoi(getenv("VB_SHOW"));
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
        test_regs();
        test_banks();
        if (!legacy) {
            test_clock();
            test_depths();
            test_tiled();
            test_half();
            test_2x();
            test_doubling();
            test_crtc_ext();
            test_cursor();
            test_status();
            test_overlay_scaled();
            test_overlay_unscaled();
            test_vga_base();
            test_vga_locks();
            test_vga_decode();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
