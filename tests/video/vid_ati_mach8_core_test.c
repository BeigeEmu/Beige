/*
 * Beige: tests of the ATI Mach8 and Mach32 cards (src/video/vid_ati_mach8.c: the Graphics Ultra and VGA
 * Wonder GT with their 28800-6, the Mach32 on ISA, VLB, PCI) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real vid_svga.c,
 * vid_8514a.c, the ATI68875/68860 DACs and the clock chip. With "legacy" as the first argument the
 * same cards run on the old code and only the checks that hold for both run. On the core, every card
 * gets a twin on the old code with the same registers: the accelerator CRTC's geometry and line period
 * are compared with what the old code works out. The 28800-6's rules are those of VGADOC's ATI.TXT.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_ati_mach8.c"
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
static int irq2;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) level; (void) irq_state; if (num & 4) irq2 = set; }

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

void xga_write_test(uint32_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; }
uint8_t xga_read_test(uint32_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void xga_set_poll(svga_t *svga) { (void) svga; abort(); }
void xga_recalctimings(svga_t *svga) { (void) svga; abort(); }

const char *machine_get_internal_name(void) { return "test"; }
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
static int inta;
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; inta = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
static const char *config_bios = "mach8_gfxultra";
const char *device_get_config_bios(const char *name) { (void) name; return config_bios; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; return strcmp(name, "mach8_wondergt") ? ATI_38800_TYPE : (ATI_38800_TYPE | 0x10000); } /* the BIOS table's */
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
static int config_ramdac;
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return config_memory;
    if (!strcmp(name, "ramdac"))
        return config_ramdac;
    if (!strcmp(name, "bus_width"))
        return 16;
    if (!strcmp(name, "slot"))
        return 1;
    return 0;
}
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

/* The drawing engine's FIFO thread: nothing runs it; the test empties the FIFO itself. */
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
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, 1); (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ io_count(b, s, p, -1); (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* What the Mach cards reach besides the display: the EISA and MCA slots, the logs, the 8514 side's
   own monitor (none: vid_8514a.c's standalone card is not made here). */
int  is286 = 1, is386 = 1, is486 = 1;
int  ibm8514_standalone_enabled;
void *device_add_inst(const device_t *dev, int inst) { (void) inst; return device_add(dev); }
int  device_get_config_hex20(const char *name) { (void) name; return 0; }
void eisa_make_id(uint8_t *id, const char *mfg, uint16_t product, uint8_t revision) { (void) mfg; (void) product; (void) revision; memset(id, 0, 4); }
uint8_t eisa_add(uint8_t slot, const uint8_t *id, uint8_t (*read)(uint16_t port, void *priv), void (*write)(uint16_t port, uint8_t val, void *priv),
                 void (*reset)(void *priv), void *priv) { (void) slot; (void) id; (void) read; (void) write; (void) reset; (void) priv; return 1; }
void eisa_remove(uint8_t slot) { (void) slot; }
uint8_t mca_add(uint8_t (*read)(uint16_t port, void *priv), void (*write)(uint16_t port, uint8_t val, void *priv), uint8_t (*feedb)(void *priv),
                void (*reset)(void *priv), void *priv) { (void) read; (void) write; (void) feedb; (void) reset; (void) priv; return 0; }
void *log_open(const char *dev_name) { (void) dev_name; return NULL; }
void log_close(void *priv) { (void) priv; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { (void) map; (void) exec; }
void mem_invalidate_range(uint32_t start_addr, uint32_t end_addr) { (void) start_addr; (void) end_addr; }
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }
int rom_init_interleaved(rom_t *rom, const char *fn_low, const char *fn_high, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn_high;
    return rom_init(rom, fn_low, address, size, mask, file_offset, flags);
}
monitor_t *video_monitor_create_named(unsigned flags, const char *settings_name) { (void) flags; (void) settings_name; return &test_monitor; }
void video_monitor_close(monitor_t *monitor) { (void) monitor; }
void video_monitor_set_name(monitor_t *monitor, const char *name) { (void) monitor; (void) name; }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* KB */
    const char     *bios;
    int             ramdac;
} card_t;

static const card_t cards[] = {
    { "GfxUltra", &mach8_vga_isa_device, 1024, "mach8_gfxultra", 0 },
    { "WonderGT", &mach8_vga_isa_device, 1024, "mach8_wondergt", 0 },
    { "M32-ISA", &mach32_isa_device, 2048, "", 0 },
    { "M32-VLB", &mach32_vlb_device, 4096, "", 0 },
    { "M32-PCI-68860", &mach32_pci_device, 4096, "", ATI_68860 },
    { "M32-PCI-68875", &mach32_pci_device, 4096, "", ATI_68875 },
};

static const card_t *card;
static int           legacy;
static mach_t       *m;     /* the card the helpers talk to */
static mach_t       *main3; /* the card under test */
static mach_t       *twin;  /* the same board on the old code (core runs only) */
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

#define M32 ((((ibm8514_t *) sv->dev8514)->local & 0xff) == ATI_68800_TYPE)

static void
use(mach_t *c)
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

static void    out(uint16_t p, uint8_t v) { mach_out(p, v, m); }
static uint8_t in(uint16_t p) { return mach_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
/* ATI register n: index 80h + n at 1CEh/1CFh. */
static void    ati(int i, int v) { out(0x1ce, i); out(0x1cf, v); }
static uint8_t ati_in(int i) { out(0x1ce, i); return in(0x1cf); }
static void    accw(uint16_t p, uint16_t v) { mach_accel_outw(p, v, m); }
static vgacore_t *core(void) { return (vgacore_t *) sv->vgacore; }

/* Mode 13h (320x200x256). */
static const uint8_t mode13_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
                                          0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };
static const uint8_t mode13_attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
                                          0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x41, 0x00, 0x0f, 0x00, 0x00 };
static const uint8_t mode13_gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0f, 0xff };
static const uint8_t mode13_seq[5]   = { 0x03, 0x01, 0x0f, 0x00, 0x0e };
/* Mode 3 (80x25 text). */
static const uint8_t mode3_crtc[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4f, 0x0d, 0x0e, 0x00,
                                         0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x1f, 0x96, 0xb9, 0xa3, 0xff };
static const uint8_t mode3_attr[21] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3a,
                                         0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x0c, 0x00, 0x0f, 0x08, 0x00 };
static const uint8_t mode3_gc[9]    = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0e, 0x00, 0xff };
static const uint8_t mode3_seq[5]   = { 0x03, 0x00, 0x03, 0x00, 0x02 };

static void
set_mode(uint8_t misc, const uint8_t *s, const uint8_t *c, const uint8_t *a, const uint8_t *g)
{
    out(0x3c2, misc);
    for (int i = 0; i < 5; i++)
        seq(i, s[i]);
    crtc(0x11, 0);
    for (int i = 0; i < 25; i++)
        crtc(i, c[i]);
    for (int i = 0; i < 21; i++)
        attr(i, a[i]);
    for (int i = 0; i < 9; i++)
        gdc(i, g[i]);
}

static void
set_mode13(void)
{
    /* No ATI extension left over: banks, 256-colour packing, locks. */
    for (int i = 0xa0; i < 0xc0; i++)
        if ((i != 0xbb) && (i != 0xb3) && (i != 0xa8) && (i != 0xa9))
            ati(i, 0);
    set_mode(0x63, mode13_seq, mode13_crtc, mode13_attr, mode13_gc);
}

static void
set_mode3(void)
{
    for (int i = 0xa0; i < 0xc0; i++)
        if ((i != 0xbb) && (i != 0xb3) && (i != 0xa8) && (i != 0xa9))
            ati(i, 0);
    set_mode(0x67, mode3_seq, mode3_crtc, mode3_attr, mode3_gc);
}

static mach_t *
make_card(const card_t *d, int old)
{
    mach_t *c;

    config_memory   = d->memory;
    config_bios     = d->bios;
    config_ramdac   = d->ramdac;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    if (d->dev->flags & DEVICE_PCI)
        mach32_pci_write(0, 0x04, 1, 3, c);
    set_mode13();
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

/* Run the same writes on the twin and the card. */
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
        vgacore_poll(sv);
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

static uint32_t
pixel(int x, int y)
{
    const vgacore_t *c = core();

    return bmp.line[(c->act_y + y) & 2047][(c->act_x + x) & 2047] & 0xffffff;
}

/* ---- tests ------------------------------------------------------------ */

/* The banks (ATI32 = B2h, ATI3E bit 3, Mach32 ATI2E): what a 64 KB window at A0000h reaches in
   256-colour packed memory. Both cores. */
static void
test_banks(void)
{
    const int nbanks = (int) (sv->vram_max >> 16);
    int       bad    = 0;

    set_mode13();
    ati(0xb0, 0x20); /* ATI30 bit 5: 256 colours, packed */
    for (int b = 0; b < nbanks; b++) {
        ati(0xb2, (b & 15) << 1);
        if (M32)
            ati(0xae, (b >> 4) & 3);
        if (!wr(0xa0123, 0x40 + b, 1)) {
            CHECK(0, "no mapping at A0000h");
            return;
        }
    }
    for (int b = 0; b < nbanks; b++)
        bad += sv->vram[(b << 16) + 0x123] != (uint8_t) (0x40 + b);
    CHECK(!bad, "%d of %d banks wrote elsewhere", bad, nbanks);
    /* Separate read and write banks (ATI3E bit 3): read bank B2h bits 0, 7:5. */
    ati(0xbe, 0x08);
    {
        const int w = 2, r = M32 ? 5 : 6;

        ati(0xb2, (w << 1) | ((r & 7) << 5) | ((r >> 3) & 1));
        if (M32)
            ati(0xae, 0);
        CHECK(rd(0xa0123, 1) == (uint8_t) (0x40 + r), "read bank %d: %02x", r, rd(0xa0123, 1));
        wr(0xa0124, 0x99, 1);
        CHECK(sv->vram[(w << 16) + 0x124] == 0x99, "write bank %d", w);
        if (M32 && (nbanks > 16)) {
            ati(0xae, (1 << 2) | 0); /* read page 4 high: bank 16 + r */
            CHECK(rd(0xa0123, 1) == (uint8_t) (0x40 + 16 + r), "ATI2E read bits: bank %d: %02x", 16 + r, rd(0xa0123, 1));
            ati(0xae, 0);
        }
    }
    ati(0xbe, 0);
    ati(0xb2, 0);
    ati(0xb0, 0);
}

/* ATI3D bit 2 (Mach32): A0000h-BFFFFh one window, the pages 128 KB. New core only (the old
   code paged B0000h onto A0000h's 64 KB). */
static void
test_win128(void)
{
    if (!M32 || legacy)
        return;
    set_mode13();
    ati(0xb0, 0x20);
    ati(0xbd, 0x04);
    ati(0xb2, 1 << 1);
    CHECK(wr(0xb0010, 0x5c, 1), "B0000h decoded");
    CHECK(sv->vram[0x20000 + 0x10010] == 0x5c, "page 1, B0010h: byte 30010h (%02x)", sv->vram[0x30010]);
    CHECK(rd(0xb0010, 1) == 0x5c, "read back");
    ati(0xbd, 0);
    ati(0xb2, 0);
    ati(0xb0, 0);
}

/* MEM_BNDRY (42EEh): with bit 4 the VGA reaches no 256 KB page at or above bits 3:0. */
static void
test_bndry(void)
{
    if (!M32)
        return;
    set_mode13();
    ati(0xb0, 0x20);
    for (int n = 1; n <= ((legacy) ? 2 : (int) (sv->vram_max >> 18) - 1); n++) {
        const uint32_t lim = (uint32_t) n << 18;
        const int      b   = (int) (lim >> 16);

        accw(0x42ee, 0x10 | n);
        ati(0xb2, ((b - 1) & 15) << 1);
        ati(0xae, ((b - 1) >> 4) & 3);
        wr(0xa0200, 0x71, 1);
        CHECK(sv->vram[lim - 0x10000 + 0x200] == 0x71, "boundary %d: the page below it written", n);
        ati(0xb2, (b & 15) << 1);
        ati(0xae, (b >> 4) & 3);
        sv->vram[lim + 0x200] = 0x12;
        wr(0xa0200, 0x72, 1);
        CHECK(sv->vram[lim + 0x200] == 0x12, "boundary %d (%d KB): the page at it not written (%02x)", n, lim >> 10, sv->vram[lim + 0x200]);
        CHECK(rd(0xa0200, 1) == 0xff, "boundary %d: the page at it reads FFh (%02x)", n, rd(0xa0200, 1));
        /* The word and doubleword paths too (new core: the old code's own boundary is 128 KB << n). */
        if (legacy)
            goto off;
        sv->vram[lim + 0x300] = sv->vram[lim + 0x301] = sv->vram[lim + 0x302] = sv->vram[lim + 0x303] = 0x12;
        wr(0xa0300, 0x7474, 2);
        wr(0xa0302, 0x7575, 2);
        CHECK(sv->vram[lim + 0x300] == 0x12 && sv->vram[lim + 0x302] == 0x12, "boundary %d: words not written", n);
        wr(0xa0300, 0x76767676, 4);
        CHECK(sv->vram[lim + 0x300] == 0x12 && sv->vram[lim + 0x303] == 0x12, "boundary %d: a doubleword not written", n);
        CHECK(rd(0xa0300, 2) == 0xffff && rd(0xa0300, 4) == 0xffffffffu, "boundary %d: words and doublewords read FFh", n);
off:
        accw(0x42ee, n);
        wr(0xa0200, 0x73, 1);
        CHECK(sv->vram[lim + 0x200] == 0x73, "boundary %d off: written", n);
    }
    /* Boundary 0: no VGA memory at all, bank 0 included. */
    ati(0xb2, 0);
    ati(0xae, 0);
    if (!legacy) {
        sv->vram[0x400] = 0x12;
        accw(0x42ee, 0x10);
        wr(0xa0400, 0x77, 1);
        wr(0xa0402, 0x7777, 2);
        CHECK(sv->vram[0x400] == 0x12, "boundary 0: bank 0 not written (%02x)", sv->vram[0x400]);
        CHECK(rd(0xa0400, 1) == 0xff, "boundary 0: bank 0 reads FFh");
        accw(0x42ee, 0);
    }

    /* Planar (mode 12h's layout, 64 KB banks of plane addresses): the boundary in byte terms. */
    if (!legacy) {
        set_mode13();
        seq(4, 0x06);
        gdc(5, 0x00);
        gdc(6, 0x05);
        ati(0xb0, 0x00);
        accw(0x42ee, 0x11); /* 256 KB: plane bytes 0-FFFFh, the first bank */
        ati(0xb2, 1 << 1);  /* bank 1: plane bytes 10000h up */
        sv->vram[(0x10000 + 0x10) << 2] = 0x12;
        wr(0xa0010, 0x78, 1);
        CHECK(sv->vram[(0x10000 + 0x10) << 2] == 0x12, "planar: bank 1 past a 256 KB boundary not written (%02x)", sv->vram[(0x10000 + 0x10) << 2]);
        accw(0x42ee, 0x12);
        wr(0xa0010, 0x79, 1);
        CHECK(sv->vram[(0x10000 + 0x10) << 2] == 0x79, "planar: bank 1 below a 512 KB boundary written (%02x)", sv->vram[(0x10000 + 0x10) << 2]);
        accw(0x42ee, 0);
    }
    ati(0xb2, 0);
    ati(0xae, 0);
    ati(0xb0, 0);
}

/* The write protects. */
static void
test_locks(void)
{
    set_mode13();
    /* ATI34 bit 6: CR00-CR07 (CR11 bit 7 off, or it would hold them anyway). */
    crtc(0x11, 0x0e);
    ati(0xb4, 0x40);
    crtc(0x00, 0x33);
    CHECK(crtc_in(0x00) == 0x5f, "ATI34 bit 6: CR00 kept (%02x)", crtc_in(0x00));
    ati(0xb4, 0);
    crtc(0x00, 0x5f);
    crtc(0x11, 0x8e);
    /* ATI38 bit 3: Misc Output. */
    ati(0xb8, 0x08);
    out(0x3c2, 0x23);
    CHECK(in(0x3cc) == 0x63, "ATI38 bit 3: 3C2h kept (%02x)", in(0x3cc));
    ati(0xb8, 0);
    if (legacy)
        return;
    /* No CRTC registers past 1Fh. */
    crtc(0x25, 0x12);
    CHECK(crtc_in(0x25) == 0xff, "CR25 reads FFh (%02x)", crtc_in(0x25));
    CHECK(crtc_in(0x05) != 0x12, "CR25 is not CR05 (%02x)", crtc_in(0x05));
    CHECK(crtc_in(0x24) == 0xff && crtc_in(0x22) == 0xff, "CR22/CR24 read FFh (%02x %02x)", crtc_in(0x22), crtc_in(0x24));
    /* ATI34 bit 7: CR11's protection does not hold. */
    crtc(0x11, 0x8e);
    ati(0xb4, 0x80);
    crtc(0x01, 0x4e);
    CHECK(crtc_in(0x01) == 0x4e, "ATI34 bit 7: CR01 written under CR11 bit 7 (%02x)", crtc_in(0x01));
    CHECK(crtc_in(0x11) == 0x8e, "ATI34 bit 7: CR11 kept (%02x)", crtc_in(0x11));
    ati(0xb4, 0);
    crtc(0x01, 0x33);
    CHECK(crtc_in(0x01) == 0x4e, "CR11 bit 7 protects CR01 (%02x)", crtc_in(0x01));
    crtc(0x11, 0x0e);
    crtc(0x01, 0x4f);
    /* ATI38 bits 0 and 1: the palette and the overscan colour. */
    attr(0x11, 0x00);
    ati(0xb8, 0x03);
    attr(0x02, 0x3f);
    attr(0x11, 0x05);
    CHECK(sv->attrregs[0x02] == 0x02 && sv->attrregs[0x11] == 0x00, "ATI38 bits 0-1: AR02 %02x AR11 %02x kept", sv->attrregs[2], sv->attrregs[0x11]);
    ati(0xb8, 0);
    attr(0x02, 0x3f);
    CHECK(sv->attrregs[0x02] == 0x3f, "AR02 written once ATI38 is clear");
    attr(0x02, 0x02);
    if (!M32)
        return;
    /* ATI38 bit 2 (Mach32): no VGA register but CR0A-CR0D. */
    ati(0xb8, 0x04);
    seq(0x02, 0x03);
    crtc(0x0c, 0x12);
    crtc(0x13, 0x11);
    gdc(0x08, 0x0f);
    CHECK(seq_in(0x02) == 0x0f, "ATI38 bit 2: SR02 kept (%02x)", seq_in(2));
    CHECK(crtc_in(0x0c) == 0x12, "ATI38 bit 2: CR0C written");
    CHECK(crtc_in(0x13) == 0x28, "ATI38 bit 2: CR13 kept (%02x)", crtc_in(0x13));
    CHECK(sv->gdcreg[8] == 0xff, "ATI38 bit 2: GR08 kept");
    ati(0xb8, 0);
    crtc(0x0c, 0);
    /* ATI2B bit 3: CR09 bit 7. */
    ati(0xab, 0x08);
    crtc(0x09, 0xc1);
    CHECK(crtc_in(0x09) == 0x41, "ATI2B bit 3: CR09 bit 7 kept (%02x)", crtc_in(0x09));
    ati(0xab, 0);
    crtc(0x09, 0x41);
    /* ATI2B bit 4: the DAC's writes. */
    out(0x3c8, 7);
    out(0x3c9, 1);
    out(0x3c9, 2);
    out(0x3c9, 3);
    CHECK(sv->vgapal[7].r == 1 && sv->vgapal[7].g == 2 && sv->vgapal[7].b == 3, "palette 7 written: %d %d %d", sv->vgapal[7].r, sv->vgapal[7].g, sv->vgapal[7].b);
    ati(0xab, 0x10);
    out(0x3c8, 7);
    out(0x3c9, 9);
    out(0x3c9, 9);
    out(0x3c9, 9);
    CHECK(sv->vgapal[7].r == 1, "ATI2B bit 4: palette 7 kept (%d)", sv->vgapal[7].r);
    ati(0xab, 0);
    /* ATI26 bit 7: 3CCh bits 7-1 read 0; bit 6 is the solid underline. */
    ati(0xa6, 0x40);
    CHECK(in(0x3cc) == 0x63, "ATI26 bit 6: 3CCh %02x", in(0x3cc));
    ati(0xa6, 0x80);
    CHECK(in(0x3cc) == 0x01, "ATI26 bit 7: 3CCh %02x", in(0x3cc));
    ati(0xa6, 0);
    CHECK(in(0x3cc) == 0x63, "3CCh %02x", in(0x3cc));
}

/* ATI28/ATI29: the line counter (VGADOC: A8h the low byte on the 28800-6 and the Mach32). */
static void
test_counter(void)
{
    int vc;

    if (legacy)
        return;
    set_mode13();
    for (int k = 0; k < 4; k++) {
        run_lines(97 + k * 131);
        vgacore_beam(sv, NULL, &vc);
        {
            const int lo = ati_in(0xa8), hi = ati_in(0xa9);

            CHECK(((hi & 3) << 8 | lo) == vc, "line %d: A9h %02x A8h %02x", vc, hi, lo);
        }
    }
}

/* What the timing hook takes from the extended registers. */
static void
test_timing(void)
{
    vgacore_t *c = core();
    int        skew, vt, ht;

    if (legacy)
        return;
    set_mode13();
    skew = c->skew;
    vt   = c->vtotal;
    ht   = c->htotal;
    CHECK(c->ext.ma_mask == 0xffff, "ATI36 bit 0 clear: the address wraps at 64K (%x)", c->ext.ma_mask);
    ati(0xb6, 0x01);
    CHECK(c->ext.ma_mask != 0xffff, "ATI36 bit 0: no 64K wrap");
    ati(0xb0, 0x40 | 0x04 | 0x01);
    CHECK(c->ext.start_hi == 0x10000 && c->ext.cursor_hi == 0x10000, "ATI30 bits 6, 2: start %x cursor %x", c->ext.start_hi, c->ext.cursor_hi);
    CHECK(c->skew == skew + 1, "ATI30 bit 0: skew %d, was %d", c->skew, skew);
    ati(0xb0, 0);
    ati(0xa3, 0x18);
    CHECK(c->ext.start_hi == 0x20000 && c->ext.cursor_hi == 0x20000, "ATI23 bits 4, 3: start %x cursor %x", c->ext.start_hi, c->ext.cursor_hi);
    ati(0xa3, 0);
    ati(0xb0, 0x20);
    CHECK(c->ext.pix8 && c->ext.start_shift == 1 && c->ext.row_mul == 4, "ATI30 bit 5: pix8 %d shift %d row %d", c->ext.pix8, c->ext.start_shift, c->ext.row_mul);
    /* Packed without ATI36 bit 0: 512 KB on the 28800, ATI30 bits 4:3's size on the 68800. */
    ati(0xb6, 0x00);
    CHECK(c->ext.ma_mask == (M32 ? 0xffff : 0x1ffff), "packed, 256 KB reserved: wrap %x", c->ext.ma_mask);
    ati(0xb0, 0x28);
    CHECK(c->ext.ma_mask == (M32 ? 0x3ffff : 0x1ffff), "packed, ATI30 bit 3 (1 MB): wrap %x", c->ext.ma_mask);
    ati(0xb0, 0x30);
    CHECK(c->ext.ma_mask == 0x1ffff, "packed, ATI30 bit 4 (512 KB): wrap %x", c->ext.ma_mask);
    ati(0xb0, 0x20);
    ati(0xb6, 0x01);
    ati(0xb6, 0x11);
    CHECK(c->ext.hmul == 2 && c->ext.row_mul == 4 && c->ext.pix4p && !c->ext.pix8, "ATI36 bit 4 packed: hmul %d row %d pix4p %d", c->ext.hmul, c->ext.row_mul, c->ext.pix4p);
    ati(0xb0, 0);
    CHECK(c->ext.hmul == 2 && !c->ext.pix4p, "ATI36 bit 4 planar: hmul %d pix4p %d", c->ext.hmul, c->ext.pix4p);
    ati(0xb6, 0x01);
    ati(0xb3, (ati_in(0xb3) & ~0x40) | 0x40);
    CHECK(c->ext.hmul == 2 && c->ext.row_mul == 4, "ATI33 bit 6: hmul %d row %d", c->ext.hmul, c->ext.row_mul);
    ati(0xb3, ati_in(0xb3) & ~0x40);
    ati(0xbe, 0x02);
    CHECK(c->ext.ilace, "ATI3E bit 1: interlaced");
    ati(0xbe, 0);
    ati(0xb1, 0x40);
    CHECK(c->vtotal == vt / 2, "ATI31 bit 6: vtotal %d, was %d", c->vtotal, vt);
    ati(0xb1, 0);
    if (M32) {
        ati(0xad, 0x0e);
        CHECK(c->ext.start_hi == 0xc0000 && c->ext.cursor_hi == 0x80000, "ATI2D: start %x cursor %x", c->ext.start_hi, c->ext.cursor_hi);
        ati(0xad, 0x50);
        CHECK(c->ext.font_hi == 0x50000, "ATI2D bits 7-4: maps %x", c->ext.font_hi);
        ati(0xad, 0);
        ati(0xa6, 0x01);
        CHECK(c->skew == skew + 2, "ATI26 bit 0: skew %d, was %d", c->skew, skew);
        ati(0xa6, 0);
        ati(0xb5, 0x20);
        CHECK(c->ext.cur_steady, "ATI35 bit 5: no blink");
        ati(0xb5, 0);
        crtc(0x09, 0x40);
        ati(0xb1, 0x08);
        CHECK(c->dscan, "ATI31 001: double scan in graphics");
        ati(0xb1, 0x28);
        CHECK(!c->dscan, "ATI31 101: not in graphics");
        ati(0xb1, 0);
        crtc(0x09, 0x41);
        /* ATI38 bit 6: the clock halved. */
        {
            const double a = mach_core_clock(sv, 1);

            ati(0xb8, 0x40);
            CHECK(fabs(mach_core_clock(sv, 1) * 2 - a) < 1, "ATI38 bit 6: %f, was %f", mach_core_clock(sv, 1), a);
            ati(0xb8, 0);
        }
    } else {
        ati(0xad, 0x09);
        CHECK(c->htotal == ht + 0x100, "28800-6 ATI2D bits 3, 0: htotal %d, was %d", c->htotal, ht);
        ati(0xad, 0x01);
        CHECK(c->htotal == ht, "ATI2D bit 0 alone: htotal %d", c->htotal);
        ati(0xad, 0);
        accw(0x6aee, 0x400);
        CHECK(c->ext.blank, "MAX_WAITSTATES bit 10: blank");
        accw(0x6aee, 0);
        CHECK(!c->ext.blank, "MAX_WAITSTATES bit 10 clear");
    }
    ati(0xb6, 0);
    /* Text: ATI31 101 doubles. */
    if (M32) {
        set_mode3();
        ati(0xb1, 0x28);
        CHECK(c->dscan, "ATI31 101: double scan in text");
        ati(0xb1, 0);
    }
    set_mode13();
}

/* What the cursor and the scan functions show (Mach32): ATI35 bit 6, ATI05 bit 7, ATI31's three of
   four. */
static void
test_cursor_scan(void)
{
    vgacore_t *c = core();
    int        rows[2][2];
    int        half[2];

    if (!M32 || legacy) /* the old code has none of these */
        return;
    /* Text: a blank character with the cursor on it, rows 6-7, then 11-12. */
    set_mode3();
    for (int i = 0; i < 80; i++) {
        wr(0xb8000 + i * 2, 0x20, 1);
        wr(0xb8001 + i * 2, 0x07, 1);
    }
    for (int i = 0; i < 32; i++)
        sv->vram[((0x20 * 32 + i) << 2) | 2] = 0; /* the space's glyph */
    crtc(0x0e, 0);
    crtc(0x0f, 0);
    crtc(0x0a, 6);
    crtc(0x0b, 7);
    vgacore_invalidate(sv);
    for (int add = 0; add < 2; add++) {
        int guard = 0;

        ati(0xb5, add ? 0x40 : 0);
        run_frames(1);
        while (!c->cursor_blink_on && (guard++ < 64))
            run_frames(1);
        run_frames(1);
        rows[add][0] = rows[add][1] = -1;
        for (int y = 0; y < 16; y++)
            if (pixel(2, y)) {
                if (rows[add][0] < 0)
                    rows[add][0] = y;
                rows[add][1] = y;
            }
    }
    CHECK(rows[0][0] == 6 && rows[0][1] == 7, "cursor rows %d-%d, want 6-7", rows[0][0], rows[0][1]);
    CHECK(rows[1][0] == 11 && rows[1][1] == 12, "ATI35 bit 6: cursor rows %d-%d, want 11-12", rows[1][0], rows[1][1]);
    ati(0xb5, 0);
    /* The blink: frames from one change to the next. */
    for (int slow = 0; slow < 2; slow++) {
        int guard = 0, last, n = 0;

        ati(0x85, slow ? 0x80 : 0);
        for (int k = 0; k < 2; k++) {
            last = c->cursor_blink_on;
            for (n = 0; (c->cursor_blink_on == last) && (guard++ < 200); n++)
                run_lines(c->vtotal);
        }
        half[slow] = n;
    }
    CHECK(half[0] == 8 && half[1] == 16, "ATI05 bit 7: cursor half periods %d and %d frames, want 8 and 16", half[0], half[1]);
    ati(0x85, 0);
    /* Three of four in text: 8-line rows take 14 scanlines. */
    crtc(0x09, 0x07);
    ati(0xb1, 0x30);
    run_frames(1);
    run_lines(14 - c->vc);
    CHECK(c->row_scan == 0 && c->vc == 14, "ATI31 110: scanline 14 shows row %d (line %d)", c->row_scan, c->vc);
    ati(0xb1, 0x10);
    run_frames(1);
    run_lines(8);
    CHECK(c->row_scan == 0, "ATI31 010: not in text (row %d)", c->row_scan);
    ati(0xb1, 0);
    /* Graphics: 256-colour lines, one row each. */
    set_mode13();
    crtc(0x09, 0x40);
    ati(0xb1, 0x10);
    fill_vram();
    run_frames(2);
    {
        static const int src[8] = { 0, 0, 1, 1, 2, 2, 3, 4 };

        for (int y = 0; y < 8; y++) {
            int bad = 0;

            run_frames(0);
            run_lines(c->vtotal + y - c->vc);
            bad = (int) (c->ma_row - c->start_latch) != (src[y] * sv->crtc[0x13] * c->ext.row_mul);
            CHECK(!bad, "ATI31 010: scanline %d at %x, want source line %d", y, c->ma_row - c->start_latch, src[y]);
        }
    }
    ati(0xb1, 0);
    set_mode13();
}

/* The accelerator's CRTC: the same geometry and line period as the old code works out. */
static void
set_8514(void)
{
    accw(0x02e8, 0x9d);   /* H_TOTAL */
    accw(0x06e8, 0x7f);   /* H_DISP */
    accw(0x0ae8, 0x81);   /* H_SYNC_STRT */
    accw(0x0ee8, 0x16);   /* H_SYNC_WID */
    accw(0x12e8, 0x660);  /* V_TOTAL */
    accw(0x16e8, 0x5fb);  /* V_DISP */
    accw(0x1ae8, 0x600);  /* V_SYNC_STRT */
    accw(0x1ee8, 0x08);   /* V_SYNC_WID */
    accw(0x22e8, 0x23);   /* DISP_CNTL: enabled, not interlaced */
    accw(0x4ae8, 0x07);   /* ADVFUNC_CNTL: the 8514 picture, 1024x768 */
}

static void
test_accel(void)
{
    const ibm8514_t *dev;
    const svga_t    *o;

    if (legacy)
        return;
    BOTH(set_8514());
    dev = (ibm8514_t *) sv->dev8514;
    CHECK(dev->on, "the accelerator CRTC on");
    o = &twin->svga;
    CHECK(sv->hdisp == o->hdisp && sv->dispend == o->dispend && sv->htotal == o->htotal && sv->vtotal == o->vtotal,
          "geometry %dx%d of %dx%d, old %dx%d of %dx%d", sv->hdisp, sv->dispend, sv->htotal, sv->vtotal, o->hdisp, o->dispend, o->htotal, o->vtotal);
    if (M32)
        CHECK(sv->hdisp == 1024 && sv->dispend == 768 && sv->dispontime > 0, "the 8514 picture: %dx%d, line %llu", sv->hdisp, sv->dispend, (unsigned long long) sv->dispontime);
    else
        CHECK(dev->hdisp == 1024 && dev->vdisp == 768 && dev->dispontime > 0, "the 8514 picture: %dx%d, line %llu", dev->hdisp, dev->vdisp, (unsigned long long) dev->dispontime);
    CHECK(sv->interlace == o->interlace, "interlace %d, old %d", sv->interlace, o->interlace);
    if (M32)
        CHECK(sv->dispontime == o->dispontime && sv->dispofftime == o->dispofftime, "line %llu+%llu, old %llu+%llu", (unsigned long long) sv->dispontime, (unsigned long long) sv->dispofftime,
              (unsigned long long) o->dispontime, (unsigned long long) o->dispofftime);
    else
        CHECK(dev->dispontime == ((ibm8514_t *) o->dev8514)->dispontime, "line %llu, old %llu", (unsigned long long) dev->dispontime, (unsigned long long) ((ibm8514_t *) o->dev8514)->dispontime);
    /* A VGA register write on the core leaves the accelerator's timing alone. */
    BOTH(crtc(0x13, 0x30));
    CHECK(sv->hdisp == o->hdisp && sv->dispend == o->dispend, "after CR13: %dx%d, old %dx%d", sv->hdisp, sv->dispend, o->hdisp, o->dispend);
    BOTH(accw(0x4ae8, 0x06));
    CHECK(!((ibm8514_t *) sv->dev8514)->on, "the accelerator CRTC off");
    CHECK(sv->hdisp == o->hdisp && sv->dispend == o->dispend, "back to the VGA: %dx%d, old %dx%d", sv->hdisp, sv->dispend, o->hdisp, o->dispend);
    BOTH(set_mode13());
}

/* The vertical interrupt reaches the bus with ATI36 bit 5 only. */
/* The DAC read back through 3C7h/3C9h: 3C7h = i gives entry i (VGA). */
static void
test_dac_read(void)
{
    uint8_t v[3];

    set_mode13();
    for (int i = 4; i < 10; i++) {
        out(0x3c8, i);
        out(0x3c9, i);
        out(0x3c9, i + 10);
        out(0x3c9, i + 20);
    }
    out(0x3c7, 7);
    for (int k = 0; k < 3; k++)
        v[k] = in(0x3c9);
    CHECK(v[0] == 7 && v[1] == 17 && v[2] == 27, "3C7h = 7 reads %d %d %d", v[0], v[1], v[2]);
    CHECK(in(0x3c9) == 8, "then entry 8");
    out(0x3c7, 7); /* through the RAMDAC on the Mach32: the same index set back */
    CHECK(in(0x3c8) == 8 || in(0x3c8) == 7, "3C8h after 3C7h = 7");

    if (!strcmp(card->name, "GfxUltra")) {
        /* One DAC index behind both port sets (ATI's TEST.COM, svga_out()). */
        out(0x3c7, 7);
        CHECK(in(0x2ec) == 8, "GU: 3C7h = 7, 2ECh reads %02X", in(0x2ec));
        out(0x2eb, 5);
        for (int k = 0; k < 3; k++)
            v[k] = in(0x3c9);
        CHECK(v[0] == 5 && v[1] == 15 && v[2] == 25, "GU: 2EBh = 5, 3C9h reads %d %d %d", v[0], v[1], v[2]);
        out(0x3c8, 9);
        CHECK(in(0x2ec) == 9, "GU: 3C8h = 9, 2ECh reads %02X", in(0x2ec));
    }

    /* While the accelerator's CRTC is on, 3C6h-3C9h read its palette (2EAh-2EDh). */
    set_8514();
    out(0x2ec, 3);
    out(0x2ed, 1);
    out(0x2ed, 2);
    out(0x2ed, 3);
    out(0x2eb, 3);
    for (int k = 0; k < 3; k++)
        v[k] = in(0x3c9);
    CHECK(v[0] == 1 && v[1] == 2 && v[2] == 3, "8514 on: 3C9h reads the 8514 entry 3: %d %d %d", v[0], v[1], v[2]);
    accw(0x4ae8, 0x06);
}

static void
test_irq(void)
{
    vgacore_t *c = core();

    if (legacy)
        return;
    irq2 = inta = 0;
    ati(0xb6, 0);
    c->irq_hook(sv, 1);
    CHECK(!irq2 && !inta, "ATI36 bit 5 clear: no interrupt");
    ati(0xb6, 0x20);
    c->irq_hook(sv, 1);
    if (card->dev->flags & DEVICE_PCI)
        CHECK(inta && !irq2, "PCI: INTA");
    else
        CHECK(irq2 && !inta, "IRQ 2");
    c->irq_hook(sv, 0);
    CHECK(!irq2 && !inta, "dropped");
    ati(0xb6, 0);
}

/* The core redraws only what was written: the accelerator's memory writes mark it while the VGA
   shows (VGACORE_ACCEL_MARK). */
static void
test_marks(void)
{
    uint32_t p0, p1, p2;
    const uint32_t a = 50 * 320 + 100;

    if (legacy || !M32)
        return;
    set_mode13();
    for (int i = 0; i < 256; i++) {
        out(0x3c8, i);
        out(0x3c9, i & 63);
        out(0x3c9, (i * 3) & 63);
        out(0x3c9, (i >> 2) & 63);
    }
    run_frames(2);
    p0 = pixel(200, 100);
    m->accel.ext_ge_config = (m->accel.ext_ge_config & ~0x30) | 0x10;
    mach32_write_common(a, sv->vram[a] ^ 0x5a, m, sv);
    run_frames(1);
    p1 = pixel(200, 100);
    vgacore_invalidate(sv);
    run_frames(1);
    p2 = pixel(200, 100);
    CHECK(p1 == p2 && p1 != p0, "an accelerator write alone in its frame: %06x, redrawn %06x, before %06x", p1, p2, p0);
    /* Under the accelerator's CRTC a VGA window write marks the 8514 renderer's pages. */
    accw(0x4ae8, 0x07);
    memset(sv->changedvram, 0, (sv->vram_max >> 12) + 1);
    ati(0xb0, 0x20);
    ati(0xb2, 3 << 1);
    wr(0xa1000, 0x11, 1);
    CHECK(sv->changedvram[(0x31000 >> 12)] != 0, "a VGA window write under the 8514 CRTC marks page %x", 0x31000 >> 12);
    memset(sv->changedvram, 0, (sv->vram_max >> 12) + 1);
    wr(0xa0fff, 0x2211, 2);
    CHECK(sv->changedvram[0x30] != 0 && sv->changedvram[0x31] != 0, "a word write across pages 30/31 marks both (%d %d)", sv->changedvram[0x30], sv->changedvram[0x31]);
    ati(0xb2, 0);
    ati(0xb0, 0);
    accw(0x4ae8, 0x06);
}

/* The VGA ports when the PCI Command register maps them anew, and the CRTC behind them in monochrome. */
static void
test_io_map(void)
{
#define IO_CMD(v)  mach32_pci_write(0, 0x04, 1, (v), main3)
#define IO_MISC(v) out(0x3c2, (v))
    const uint8_t misc = sv->miscout;
    uint8_t       old;

    if (!main3->pci_bus)
        return;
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
    const char *only = getenv("M32_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("M32_SHOW"))
        max_shown = atoi(getenv("M32_SHOW"));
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
    ibm8514_active = 1; /* as video_inform_card() sets it for VIDEO_FLAG_TYPE_8514 */
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        if (!main3) {
            printf("card %s: no card\n", cards[i].name);
            failures++;
            continue;
        }
        CHECK(main3->core == !legacy, "which core");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_io_map();
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        test_banks();
        test_win128();
        test_bndry();
        test_locks();
        test_counter();
        test_timing();
        test_cursor_scan();
        test_accel();
        test_dac_read();
        test_irq();
        test_marks();
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
