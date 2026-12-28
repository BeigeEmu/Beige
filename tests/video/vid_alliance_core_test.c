/*
 * Beige: tests of the Alliance ProMotion cards (src/video/vid_alliance_promotion.c: 6410, 6422,
 * AT3D/AT25, the Voodoo Rush's AT25) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real
 * vid_svga.c and the AT&T 20C498 the 6410 drives; a small bus model stands for the machine,
 * and the 3D chips (the AT3D's own engine, the Rush's SST-96) are stand-ins that only mark
 * what they would write. With "legacy" as the first argument the same cards run on the old
 * code and only the checks that hold for both run (the CPU's window and banks, the memory
 * sizing, the linear aperture, autoreset). On the core, every card also gets a twin on the old
 * code with the same registers: the picture's width, height, line period and line count are
 * compared with what the old code works out, and the picture with the memory as the chips
 * lay it out: the extended modes (XR80 bit 6
 * and depth on the AT3D, SR1C bit 2 on the 6410/6422), CR1A-CR1D, the clocks (XREC, XRF0,
 * XRF4, XRC8), the pointer (XR140-XR14D), the video windows (both designs), the colour
 * correction, interlace, the DAC's power, the interrupt and the 20C498's 8-bit DAC.
 */
#define HAVE_STDARG_H
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_alliance_promotion.c"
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
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI } };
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
static int pci_irq_calls;
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; pci_irq_calls++; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return config_memory;
    if (!strcmp(name, "texture_memory"))
        return 2;
    return 0;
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
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}

/* The Voodoo Rush's SST-96: a stand-in. Its renderer marks the pages it writes in the
   changedvram it was given (voodoo_rush_writel()); the test does the same. */
static uint8_t *rush_changed;
static int      rush_dummy;
voodoo_rush_t *voodoo_rush_init(uint8_t *vram, uint32_t vram_mask, uint8_t *changedvram, int texture_mb)
{
    (void) vram; (void) vram_mask; (void) texture_mb;
    rush_changed = changedvram;
    return (voodoo_rush_t *) &rush_dummy;
}
void voodoo_rush_close(voodoo_rush_t *rush) { (void) rush; }
void voodoo_rush_reset(voodoo_rush_t *rush) { (void) rush; }
uint32_t voodoo_rush_vsync(voodoo_rush_t *rush) { (void) rush; return 0; }
uint32_t voodoo_rush_status(voodoo_rush_t *rush, int vsync) { (void) rush; return vsync ? 0x40 : 0; }
uint32_t voodoo_rush_readl(voodoo_rush_t *rush, uint32_t addr, int vsync) { (void) rush; (void) addr; return vsync; }
void voodoo_rush_writel(voodoo_rush_t *rush, uint32_t addr, uint32_t val) { (void) rush; (void) addr; (void) val; }
void voodoo_rush_fb_written(voodoo_rush_t *rush, uint32_t addr, int len) { (void) rush; (void) addr; (void) len; }
void voodoo_rush_debug(voodoo_rush_t *rush, const char *args) { (void) rush; (void) args; }
int voodoo_rush_swap_pending(voodoo_rush_t *rush) { (void) rush; return 0; }
int voodoo_rush_busy(voodoo_rush_t *rush) { (void) rush; return 0; }

/* The AT3D's 3D engine: not here (pm3d_init gives none). */
pm3d_t *pm3d_init(svga_t *svga, uint32_t vram_mask, int gpu) { (void) svga; (void) vram_mask; (void) gpu; return NULL; }
void pm3d_close(pm3d_t *p3d) { (void) p3d; }
void pm3d_reset(pm3d_t *p3d) { (void) p3d; }
void pm3d_sync(pm3d_t *p3d) { (void) p3d; }
void pm3d_write(pm3d_t *p3d, uint32_t addr, uint8_t val) { (void) p3d; (void) addr; (void) val; }
uint8_t pm3d_read(pm3d_t *p3d, uint32_t addr) { (void) p3d; (void) addr; return 0; }
void pm3d_access_done(pm3d_t *p3d) { (void) p3d; }
uint8_t pm3d_tlut_read(pm3d_t *p3d, uint32_t off) { (void) p3d; (void) off; return 0; }
void pm3d_tlut_write(pm3d_t *p3d, uint32_t addr, uint8_t val) { (void) p3d; (void) addr; (void) val; }
void pm3d_debug(pm3d_t *p3d, const char *args) { (void) p3d; (void) args; }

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
static int io_mono_mapped;
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) iw; (void) il; (void) ow; (void) ol; (void) p;
    /* Which of the CRTC ports the card maps, by pm_in/pm_out (the old core gets 3B0h-3BFh
       from svga_out() at a mono Misc Output write). */
    if ((ib != NULL) && (ob != NULL) && (b <= 0x3b4) && ((b + s) > 0x3b5))
        io_mono_mapped++;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "6410", &pm6410_pci_device, 2 },
    { "6410-1MB", &pm6410_pci_device, 1 },
    { "6422", &pm6422_pci_device, 2 },
    { "6422-1MB", &pm6422_pci_device, 1 },
    { "AT3D", &pm_at3d_pci_device, 4 },
    { "Rush", &voodoo_rush_at25_pci_device, 4 },
};

static const card_t *card;
static int           legacy;
static pm_t         *v;     /* the card the helpers talk to */
static pm_t         *main3; /* the card under test */
static pm_t         *twin;  /* the same board on the old code (core runs only) */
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
use(pm_t *c)
{
    v  = c;
    sv = &c->svga;
}

static int
at3d(void)
{
    return v->chip >= PM_AT3D;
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

static void     out(uint16_t p, uint8_t val) { pm_out(p, val, v); }
static uint8_t  in(uint16_t p) { return pm_in(p, v); }
static void     crtc(int i, int val) { out(0x3d4, i); out(0x3d5, val); }
static uint8_t  crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(0x3da); out(0x3c0, i); out(0x3c0, val); in(0x3da); out(0x3c0, 0x20); }
static void     xr(int a, int val) { pm_xr_write(v, a, val); pm_xr_access_done(v); }
static void     xr16(int a, int val) { xr(a, val & 0xff); xr(a + 1, (val >> 8) & 0xff); }
static void     xr32(int a, uint32_t val) { xr16(a, val & 0xffff); xr16(a + 2, val >> 16); }

/* The palette through 3C8h/3C9h: a scrambled one (6 bits a colour). */
static uint8_t pal_rgb[256][3];

static void
load_pal(int kind)
{
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : (i & 63);
        pal_rgb[i][1] = kind ? (255 - i) : ((i >> 2) & 63);
        pal_rgb[i][2] = kind ? ((i * 7) & 255) : ((i * 5) & 63);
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
setup_regs(void)
{
    out(0x3c2, 0x23);
    seq(0x10, 0x12); /* unlock */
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
    load_pal(0);
}

static pm_t *
make_card(const card_t *d, int old)
{
    pm_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    pm_pci_write(0, 0x04, 1, 3, c);
    pm_pci_write(0, 0x13, 1, 0xe0, c); /* the linear aperture at E0000000h */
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
    io_mono_mapped = 0;
    main3      = make_card(d, legacy);
    /* The new core decodes 3B4h/3B5h itself: the card must map them (mode Fh lost its CRTC). */
    CHECK(legacy || (io_mono_mapped == 1), "%s: 3B4h/3B5h mapped %d times", d->name, io_mono_mapped);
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

/* ---- the extended modes ---------------------------------------------- */

/* XR80's depth codes as the drivers write them (bit 3: direct colour). */
static int
xr80_of(int bpp)
{
    switch (bpp) {
        case 4:
            return 0x01;
        case 9:
            return 0x0a;
        case 15:
            return 0x0c;
        case 16:
            return 0x0d;
        case 24:
            return 0x0e;
        case 32:
            return 0x0f;
        default:
            return 0x02;
    }
}

/* The 20C498's control register: the fourth read of 3C6h in a row opens it. */
static void
dac_ctrl(uint8_t val)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, val);
}

/* A 640x480 extended mode at bpp: 100 character clocks a line of 80 shown, 525 lines;
   offset in 8 bytes (CR13, CR1C bits 7:4), start in doublewords (CR0C/0D, CR1C 3:0). */
static void
set_mode(int bpp, int offset, uint32_t start)
{
    out(0x3c2, 0xe3);
    seq(1, 0x01);
    crtc(0x11, 0x00);
    crtc(0x00, 0x5f);
    crtc(0x01, 0x4f);
    crtc(0x02, 0x50);
    crtc(0x03, 0x82);
    crtc(0x04, 0x54);
    crtc(0x05, 0x80);
    crtc(0x06, 0x0b);
    crtc(0x07, 0x3e);
    crtc(0x08, 0x00);
    crtc(0x09, 0x40);
    crtc(0x10, 0xea);
    crtc(0x11, 0x0c);
    crtc(0x12, 0xdf);
    crtc(0x13, offset & 0xff);
    crtc(0x14, 0x00);
    crtc(0x15, 0xe7);
    crtc(0x16, 0x04);
    crtc(0x17, 0xe3);
    crtc(0x18, 0xff);
    crtc(0x0c, (start >> 8) & 0xff);
    crtc(0x0d, start & 0xff);
    crtc(0x1e, 0x01); /* no autoreset from here on */
    crtc(0x1c, ((offset >> 4) & 0xf0) | ((start >> 16) & 0x0f));
    gdc(5, 0x40);
    seq(4, 0x0e);
    seq(0x1c, 0x05);
    if (v->ramdac) {
        /* The 6410: 8-bit pixels from the chip, the 20C498 makes the wider ones. */
        xr(0x80, 0x02);
        dac_ctrl((bpp == 15) ? 0x10 | 0x04 : (bpp == 16) ? 0x30 : (bpp == 32) ? 0x50 : (bpp == 24) ? 0xe0 : 0x00);
    } else
        xr(0x80, (at3d() ? 0x40 : 0x00) | xr80_of(bpp));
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
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline,
          oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
}

static int
bytes_pp(int bpp)
{
    switch (bpp) {
        case 15:
        case 16:
            return 2;
        case 24:
            return 3;
        case 32:
            return 4;
        default:
            return 1;
    }
}

/* Pixel x of a line at byte a of memory, as the display formats have it. */
static uint32_t
mem_pixel(uint32_t a, int x, int bpp)
{
    const uint8_t *m    = sv->vram;
    const uint32_t mask = sv->vram_max - 1;

    switch (bpp) {
        case 4: {
            const uint8_t b = m[(a + (x >> 1)) & mask];
            /* The left pixel in bits 7:4, unless XR80 bit 7 swaps them. */
            const int     n = ((x & 1) ^ !!(v->xr[0x80] & 0x80)) ? (b & 0x0f) : (b >> 4);

            return pal(n);
        }
        case 9:
            return t332[m[(a + x) & mask]] & 0xffffff;
        case 15:
            return t15[m[(a + x * 2) & mask] | (m[(a + x * 2 + 1) & mask] << 8)] & 0xffffff;
        case 16:
            return t16[m[(a + x * 2) & mask] | (m[(a + x * 2 + 1) & mask] << 8)] & 0xffffff;
        case 24:
            return (m[(a + x * 3 + 2) & mask] << 16) | (m[(a + x * 3 + 1) & mask] << 8) | m[(a + x * 3) & mask];
        case 32:
            return (m[(a + x * 4 + 2) & mask] << 16) | (m[(a + x * 4 + 1) & mask] << 8) | m[(a + x * 4) & mask];
        default:
            return pal(m[(a + x) & mask]);
    }
}

/* The picture's w x h pixels against memory from start (bytes) with step bytes a line. */
static void
picture(int bpp, uint32_t start, uint32_t step, int w, int h, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y += 7)
        for (int x = 0; x < w; x += 3) {
            const uint32_t e = mem_pixel(start + (uint32_t) y * step, x, bpp);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s: pixel %d,%d is %06x, the memory's %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
}

static void
test_formats(void)
{
    static const int depths[] = { 8, 15, 16, 24, 32, 9, 4 };

    for (unsigned i = 0; i < sizeof(depths) / sizeof(depths[0]); i++) {
        const int bpp    = depths[i];
        const int bypp   = bytes_pp(bpp);
        const int offset = (bpp == 4) ? 40 : ((640 * bypp) / 8);
        char      what[64];

        if (v->ramdac && ((bpp == 9) || (bpp == 4)))
            continue; /* the 6410's modes come from its DAC */
        if (!at3d() && !v->ramdac && ((bpp == 9) || (bpp == 4)))
            continue; /* not known on the 6422: only the AT3D's formats */
        sprintf(what, "%d bpp", bpp);
        BOTH(set_mode(bpp, offset, 0x100));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        if ((bpp != 9) && (bpp != 4))
            compare_old(what);
        picture(bpp, 0x400, (uint32_t) offset * 8, 640, 480, what);
    }
    /* XR80 bit 7 swaps the nibbles of the packed 4-bit mode (AT3D). */
    if (at3d()) {
        set_mode(4, 40, 0x100);
        xr(0x80, 0xc1);
        run_frames(2);
        picture(4, 0x400, 40 * 8, 640, 480, "4 bpp, XR80 bit 7");
    }
    /* The extended modes count in doublewords whatever CR14/CR17 say. */
    set_mode(8, 80, 0x100);
    crtc(0x17, 0xa3); /* word mode */
    run_frames(2);
    picture(8, 0x400, 640, 640, 480, "8 bpp, CR17 word mode");
    crtc(0x17, 0xeb); /* count by 2 */
    run_frames(2);
    picture(8, 0x400, 640, 640, 480, "8 bpp, CR17 bit 3");
    crtc(0x17, 0xe3);
    crtc(0x14, 0x20); /* count by 4 */
    run_frames(2);
    picture(8, 0x400, 640, 640, 480, "8 bpp, CR14 bit 5");
    crtc(0x14, 0x00);
    /* AR10 bit 0 clear (text): no extended pixels whatever SR1C and XR80 hold, as the
       6410/6422 Windows driver's full-screen DOS box needs. */
    {
        vgacore_t *tc = (vgacore_t *) sv->vgacore;

        set_mode(16, 160, 0);
        attr(0x10, 0x41);
        run_frames(1);
        CHECK(pm_core_bpp(v) && pm_ext_bpp(v), "AR10 41h: not extended (%d, %d)", pm_core_bpp(v), pm_ext_bpp(v));
        attr(0x10, 0x0c);
        run_frames(1);
        CHECK(!pm_core_bpp(v) && !pm_ext_bpp(v) && (!tc || !tc->ext.hicolor), "AR10 0Ch: still extended (%d, %d)",
              pm_core_bpp(v), pm_ext_bpp(v));
        attr(0x10, 0x41);
        crtc(0x1c, 0x00);
        seq(0x1c, 0x00);
        xr(0x80, 0x00);
        if (v->ramdac)
            dac_ctrl(0x00);
    }
    /* SR1C bit 2 clear: a VGA mode whatever XR80 holds (the BIOSes leave it set). */
    if (!v->ramdac) {
        vgacore_t *c = (vgacore_t *) sv->vgacore;

        set_mode(16, 160, 0);
        seq(0x1c, 0x00);
        run_frames(1);
        CHECK(!c->ext.hicolor && !c->ext.dword && !c->ext.packed, "SR1C bit 2 clear, XR80 %02x: still extended", v->xr[0x80]);
        /* A 16-colour mode with the blank starting on the last display character, as the
           BIOSes' 104h/106h have it (CR02 = CR01): all 640 dots still shown. */
        gdc(5, 0x00);
        seq(4, 0x06);
        crtc(0x02, 0x4f);
        run_frames(2);
        CHECK(c->act_w == 640, "CR02 = CR01: %d dots shown, not 640", c->act_w);
        crtc(0x02, 0x50);
        seq(4, 0x0e);
        gdc(5, 0x40);
    }
    /* Past CR13: the offset's bits 11:8 in CR1C 7:4, the start's 19:16 in 3:0. */
    BOTH(set_mode(8, 0x150, 0x12345));
    run_frames(2);
    picture(8, 0x12345 * 4, 0x150 * 8, 640, 200, "CR1C offset and start");
    BOTH(crtc(0x1c, 0x00));
    BOTH(seq(0x1c, 0x00));
    BOTH(xr(0x80, 0x00));
    if (v->ramdac)
        BOTH(dac_ctrl(0x00));
}

/* The start address is taken at vertical retrace: a flip shows from the next frame on. */
static void
test_start(void)
{
    set_mode(8, 80, 0);
    run_frames(2);
    picture(8, 0, 640, 640, 480, "start 0");
    run_lines(100);
    crtc(0x0c, 0x01);
    crtc(0x0d, 0x00);
    crtc(0x1c, 0x05 | 0x00);
    run_lines(10);
    CHECK(pixel(0, 50) == mem_pixel(50 * 640, 0, 8), "a flip mid-frame shows at once");
    run_frames(2);
    picture(8, (0x50100u) * 4, 640, 640, 480, "after a flip");
    crtc(0x1c, 0x00);
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
}

/* CR1A and CR1B: the counts' high bits; the old code has the total and display end. */
static void
test_ext_counts(void)
{
    vgacore_t *c = (vgacore_t *) main3->svga.vgacore;
    int        vt;
    int        ht;

    BOTH(set_mode(8, 80, 0));
    run_frames(1);
    vt = c->vtotal;
    ht = c->htotal;
    BOTH(crtc(0x1a, 0x01));
    BOTH(crtc(0x1b, 0x01));
    run_frames(1);
    CHECK(c->vtotal == vt + 0x400, "CR1A bit 0: %d lines, not %d", c->vtotal, vt + 0x400);
    CHECK(c->htotal == ht + 0x100, "CR1B bit 0: %d characters, not %d", c->htotal, ht + 0x100);
    compare_old("CR1A/CR1B totals");
    BOTH(crtc(0x1a, 0x00));
    BOTH(crtc(0x1b, 0x00));
    run_frames(1);
    {
        const int vd = c->vdispend;
        const int vb = c->vblank_start;
        const int vs = c->vsync_start;
        const int lc = c->line_compare;
        const int hb = c->hblank_start;
        const int hs = c->hsync_start;
        const int hd = c->hdispend;

        crtc(0x1a, 0x1e);
        crtc(0x1b, 0x0e);
        run_lines(2);
        CHECK(c->vdispend == vd + 0x400, "CR1A bit 1: display end %d, not %d", c->vdispend, vd + 0x400);
        CHECK(c->vblank_start == vb + 0x400, "CR1A bit 2: blank start %d, not %d", c->vblank_start, vb + 0x400);
        CHECK(c->vsync_start == vs + 0x400, "CR1A bit 3: retrace start %d, not %d", c->vsync_start, vs + 0x400);
        CHECK(c->line_compare == lc + 0x400, "CR1A bit 4: line compare %d, not %d", c->line_compare, lc + 0x400);
        CHECK(c->hdispend == hd + 0x100, "CR1B bit 1: display end %d, not %d", c->hdispend, hd + 0x100);
        CHECK(c->hblank_start == hb + 0x100, "CR1B bit 2: blank start %d, not %d", c->hblank_start, hb + 0x100);
        CHECK(c->hsync_start == hs + 0x100, "CR1B bit 3: retrace start %d, not %d", c->hsync_start, hs + 0x100);
    }
    BOTH(crtc(0x1a, 0x00));
    BOTH(crtc(0x1b, 0x00));
    /* CR1D: the last character is 0-5 dots shorter (AT3D). */
    if (at3d()) {
        const double line0 = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
        const double dot   = (double) c->char_ticks / (double) c->dots;

        crtc(0x1d, 0x03);
        run_lines(2);
        {
            const double line1 = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;

            CHECK(fabs((line0 - line1) - 3.0 * dot) < 2.0, "CR1D 3: the line %.1f dots shorter", (line0 - line1) / dot);
        }
        crtc(0x1d, 0x06); /* 11x: not valid, no change */
        run_lines(2);
        CHECK(c->line_extra == 0, "CR1D 6: %lld", (long long) c->line_extra);
        crtc(0x1d, 0x00);
    }
    crtc(0x1c, 0x00);
    BOTH(seq(0x1c, 0x00));
    BOTH(xr(0x80, 0x00));
}

/* The clocks: MISC bits 3:2 and the synthesizers. */
static void
test_clocks(void)
{
    vgacore_t *c = (vgacore_t *) main3->svga.vgacore;

    BOTH(set_mode(8, 80, 0));
    if (at3d()) {
        /* VCLK default 0 and 1 (XRF0, XRF4): what the BIOS programs, and XREC. */
        xr32(0xf0, 0x001b016c);
        xr32(0xf4, 0x002e025c);
        xr32(0xec, 0x0040030c | (2 << 2));
        out(0x3c2, 0xe3);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 28 / (2 * 8)) < 100.0, "XRF0: %.0f Hz", c->dot_clock);
        out(0x3c2, 0xe7);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 47 / (3 * 8)) < 100.0, "XRF4: %.0f Hz", c->dot_clock);
        out(0x3c2, 0xeb);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 65 / (4 * 8)) < 100.0, "MISC 10: XREC %.0f Hz", c->dot_clock);
        out(0x3c2, 0xef);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 65 / (4 * 8)) < 100.0, "MISC 11: XREC %.0f Hz", c->dot_clock);
        /* XRC8 bit 9 forces 11. */
        out(0x3c2, 0xe3);
        xr16(0xc8, 0x0200);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 65 / (4 * 8)) < 100.0, "XRC8 bit 9: %.0f Hz", c->dot_clock);
        xr16(0xc8, 0x0000);
        /* N and M are 7 bits. */
        xr32(0xec, 0x00c0830c | (2 << 2));
        out(0x3c2, 0xef);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 14318180.0 * 65 / (4 * 8)) < 100.0, "XREC bit 7: %.0f Hz", c->dot_clock);
        /* Unprogrammed: the VGA's. */
        xr32(0xf0, 0x0000000c);
        out(0x3c2, 0xe3);
        run_lines(2);
        CHECK(fabs(c->dot_clock - 25175000.0) < 100.0, "XRF0 empty: %.0f Hz", c->dot_clock);
        xr32(0xf4, 0);
        xr32(0xec, 0);
    } else if (v->chip == PM_6422) {
        BOTH(xr32(0xec, 0x0040030c | (1 << 2)));
        BOTH(out(0x3c2, 0xef));
        run_frames(1);
        CHECK(fabs(c->dot_clock - 14318180.0 * 65 / (4 * 8)) < 100.0, "XREC: %.0f Hz", c->dot_clock);
        compare_old("6422 PLL");
        BOTH(out(0x3c2, 0xe3));
        BOTH(xr32(0xec, 0));
    } else {
        BOTH(xr(0xd8, 0x02));
        BOTH(out(0x3c2, 0xef));
        run_frames(1);
        CHECK(fabs(c->dot_clock - 40568000.0) < 100.0, "XRD8 2: %.0f Hz", c->dot_clock);
        compare_old("6410 clock 2");
        BOTH(dac_ctrl(0x30)); /* 16 bpp through the 16-bit port: two clocks a pixel */
        run_frames(1);
        CHECK(fabs(c->dot_clock - 40568000.0 / 2) < 100.0, "XRD8 2 at 16 bpp: %.0f Hz", c->dot_clock);
        compare_old("6410 clock 2, 16 bpp");
        BOTH(dac_ctrl(0x00));
        BOTH(out(0x3c2, 0xe3));
        BOTH(xr(0xd8, 0));
    }
    BOTH(crtc(0x1c, 0x00));
    BOTH(seq(0x1c, 0x00));
    BOTH(xr(0x80, 0x00));
}

/* The pointer: 64x64, two bits a pixel at XR144 << 10, 16 bytes a row. */
static void
test_cursor(void)
{
    const uint32_t base = 0x1fc00;
    const int      cx   = 100;
    const int      cy   = 50;

    set_mode(8, 80, 0);
    load_pal(0);
    for (int i = 0; i < 1024; i++)
        sv->vram[base + i] = (uint8_t) ((i * 37) ^ (i >> 3));
    vgacore_invalidate(sv);
    xr16(0x144, base >> 10);
    xr(0x141, 0x21);
    xr(0x142, 0x42);
    xr(0x143, 0x63);
    xr16(0x148, cx);
    xr16(0x14a, cy);
    xr(0x14c, 0);
    xr(0x14d, 0);
    xr(0x140, 0x01);
    run_frames(2);
    {
        int bad = 0;

        for (int r = 0; r < 64; r += 3)
            for (int i = 0; i < 64; i++) {
                const int      c  = (sv->vram[base + r * 16 + (i >> 2)] >> ((i & 3) << 1)) & 3;
                const uint32_t bg = mem_pixel((uint32_t) (cy + r) * 640, cx + i, 8);
                const uint32_t e  = (c == 0) ? pal(0x42) : (c == 1) ? pal(0x21) : (c == 3) ? (bg ^ 0xffffff) : bg;

                if ((pixel(cx + i, cy + r) != e) && !bad++)
                    CHECK(0, "pointer row %d pixel %d (%d): %06x, not %06x", r, i, c, pixel(cx + i, cy + r), e);
            }
        checks++;
        CHECK(pixel(cx - 1, cy) == mem_pixel(cy * 640, cx - 1, 8), "left of the pointer");
        CHECK(pixel(cx, cy + 64) == mem_pixel((cy + 64) * 640, cx, 8), "below the pointer");
    }
    /* The 3-colour mode (XR140 bit 1): pixel 11 is XR143. */
    xr(0x140, 0x03);
    run_frames(2);
    {
        int bad = 0;

        for (int i = 0; i < 64; i++) {
            const int c = (sv->vram[base + 16 * 5 + (i >> 2)] >> ((i & 3) << 1)) & 3;

            if ((c == 3) && (pixel(cx + i, cy + 5) != pal(0x63)) && !bad++)
                CHECK(0, "3-colour pointer pixel %d: %06x, not %06x", i, pixel(cx + i, cy + 5), pal(0x63));
        }
        checks++;
    }
    /* The offsets: xoff pixels and yoff rows of the pattern left out. */
    xr(0x140, 0x01);
    xr(0x14c, 5);
    xr(0x14d, 7);
    run_frames(2);
    {
        const int      c  = (sv->vram[base + 7 * 16 + 1] >> 2) & 3; /* pattern row 7, pixel 5 */
        const uint32_t bg = mem_pixel(cy * 640, cx, 8);
        const uint32_t e  = (c == 0) ? pal(0x42) : (c == 1) ? pal(0x21) : (c == 3) ? (bg ^ 0xffffff) : bg;

        CHECK(pixel(cx, cy) == e, "pointer offsets: %06x, not %06x", pixel(cx, cy), e);
        {
            int bad = 0;

            for (int i = 0; i < 59; i++) {
                const int      pc  = (sv->vram[base + 7 * 16 + ((i + 5) >> 2)] >> (((i + 5) & 3) << 1)) & 3;
                const uint32_t pbg = mem_pixel(cy * 640, cx + i, 8);
                const uint32_t pe  = (pc == 0) ? pal(0x42) : (pc == 1) ? pal(0x21) : (pc == 3) ? (pbg ^ 0xffffff) : pbg;

                if ((pixel(cx + i, cy) != pe) && !bad++)
                    CHECK(0, "pointer X offset 5, pixel %d: %06x, not %06x", i, pixel(cx + i, cy), pe);
            }
            checks++;
            CHECK(pixel(cx + 59, cy) == mem_pixel(cy * 640, cx + 59, 8), "pointer X offset: pixel 59 past its end");
        }
        CHECK(pixel(cx, cy + 57) == mem_pixel((cy + 57) * 640, cx, 8), "pointer offsets: row 57 past its end");
    }
    /* Taken once a frame: a move mid-frame shows from the next. */
    xr(0x14c, 0);
    xr(0x14d, 0);
    run_frames(1);
    run_lines(cy + 70);
    xr16(0x14a, cy + 200);
    run_lines(100);
    CHECK(main3->shown.y == cy, "the pointer moved mid-frame: %d", main3->shown.y);
    run_frames(2);
    CHECK(main3->shown.y == cy + 200, "the pointer after a frame: %d", main3->shown.y);
    CHECK(pixel(cx - 1, cy + 200) == mem_pixel((cy + 200) * 640, cx - 1, 8), "left of the moved pointer");
    {
        const int      c  = sv->vram[base] & 3;
        const uint32_t bg = mem_pixel((cy + 200) * 640, cx, 8);
        const uint32_t e  = (c == 0) ? pal(0x42) : (c == 1) ? pal(0x21) : (c == 3) ? (bg ^ 0xffffff) : bg;

        CHECK(pixel(cx, cy + 200) == e, "the moved pointer: %06x, not %06x", pixel(cx, cy + 200), e);
    }
    /* At 16 bpp the colours are 3:3:2. */
    if (!v->ramdac) {
        set_mode(16, 160, 0);
        xr16(0x14a, cy);
        run_frames(2);
        {
            int bad = 0;

            for (int i = 0; i < 64; i++) {
                const int c = (sv->vram[base + (i >> 2)] >> ((i & 3) << 1)) & 3;

                if ((c == 0) && (pixel(cx + i, cy) != pm_cursor_color(main3, 0x42)) && !bad++)
                    CHECK(0, "16 bpp pointer pixel %d: %06x", i, pixel(cx + i, cy));
            }
            checks++;
        }
    }
    /* Off in a VGA mode (SR1C bit 2 clear). */
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    if (v->ramdac)
        dac_ctrl(0x00);
    run_frames(2);
    CHECK(!main3->shown.ena, "the pointer in a VGA mode");
    xr(0x140, 0x00);
    crtc(0x1c, 0x00);
}

/* The CPU's window: the bank (XRC0/C1, 4 KB units) in A0000h, and in B0000h/B8000h only
   in a packed chain-4 mode; the memory sizing holes of 1 MB boards. Both cores. */
static void
test_banks(void)
{
    const uint32_t bank = 0x31000 & (sv->vram_max - 1) & ~0xfffu;

    gdc(6, 0x05);
    seq(4, 0x0e);
    gdc(5, 0x40);
    xr(0xc0, (bank >> 12) & 0xff);
    xr(0xc1, (bank >> 20) & 0xff);
    CHECK(wr(0xa0123, 0x5a, 1), "no window at A0000h");
    CHECK(sv->vram[bank + 0x123] == 0x5a, "bank %05x: the write went elsewhere (%02x)", bank, sv->vram[bank + 0x123]);
    sv->vram[bank + 0x456] = 0xa7;
    CHECK(rd(0xa0456, 1) == 0xa7, "bank read: %02x", rd(0xa0456, 1));
    CHECK(rd(0xa0123, 2) == (0x5a | (sv->vram[bank + 0x124] << 8)), "bank word read");
    /* B8000h, 32 KB, packed chain 4: the bank applies. */
    gdc(6, 0x0d);
    pm_recalc_mappings(v);
    CHECK(wr(0xb8010, 0x3c, 1), "no window at B8000h");
    CHECK(sv->vram[bank + 0x10] == 0x3c, "B8000h with a bank: %02x", sv->vram[bank + 0x10]);
    /* Planar (no chain 4) at B8000h: no bank there. */
    if (!legacy) {
        seq(4, 0x06);
        seq(2, 0x01);
        gdc(5, 0x00);
        sv->vram[0x40]        = 0;
        sv->vram[bank + 0x40] = 0;
        wr(0xb8010, 0x3d, 1);
        CHECK(sv->vram[0x40] == 0x3d, "planar B8000h: plane 0 byte 10h is %02x", sv->vram[0x40]);
        CHECK(sv->vram[bank + 0x40] != 0x3d, "planar B8000h: the bank applied");
        seq(4, 0x0e);
        seq(2, 0x0f);
        gdc(5, 0x40);
    }
    /* Without a bank and SR1C bit 4: planar chain 4, no bank. */
    xr(0xc0, 0);
    xr(0xc1, 0);
    CHECK(!sv->packed_chain4, "no bank: still packed");
    gdc(6, 0x05);
    pm_recalc_mappings(v);
    /* SR1C bit 4: the VGA aperture packed without a bank. */
    seq(0x1c, 0x10);
    CHECK(sv->packed_chain4, "SR1C bit 4: not packed");
    wr(0xa0007, 0x66, 1);
    CHECK(sv->vram[7] == 0x66, "SR1C bit 4: byte 7 is %02x", sv->vram[7]);
    seq(0x1c, 0x00);
    /* SR1C bit 3: no VGA memory decoding. */
    seq(0x1c, 0x08);
    pm_recalc_mappings(v);
    CHECK(!wr(0xa0000, 1, 1), "SR1C bit 3: a window");
    seq(0x1c, 0x00);
    pm_recalc_mappings(v);
    /* Sizing: XRC4 bit 0 on a 1 MB board leaves address bit 16 empty. */
    xr(0xc0, 0x01); /* bank 4 KB: packed */
    xr(XR_MEM_CONFIG, 0x01);
    sv->vram[0x11000 + 0x20] = 0x11;
    if (v->vram_size <= 0x100000) {
        xr(0xc0, 0x10); /* 64 KB: bit 16 */
        wr(0xa0020, 0x99, 1);
        CHECK(rd(0xa0020, 1) == 0xff, "XRC4 bit 0, 1 MB: bit 16 reads %02x", rd(0xa0020, 1));
        CHECK(sv->vram[0x10020] != 0x99, "XRC4 bit 0, 1 MB: bit 16 written");
    } else {
        xr(0xc0, 0x10);
        wr(0xa0020, 0x99, 1);
        CHECK(rd(0xa0020, 1) == 0x99, "XRC4 bit 0, 2 MB: bit 16 reads %02x", rd(0xa0020, 1));
    }
    xr(XR_MEM_CONFIG, 0x00);
    /* The 6422's: XRC5 bit 0 with SR1C bit 4, the upper half of each 64-bit word. */
    if (v->chip == PM_6422) {
        xr(0xc0, 0);
        xr(XR_MEM_CONFIG + 1, 0x01);
        seq(0x1c, 0x10);
        wr(0xa0004, 0x77, 1);
        wr(0xa0003, 0x78, 1);
        if (v->vram_size <= 0x100000) {
            CHECK(rd(0xa0004, 1) == 0xff, "XRC5 bit 0, 1 MB: byte 4 reads %02x", rd(0xa0004, 1));
            CHECK(rd(0xa0003, 1) == 0x78, "XRC5 bit 0, 1 MB: byte 3 reads %02x", rd(0xa0003, 1));
        } else
            CHECK(rd(0xa0004, 1) == 0x77, "XRC5 bit 0, 2 MB: byte 4 reads %02x", rd(0xa0004, 1));
        xr(XR_MEM_CONFIG + 1, 0x00);
        seq(0x1c, 0x00);
    }
    xr(0xc0, 0);
    xr(0xc1, 0);
}

/* The linear aperture: memory at offset 0, both cores. */
static void
test_linear(void)
{
    const uint32_t lfb = 0xe0000000;

    CHECK(wr(lfb + 0x1234, 0xc3, 1), "no linear aperture");
    CHECK(sv->vram[0x1234] == 0xc3, "linear write: %02x", sv->vram[0x1234]);
    sv->vram[0x2000] = 0x81;
    CHECK(rd(lfb + 0x2000, 1) == 0x81, "linear read: %02x", rd(lfb + 0x2000, 1));
}

/* Writes the picture must show: through the window, the aperture, and the Rush's 3D chip. */
static void
test_marks(void)
{
    set_mode(8, 80, 0);
    run_frames(2);
    picture(8, 0, 640, 640, 480, "before the writes");
    wr(0xe0000000 + 100 * 640 + 10, 0x5c, 1);
    wr(0xe0000000 + 200 * 640 + 20, 0x12345678, 4);
    run_frames(1);
    CHECK(pixel(10, 100) == pal(0x5c), "the aperture's byte write: %06x", pixel(10, 100));
    CHECK(pixel(23, 200) == pal(0x12), "the aperture's dword write: %06x", pixel(23, 200));
    xr(0xc0, 0x05); /* bank 20 KB */
    wr(0xa0000 + 0x100, 0xe1, 1);
    xr(0xc0, 0);
    run_frames(1);
    picture(8, 0, 640, 640, 480, "after the writes");
    CHECK(pixel(10, 100) == pal(0x5c), "the aperture's write: %06x", pixel(10, 100));
    CHECK(pixel(0x5100 % 640, 0x5100 / 640) == pal(0xe1), "the window's write: %06x", pixel(0x5100 % 640, 0x5100 / 640));
    if (v->rush) {
        /* The SST-96 renders straight into memory and marks changedvram. */
        const uint32_t a = 300 * 640 + 33;

        sv->vram[a]          = sv->vram[a] ^ 0xff;
        rush_changed[a >> 12] = 1;
        run_frames(2);
        CHECK(pixel(33, 300) == pal(sv->vram[a]), "the 3D chip's write: %06x, not %06x", pixel(33, 300), pal(sv->vram[a]));
        CHECK(!rush_changed[a >> 12], "changedvram left marked");
    }
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    if (v->ramdac)
        dac_ctrl(0x00);
    crtc(0x1c, 0x00);
}

/* The vertical interrupt: CR11 bit 5 enables, bit 4 clears; INTA. */
static void
test_irq(void)
{
    set_mode(8, 80, 0);
    crtc(0x11, 0x0c | 0x20 | 0x10); /* bit 5 set: disabled */
    run_frames(1);
    CHECK(!v->irq_state, "an interrupt with CR11 bit 5 set");
    crtc(0x11, 0x0c);        /* bit 4 clear holds it cleared */
    crtc(0x11, 0x0c | 0x10); /* bit 5 clear: enabled; bit 4 set: latching */
    run_frames(1);
    CHECK(v->irq_state, "no interrupt at vertical retrace");
    CHECK(in(0x3c2) & 0x80, "IS0 bit 7 clear with an interrupt");
    crtc(0x11, 0x0c);
    CHECK(!v->irq_state, "CR11 bit 4 clear left the interrupt");
    crtc(0x11, 0x2c); /* disabled */
    run_frames(1);
    CHECK(!v->irq_state, "an interrupt with CR11 bit 5 set");
    crtc(0x11, 0x8c);
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    if (v->ramdac)
        dac_ctrl(0x00);
    crtc(0x1c, 0x00);
}

/* The status registers that read the retrace and the scan line. */
static void
test_status(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    set_mode(8, 80, 0);
    run_frames(1);
    run_lines(100);
    CHECK(!pm_vretrace(v), "retrace at line 100");
    CHECK(pm_scanline(v) == c->vc, "scan line %d, the core's %d", pm_scanline(v), c->vc);
    while (c->vc != (c->vsync_start + 1))
        run_lines(1);
    CHECK(pm_vretrace(v), "no retrace at line %d", c->vc);
    if (at3d())
        CHECK(pm_xr_read(v, XR_STATUS + 1) & 0x08, "XR status bit 11 clear in retrace");
    run_frames(1);
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    if (v->ramdac)
        dac_ctrl(0x00);
    crtc(0x1c, 0x00);
}

/* The 6410's 20C498: control bit 1 makes the DAC 8 bits a colour. */
static void
test_dac(void)
{
    set_mode(8, 80, 0);
    if (v->ramdac) {
        /* Loaded after the switch: in 6-bit mode the DAC keeps 6 bits. */
        dac_ctrl(0x02);
        load_pal(1);
        CHECK(sv->ramdac_type == RAMDAC_8BIT, "20C498 bit 1: %d", sv->ramdac_type);
        run_frames(2);
        CHECK(pixel(0, 0) == makecol32(pal_rgb[sv->vram[0]][0], pal_rgb[sv->vram[0]][1], pal_rgb[sv->vram[0]][2]) % 0x1000000,
              "8-bit DAC: %06x", pixel(0, 0));
        picture(8, 0, 640, 640, 480, "8-bit DAC");
        dac_ctrl(0x00);
        CHECK(sv->ramdac_type == RAMDAC_6BIT, "20C498 bit 1 clear: %d", sv->ramdac_type);
    }
    run_frames(2);
    picture(8, 0, 640, 640, 480, "6-bit DAC");
    load_pal(0);
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    crtc(0x1c, 0x00);
}

/* AT3D: interlace (XRD2 bit 0), the DAC's power (XRE4 bit 3), XRC8's overrides, the
   colour correction (XRE0 1:0) at 16 bpp. */
static void
test_at3d_bits(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (!at3d()) {
        /* The 6410/6422: interlace in the extended modes; a CR00 write ends it. */
        set_mode(8, 80, 0);
        xr(0xd2, 0x01);
        run_frames(2);
        CHECK(c->ext.ilace && (c->act_h == 480), "XRD2 bit 0: interlaced %d, %d lines shown", c->ext.ilace, c->act_h);
        crtc(0x00, 0x5f);
        run_frames(2);
        CHECK(!(v->xr[0xd2] & 0x01) && !c->ext.ilace, "a CR00 write left XRD2 %02x", v->xr[0xd2]);
        seq(0x1c, 0x00);
        xr(0x80, 0x00);
        if (v->ramdac)
            dac_ctrl(0x00);
        crtc(0x1c, 0x00);
        return;
    }
    set_mode(8, 80, 0);
    xr(0xd2, 0x01);
    run_frames(2);
    CHECK(c->ext.ilace, "XRD2 bit 0: not interlaced");
    /* The counts are the frame's: a field is half of them, the picture all 480 lines. */
    CHECK(c->vtotal == 262, "interlaced: %d lines a field, not 262", c->vtotal);
    CHECK(c->act_h == 480, "interlaced: %d lines shown, not 480", c->act_h);
    picture(8, 0, 640, 640, 480, "interlaced");
    xr(0xd2, 0x00);
    xr(0xe4, 0x08);
    run_frames(2);
    CHECK(c->ext.blank, "XRE4 bit 3: not blanked");
    xr(0xe4, 0x00);
    run_frames(2);
    CHECK(!c->ext.blank, "XRE4 bit 3 clear: blanked");
    /* XRC8 in a VGA mode: 8-dot characters, graphics, a steady cursor. */
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    seq(1, 0x00);
    xr16(0xc8, 0x04c0);
    run_lines(3);
    CHECK(c->dots == 8, "XRC8 bit 6: %d dots", c->dots);
    CHECK(c->ext.gfx, "XRC8 bit 7: text");
    CHECK(c->ext.cur_steady, "XRC8 bit 10: a blinking cursor");
    xr16(0xc8, 0x0000);
    seq(1, 0x01);
    /* The correction at 16 bpp: the picture is the memory through pm_correct(). */
    set_mode(16, 160, 0);
    xr(0xe0, (v->xr[0xe0] & ~3) | 1);
    run_frames(2);
    {
        int bad = 0;

        for (int y = 0; y < 480; y += 11)
            for (int x = 0; x < 640; x += 7) {
                const uint32_t e = pm_correct(v, 1, mem_pixel((uint32_t) y * 1280, x, 16)) & 0xffffff;

                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "corrected pixel %d,%d: %06x, not %06x", x, y, pixel(x, y), e);
            }
        checks++;
    }
    xr(0xe0, v->xr[0xe0] & ~3);
    run_frames(2);
    picture(16, 0, 1280, 640, 480, "correction off");
    seq(0x1c, 0x00);
    xr(0x80, 0x00);
    crtc(0x1c, 0x00);
}

/* Text mode 3 on both cores: the VGA itself still works through pm_out()/pm_in(). */
static void
test_vga(void)
{
    vgacore_t *c = (vgacore_t *) main3->svga.vgacore;

    BOTH(setup_regs());
    BOTH(out(0x3c2, 0x67));
    BOTH(seq(1, 0x00));
    BOTH(seq(4, 0x02));
    BOTH(gdc(5, 0x10));
    BOTH(gdc(6, 0x0e));
    BOTH(attr(0x10, 0x0c));
    BOTH(crtc(0x11, 0x00));
    BOTH(crtc(0x00, 0x5f));
    BOTH(crtc(0x01, 0x4f));
    BOTH(crtc(0x02, 0x50));
    BOTH(crtc(0x03, 0x82));
    BOTH(crtc(0x04, 0x55));
    BOTH(crtc(0x05, 0x81));
    BOTH(crtc(0x06, 0xbf));
    BOTH(crtc(0x07, 0x1f));
    BOTH(crtc(0x09, 0x4f));
    BOTH(crtc(0x10, 0x9c));
    BOTH(crtc(0x11, 0x8e));
    BOTH(crtc(0x12, 0x8f));
    BOTH(crtc(0x13, 0x28));
    BOTH(crtc(0x14, 0x1f));
    BOTH(crtc(0x15, 0x96));
    BOTH(crtc(0x16, 0xb9));
    BOTH(crtc(0x17, 0xa3));
    run_frames(2);
    compare_old("mode 3");
    CHECK(c->dots == 9, "mode 3: %d dots", c->dots);
    CHECK(crtc_in(0x13) == 0x28, "CR13 reads %02x", crtc_in(0x13));
    /* Mono addressing: CRTC at 3B4h. */
    out(0x3c2, 0x66);
    out(0x3b4, 0x13);
    CHECK(in(0x3b5) == 0x28, "3B5h CR13 reads %02x", in(0x3b5));
    out(0x3c2, 0x67);
    /* The GR index keeps all its bits: GR16h is not GR6. */
    {
        const uint8_t gr6 = sv->gdcreg[6];

        out(0x3ce, 0x16);
        out(0x3cf, gr6 ^ 0x0c);
        CHECK(sv->gdcreg[6] == gr6, "GR16h wrote GR6: %02x", sv->gdcreg[6]);
        CHECK(in(0x3cf) == 0xff, "GR16h reads %02x", in(0x3cf));
        out(0x3ce, 0x06);
        CHECK(in(0x3cf) == gr6, "GR6 reads %02x", in(0x3cf));
    }
    /* The protect bit (CR11 bit 7) holds CR0-7. */
    crtc(0x00, 0x11);
    CHECK(crtc_in(0x00) == 0x5f, "CR0 written through CR11 bit 7: %02x", crtc_in(0x00));
}

/* A reset puts the registers back; the core draws from them as they are then. */
static void
test_reset(void)
{
    set_mode(8, 80, 0);
    if (!legacy) {
        crtc(0x11, 0x0c | 0x10); /* the vertical interrupt on */
        run_frames(1);
        CHECK(in(0x3c2) & 0x80, "reset test: no interrupt before the reset");
        run_lines(100);
    }
    pm_reset(v);
    if (!legacy) {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;

        CHECK(!(in(0x3c2) & 0x80), "IS0 bit 7 after a reset");
        CHECK(c->vc == 0, "the line counter after a reset: %d", c->vc);
    }
    CHECK(v->core == !legacy, "the core after a reset");
    CHECK(v->xr[0x80] == 0, "XR80 after a reset: %02x", v->xr[0x80]);
    if (!legacy) {
        setup_regs();
        set_mode(8, 80, 0);
        run_frames(2);
        picture(8, 0, 640, 640, 480, "after a reset");
        seq(0x1c, 0x00);
        xr(0x80, 0x00);
        if (v->ramdac)
            dac_ctrl(0x00);
    }
}

int
main(int argc, char **argv)
{
    const char *only = getenv("PM_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("PM_SHOW"))
        max_shown = atoi(getenv("PM_SHOW"));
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
        test_banks();
        test_linear();
        if (!legacy) {
            fill_vram();
            test_formats();
            fill_vram();
            test_start();
            test_ext_counts();
            test_clocks();
            test_cursor();
            fill_vram();
            test_marks();
            test_irq();
            test_status();
            test_dac();
            test_at3d_bits();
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
