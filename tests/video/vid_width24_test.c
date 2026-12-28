/*
 * Beige: the picture's width in 24-bit modes on the old VGA core, card by card.
 *
 * A 24-bit pixel takes three byte clocks, so a character clock is 8/3 or 16/3 pixels. The cards'
 * old code rounded that down (2 or 5) and the blanking then cut the picture. Here the cards are
 * included as C, built on the real vid_svga.c, and given the horizontal registers of their BIOSes'
 * modes: ET4000AX, OTI-087, TVGA8900D and ATI's VGA Wonder XL24. The ET4000/W32 and the Trident 9400CXi are
 * checked in their own tests. "legacy" as the first argument puts the cards on the old core;
 * without it only the register checks that hold for both cores run.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_et4000.c"
#undef BIOS_ROM_PATH
#include "../../src/video/vid_oak_oti.c"
#include "../../src/video/vid_ati28800.c"
#define crtc_mask tvga_crtc_mask
#include "../../src/video/vid_tvga.c"
#undef crtc_mask
#include "cpu.h"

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
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_VLB } };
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
int rom_present(const char *fn) { (void) fn; return 1; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }

uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int      config_memory;
static uint32_t bios_local;
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return bios_local; }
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
{
    (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p;
}

/* Bus master and physical memory: nothing behind them. */
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

/* The paradise's other machines. */
void mca_add_to_slot(uint8_t (*rd)(uint16_t, void *), void (*wrt)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rst)(void *), void *priv, uint8_t slot)
{ (void) rd; (void) wrt; (void) fb; (void) rst; (void) priv; (void) slot; }
int rom_init_interleaved(rom_t *rom, const char *lo, const char *hi, uint32_t address, int size, int mask, int off, uint32_t flags)
{ (void) lo; (void) hi; return rom_init(rom, lo, address, size, mask, off, flags); }

/* What the three cards need beyond that. */
uint8_t mca_add(uint8_t (*read)(uint16_t port, void *priv), void (*write)(uint16_t port, uint8_t val, void *priv), uint8_t (*feedb)(void *priv), void (*reset)(void *priv), void *priv)
{ (void) read; (void) write; (void) feedb; (void) reset; (void) priv; return 0; }
void video_load_font(char *fn, int format, int offset) { (void) fn; (void) format; (void) offset; }
void ati_eeprom_load(ati_eeprom_t *eeprom, char *fn, int type) { (void) eeprom; (void) fn; (void) type; }
void ati_eeprom_write(ati_eeprom_t *eeprom, int ena, int clk, int dat) { (void) eeprom; (void) ena; (void) clk; (void) dat; }
int ati_eeprom_read(ati_eeprom_t *eeprom) { (void) eeprom; return 0; }
uint32_t mem_size;
void mem_invalidate_range(uint32_t start, uint32_t end) { (void) start; (void) end; }
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { map->exec = exec; }
void video_clamp_vram(uint64_t flags, int *vram) { (void) flags; (void) vram; }

/* ---- the walk ----------------------------------------------------------- */

static int checks;
static int failures;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond) && (failures++ < 40)) {                 \
            printf("line %d: ", __LINE__);                  \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static svga_t *sv;

static void    out(uint16_t port, uint8_t val) { sv->video_out(port, val, sv->priv); }
static uint8_t in(uint16_t port) { return sv->video_in(port, sv->priv); }
static void    idx(uint16_t port, uint8_t i, uint8_t val) { out(port, i); out(port + 1, val); }

/* The DAC's command register: behind the pixel mask after four reads of it. */
static void
dac_command(uint8_t val)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, val);
}

enum { ET4000, OAK, ATI, TVGA };

typedef struct {
    const char    *name;
    int            kind;
    const device_t *dev;
    int            local; /* the ET4000's BIOS option */
} card_t;

static const card_t cards[] = {
    { "ET4000AX", ET4000, &et4000_isa_device, ET4000_TYPE_ISA },
    { "ET4000AX, Korean", ET4000, &et4000_isa_device, ET4000_TYPE_KOREAN },
    { "ET4000AX, TriGem", ET4000, &et4000_isa_device, ET4000_TYPE_TRIGEM },
    { "ET4000AX, Kasan", ET4000, &et4000_isa_device, ET4000_TYPE_KASAN },
    { "OTI-087 ISA", OAK, &oti087_isa_device, 0 },
    { "OTI-087 VLB", OAK, &oti087_vlb_device, 0 },
    { "VGA Wonder XL24", ATI, &ati28800_wonderxl24_device, 0 },
    { "TVGA8900D", TVGA, &tvga8900d_onboard_device, 0 }
};

typedef struct {
    const char *name;
    int         kind;
    int         bpp;
    uint8_t     dac;    /* the DAC's command */
    uint8_t     ext;    /* ET4000: CR3F; OTI-087: 21h; ATI: ADh; Trident: graphics 0Fh, bit 4 for the paging mode */
    uint8_t     seq1;
    int         width;
    uint8_t     h[6]; /* CR0-CR5 */
    uint8_t     planar;
    double      khz;  /* the line rate, on both cores, where the mode is here for it */
} walk_t;

static const walk_t walk[] = {
    /* The ET4000's BIOS uses one set for its three 24-bit modes, 2Dh-2Fh. */
    { "2Eh", ET4000, 8, 0x00, 0x00, 0x01, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 } },
    { "2Eh, 16 bits", ET4000, 16, 0xc0, 0x00, 0x01, 320, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 } },
    { "2Eh, 24 bits", ET4000, 24, 0x60, 0x01, 0x01, 640, { 0x27, 0xef, 0xf2, 0x88, 0xf8, 0x98 } },
    /* The OTI-087's own true colour (5Fh), and pixels the DAC makes from bytes. */
    { "53h", OAK, 8, 0x00, 0x04, 0x01, 640, { 0x63, 0x4f, 0x50, 0x86, 0x58, 0x81 } },
    { "5Fh", OAK, 24, 0x60, 0x06, 0x01, 640, { 0x62, 0x4e, 0x50, 0x85, 0x54, 0x80 }, 0, 78000.0 / 3.0 / 824.0 },
    { "320 pixels, 24 bits", OAK, 24, 0x60, 0x04, 0x01, 320, { 0x8f, 0x77, 0x78, 0x92, 0x7c, 0x10 } },
    { "320 pixels, 16 bits", OAK, 16, 0xc0, 0x04, 0x01, 320, { 0x63, 0x4f, 0x50, 0x86, 0x58, 0x81 } },
    /* The XL24's 75h, which was right all along: the ATI cards leave the blanking out of it. */
    { "62h", ATI, 8, 0x00, 0x00, 0x01, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 } },
    { "75h", ATI, 24, 0xf0, 0x01, 0x01, 640, { 0x25, 0xef, 0xf5, 0x83, 0xf9, 0x98 } },
    /* The 8900D's 320x200 modes don't page: a byte lasts two clocks and a pixel shows twice.
       6Bh's line total is below its display's end. */
    { "5Dh", TVGA, 8, 0x00, 0x14, 0x01, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 } },
    { "13h", TVGA, 8, 0x00, 0x00, 0x01, 640, { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80 } },
    { "6Bh", TVGA, 24, 0xc0, 0x04, 0x01, 640, { 0x24, 0xef, 0xf2, 0x85, 0xf5, 0x95 } },
    { "6Ch", TVGA, 24, 0xc0, 0x1c, 0x01, 640, { 0x90, 0x77, 0x79, 0x91, 0x7b, 0x0d } },
    { "7Eh", TVGA, 15, 0xa0, 0x04, 0x01, 640, { 0xc3, 0x9f, 0xa1, 0x84, 0xa6, 0x00 } },
    /* Characters of 16 dots, the blanking's too; 70h and 71h don't double their lines, nor their pixels. */
    { "63h", TVGA, 8, 0x00, 0x0c, 0x01, 1280, { 0x62, 0x4f, 0x53, 0x04, 0x53, 0x81 }, 1 },
    { "70h", TVGA, 15, 0xa0, 0x0c, 0x01, 512, { 0x95, 0x7f, 0x82, 0x97, 0x81, 0x14 } },
    { "71h", TVGA, 16, 0xe0, 0x0c, 0x01, 512, { 0x95, 0x7f, 0x82, 0x97, 0x81, 0x14 } },
};

static void
set_mode(const walk_t *w)
{
    idx(0x3d4, 0x11, 0x00);
    for (int r = 0; r < 6; r++)
        idx(0x3d4, r, w->h[r]);
    idx(0x3d4, 0x09, ((w->kind == TVGA) && !(w->ext & 0x08)) ? 0x41 : 0x40);
    idx(0x3d4, 0x12, 0xdf);
    idx(0x3d4, 0x17, 0xc3);
    idx(0x3c4, 0x01, w->seq1);
    idx(0x3ce, 0x05, w->planar ? 0x00 : 0x40);
    idx(0x3ce, 0x06, 0x05);
    in(0x3da);
    out(0x3c0, 0x10);
    out(0x3c0, ((w->kind == TVGA) && !(w->ext & 0x10) && !w->planar) ? 0x41 : 0x01);
    out(0x3c0, 0x20);
    switch (w->kind) {
        case ET4000:
            idx(0x3d4, 0x3f, w->ext);
            break;
        case OAK:
            idx(0x3de, 0x21, w->ext);
            break;
        case TVGA:
            idx(0x3ce, 0x0f, w->ext & 0x0f);
            ((tvga_t *) sv->priv)->oldctrl2 = w->ext & 0x10;
            break;
        default:
            ((ati28800_t *) sv->priv)->regs[0xad] = w->ext;
            ((ati28800_t *) sv->priv)->regs[0xb0] = 0x20;
            break;
    }
    dac_command(w->dac);
    if (w->kind == OAK) /* clock 0Ah: 78 MHz for 5Fh */
        idx(0x3de, 0x06, 0x08);
    out(0x3c2, (w->khz > 0.0) ? 0x2b : 0x23);
    svga_recalctimings(sv);
}

int
main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    vga_legacy_core = (argc > 1) && !strcmp(argv[1], "legacy");
    config_memory   = 1024;
    TIMER_USEC      = 1ULL << 32;
    VGACONST1 = VGACONST2 = 1ULL << 32;
    video_6to8 = calloc(256, 4); video_8togs = calloc(256, 4); video_8to32 = calloc(256, 4);
    video_15to32 = calloc(65536, 4); video_16to32 = calloc(65536, 4);
    test_monitor.mon_changeframecount = 2;

    for (unsigned c = 0; c < sizeof(cards) / sizeof(cards[0]); c++) {
        const card_t *card = &cards[c];
        void         *priv;

        bios_local = card->local;
        priv       = card->dev->init(card->dev);
        sv         = (card->kind == ET4000) ? &((et4000_t *) priv)->svga : ((card->kind == OAK) ? &((oti_t *) priv)->svga :
                     ((card->kind == TVGA) ? &((tvga_t *) priv)->svga : &((ati28800_t *) priv)->svga));
        out(0x3c2, 0x23);
        out(0x3bf, 0x03); /* the ET4000's key */
        out(0x3d8, 0xa0);

        if ((card->kind == ET4000) || (card->kind == OAK)) {
            /* The SC15025's command register: after four reads of the pixel mask, and in its
               place while its bit 4 is set (the ET4000's BIOS knows the DAC by that). */
            out(0x3c6, 0xef);
            dac_command(0x10);
            CHECK(in(0x3c6) == 0x10, "%s: the DAC's open command register reads %02x", card->name, in(0x3c6));
            CHECK(in(0x3c6) == 0x10, "%s: and %02x again", card->name, in(0x3c6));
            out(0x3c6, 0x00);
            in(0x3c8);
            CHECK(in(0x3c6) == 0xef, "%s: the pixel mask reads %02x", card->name, in(0x3c6));
            out(0x3c6, 0xff);
        }
        if (card->kind == ET4000) {
            idx(0x3d4, 0x3f, 0xff);
            CHECK(in(0x3d5) == 0x95, "%s: CR3F holds %02x", card->name, in(0x3d5));
        }
        if (vga_legacy_core) {
            for (unsigned i = 0; i < sizeof(walk) / sizeof(walk[0]); i++) {
                if (walk[i].kind != card->kind)
                    continue;
                set_mode(&walk[i]);
                CHECK(sv->bpp == walk[i].bpp, "%s, %s: %d bits a pixel", card->name, walk[i].name, sv->bpp);
                CHECK(sv->hdisp == walk[i].width, "%s, %s: %d wide, not %d", card->name, walk[i].name, sv->hdisp, walk[i].width);
                CHECK((sv->htotal * sv->char_width) > (walk[i].width * (((walk[i].kind == OAK) && (walk[i].ext & 2)) ? 1 : (walk[i].bpp >> 3))), "%s, %s: a line of %d characters is too short", card->name, walk[i].name, sv->htotal);
            }
        }
        for (unsigned i = 0; i < sizeof(walk) / sizeof(walk[0]); i++) {
            const vgacore_t *c = (vgacore_t *) sv->vgacore;
            double           line;

            if ((walk[i].kind != card->kind) || (walk[i].khz == 0.0))
                continue;
            set_mode(&walk[i]);
            line = c ? ((double) c->char_ticks * c->htotal) : (sv->clock * sv->char_width * sv->htotal);
            line = cpuclock * 4294967.296 / line;
            CHECK(fabs((line / walk[i].khz) - 1.0) < 0.001, "%s, %s: %.2f kHz, not %.2f", card->name, walk[i].name, line, walk[i].khz);
        }
        card->dev->close(priv);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
