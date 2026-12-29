/*
 * Beige: tests of the ATI Mach64 cards (src/video/vid_ati_mach64.c: GX to Rage XL) on the new VGA
 * core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real vid_svga.c,
 * its drawing engine, the ATI68860 DAC and the clock chip. With "legacy" as the first argument the
 * same cards run on the old code and only the checks that hold for both run (the registers, the
 * memory paths). On the core, every card also gets a twin on the old code with the same registers:
 * the accelerator CRTC's width, height, line period and line count are compared with what the old
 * code works out, and the picture with the memory as the Mach64 lays it out: CRTC_OFFSET in qwords,
 * CRTC_PITCH in 8 pixels, PIX_WIDTH 1-6 = 4/8/15/16/24/32 bpp, the GX's format from the ATI68860, from
 * the VT the true colour through the palette; the border from OVR_WID_* and OVR_CLR; the pointer; the
 * palette and CRTC ports.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_ati_mach64.c"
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
static uint16_t isa_lines; /* the ISA interrupt lines raised */
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    (void) level; (void) irq_state;
    isa_lines = set ? (isa_lines | num) : (isa_lines & ~num);
}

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
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? config_memory : (!strcmp(name, "colorkey") ? 1 : 0); }
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }
uint64_t plat_timer_read(void) { return 0; }

/* The ELSA boards' serial EEPROM: nothing here reads it. */

/* The Trio64V+/V2's LPB video input, decoder and TV parts: none attached. */
void *i2c_eeprom_init(void *i2c, uint8_t addr, uint8_t *data, uint32_t size, uint8_t writable) { (void) i2c; (void) addr; (void) data; (void) size; (void) writable; return NULL; }
void i2c_eeprom_close(void *dev_handle) { (void) dev_handle; }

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

/* The drawing engine's FIFO thread: nothing runs it; the test empties the FIFO itself. In
   test_engine_time() it is behind: it gets its work done once the card waits for it. */
static void engine_event(void);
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
void thread_set_event(event_t *e) { (void) e; engine_event(); }

/* What the card reaches outside the display, none of it used here: the All-in-Wonder's capture
   (vid_ati_aiw.c), the bus master's memory, the I2C bus, the EEPROM's file. */
void *ati_aiw_init(mach64_t *mach64, int pro) { (void) mach64; (void) pro; return NULL; }
void ati_aiw_close(void *aiw) { (void) aiw; }
void ati_aiw_reset(void *aiw) { (void) aiw; }
void ati_aiw_cap_written(void *aiw, uint32_t off) { (void) aiw; (void) off; }
void ati_aiw_int_written(void *aiw, uint32_t enables) { (void) aiw; (void) enables; }
uint8_t ati_aiw_cap_readb(void *aiw, uint32_t off, uint8_t val) { (void) aiw; (void) off; return val; }
int ati_aiw_overlay_buf(void *aiw) { (void) aiw; return 0; }
void ati_aiw_patch_bios(mach64_t *mach64) { (void) mach64; }
uint8_t ati_aiw_mpp_read(mach64_t *mach64) { (void) mach64; return 0xff; }
void ati_aiw_mpp_write(mach64_t *mach64, uint8_t val) { (void) mach64; (void) val; }
const uint8_t *agpgart_bus_ptr(uint32_t addr, uint32_t len) { (void) addr; (void) len; return NULL; }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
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
#include "vid_io_count.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, 1); (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, -1); (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "GX-ISA", &mach64gx_isa_device, 2 },
    { "GX-PCI", &mach64gx_pci_device, 4 },
    { "CT", &mach64ct_device, 2 },
    { "VT", &mach64vt_device, 2 },
    { "VT2", &mach64vt2_device, 4 },
    { "VT3", &mach64vt3_onboard_device, 2 },
    { "GT", &mach64gt_device, 4 },
    { "Rage2", &mach64rage2_device, 4 },
    { "AIW", &mach64aiw_device, 4 },
    { "RagePro", &mach64ragepro_pci_device, 4 },
    { "RageXL", &mach64ragexl_pci_device, 8 },
    { "RageLTPro", &mach64ragelt_agp_device, 8 },
};

static const card_t *card;
static int           legacy;
static mach64_t     *m;     /* the card the helpers talk to */
static mach64_t     *main3; /* the card under test */
static mach64_t     *twin;  /* the same board on the old code (core runs only) */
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
use(mach64_t *c)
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
wr(uint32_t a, uint32_t v, int n)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    if (n == 4)
        mp->write_l(a, v, mp->priv);
    else if (n == 2)
        mp->write_w(a, v, mp->priv);
    else
        mp->write_b(a, v, mp->priv);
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

static void     out(uint16_t p, uint8_t v) { mach64_out(p, v, m); }
static uint8_t  in(uint16_t p) { return mach64_in(p, m); }
static void     crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void     gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void     seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void     attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
/* An ATI extended register: index bits 7:6 match the ATI register port's (ATI_REG 81CEh: 2). */
static void     ati(int i, int v) { out(0x1ce, 0x80 | i); out(0x1cf, v); }
/* Block 0 of the registers, as the memory-mapped window has them (MM offset = 400h + reg). */
static void     reg(int off, uint32_t v) { mach64_ext_writel(0x400 | off, v, m); }
static void     regb(int off, uint8_t v) { mach64_ext_writeb(0x400 | off, v, m); }
static uint32_t reg_in(int off) { return mach64_ext_readl(0x400 | off, m); }
static void     engine_run(void) { mach64_wait_fifo_idle(m); }

/* The DAC's index register 0Bh (the GX's ATI68860: RS3-RS0 = 1011, RS3 and RS2 in DAC_CNTL 1:0). */
static void
dac_mode(int v)
{
    const uint32_t d = m->dac_cntl;

    reg(0xc4, (d & ~3u) | 2);
    regb(0xc3, v);
    reg(0xc4, d);
}

/* The palette through DAC_REGS (the VGA's 3C8h and 3C9h are not decoded under the accelerator
   CRTC unless DAC_CNTL bit 13 says so). Kind 0: a scrambled one; kind 1: the identity
   (8-bit DAC), for the true colour that goes through it. */
static uint8_t pal_rgb[256][3];

static void
load_pal(int kind)
{
    reg(0xc4, m->dac_cntl & ~3u);
    regb(0xc2, 0xff);
    regb(0xc0, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : (i & 63);
        pal_rgb[i][1] = kind ? i : ((i >> 2) & 63);
        pal_rgb[i][2] = kind ? i : ((i * 5) & 63);
        for (int k = 0; k < 3; k++)
            regb(0xc1, pal_rgb[i][k]);
    }
}

static uint32_t
pal(int i)
{
    if (sv->ramdac_type == RAMDAC_8BIT)
        return makecol32(pal_rgb[i][0], pal_rgb[i][1], pal_rgb[i][2]) & 0xffffff;
    return makecol32(t6[pal_rgb[i][0] & 63], t6[pal_rgb[i][1] & 63], t6[pal_rgb[i][2] & 63]) & 0xffffff;
}

/* DAC_CNTL bit 8: the 8-bit DAC. */
static void
dac8(int on)
{
    reg(0xc4, (m->dac_cntl & ~0x100u) | (on ? 0x100 : 0));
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
    dac8(0);
    load_pal(0);
    reg(0xd0, m->gen_test_cntl | 0x100); /* GEN_GUI_EN: the engine on */
}

static mach64_t *
make_card(const card_t *d, int old)
{
    mach64_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    if (d->dev->flags & (DEVICE_PCI | DEVICE_AGP))
        mach64_pci_write(0, 0x04, 1, 3, c);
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

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

static int
is_vt(void)
{
    return m->type >= MACH64_VT;
}

/* ---- the accelerator CRTC ------------------------------------------- */

/* A 640x480 picture: 100 characters a line, 525 lines, CRTC_OFFSET off (qwords), CRTC_PITCH
   pitch (8 pixels), PIX_WIDTH pw; gen: further CRTC_GEN_CNTL bits. */
static void
set_crtc(int pw, uint32_t off, int pitch, uint32_t gen)
{
    reg(0x00, 99 | (79 << 16));                         /* CRTC_H_TOTAL_DISP */
    reg(0x04, 83 | (8 << 16));                          /* CRTC_H_SYNC_STRT_WID */
    reg(0x08, 524 | (479 << 16));                       /* CRTC_V_TOTAL_DISP */
    reg(0x0c, 490 | (2 << 16));                         /* CRTC_V_SYNC_STRT_WID */
    reg(0x14, off | ((uint32_t) pitch << 22));          /* CRTC_OFF_PITCH */
    reg(0x44, 0);                                       /* OVR_WID_LEFT_RIGHT */
    reg(0x48, 0);                                       /* OVR_WID_TOP_BOTTOM */
    reg(0x1c, (3u << 24) | ((uint32_t) pw << 8) | gen); /* CRTC_GEN_CNTL: CRTC_EXT_DISP_EN, CRTC_EN */
}

static void
compare_old(const char *what)
{
    vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    /* Interlaced, the core's picture is the frame (both fields), the old code's a field. */
    CHECK(c->act_h == (o->dispend << (c->ext.ilace ? 1 : 0)), "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    if (main3->crtc_gen_cntl & 0x20) {
        /* CRTC_PIX_BY_2_EN: a character of 8 pixels in 4 clocks, at the old code's
           clock; the old code's own line is longer (old-core bugs). */
        const double book = (double) o->htotal * 4.0 * o->clock;

        CHECK(fabs(newline - book) <= (book * 0.002 + 2.0), "%s: line period %.0f, expected %.0f", what, newline, book);
        if (fabs(newline - oldline) > (oldline * 0.002 + 2.0))
            printf("note %s %s: the old code's line period is %.3f of the expected\n", card->name, what, oldline / book);
    } else
        CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline,
              oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("M64_DBG"))
        printf("  [%s] old htotal %d hdisp_time %d cw %d mult %f clock %f; new htotal %d dots %d div %d clk %f\n", what, o->htotal, o->hdisp_time,
               o->char_width, o->multiplier, o->clock, c->htotal, c->dots, c->dot_div, c->dot_clock);
}

/* The expected pixel of the frame buffer: bpp bits at a, rgb the GX's 32-bit order. */
static uint32_t
want(int bpp, uint32_t a, int x, int rgb, int lo_first)
{
    const uint8_t *v  = sv->vram;
    const uint32_t mk = sv->vram_mask;
    const uint8_t  b0 = v[a & mk];
    const uint8_t  b1 = v[(a + 1) & mk];
    const uint8_t  b2 = v[(a + 2) & mk];
    const uint8_t  b3 = v[(a + 3) & mk];
    const uint32_t w  = b0 | (b1 << 8);

    switch (bpp) {
        case 4: {
            const int hi = lo_first ? (x & 1) : !(x & 1);

            return pal(hi ? (b0 >> 4) : (b0 & 15));
        }
        case 8:
            return pal(b0);
        case 15:
            if (is_vt())
                return makecol32(((w >> 10) & 31) << 3, ((w >> 5) & 31) << 3, (w & 31) << 3) & 0xffffff;
            return t15[w & 0x7fff] & 0xffffff;
        case 16:
            if (is_vt())
                return makecol32(((w >> 11) & 31) << 3, ((w >> 5) & 63) << 2, (w & 31) << 3) & 0xffffff;
            return t16[w] & 0xffffff;
        default:
            if (rgb == 1)
                return makecol32(b0, b1, b2) & 0xffffff;
            if (rgb == 3)
                return makecol32(b3, b2, b1) & 0xffffff;
            return makecol32(b2, b1, b0) & 0xffffff;
    }
}

static int
picture(int bpp, uint32_t start, uint32_t pitch, int w, int h, int rgb, int lo_first, const char *what)
{
    const int bits = (bpp == 15) ? 16 : bpp;
    int       bad  = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t a = start + (uint32_t) y * pitch + (uint32_t) ((x * bits) >> 3);
            const uint32_t e = want(bpp, a, x, rgb, lo_first);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
    return !bad;
}

static const struct {
    int pw;    /* CRTC_PIX_WIDTH */
    int bpp;
    int gxdac; /* the GX's ATI68860 mode */
    int rgb;
} fmts[] = {
    { 1, 4, 0x82, 0 },
    { 2, 8, 0x83, 0 },
    { 3, 15, 0xa0, 0 },
    { 4, 16, 0xa1, 0 },
    { 5, 24, 0xc0, 0 },
    { 6, 32, 0xe2, 0 },
    { 6, 32, 0xe3, 1 },
    { 6, 32, 0xf2, 3 },
};

/* Every pixel width: the raster against the old code, the picture against the memory. */
static void
test_formats(void)
{
    char what[64];

    for (unsigned f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
        const int bits  = (fmts[f].bpp == 15) ? 16 : fmts[f].bpp;
        const int pitch = 96; /* 768 pixels a line */

        if ((m->type != MACH64_GX) && fmts[f].rgb)
            continue;
        snprintf(what, sizeof(what), "%d bpp%s", fmts[f].bpp, fmts[f].rgb ? " (order)" : "");
        BOTH(dac8(fmts[f].bpp > 8));
        BOTH(load_pal(fmts[f].bpp > 8));
        if (m->type == MACH64_GX)
            BOTH(dac_mode(fmts[f].gxdac));
        BOTH(set_crtc(fmts[f].pw, 0x100, pitch, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        compare_old(what);
        picture(fmts[f].bpp, 0x800, (uint32_t) pitch * bits, 640, 480, fmts[f].rgb, 0, what);
    }
    BOTH(dac8(0));
    BOTH(load_pal(0));
    if (m->type == MACH64_GX)
        BOTH(dac_mode(0x83));
    /* CRTC_BYTE_PIX_ORDER (bit 11): at 4 bpp the low nibble first. */
    BOTH(set_crtc(1, 0, 80, 1u << 11));
    run_frames(2);
    picture(4, 0, 80 * 4, 640, 480, 0, 1, "4 bpp low nibble first");
}

/* CRTC_OFFSET and CRTC_PITCH: a picture anywhere in memory, a line longer than the display. */
static void
test_offset(void)
{
    BOTH(set_crtc(2, 0x12345, 128, 0));
    run_frames(2);
    compare_old("offset");
    picture(8, 0x12345 << 3, 1024, 640, 480, 0, 0, "offset 12345h, pitch 1024");
    /* Taken at the frame's start: a change in the middle of a frame shows in the next one. */
    run_lines(100);
    reg(0x14, 0x200 | (128u << 22));
    run_lines(10);
    picture(8, 0x12345 << 3, 1024, 640, 100, 0, 0, "offset changed in the frame (the frame keeps the old one)");
    run_frames(2);
    picture(8, 0x200 << 3, 1024, 640, 480, 0, 0, "offset changed, next frame");
}

/* Interlace (bit 1: the vertical counts are the frame's), double scan (bit 0), two pixels a clock
   (bit 5): the raster against the old code. */
static void
test_scan(void)
{
    static const struct {
        uint32_t    gen;
        const char *what;
    } t[] = {
        { 0x02, "interlaced" },
        { 0x01, "double scan" },
        { 0x20, "two pixels a clock" },
    };

    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        BOTH(set_crtc(2, 0, 80, t[i].gen));
        run_frames(3);
        compare_old(t[i].what);
    }
    BOTH(set_crtc(2, 0, 80, 0x01));
    run_frames(2);
    {
        int bad = 0;

        for (int y = 0; y < 480; y++)
            for (int x = 0; x < 640; x += 7)
                if ((pixel(x, y) != pal(sv->vram[(y >> 1) * 640 + x])) && !bad++)
                    CHECK(0, "double scan at %d,%d: %06x not %06x", x, y, pixel(x, y), pal(sv->vram[(y >> 1) * 640 + x]));
    }
    BOTH(set_crtc(2, 0, 80, 0x02));
    run_frames(4);
    {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;

        CHECK(c->vtotal == 262, "interlaced: a field of %d lines, not 262", c->vtotal);
        CHECK(c->ext.ilace, "interlaced: not interlaced");
    }
}

/* The border: OVR_WID_LEFT_RIGHT and OVR_WID_TOP_BOTTOM in characters and lines, OVR_CLR's true
   colour from the CT, the palette's at 8 bpp on the GX. DISPLAY_DIS blanks all. */
static void
test_border(void)
{
    uint32_t bc;

    BOTH(set_crtc(2, 0, 80, 0));
    BOTH(reg(0x40, 0x11223344));    /* OVR_CLR */
    BOTH(reg(0x44, 2 | (3 << 16))); /* 2 characters left, 3 right */
    BOTH(reg(0x48, 5 | (6 << 16))); /* 5 lines top, 6 bottom */
    memset(bmp.dat, 0, 2048 * 2048 * 4); /* what is not output stays black */
    run_frames(2);
    bc = (m->type == MACH64_GX) ? pal(0x44) : 0x112233;
    CHECK(pixel(-1, 10) == bc, "left border %06x, not %06x", pixel(-1, 10), bc);
    CHECK(pixel(-16, 10) == bc, "left border's first dot %06x, not %06x", pixel(-16, 10), bc);
    CHECK(pixel(-17, 10) == 0, "before the left border %06x, not black", pixel(-17, 10));
    CHECK(pixel(640, 10) == bc, "right border %06x, not %06x", pixel(640, 10), bc);
    CHECK(pixel(640 + 23, 10) == bc, "right border's last dot %06x, not %06x", pixel(640 + 23, 10), bc);
    CHECK(pixel(640 + 24, 10) == 0, "after the right border %06x, not black", pixel(640 + 24, 10));
    CHECK(pixel(10, -1) == bc, "top border %06x, not %06x", pixel(10, -1), bc);
    CHECK(pixel(10, -5) == bc, "top border's first line %06x, not %06x", pixel(10, -5), bc);
    CHECK(pixel(10, -6) == 0, "above the top border %06x, not black", pixel(10, -6));
    CHECK(pixel(10, 480) == bc, "bottom border %06x, not %06x", pixel(10, 480), bc);
    CHECK(pixel(10, 485) == bc, "bottom border's last line %06x, not %06x", pixel(10, 485), bc);
    CHECK(pixel(10, 486) == 0, "below the bottom border %06x, not black", pixel(10, 486));
    CHECK(pixel(10, 10) == pal(sv->vram[10 * 640 + 10]), "the display under a border: %06x", pixel(10, 10));
    if (MACH64_LT_REGS(m)) {
        /* The LT Pro's and XL's wider fields: 5:0 and 8:0. */
        BOTH(reg(0x00, 199 | (79 << 16)));
        BOTH(reg(0x04, 85 | (8 << 16)));
        BOTH(reg(0x08, 799 | (479 << 16)));
        BOTH(reg(0x0c, 790 | (2 << 16)));
        BOTH(reg(0x44, 0x21));
        BOTH(reg(0x48, 0x101 << 16));
        memset(bmp.dat, 0, 2048 * 2048 * 4);
        run_frames(2);
        CHECK(pixel(-33 * 8, 10) == bc, "LT: 33 characters of left border: %06x", pixel(-33 * 8, 10));
        CHECK(pixel(-33 * 8 - 1, 10) == 0, "LT: before 33 characters of left border: %06x", pixel(-33 * 8 - 1, 10));
        CHECK(pixel(10, 480 + 256) == bc, "LT: 257 lines of bottom border: %06x", pixel(10, 480 + 256));
        CHECK(pixel(10, 480 + 257) == 0, "LT: after 257 lines of bottom border: %06x", pixel(10, 480 + 257));
    } else {
        BOTH(reg(0x44, 0x12));
        memset(bmp.dat, 0, 2048 * 2048 * 4);
        run_frames(2);
        CHECK(pixel(-2 * 8, 10) == bc, "4-bit left width: %06x", pixel(-2 * 8, 10));
        CHECK(pixel(-2 * 8 - 1, 10) == 0, "4-bit left width (bit 4 is not the width): %06x", pixel(-2 * 8 - 1, 10));
    }
    /* The VGA's screen off (SR01 bit 5) does not reach the accelerator CRTC's picture. */
    BOTH(set_crtc(2, 0, 80, 0));
    run_frames(2);
    {
        const uint32_t on = pixel(100, 100);

        BOTH(seq(1, 0x21));
        memset(bmp.dat, 0, 2048 * 2048 * 4);
        m->svga.fullchange = 3;
        run_frames(3);
        CHECK(on && (pixel(100, 100) == on), "SR01 screen off under the accelerator CRTC: %06x, not %06x", pixel(100, 100), on);
        BOTH(seq(1, 0x01));
    }
    /* CRTC_DISPLAY_DIS (bit 6). */
    BOTH(set_crtc(2, 0, 80, 0x40));
    BOTH(reg(0x44, 2 | (3 << 16)));
    run_frames(2);
    {
        int lit = 0;

        for (int y = 0; y < 480; y += 3)
            for (int x = -16; x < 664; x += 5)
                if ((pixel(x, y) != 0) && !lit++ && getenv("M64_DBG"))
                    printf("  DISPLAY_DIS: %d,%d is %06x\n", x, y, pixel(x, y));
        CHECK(!lit, "DISPLAY_DIS: %d dots lit", lit);
    }
    BOTH(reg(0x44, 0));
    BOTH(reg(0x48, 0));
}

/* The pointer: 64x64 at 2 bits a pixel at CUR_OFFSET (qwords), 00 colour 0, 01 colour 1, 10 the
   screen, 11 its complement; CUR_HORZ_OFF skips dots, CUR_VERT_OFF lines from the end.
   From the CT, CUR_CLR0/1; the GX's from the ATI68860. GEN_TEST_CNTL bit 7 shows it. */
static void
test_cursor(void)
{
    const uint32_t base = 0x100000;
    uint32_t       c0   = 0x102030;
    uint32_t       c1   = 0xa0b0c0;

    BOTH(set_crtc(2, 0, 80, 0));
    for (int r = 0; r < 64; r++)
        for (int b = 0; b < 16; b++) {
            /* Every row: dots 0-15 colour 0, 16-31 colour 1, 32-47 the screen, 48-63 the complement. */
            static const uint8_t q[4] = { 0x00, 0x55, 0xaa, 0xff };

            main3->svga.vram[base + r * 16 + b] = q[b >> 2];
            if (twin)
                twin->svga.vram[base + r * 16 + b] = q[b >> 2];
        }
    if (m->type == MACH64_GX) {
        /* The ATI68860's pointer colours: its index register (RS 0100) and data (RS 0101). */
        static const uint8_t cc[6] = { 0x04, 0x08, 0x0c, 0x28, 0x2c, 0x30 };

        BOTH(reg(0xc4, (m->dac_cntl & ~3u) | 1));
        BOTH(regb(0xc0, 0));
        for (int i = 0; i < 6; i++)
            BOTH(regb(0xc1, cc[i]));
        BOTH(reg(0xc4, m->dac_cntl & ~3u));
        c0 = ati68860_hwcursor_colour(sv->ramdac, 0) & 0xffffff;
        c1 = ati68860_hwcursor_colour(sv->ramdac, 1) & 0xffffff;
        CHECK(c0 == 0x102030, "ATI68860 pointer colour 0: %06x", c0);
        CHECK(c1 == 0xa0b0c0, "ATI68860 pointer colour 1: %06x", c1);
    } else {
        BOTH(reg(0x60, 0x10203000));
        BOTH(reg(0x64, 0xa0b0c000));
    }
    BOTH(reg(0x68, base >> 3));
    BOTH(reg(0x6c, 100 | (50 << 16)));
    BOTH(reg(0x70, 0));
    BOTH(reg(0xd0, m->gen_test_cntl | 0x80));
    run_frames(2);
    CHECK(pixel(100, 50) == c0, "pointer colour 0: %06x, not %06x", pixel(100, 50), c0);
    CHECK(pixel(116, 50) == c1, "pointer colour 1: %06x, not %06x", pixel(116, 50), c1);
    CHECK(pixel(132, 50) == pal(sv->vram[50 * 640 + 132]), "pointer: the screen at 132,50: %06x", pixel(132, 50));
    CHECK(pixel(148, 50) == (pal(sv->vram[50 * 640 + 148]) ^ 0xffffff), "pointer: the complement at 148,50: %06x", pixel(148, 50));
    CHECK(pixel(163, 113) == (pal(sv->vram[113 * 640 + 163]) ^ 0xffffff), "pointer: its last dot: %06x", pixel(163, 113));
    CHECK(pixel(164, 50) == pal(sv->vram[50 * 640 + 164]), "pointer: past its right end: %06x", pixel(164, 50));
    CHECK(pixel(100, 114) == pal(sv->vram[114 * 640 + 100]), "pointer: below it: %06x", pixel(100, 114));
    CHECK(pixel(99, 50) == pal(sv->vram[50 * 640 + 99]), "pointer: left of it: %06x", pixel(99, 50));
    /* CUR_HORZ_OFF 16: the colour 1 dots first; CUR_VERT_OFF 10: 54 rows. */
    BOTH(reg(0x70, 16 | (10 << 16)));
    run_frames(2);
    CHECK(pixel(100, 50) == c1, "HORZ_OFF 16: %06x, not colour 1", pixel(100, 50));
    CHECK(pixel(147, 50) == (pal(sv->vram[50 * 640 + 147]) ^ 0xffffff), "HORZ_OFF 16: the complement at 147: %06x", pixel(147, 50));
    CHECK(pixel(148, 50) == pal(sv->vram[50 * 640 + 148]), "HORZ_OFF 16: ends at 147: %06x", pixel(148, 50));
    CHECK(pixel(99, 50) == pal(sv->vram[50 * 640 + 99]), "HORZ_OFF 16: the skipped dots are not drawn left of it: %06x", pixel(99, 50));
    CHECK(pixel(105, 103) == c1, "VERT_OFF 10: row 53: %06x", pixel(105, 103));
    CHECK(pixel(105, 104) == pal(sv->vram[104 * 640 + 105]), "VERT_OFF 10: no row 54: %06x", pixel(105, 104));
    BOTH(reg(0x70, 0));
    BOTH(reg(0xd0, m->gen_test_cntl & ~0x80u));
    run_frames(2);
    CHECK(pixel(100, 50) == pal(sv->vram[50 * 640 + 100]), "pointer off: %06x", pixel(100, 50));
}

/* Writes the picture must show at the next frame: the linear aperture, the VGA window under the
   accelerator CRTC (packed), the drawing engine. */
static void
test_writes(void)
{
    BOTH(set_crtc(2, 0, 80, 0));
    run_frames(2);
    mach64_write_linear(5 * 640 + 7, 0x33, sv);
    mach64_writew_linear(6 * 640 + 8, 0x4455, sv);
    mach64_writel_linear(400 * 640 + 600, 0x66778899, sv);
    run_frames(1);
    CHECK(pixel(7, 5) == pal(0x33), "linear byte: %06x", pixel(7, 5));
    CHECK(pixel(9, 6) == pal(0x44), "linear word: %06x", pixel(9, 6));
    CHECK(pixel(603, 400) == pal(0x66), "linear dword: %06x", pixel(603, 400));
    /* The VGA window at A0000h: packed, a byte a pixel, paged by ATI32. */
    ati(0x32, 0);
    CHECK(wr(0xa0000 + 7 * 640 + 9, 0x21, 1), "a VGA window at A0000h");
    wr(0xa0000 + 8 * 640 + 10, 0x2223, 2);
    run_frames(1);
    CHECK(sv->vram[7 * 640 + 9] == 0x21, "VGA window: %02x in memory, not 21h", sv->vram[7 * 640 + 9]);
    CHECK(pixel(9, 7) == pal(0x21), "VGA window byte: %06x", pixel(9, 7));
    CHECK(pixel(11, 8) == pal(0x22), "VGA window word: %06x", pixel(11, 8));
    CHECK(rd(0xa0000 + 7 * 640 + 9, 1) == 0x21, "VGA window read: %02x", rd(0xa0000 + 7 * 640 + 9, 1));
    /* 64K page 3 at A0000h (ATI32 bits 4:1). */
    ati(0x32, 3 << 1);
    wr(0xa0000 + 5, 0x5a, 1);
    run_frames(1);
    CHECK(sv->vram[3 * 0x10000 + 5] == 0x5a, "VGA window page 3: %02x in memory", sv->vram[3 * 0x10000 + 5]);
    CHECK(pixel((3 * 0x10000 + 5) % 640, (3 * 0x10000 + 5) / 640) == pal(0x5a), "VGA window page 3 on the screen");
    CHECK(rd(0xa0000 + 5, 1) == 0x5a, "VGA window page 3 read: %02x", rd(0xa0000 + 5, 1));
    ati(0x32, 0);
    /* The drawing engine: a solid rectangle in DP_FRGD_CLR. */
    reg(0x100, 80u << 22);           /* DST_OFF_PITCH: 640 pixels */
    reg(0x130, 3);                   /* DST_CNTL: left to right, top to bottom */
    reg(0x2c8, 0xffffffff);          /* DP_WRITE_MASK */
    reg(0x2d0, 0x00020202);          /* DP_PIX_WIDTH: 8 bpp */
    reg(0x2d8, 0x00000100);          /* DP_SRC: DP_FRGD_CLR */
    reg(0x2d4, 0x00070003);          /* DP_MIX: S */
    reg(0x2a8, 639u << 16);          /* SC_LEFT_RIGHT */
    reg(0x2b4, 479u << 16);          /* SC_TOP_BOTTOM */
    reg(0x308, 0);                   /* CLR_CMP_CNTL */
    reg(0x2c4, 0x77);                /* DP_FRGD_CLR */
    reg(0x10c, (200u << 16) | 300);  /* DST_Y_X: x 200, y 300 */
    reg(0x118, (40u << 16) | 20);    /* DST_HEIGHT_WIDTH: 40 wide, 20 high */
    engine_run();
    run_frames(1);
    CHECK(sv->vram[300 * 640 + 200] == 0x77, "engine fill: %02x in memory", sv->vram[300 * 640 + 200]);
    CHECK(pixel(200, 300) == pal(0x77), "engine fill: %06x on the screen", pixel(200, 300));
    CHECK(pixel(239, 319) == pal(0x77), "engine fill: its last dot %06x", pixel(239, 319));
    CHECK(pixel(240, 319) == pal(sv->vram[319 * 640 + 240]), "engine fill: past it");
}

/* CONFIG_CNTL: in block 0 from the CT; the GX has it at I/O 6AECh only. */
static void
cfg_cntl(uint32_t v)
{
    if (m->type == MACH64_GX) {
        for (int i = 0; i < 4; i++)
            mach64_ext_outb(0x6aec + i, (v >> (i * 8)) & 0xff, m);
    } else
        reg(0xdc, v);
}

/* The core redraws only lines whose memory was written: every way into memory marks what it
   writes, each write alone in its frame, past the 64 KB the core's buckets never straddle
   (lines of 1024 pixels: line 64 starts at 64 KB). */
static void
test_marks(void)
{
    const uint32_t f = 2 * 65536 - 2;

    set_crtc(2, 0, 128, 0);
    run_frames(2);
    mach64_write_linear(10 * 1024 + 5, sv->vram[10 * 1024 + 5] ^ 0x5a, sv);
    run_frames(1);
    CHECK(pixel(5, 10) == pal(sv->vram[10 * 1024 + 5]), "a linear byte alone in its frame: %06x", pixel(5, 10));
    /* A word over 64 KB: its second byte is the first of line 64. */
    mach64_writew_linear(65535, 0xa1a2 ^ (sv->vram[65536] << 8), sv);
    run_frames(1);
    CHECK(pixel(0, 64) == pal(sv->vram[65536]), "a linear word over 64 KB: %06x, not %06x", pixel(0, 64), pal(sv->vram[65536]));
    /* A dword over 128 KB: its last two bytes start line 128. */
    mach64_writel_linear(f, 0xb1b2b3b4 ^ ((uint32_t) sv->vram[f + 2] << 16), sv);
    run_frames(1);
    CHECK(pixel(0, 128) == pal(sv->vram[f + 2]), "a linear dword over 128 KB: %06x, not %06x", pixel(0, 128), pal(sv->vram[f + 2]));
    /* The drawing engine: set up, a frame, then the fill alone. */
    reg(0x100, 128u << 22);          /* DST_OFF_PITCH: 1024 pixels */
    reg(0x130, 3);                   /* DST_CNTL: left to right, top to bottom */
    reg(0x2c8, 0xffffffff);          /* DP_WRITE_MASK */
    reg(0x2d0, 0x00020202);          /* DP_PIX_WIDTH: 8 bpp */
    reg(0x2d8, 0x00000100);          /* DP_SRC: DP_FRGD_CLR */
    reg(0x2d4, 0x00070003);          /* DP_MIX: S */
    reg(0x2a8, 1023u << 16);         /* SC_LEFT_RIGHT */
    reg(0x2b4, 479u << 16);          /* SC_TOP_BOTTOM */
    reg(0x308, 0);                   /* CLR_CMP_CNTL */
    reg(0x2c4, sv->vram[200 * 1024 + 100] ^ 0x3c); /* DP_FRGD_CLR */
    reg(0x10c, (100u << 16) | 200);  /* DST_Y_X: x 100, y 200 */
    engine_run();
    run_frames(2);
    reg(0x118, (8u << 16) | 4);      /* DST_HEIGHT_WIDTH: 8 wide, 4 high */
    engine_run();
    run_frames(1);
    CHECK(pixel(100, 200) == pal(sv->vram[200 * 1024 + 100]), "an engine fill alone in its frame: %06x, not %06x", pixel(100, 200),
          pal(sv->vram[200 * 1024 + 100]));
    /* The small apertures (CFG_MEM_VGA_AP_EN, CONFIG_CNTL bit 2): A0000h-A7FFFh paged by
       MEM_VGA_WP_SEL in 32K pages, as the LT Pro's BIOS draws its VESA modes. */
    {
        const uint32_t cfg = m->config_cntl;
        const uint32_t a   = 3 * 0x8000 + 2 * 1024 + 9; /* page 3: line 98 of 1024 */

        cfg_cntl(cfg | 4);
        reg(0xb4, 3 | (4u << 16));       /* MEM_VGA_WP_SEL: page 3 at A0000h, 4 at A8000h */
        reg(0xb8, 3 | (4u << 16));       /* MEM_VGA_RP_SEL */
        run_frames(2);
        CHECK(wr(0xa0000 + 2 * 1024 + 9, sv->vram[a] ^ 0x66, 1), "a small aperture at A0000h");
        CHECK(rd(0xa0000 + 2 * 1024 + 9, 1) == sv->vram[a], "small aperture: page 3 read back %02x, memory %02x", rd(0xa0000 + 2 * 1024 + 9, 1), sv->vram[a]);
        run_frames(1);
        CHECK(pixel(9 + 2 * 1024 % 1024, a / 1024) == pal(sv->vram[a]), "small aperture write alone in its frame: %06x, not %06x", pixel(9, a / 1024), pal(sv->vram[a]));
        /* A page past the memory fitted holds nothing: the BIOSes size the memory by it. */
        if (sv->vram_max < (8 << 20)) {
            const uint8_t was = sv->vram[0x123];

            reg(0xb4, sv->vram_max >> 15);
            reg(0xb8, sv->vram_max >> 15);
            BOTH(wr(0xa0123, was ^ 0x5a, 1));
            CHECK(sv->vram[0x123] == was, "a write past the memory reached offset 123h");
            CHECK(rd(0xa0123, 1) == 0xff, "past the memory: read %02x", rd(0xa0123, 1));
        }
        cfg_cntl(cfg);
    }
    /* The accelerator CRTC is outside the VGA's attribute path: with the palette address source
       (AR index bit 5) clear, as the LT Pro's BIOS leaves it after a VESA mode set, the picture
       still shows. */
    (void) in(0x3da);
    out(0x3c0, 0x00);
    run_frames(1);
    CHECK(pixel(5, 10) == pal(sv->vram[10 * 1024 + 5]), "AR index bit 5 clear under the accelerator CRTC: %06x, not %06x", pixel(5, 10),
          pal(sv->vram[10 * 1024 + 5]));
    (void) in(0x3da);
    out(0x3c0, 0x20);
    set_crtc(2, 0, 80, 0);
}

/* The vertical counter and the blanking status (CRTC_VLINE_CRNT_VLINE, CRTC_INT_CNTL bit 0). */
static void
test_counter(void)
{
    BOTH(set_crtc(2, 0, 80, 0));
    run_frames(1);
    run_lines(100);
    {
        const uint32_t v = (reg_in(0x10) >> 16) & 0x7ff;

        CHECK(abs((int) v - 100) <= 1, "CRTC_CRNT_VLINE %u on line 100", v);
        CHECK(!(reg_in(0x18) & 1), "CRTC_VBLANK during the display");
    }
    run_lines(390);
    CHECK((reg_in(0x18) & 1), "CRTC_VBLANK in the blanking");
}

static int
find_byte(uint8_t b, int *x, int *y)
{
    for (int yy = 0; yy < 480; yy++)
        for (int xx = 0; xx < 640; xx++)
            if (sv->vram[yy * 640 + xx] == b) {
                *x = xx;
                *y = yy;
                return 1;
            }
    return 0;
}

/* A palette change between two frames reaches the screen: the write goes through the core's own
   port (vgacore_pal_out), which redraws what it changes; the old svga_out would leave the core
   showing the frame it already has. Every entry goes white, through the VGA's 3C9h or DAC_REGS. */
static void
pal_change_check(int via_vga, const char *what)
{
    const int v = (sv->ramdac_type == RAMDAC_8BIT) ? 0xff : 0x3f;

    run_frames(1);
    if (via_vga) {
        out(0x3c6, 0xff);
        out(0x3c8, 0);
        for (int i = 0; i < 768; i++)
            out(0x3c9, v);
    } else {
        reg(0xc4, m->dac_cntl & ~3u);
        regb(0xc2, 0xff);
        regb(0xc0, 0);
        for (int i = 0; i < 768; i++)
            regb(0xc1, v);
    }
    run_frames(1);
    CHECK(pixel(10, 10) == 0xffffff, "%s: a palette change between frames shows %06x, not white", what, pixel(10, 10));
    load_pal(0);
    run_frames(1);
}

/* The palette and CRTC ports: 3C8h/3C9h reach the core's palette (the BIOS's first writes), and
   with Misc Output bit 0 clear the CRTC answers at 3B4h/3B5h. */
static void
test_ports(void)
{
    int x;
    int y;

    /* On the VGA CRTC the ports reach the DAC; under the accelerator CRTC (bit 24) they do not. */
    BOTH(reg(0x1c, 0));
    out(0x3c8, 0x12);
    out(0x3c9, 0x3f);
    out(0x3c9, 0x00);
    out(0x3c9, 0x21);
    BOTH(set_crtc(2, 0, 80, 0));
    out(0x3c8, 0x13);
    out(0x3c9, 0x3f);
    out(0x3c9, 0x3f);
    out(0x3c9, 0x3f);
    run_frames(1);
    if (find_byte(0x13, &x, &y))
        CHECK(pixel(x, y) == pal(0x13), "3C9h under the accelerator CRTC: %06x, not the palette's %06x", pixel(x, y), pal(0x13));
    if (find_byte(0x12, &x, &y))
        CHECK(pixel(x, y) == (makecol32(0xff, 0, t6[0x21]) & 0xffffff), "palette entry 12h through 3C9h: %06x", pixel(x, y));
    else
        CHECK(0, "no 12h byte on the screen");
    regb(0xc0, 0x12);
    for (int k = 0; k < 3; k++)
        regb(0xc1, pal_rgb[0x12][k]);
    pal_change_check(0, "DAC_REGS under the accelerator CRTC");
    /* Mono: the CRTC at 3B4h/3B5h. */
    out(0x3c2, 0x22);
    out(0x3b4, 0x13);
    out(0x3b5, 0x5a);
    CHECK(sv->crtc[0x13] == 0x5a, "CR13 through 3B5h with Misc Output bit 0 clear: %02x", sv->crtc[0x13]);
    out(0x3b4, 0x13);
    CHECK(in(0x3b5) == 0x5a, "CR13 read through 3B5h: %02x", in(0x3b5));
    out(0x3d4, 0x13);
    out(0x3d5, 0x11);
    CHECK(sv->crtc[0x13] == 0x5a, "CR13 through 3D5h in mono: %02x (must not take it)", sv->crtc[0x13]);
    out(0x3c2, 0x23);
    out(0x3d4, 0x13);
    out(0x3d5, 0x28);
    CHECK(sv->crtc[0x13] == 0x28, "CR13 through 3D5h in colour: %02x", sv->crtc[0x13]);
    /* The 8-bit DAC from DAC_CNTL: the core's palette follows at once, a change alone in its frame
       (the lines it shows are drawn again). */
    run_frames(2);
    dac8(1);
    run_frames(1);
    if (find_byte(0x31, &x, &y))
        CHECK(pixel(x, y) == (makecol32(pal_rgb[0x31][0], pal_rgb[0x31][1], pal_rgb[0x31][2]) & 0xffffff), "8-bit DAC from DAC_CNTL: %06x",
              pixel(x, y));
    dac8(0);
}

/* The VGA side: a 640x480 16-colour graphics mode, then ATI30 bit 5's 256 colours and the start
   address's bit 16 (ATI30 bit 6, GX). */
static void
set_vga480(void)
{
    reg(0x1c, 0);
    out(0x3c2, 0xe3);
    crtc(0x11, 0);
    crtc(0x00, 0x5f);
    crtc(0x01, 0x4f);
    crtc(0x02, 0x50);
    crtc(0x03, 0x82);
    crtc(0x04, 0x54);
    crtc(0x05, 0x80);
    crtc(0x06, 0x0b);
    crtc(0x07, 0x3e);
    crtc(0x09, 0x40);
    crtc(0x10, 0xea);
    crtc(0x11, 0x8c);
    crtc(0x12, 0xdf);
    crtc(0x13, 0x28);
    crtc(0x14, 0x00);
    crtc(0x15, 0xe7);
    crtc(0x16, 0x04);
    crtc(0x17, 0xe3);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    seq(1, 1);
    seq(4, 0x06);
    gdc(5, 0x00);
    gdc(6, 0x05);
    attr(0x10, 0x01);
}

static void
test_vga(void)
{
    BOTH(set_vga480());
    run_frames(2);
    compare_old("VGA 640x480x16");
    pal_change_check(1, "3C9h on the VGA CRTC");
    /* ATI30 bit 5: a byte a pixel. */
    BOTH(ati(0x30, 0x20));
    BOTH(seq(4, 0x0e));
    BOTH(crtc(0x14, 0x40));
    BOTH(crtc(0x13, 0x50));
    run_frames(2);
    compare_old("ATI30 256 colours");
    if (m->type == MACH64_GX) {
        BOTH(ati(0x30, 0x60));
        run_frames(2);
        compare_old("ATI30 bit 6");
        CHECK(((vgacore_t *) sv->vgacore)->ext.start_hi & 0x10000, "ATI30 bit 6: start bit 16");
    }
    BOTH(ati(0x30, 0x00));
    BOTH(set_vga480());
}

/* The card's interrupt line: INTA# on PCI, the jumper's (IRQ 5 here) on ISA. */
static int
line(void)
{
    if (m->pci)
        return m->irq_state;
    return isa_lines == (1 << 5);
}

/* The VGA's vertical retrace interrupt: CR11 bit 4 low clears and holds it, bit 5 low lets it out;
   the GX needs ATI36 bit 5 as well. The Rage XL's CRTC_VSYNC_INT: CRTC_GEN_CNTL 12 (enable) and 13
   (status, cleared by writing 1). */
static void
test_irq(void)
{
    const int gx = (m->type == MACH64_GX);

    BOTH(set_vga480());
    BOTH(crtc(0x11, 0x20));
    BOTH(regb(0x18, 0x00));
    if (gx)
        BOTH(ati(0x36, m->regs[0x36] & ~0x20));
    m->isa_irq = 5;
    crtc(0x11, 0x0c);
    run_frames(2);
    CHECK(!line() && !(in(0x3c2) & 0x80), "CR11 bit 4 low holds the interrupt cleared");
    crtc(0x11, 0x3c);
    run_frames(2);
    CHECK(!line(), "CR11 bit 5 high: no interrupt");
    CHECK(in(0x3c2) & 0x80, "but Input Status 0 bit 7 shows it");
    crtc(0x11, 0x0c);
    CHECK(!(in(0x3c2) & 0x80), "CR11 bit 4 low clears Input Status 0 bit 7");
    crtc(0x11, 0x1c);
    CHECK(!line(), "nothing before the retrace");
    run_frames(2);
    if (gx) {
        CHECK(!line(), "a GX without ATI36 bit 5: no interrupt");
        ati(0x36, m->regs[0x36] | 0x20);
    }
    CHECK(line(), "the vertical retrace interrupt");
    /* CRTC_VBLANK_INT comes and goes without taking the VGA's request away. */
    regb(0x18, 0x02);
    CHECK(line(), "still raised with CRTC_VBLANK_INT's enable");
    regb(0x18, 0x04);
    CHECK(line(), "still raised after CRTC_VBLANK_INT's acknowledge");
    if (gx) {
        ati(0x36, m->regs[0x36] & ~0x20);
        CHECK(!line(), "ATI36 bit 5 low takes it away");
        ati(0x36, m->regs[0x36] | 0x20);
        CHECK(line(), "ATI36 bit 5 high brings it back");
    }
    crtc(0x11, 0x0c);
    CHECK(!line(), "CR11 bit 4 low clears it");
    run_frames(1);
    crtc(0x11, 0x1c);
    run_frames(2);
    CHECK(line(), "raised again");
    crtc(0x11, 0x2c);
    CHECK(!line(), "cleared and off");
    if (gx)
        ati(0x36, m->regs[0x36] & ~0x20);
    if (m->ragexl) {
        regb(0x1d, 0x20);
        CHECK(!(m->crtc_gen_cntl & 0x3000), "CRTC_VSYNC_INT cleared by writing 1: %08x", m->crtc_gen_cntl);
        run_frames(2);
        CHECK((m->crtc_gen_cntl & 0x3000) == 0x2000, "CRTC_VSYNC_INT set by the sync: %08x", m->crtc_gen_cntl);
        CHECK(!line(), "and not let out");
        regb(0x1d, 0x10);
        CHECK(line(), "CRTC_VSYNC_INT_EN lets it out");
        regb(0x1c, 0x00);
        CHECK(line(), "a write of another byte leaves it");
        regb(0x1d, 0x30);
        CHECK(!line() && ((m->crtc_gen_cntl & 0x3000) == 0x1000), "acknowledged, still enabled: %08x", m->crtc_gen_cntl);
        run_frames(2);
        CHECK(line(), "and again at the next sync");
        regb(0x1d, 0x20);
        CHECK(!line(), "off");
    }
    m->isa_irq = 0;
}

/* From the CT, Misc Output bits 3:2 = 0 and 1 are the VGA's own 25.175 and 28.322 MHz, also after
   VCLK2 was the clock. */
static void
test_clock(void)
{
    vgacore_t *c = (vgacore_t *) m->svga.vgacore;

    if (m->type == MACH64_GX)
        return;
    BOTH(set_vga480());
    CHECK(fabs(c->dot_clock - 25175000.0) < 1000.0, "clock 0: %.0f Hz", c->dot_clock);
    out(0x3c2, 0x67);
    CHECK(fabs(c->dot_clock - 28322000.0) < 1000.0, "clock 1: %.0f Hz", c->dot_clock);
    out(0x3c2, 0x6b);
    out(0x3c2, 0x63);
    CHECK(fabs(c->dot_clock - 25175000.0) < 1000.0, "clock 0 after clock 2: %.0f Hz", c->dot_clock);
    /* The VGA's 25.175 MHz as the Rage II BIOSes program it: 232 over a reference divider of 33 and
       a post divider of 8, or of 66 on the All-in-Wonder's 28.6 MHz board. */
    if ((m->type == MACH64_GTB) && !m->ragepro) {
        const uint8_t regs[][2] = { { 2, strcmp(card->name, "AIW") ? 33 : 66 }, { 5, 3 }, { 6, 0x30 }, { 9, 232 }, { 11, 0 } };

        for (unsigned i = 0; i < 5; i++)
            reg(0x90, 2 | 0x200 | ((uint32_t) regs[i][0] << 10) | ((uint32_t) regs[i][1] << 16));
        out(0x3c2, 0x6b);
        CHECK(fabs(c->dot_clock - 25175000.0) < 20000.0, "VCLK2 at 25.175 MHz: %.0f Hz", c->dot_clock);
    }
    BOTH(set_vga480());
}

/* The VGA's CR12 is CRTC_V_DISP 7:0 on the Rage II+, the LT Pro and the XL: their BIOSes write it
   and read it back in CRTC_V_TOTAL_DISP, and leave the accelerator's mode only when it is there. */
static void
test_cr12(void)
{
    const int shared = !strcmp(card->name, "Rage2") || !strcmp(card->name, "AIW") || !strcmp(card->name, "RageXL") ||
                       !strcmp(card->name, "RageLTPro");

    for (int old = 0; old < 2; old++) {
        if (old && !twin)
            break;
        use(old ? twin : main3);
        set_crtc(2, 0, 80, 0);
        crtc(0x12, 0xde);
        CHECK(((reg_in(0x08) >> 16) & 0xff) == (shared ? 0xde : 0xdf), "%s: CRTC_V_DISP %02x after CR12 = DEh", old ? "old code" : "core",
              (reg_in(0x08) >> 16) & 0xff);
        crtc(0x12, 0xdf);
    }
    use(main3);
}

/* 640x480 in 256 colours on the VGA's CRTC, as the Rage II+DVD All-in-Wonder's BIOS sets it for
   its logo: GR05 bit 6 without AR10 bit 6, CR13 50h in byte mode, CRTC_GEN_CNTL's
   VGA_XCRT_CNT_EN and VGA_ATI_LINEAR: a byte a dot, 640 bytes a line. */
static void
test_vga_linear8(void)
{
    if (m->type == MACH64_GX)
        return;
    BOTH(set_vga480());
    BOTH(attr(0x10, 0x01));
    BOTH(gdc(5, 0x40));
    BOTH(gdc(6, 0x05));
    BOTH(crtc(0x13, 0x50));
    BOTH(crtc(0x14, 0x00));
    BOTH(crtc(0x17, 0xe3));
    BOTH(reg(0x1c, 0x4a000200));
    run_frames(2);
    picture(8, 0, 640, 640, 480, 0, 0, "256 colours on the VGA CRTC");
    BOTH(attr(0x10, 0x41));
    BOTH(set_vga480());
}

/* The VGA ports when the PCI Command register maps them anew. */
static void
test_io_map(void)
{
#define IO_CMD(v)  mach64_pci_write(0, 0x04, 1, (v), main3)
#define IO_MISC(v) out(0x3c2, (v))
    const uint8_t misc = sv->miscout;

    if (main3->pci)
        IO_COUNT_TEST(main3, IO_CMD, IO_MISC, misc, main3->core, CHECK);
    IO_MISC(misc);
}

static int engine_late; /* the FIFO thread is behind */

static void
engine_event(void)
{
    if (engine_late) {
        engine_late = 0;
        engine_run();
        m->blitter_busy = 0;
    }
}

static void
engine_fill(void)
{
    static const uint32_t setup[][2] = {
        { 0x130, 0x00000003 }, /* DST_CNTL: left to right, top to bottom */
        { 0x100, 80u << 22 },  /* DST_OFF_PITCH: 640 pixels */
        { 0x2a8, 639u << 16 }, /* SC_LEFT_RIGHT */
        { 0x2b4, 479u << 16 }, /* SC_TOP_BOTTOM */
        { 0x2c4, 0x00001234 }, /* DP_FRGD_CLR */
        { 0x2c8, 0xffffffff }, /* DP_WRITE_MASK */
        { 0x2d0, 0x00040404 }, /* DP_PIX_WIDTH: 565 */
        { 0x2d4, 0x00070003 }, /* DP_MIX: the source */
        { 0x2d8, 0x00000100 }, /* DP_SRC: the foreground colour */
        { 0x308, 0x00000000 }, /* CLR_CMP_CNTL */
        { 0x10c, 0x00000000 }, /* DST_Y_X */
    };

    for (unsigned i = 0; i < sizeof(setup) / sizeof(setup[0]); i++)
        reg(setup[i][0], setup[i][1]);
    engine_run();
    tsc += (uint64_t) (cpuclock / 1000.0);
    reg_in(0x338);                  /* the set-up has left the FIFO */
    reg(0x118, (640 << 16) | 480);  /* DST_HEIGHT_WIDTH: the fill */
}

/* The draw engine takes emulated time, whatever the host's thread takes. DirectDraw drivers hold a
   page flip until FIFO_STAT and GUI_STAT say the engine is idle: in host time a full screen fill
   lasted several emulated refreshes when the machine ran faster than real time. */
static void
test_engine_time(void)
{
    const uint64_t ms = (uint64_t) (cpuclock / 1000.0);
    uint32_t       fifo;
    uint32_t       gui;

    use(main3);

    /* A host thread that takes longer than the engine would: the engine is done all the same. */
    engine_fill();
    m->blitter_busy = 1;
    atomic_store(&m->fifo_wake_pending, 0);
    engine_late = 1;
    tsc += 10 * ms;
    gui = reg_in(0x338);
    CHECK(!(gui & 1), "GUI_STAT %08X 10 ms after a 640x480x16 fill", gui);
    fifo = reg_in(0x310);
    CHECK(!fifo, "FIFO_STAT %08X 10 ms after a 640x480x16 fill", fifo);
    engine_late     = 0;
    m->blitter_busy = 0;
    engine_run();
    CHECK((sv->vram[0] == 0x34) && (sv->vram[640 * 480 * 2 - 1] == 0x12), "the fill is not there");

    /* One that takes no time: the engine is busy all the same, with what follows in its FIFO. */
    engine_fill();
    for (int i = 0; i < 3; i++)
        reg(0x2c4, i);
    engine_run();
    tsc += ms / 100;
    gui  = reg_in(0x338);
    fifo = reg_in(0x310);
    CHECK(gui & 1, "GUI_STAT %08X 10 us after a 640x480x16 fill", gui);
    if (!m->gt3d) {
        /* The GX's FIFO is 16 deep, a bit an entry; the CT's and VT's 32, counted in GUI_STAT. */
        CHECK(fifo == ((m->type == MACH64_GX) ? 7 : 0), "FIFO_STAT %08X with three writes waiting", fifo);
        CHECK((gui >> 16) == ((m->type == MACH64_GX) ? 0 : 29), "GUI_STAT %08X with three writes waiting", gui);
    }
    tsc += 10 * ms;
    gui = reg_in(0x338);
    CHECK(!(gui & 1), "GUI_STAT %08X 10 ms after the second fill", gui);

    /* A reset of the card forgets what its engine had to do. */
    engine_fill();
    mach64_reset(m);
    gui = reg_in(0x338);
    CHECK(!(gui & 1), "GUI_STAT %08X after a reset", gui);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("M64_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("M64_SHOW"))
        max_shown = atoi(getenv("M64_SHOW"));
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
        if (!legacy) {
            test_formats();
            fill_vram();
            test_offset();
            test_scan();
            test_border();
            test_cursor();
            test_writes();
            test_marks();
            test_counter();
            test_ports();
            test_vga();
            test_irq();
            test_clock();
            test_vga_linear8();
            test_cr12();
        }
        test_engine_time();
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
