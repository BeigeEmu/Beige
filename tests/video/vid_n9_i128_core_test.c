/*
 * Beige: tests of the Number Nine Imagine 128 family (src/video/vid_n9_i128.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c and the
 * real IBM RGB52x and TI TVP3025 models; the Series 1's CL-GD5424 companion is stubbed
 * and its 3D engine is the real one, drawing on the CPU.
 * With "legacy" as the first argument the cards run on the old code and only the checks that hold for both
 * run (the VGA ports, the DAC's ports behind VGA_CTRL VDE, the status bits). On the core, each card also
 * gets a twin on the old code with the same registers: width, height, line period, line count and depth
 * are compared with what the old code works out, and the picture with the memory as the chip lays it out: the I128's CRT at 8/15/16/32 bpp (horizontal values
 * in VCLKs of the DAC's pixels a word), DB_ADR taken at the vertical blank, DB_PTCH, CRT_ZOOM's line repeat,
 * CRT_1CON's video enable, the RGB52x's indirect colour (sparse, through the palettes) and direct colour,
 * the TVP3025's true colour, the DACs' cursors, the memory windows' writes reaching the picture, which
 * picture the Series 1 and EXTVGA boards show, and the internal VGA in mode 13h.
 */
#define HAVE_STDARG_H
#include <stdarg.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_n9_i128.c"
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
const machine_t machines[] = { { .bus_flags = MACHINE_AT | MACHINE_PCI | MACHINE_VLB | MACHINE_AGP } };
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
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? config_memory : 0; }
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
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

#define MAX_MAPPINGS 1024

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
void mem_mapping_set_exec(mem_mapping_t *map, uint8_t *exec) { map->exec = exec; }
/* The VGA port range the card has registered (one handler set at a time). */
static void (*vga_ob)(uint16_t, uint8_t, void *);
static int  vga_io_lo = -1;
static int  vga_io_hi = -1;
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) ib; (void) iw; (void) il; (void) ow; (void) ol; (void) p;
    if (vga_ob && (ob == vga_ob)) {
        vga_io_lo = b;
        vga_io_hi = b + s - 1;
    }
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ow; (void) ol; (void) p;
    if (vga_ob && (ob == vga_ob))
        vga_io_lo = vga_io_hi = -1;
}

/* The I128's own outside world: the Series 1's CL-GD5424 (a bare svga_t: which
   picture shows is its override). */
static svga_t cl_svga;
static int    cl_outs;
void   *gd5424_companion_add(int vram_kb) { (void) vram_kb; memset(&cl_svga, 0, sizeof(cl_svga)); cl_svga.monitor = &test_monitor; return &cl_svga; }
uint8_t gd54xx_companion_in(uint16_t addr, void *priv) { (void) addr; (void) priv; return 0xff; }
void    gd54xx_companion_out(uint16_t addr, uint8_t val, void *priv) { (void) addr; (void) val; (void) priv; cl_outs++; }
svga_t *gd54xx_companion_svga(void *priv) { return (svga_t *) priv; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "S1", &n9_imagine128_pci_device, 4 },
    { "S2", &n9_imagine128_2_pci_device, 4 },
    { "S2-8M", &n9_imagine128_2_pci_device, 8 },
    { "S2X", &n9_imagine128_2x_pci_device, 4 },
    { "T2R", &n9_revolution3d_pci_device, 8 },
    { "T2R4", &n9_revolution4_pci_device, 16 },
    { "T2R4-AGP", &n9_revolution4_agp_device, 32 },
};

static const card_t *card;
static int           legacy;
static n9_t         *m;     /* the card the helpers talk to */
static n9_t         *main3; /* the card under test */
static n9_t         *twin;  /* the same board on the old code (core runs only) */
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
use(n9_t *c)
{
    m  = c;
    sv = &c->svga;
}

static int     s1(void) { return m->type == N9_I128; }
static int     t4(void) { return m->type == N9_T2R4; }
static int     own_vga(void) { return (m->type != N9_I128) && !m->extvga; }
static void    out(uint16_t p, uint8_t v) { n9_vga_out(p, v, m); }
static uint8_t in(uint16_t p) { return n9_vga_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void    g(uint32_t off, uint32_t v) { n9_g_write(m, off, v, 0xffffffff); }
static uint32_t g_in(uint32_t off) { return n9_g_read(m, off); }
static void    vga_ctrl(uint32_t v) { n9_cfg_write(m, 0x30, v, 0xffffffff); }

/* A DAC register: the RGB52x's index low/high and data (RS 4, 5, 6), the TVP3025's index and data
   (RS 6, 7). */
static void
dac(int idx, int v)
{
    if (s1()) {
        n9_dac_write(m, 6, idx);
        n9_dac_write(m, 7, v);
    } else {
        n9_dac_write(m, 4, idx & 0xff);
        n9_dac_write(m, 5, idx >> 8);
        n9_dac_write(m, 6, v);
    }
}

static uint8_t pal_rgb[256][3];

/* The palette through the DAC's RS 0/1 (8-bit values; a 6-bit DAC keeps the low 6). Kind 0
   scrambled, kind 1 the identity. */
static void
load_pal(int kind)
{
    n9_dac_write(m, 2, 0xff);
    n9_dac_write(m, 0, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : ((i * 7 + 3) & 0xff);
        pal_rgb[i][1] = kind ? i : ((i * 13 + 5) & 0xff);
        pal_rgb[i][2] = kind ? i : (255 - i);
        for (int k = 0; k < 3; k++)
            n9_dac_write(m, 1, pal_rgb[i][k]);
    }
}

static int dac8 = 1;

static int
pal_part(int i, int k)
{
    return dac8 ? pal_rgb[i][k] : (int) t6[pal_rgb[i][k] & 63];
}

static uint32_t
pal(int i)
{
    return (uint32_t) ((pal_part(i, 0) << 16) | (pal_part(i, 1) << 8) | pal_part(i, 2));
}

static n9_t *
make_card(const card_t *d, int old)
{
    n9_t *c;

    config_memory   = d->memory;
    vga_legacy_core = old;
    c               = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    n9_pci_write(0, 0x04, 1, 0x03, c);
    return c;
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < m->vram_size; i++)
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

/* To the start of a frame, then n whole frames. */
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

/* To line vc of the frame. */
static void
run_to(int vc)
{
    vgacore_t *c     = (vgacore_t *) sv->vgacore;
    int        guard = 0;

    while ((c->vc != vc) && (guard++ < 10000))
        run_lines(1);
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
    const int    oldh    = o->dispend * ((twin->hzoom > 0) ? 1 : 1);

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == (oldh << (c->ext.ilace ? 1 : 0)) * (c->dscan ? 1 : 1), "%s: %d high, the old code %d", what, c->act_h, oldh);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what,
          newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("N9_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

static int      mode_w;
static int      mode_h;
static int      mode_bpp;
static int      mode_bytes;
static uint32_t mode_pitch;
static uint32_t mode_start;

/* The DAC's depth and pixel path: direct colour, or (indirect) through the palettes. */
static void
dac_depth(int bpp, int indirect)
{
    if (s1()) {
        /* MCR1 (18h): 80h pseudo colour; 0n direct, 4n true colour: n 4 555, 5 565, 6 8888. */
        int v = (bpp == 8) ? 0x80 : (bpp == 15) ? 0x04 : (bpp == 16) ? 0x05 : 0x06;

        if ((bpp > 8) && indirect)
            v |= 0x40;
        dac(0x18, v);
        dac(0x19, 0x00);
        dac(0x1e, dac8 ? 0x08 : 0x00);
        return;
    }
    /* Pixel Format (0Ah) 3 8, 4 16, 6 32; 16 BPP Control (0Ch) bits 7:6 DCOL (00 indirect,
       11 direct), bit 2 LIN, bit 1 565; 32 BPP Control (0Eh) bits 1:0 DCOL. */
    dac(0x0a, (bpp == 8) ? 3 : (bpp <= 16) ? 4 : 6);
    dac(0x0c, (indirect ? 0x00 : 0xc4) | ((bpp == 16) ? 0x02 : 0x00));
    dac(0x0e, indirect ? 0x00 : 0x03);
    dac(0x71, 0x01 | (dac8 ? 0x04 : 0x00));
}

/* A mode of the I128's own CRT: w x h at bpp from start, pitch bytes a line. */
static void
mode_full(int w, int h, int bpp, uint32_t start, uint32_t pitch, int indirect)
{
    int ppc;

    mode_w     = w;
    mode_h     = h;
    mode_bpp   = bpp;
    mode_bytes = (bpp + 7) / 8;
    mode_pitch = pitch;
    mode_start = start;
    vga_ctrl(0);
    if (s1()) {
        /* Output clock select (1Bh): V field 2 (four pixels a VCLK); the pixel PLL (1Ah 05h):
           N, M, P = 10, 20, 2 (52.5 MHz). */
        dac(0x1b, 0x10);
        dac(0x1a, 0x05);
        dac(0x2c, 0x00);
        dac(0x2d, 10);
        dac(0x2d, 20);
        dac(0x2d, 2);
    } else {
        /* Misc Control 1 (70h): a 64-bit pixel port; PLL 22h: DF 4, VCO count 16. */
        dac(0x70, 0x01);
        dac(0x10, 0x00);
        dac(0x22, 0x40 | 16);
    }
    dac_depth(bpp, indirect);
    ppc = n9_pixels_per_vclk(m, bpp);
    g(G_CRT_HAC, w / ppc);
    g(G_CRT_HBL, 160 / ppc);
    g(G_CRT_HFP, 16 / ppc);
    g(G_CRT_HS, 64 / ppc);
    g(G_CRT_VAC, h);
    g(G_CRT_VBL, 40);
    g(G_CRT_VFP, 3);
    g(G_CRT_VS, 4);
    g(G_CRT_ZOOM, 0);
    g(G_DB_PTCH, pitch);
    g(G_DB_ADR, start);
    g(G_CRT_2CON, 0x100);
    g(G_CRT_1CON, 0x70);
}

static void
mode(int w, int h, int bpp)
{
    mode_full(w, h, bpp, 0, (uint32_t) (w * ((bpp + 7) / 8)), 0);
}

static uint32_t
vram_at(uint32_t a)
{
    return sv->vram[a & m->vram_mask];
}

static uint32_t
raw_at(uint32_t a, int bytes)
{
    uint32_t v = 0;

    for (int i = 0; i < bytes; i++)
        v |= vram_at(a + i) << (i * 8);
    return v;
}

/* The colour of the pixel at x, y of the I128's picture. */
static int ind; /* the mode's pixels go through the palettes */

static uint32_t
expect(int x, int y)
{
    const uint32_t a = mode_start + (uint32_t) y * mode_pitch + (uint32_t) (x * mode_bytes);
    const uint32_t v = raw_at(a, mode_bytes);

    if (mode_bpp == 8)
        return pal(v & 0xff);
    if (ind) {
        int ri;
        int gi;
        int bi;

        if (mode_bpp == 16) {
            ri = (v >> 8) & 0xf8;
            gi = (v >> 3) & 0xfc;
            bi = (v << 3) & 0xf8;
            if (ind == 2) { /* ZIB/LIN set: the top bits repeated (inferred) */
                ri |= ri >> 5;
                gi |= gi >> 6;
                bi |= bi >> 5;
            }
        } else if (mode_bpp == 15) {
            ri = (v >> 7) & 0xf8;
            gi = (v >> 2) & 0xf8;
            bi = (v << 3) & 0xf8;
        } else {
            ri = (v >> 16) & 0xff;
            gi = (v >> 8) & 0xff;
            bi = v & 0xff;
        }
        return (uint32_t) ((pal_part(ri, 0) << 16) | (pal_part(gi, 1) << 8) | pal_part(bi, 2));
    }
    if (mode_bpp == 15)
        return t15[v & 0x7fff] & 0xffffff;
    if (mode_bpp == 16)
        return t16[v & 0xffff] & 0xffffff;
    return v & 0xffffff;
}

static int
check_picture(const char *what, int step)
{
    int bad = 0;

    for (int y = 0; y < mode_h; y += step) {
        for (int x = 0; x < mode_w; x += step) {
            const uint32_t want = expect(x, y);
            const uint32_t got  = pixel(x, y);

            if (want != got) {
                if (!bad)
                    CHECK(0, "%s: (%d,%d) %06X, want %06X", what, x, y, got, want);
                bad++;
            }
        }
    }
    CHECK(!bad, "%s: %d pixels wrong", what, bad);
    return bad;
}

/* ---- the tests ---------------------------------------------------------- */

/* The VGA's ports (both cores): CRTC index 6 bits, 20h-3Fh decode nothing; the DAC's ports only
   with VGA_CTRL VDE. */
static void
test_regs(void)
{
    if (!own_vga())
        return;
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX);
    out(0x3c2, 0x23);
    crtc(0x13, 0x5a);
    CHECK(crtc_in(0x13) == 0x5a, "CR13 reads %02X", crtc_in(0x13));
    out(0x3d4, 0x53);
    CHECK(in(0x3d4) == 0x13, "CRTC index %02X, want 13 (6 bits)", in(0x3d4));
    CHECK(crtc_in(0x13) == 0x5a, "CR53 is CR13");
    crtc(0x25, 0x77);
    CHECK(crtc_in(0x25) == 0xff, "CR25 reads %02X, want FF", crtc_in(0x25));
    seq(0x02, 0x0f);
    out(0x3c4, 0x02);
    CHECK((in(0x3c5) & 0x0f) == 0x0f, "SR02 reads %02X", in(0x3c5));

    /* The DAC: palette entry 5 through 3C8/3C9 with VDE, nothing without. */
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX | VC_VDE);
    out(0x3c8, 5);
    out(0x3c9, 0x11);
    out(0x3c9, 0x22);
    out(0x3c9, 0x33);
    out(0x3c7, 5);
    CHECK((in(0x3c9) & 0x3f) == 0x11, "palette 5 red");
    CHECK((in(0x3c9) & 0x3f) == 0x22, "palette 5 green");
    CHECK((in(0x3c9) & 0x3f) == 0x33, "palette 5 blue");
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX);
    out(0x3c8, 5);
    out(0x3c9, 0x01);
    out(0x3c9, 0x02);
    out(0x3c9, 0x03);
    CHECK(in(0x3c9) == 0xff, "3C9 without VDE reads %02X", in(0x3c9));
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX | VC_VDE);
    out(0x3c7, 5);
    CHECK((in(0x3c9) & 0x3f) == 0x11, "palette 5 kept without VDE");

    /* The mono CRTC (3B4/3B5, Misc bit 0 clear): on the new core the card itself must take
       3B0h-3BFh, as nothing else maps them (the old svga code moves its own handler there). */
    if (!legacy) {
        CHECK((vga_io_lo == 0x3b0) && (vga_io_hi == 0x3df), "VGA ports %03X-%03X, want 3B0-3DF", vga_io_lo, vga_io_hi);
        out(0x3c2, 0x22);
        out(0x3b4, 0x13);
        out(0x3b5, 0x28);
        CHECK(sv->crtc[0x13] == 0x28, "CR13 through 3B5 reads %02X", sv->crtc[0x13]);
        out(0x3c2, 0x23);
    }
    vga_ctrl(0);
}

/* DB_ADR's VS bit and CRT_LCNT (on the core: the beam). */
static void
test_status(void)
{
    vgacore_t *c;

    mode(640, 480, 8);
    if (legacy)
        return;
    c = (vgacore_t *) sv->vgacore;
    run_frames(1);
    run_to(100);
    CHECK(g_in(G_DB_ADR) & 0x20000000, "VS in the active lines");
    CHECK(g_in(G_CRT_LCNT) == (uint32_t) (100 + 40), "LCNT %u at line 100, want 140", g_in(G_CRT_LCNT));
    run_to(485);
    CHECK(!(g_in(G_DB_ADR) & 0x20000000), "VS clear in the blank");
    CHECK(g_in(G_CRT_LCNT) == 5, "LCNT %u at line 485, want 5", g_in(G_CRT_LCNT));
    (void) c;
}

static void
test_depths(void)
{
    static const struct {
        int w, h, bpp;
    } modes[] = {
        { 640, 480, 8 },  { 800, 600, 8 },   { 1024, 768, 8 }, { 640, 480, 15 }, { 800, 600, 16 },
        { 1024, 768, 16 }, { 640, 480, 32 }, { 1152, 864, 8 }, { 1280, 1024, 8 },
    };
    char what[64];

    for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        if (((uint32_t) modes[i].w * modes[i].h * ((modes[i].bpp + 7) / 8)) > main3->vram_size)
            continue;
        for (int d8 = 0; d8 < 2; d8++) {
            snprintf(what, sizeof(what), "%dx%d %d bpp %s DAC", modes[i].w, modes[i].h, modes[i].bpp, d8 ? "8-bit" : "6-bit");
            dac8 = d8;
            ind  = 0;
            BOTH(mode(modes[i].w, modes[i].h, modes[i].bpp));
            BOTH(load_pal(0));
            compare_old(what);
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            run_frames(2);
            check_picture(what, 7);
        }
    }
    dac8 = 1;
}

/* Indirect colour: 15/16/32 bpp through the palettes, each field indexing its palette from the
   top bits (sparse, the low bits 0); the TVP3025's true colour. Contiguous addressing shows direct. */
static void
test_indirect(void)
{
    static const int bpps[] = { 15, 16, 32 };
    char             what[64];

    dac8 = 1;
    for (unsigned i = 0; i < 3; i++) {
        snprintf(what, sizeof(what), "640x480 %d bpp indirect", bpps[i]);
        /* The T2R4's own DAC: 15/16 bpp direct whatever 0Ch says (inferred). */
        const int want = (t4() && (bpps[i] <= 16)) ? 0 : 1;

        ind = want;
        mode_full(640, 480, bpps[i], 0, 640 * ((bpps[i] + 7) / 8), 1);
        load_pal(0);
        run_frames(2);
        CHECK(((vgacore_t *) sv->vgacore)->ext.hicolor_lut == want, "%s: hicolor_lut %d", what, ((vgacore_t *) sv->vgacore)->ext.hicolor_lut);
        check_picture(what, 5);
    }
    if (!s1()) {
        /* 16 bpp sparse with ZIB/LIN set (Number Nine's Win9x driver: 06h): the low index bits
           repeat the top ones (hicolor_lut 2; inferred). */
        ind = t4() ? 0 : 2;
        mode_full(640, 480, 16, 0, 1280, 1);
        dac(0x0c, 0x06);
        load_pal(0);
        run_frames(2);
        CHECK(((vgacore_t *) sv->vgacore)->ext.hicolor_lut == ind, "16 bpp LIN: hicolor_lut %d", ((vgacore_t *) sv->vgacore)->ext.hicolor_lut);
        check_picture("16 bpp sparse LIN", 5);
        /* Contiguous (SPR/CNT 1): shown direct (open item). */
        ind = 0;
        mode_full(640, 480, 16, 0, 1280, 1);
        dac(0x0c, 0x03);
        load_pal(0);
        run_frames(2);
        check_picture("16 bpp contiguous", 9);
    }
    ind = 0;
}

/* The start and the pitch; DB_ADR waits for the vertical blank (a write in the active lines shows
   the next frame, one in the blank before the sync this one). */
static void
test_start(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    dac8 = 1;
    ind  = 0;
    BOTH(mode_full(640, 400, 8, 0x12340, 1024, 0));
    BOTH(load_pal(0));
    compare_old("640x400 pitch 1024");
    run_frames(2);
    check_picture("start 12340h pitch 1024", 3);

    run_frames(1);
    run_to(100);
    g(G_DB_ADR, 0x40000);
    CHECK(g_in(G_DB_ADR) & 0x80000000, "AS set while waiting");
    run_to(399);
    run_lines(c->vtotal - 399 + 10);
    CHECK(!(g_in(G_DB_ADR) & 0x80000000), "AS clear after the blank");
    run_frames(1);
    mode_start = 0x40000;
    check_picture("DB_ADR 40000h after the blank", 3);

    run_to(402);
    g(G_DB_ADR, 0x80000);
    run_frames(1);
    mode_start = 0x80000;
    check_picture("DB_ADR 80000h written in the blank", 3);

    g(G_DB_PTCH, 2048);
    mode_pitch = 2048;
    run_frames(2);
    check_picture("DB_PTCH 2048", 3);
}

/* Writes through memory window 0 reach the picture. */
static void
test_window(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    dac8 = 1;
    ind  = 0;
    mode(640, 480, 8);
    load_pal(0);
    run_frames(2);
    check_picture("before the window writes", 11);
    m->wregs[0x00 >> 2] = 0;
    m->wregs[0x08 >> 2] = 0x0d;
    m->wregs[0x0c >> 2] = 0;
    m->wregs[0x10 >> 2] = 0;
    m->wregs[0x24 >> 2] = 0xffffffff;
    for (int y = 0; y < 480; y += 37)
        for (int x = 0; x < 640; x += 4)
            n9_mw_writel((uint32_t) (y * 640 + x), 0x01020304u * (uint32_t) (x + y), &m->mw[0]);
    for (int x = 0; x < 640; x++)
        n9_mw_writeb((uint32_t) (300 * 640 + x), (uint8_t) (x * 3), &m->mw[0]);
    run_frames(1);
    check_picture("window writes", 1);
    (void) c;
}

/* CRT_ZOOM: n + 1 lines a row; CRT_1CON bit 6 off blanks. */
static void
test_zoom(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    dac8 = 1;
    ind  = 0;
    for (int z = 1; z <= 3; z++) {
        char what[48];
        int  bad = 0;

        snprintf(what, sizeof(what), "CRT_ZOOM %d", z);
        BOTH(mode(640, 480, 8));
        BOTH(load_pal(0));
        BOTH(g(G_CRT_ZOOM, z));
        compare_old(what);
        run_frames(2);
        for (int y = 0; y < 480; y += 3)
            for (int x = 0; x < 640; x += 7)
                if (pixel(x, y) != expect(x, y / (z + 1)))
                    bad++;
        CHECK(!bad, "%s: %d pixels wrong", what, bad);
    }
    mode(640, 480, 8);
    load_pal(0);
    g(G_CRT_1CON, 0x30);
    run_frames(2);
    CHECK(c->ext.blank, "CRT_1CON bit 6 clear: blank");
    CHECK(pixel(100, 100) == 0 && pixel(600, 400) == 0, "blank picture %06X %06X", pixel(100, 100), pixel(600, 400));
    g(G_CRT_1CON, 0x70);
}

/* The DAC's cursor: RGB52x (three colours, 32x32 and 64x64), TVP3025 (three colours, 64x64). */
static void
test_cursor(void)
{
    static const uint32_t col[3] = { 0xff0000, 0x00ff00, 0x0000ff };
    const int             cx = 200, cy = 150;

    dac8 = 1;
    ind  = 0;
    for (int big = 0; big < 2; big++) {
        const int size = (s1() || big) ? 64 : 32;
        int       bad  = 0;

        mode(640, 480, 8);
        load_pal(0);
        if (s1()) {
            /* Cursor colours 0 (23h-25h) and 1 (26h-28h); the cursor RAM through 08h/09h/0Ah (16
               bytes a row, 2 bits a pixel, the first in bits 7:6); CCR 06h bit 6 on; origin 04h/05h
               0, so the crosshair (00h-03h) is the sprite's top left (TVP3020 2.5.3). */
            for (int k = 0; k < 3; k++) {
                dac(0x23 + k, (col[0] >> (16 - 8 * k)) & 0xff);
                dac(0x26 + k, (col[1] >> (16 - 8 * k)) & 0xff);
            }
            dac(0x08, 0);
            dac(0x09, 0);
            for (int i = 0; i < 1024; i++)
                dac(0x0a, (i & 1) ? 0x1b : 0xe4);
            dac(0x04, 0);
            dac(0x05, 0);
            dac(0x06, 0x40);
            dac(0x00, cx & 0xff);
            dac(0x01, cx >> 8);
            dac(0x02, cy & 0xff);
            dac(0x03, cy >> 8);
        } else {
            for (int k = 0; k < 3; k++) {
                dac(0x40 + k * 3, col[k] >> 16);
                dac(0x41 + k * 3, (col[k] >> 8) & 0xff);
                dac(0x42 + k * 3, col[k] & 0xff);
            }
            /* Cursor data: 2 bits a pixel, the first pixel in bits 1:0: pixel i of every row
               colour (i % 3) + 1. */
            for (int r = 0; r < size; r++)
                for (int b = 0; b < size / 4; b++) {
                    int v = 0;

                    for (int p = 0; p < 4; p++)
                        v |= (((b * 4 + p) % 3) + 1) << (p * 2);
                    dac(0x100 + r * (size / 4) + b, v);
                }
            dac(0x35, 0);
            dac(0x36, 0);
            dac(0x30, (size == 64) ? 0x05 : 0x01);
            dac(0x31, cx & 0xff);
            dac(0x32, cx >> 8);
            dac(0x33, cy & 0xff);
            dac(0x34, cy >> 8);
        }
        run_frames(2);
        if (s1()) {
            /* What the model's cursor_line draws for the same position, compared pixel by pixel. */
            for (int y = cy - 2; y < cy + size + 2; y++) {
                uint32_t line[64 + 8];
                int      row = y - sv->dac_hwcursor_latch.y;

                for (int i = 0; i < size; i++)
                    line[i] = expect(sv->dac_hwcursor_latch.x + i, y);
                if ((row >= 0) && (row < size))
                    tvp3020_cursor_line(sv, row, 0, line, size);
                for (int i = 0; i < size; i++)
                    if (pixel(sv->dac_hwcursor_latch.x + i, y) != (line[i] & 0xffffff)) {
                        if (!bad)
                            CHECK(0, "TVP cursor: (%d,%d) %06X want %06X", sv->dac_hwcursor_latch.x + i, y,
                                  pixel(sv->dac_hwcursor_latch.x + i, y), line[i]);
                        bad++;
                    }
            }
            CHECK(sv->dac_hwcursor_latch.ena, "TVP cursor on");
        } else {
            for (int y = cy - 2; y < cy + size + 2; y++)
                for (int x = cx - 2; x < cx + size + 2; x++) {
                    const int      in_c = (x >= cx) && (x < cx + size) && (y >= cy) && (y < cy + size);
                    const uint32_t want = in_c ? col[(x - cx) % 3] : expect(x, y);

                    if (pixel(x, y) != want) {
                        if (!bad)
                            CHECK(0, "cursor %d: (%d,%d) %06X want %06X", size, x, y, pixel(x, y), want);
                        bad++;
                    }
                }
        }
        CHECK(!bad, "cursor %d: %d pixels wrong", size, bad);
        if (s1()) {
            CHECK((sv->dac_hwcursor_latch.x == cx) && (sv->dac_hwcursor_latch.y == cy), "TVP cursor at %d,%d", sv->dac_hwcursor_latch.x, sv->dac_hwcursor_latch.y);
            dac(0x06, 0x00);
            break;
        }
        dac(0x30, 0x00);
    }
    run_frames(1);
    check_picture("cursor off", 5);
}

/* Series 1 and EXTVGA: the CL-GD5424's picture (TVP3025 pass-through, RGB526 PORT SEL clear) or the
   I128's; the other kept from drawing. */
static void
test_pictures(void)
{
    if (own_vga())
        return;
    if (s1()) {
        dac(0x18, 0x80);
        dac(0x19, 0x98);
    } else
        dac(0x71, 0x00);
    svga_recalctimings(sv);
    CHECK(sv->override == 1, "VGA shown: the I128's override %d", sv->override);
    CHECK(cl_svga.override == 0, "VGA shown: the CL-GD5424's override %d", cl_svga.override);
    mode(640, 480, 8);
    svga_recalctimings(sv);
    CHECK(sv->override == 0, "GUI shown: the I128's override %d", sv->override);
    CHECK(cl_svga.override == 1, "GUI shown: the CL-GD5424's override %d", cl_svga.override);
}

/* The internal VGA in mode 13h: A0000h through the core, its palette through VDE. */
static void
test_vga(void)
{
    const uint8_t crtc13[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f, 0x00, 0x41, 0x00, 0x00, 0x00,
                                 0x00, 0x00, 0x00, 0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff };
    int           bad      = 0;

    if (!own_vga())
        return;
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX | VC_VDE);
    dac(0x71, 0x00);
    out(0x3c2, 0x63);
    seq(0, 3);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(3, 0x00);
    seq(4, 0x0e);
    crtc(0x11, 0x00);
    for (int i = 0; i < 25; i++)
        crtc(i, crtc13[i]);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    attr(0x13, 0x00);
    attr(0x14, 0x00);
    dac8 = 0;
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = i & 63;
        pal_rgb[i][1] = (i >> 2) & 63;
        pal_rgb[i][2] = (i * 5) & 63;
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
    for (int i = 0; i < 320 * 200; i++)
        vgacore_write(0xa0000 + i, (uint8_t) (i * 7 + (i >> 8)), sv);
    run_frames(2);
    for (int y = 0; y < 400; y += 3)
        for (int x = 0; x < 640; x += 5) {
            const int      i    = (y / 2) * 320 + x / 2;
            const uint32_t want = pal((uint8_t) (i * 7 + (i >> 8)));

            if (pixel(x, y) != want) {
                if (!bad)
                    CHECK(0, "mode 13h (%d,%d) %06X want %06X", x, y, pixel(x, y), want);
                bad++;
            }
        }
    CHECK(!bad, "mode 13h: %d pixels wrong", bad);
    CHECK(vgacore_read(0xa0000 + 1234, sv) == (uint8_t) (1234 * 7 + (1234 >> 8)), "A0000h reads back");
    dac8 = 1;
    vga_ctrl(0);
}

/* Beige: from a reset, a memory window decodes as much as its BAR asks for: at 32 MB the Series 1's 4 MB windows lay over
   its register block where a BIOS put that above them. */
static void
test_window_size(void)
{
    for (int i = 0; i < 2; i++)
        CHECK(n9_mw_size(m, i) == ~m->bar_mask[i] + 1, "window %d decodes %08X, its BAR asks for %08X", i, n9_mw_size(m, i), ~m->bar_mask[i] + 1);
}

/* Beige: Series 1, CONFIG1 bit 0: 3C6h-3C9h reach the TVP3025 with it set; with it clear, and the GD5424's
   extended palette open (SR12 bit 1), the GD5424's DAC, where the BIOS keeps the monitor's power state. */
static void
test_own_dac(void)
{
    const uint32_t c1 = m->config1;
    const uint8_t  sr = cl_svga.seqregs[0x12];
    int            n;

    if (!s1())
        return;
    n9_s1_vga_out(0x3c6, 0xff, m);
    for (int i = 0; i < 3; i++) {
        n9_cfg_write(m, 0x1c, (i == 1) ? (c1 & ~1u) : (c1 | 1), 0xffffffff);
        cl_svga.seqregs[0x12] = (i == 1) ? 0x02 : 0x00;
        n = cl_outs;
        n9_s1_vga_out(0x3c8, 1, m);
        n9_s1_vga_out(0x3c9, 0x11 + i, m);
        n9_s1_vga_out(0x3c9, 0x21 + i, m);
        n9_s1_vga_out(0x3c9, 0x31 + i, m);
        CHECK(cl_outs - n == ((i == 1) ? 4 : 0), "step %d: %d DAC writes reach the GD5424", i, cl_outs - n);
        if (i == 1) {
            n9_s1_vga_out(0x3c7, 1, m);
            CHECK(n9_s1_vga_in(0x3c9, m) == 0xff, "the GD5424's palette is read");
            n9_s1_vga_out(0x3c6, 0x43, m);
            n9_cfg_write(m, 0x1c, c1 | 1, 0xffffffff);
            CHECK(n9_s1_vga_in(0x3c6, m) == 0xff, "the TVP3025's pixel mask is left alone");
        }
        n9_s1_vga_out(0x3c7, 1, m);
        CHECK(n9_s1_vga_in(0x3c9, m) == ((i == 2) ? 0x13 : 0x11), "step %d: the TVP3025's palette", i);
    }
    n9_cfg_write(m, 0x1c, c1, 0xffffffff);
    cl_svga.seqregs[0x12] = sr;
}

static uint32_t
vram_w(const n9_t *n, uint32_t a)
{
    return n->svga.vram[a] | (n->svga.vram[a + 1] << 8);
}

/* Beige: a glyph sent through the 2D cache: BUF_CTRL bits 9-8 = 3 selects it, on the Revolution IV bit 8 alone. */
static void
test_cache_glyph(void)
{
    n9_t          *n    = main3;
    const uint32_t old[] = { n->dregs[DE_BUF_CTRL >> 2], n->dregs[DE_CMD_STY >> 2], n->dregs[DE_CMD_PAT >> 2],
                             n->dregs[DE_CMD_CLP >> 2], n->dregs[DE_CMD_HDF >> 2], n->dregs[DE_CMD_ROP >> 2] };
    int            bad  = 0;

    memset(n->svga.vram, 0, 0x20000);
    memset(&n->svga.vram[0x10000], 0xff, 0x100);
    memset(n->cache2d, 0, sizeof(n->cache2d));
    n->cache2d[0x40] = 0x05; /* row 0: pixels 0 and 2 */
    n->cache2d[0x42] = 0x02; /* row 1 (2 bytes a row): pixel 1 */
    n->dregs[DE_BUF_CTRL >> 2] = ((n->type == N9_T2R4) ? 0x100 : 0x300);
    n->dregs[DE_CMD_STY >> 2]  = 0x0e;
    n->dregs[DE_CMD_PAT >> 2] = n->dregs[DE_CMD_CLP >> 2] = n->dregs[DE_CMD_HDF >> 2] = 0;
    n->dregs[DE_CMD_ROP >> 2] = 0x0c;
    n->dregs[DE_SORG >> 2]    = 0x10000;
    n->dregs[DE_DORG >> 2]    = 0;
    n->dregs[DE_DPTCH >> 2] = n->dregs[DE_SPTCH >> 2] = 0x100;
    n->dregs[DE_MASK >> 2]    = 0xffffffff;
    n->dregs[DE_FORE >> 2]    = 0x5a5a5a5a;
    n->dregs[DE_XY0 >> 2]     = 0x00400000;
    n->dregs[DE_XY1 >> 2]     = 0x00080003;
    n->dregs[DE_XY2 >> 2]     = 0x000c0002;
    n->dregs[DE_XY3 >> 2]     = 0;
    n9_bitblt(n);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 32; x++) {
            const int on = ((y == 3) && ((x == 8) || (x == 10))) || ((y == 4) && (x == 9));

            bad += n->svga.vram[(y * 0x100) + x] != (on ? 0x5a : 0);
        }
    CHECK(!bad, "glyph from the 2D cache: %d pixels wrong", bad);
    n->dregs[DE_BUF_CTRL >> 2] = old[0];
    n->dregs[DE_CMD_STY >> 2]  = old[1];
    n->dregs[DE_CMD_PAT >> 2]  = old[2];
    n->dregs[DE_CMD_CLP >> 2]  = old[3];
    n->dregs[DE_CMD_HDF >> 2]  = old[4];
    n->dregs[DE_CMD_ROP >> 2]  = old[5];
}

/* Beige: the Series 2's spans (op 08) as Windows 2000's OpenGL driver draws them: CMD bit 31 shaded, else FORE's
   colour; 018h the Z test. */
static void
test_shading(void)
{
    n9_t        *n = main3;
    uint32_t     save[0x200 / 4];

    if (n->type != N9_I128_2)
        return;
    memcpy(save, n->dregs, sizeof(save));
    memset(n->svga.vram, 0, 0x20000);
    n->dregs[DE_DORG >> 2]    = 0;
    n->dregs[DE_DPTCH >> 2] = n->dregs[DE_SPTCH >> 2] = 0x100;
    n->dregs[DE_MASK >> 2]    = 0xffffffff;
    n->dregs[DE_FORE >> 2]    = 0x7ae7;
    n->dregs[DE_CMD_CLP >> 2] = n->dregs[DE_CMD_STY >> 2] = n->dregs[DE_CMD_PAT >> 2] = 0;
    n->dregs[DE_CMD_ROP >> 2] = 0x0c;
    /* 8 pixels a line, 4 lines at 4,4; Z buffer (7FFFh) at 10000h. */
    for (int op = 0; op < 8; op++) {
        for (int zv = 0; zv < 3; zv++) {
            static const uint8_t pass[8] = { 0, 7, 1, 3, 2, 6, 4, 5 }; /* less, equal, greater */
            const int            on      = (pass[op] >> zv) & 1;

            memset(n->svga.vram, 0, 0x1000);
            for (int i = 0; i < 0x1000; i += 2) {
                n->svga.vram[0x10000 + i]     = 0xff;
                n->svga.vram[0x10000 + i + 1] = 0x3f;
            }
            n9_de_write(n, DE_BUF_CTRL, 0x05000000, 0xffffffff);
            n9_de_write(n, DE_SORG, 0x10000, 0xffffffff);
            n9_de_write(n, 0x018, 0x91 | (op << 1), 0xffffffff);
            n9_de_write(n, DE_CMD, 0x08000c08, 0xffffffff);
            n9_de_write(n, 0x098, 0, 0xffffffff);
            n9_de_write(n, 0x09c, 0, 0xffffffff);
            n9_de_write(n, 0x0bc, 0, 0xffffffff);
            n9_de_write(n, 0x0c4, 0, 0xffffffff);
            n9_de_write(n, 0x0b4, 0x3ffe8000 + ((uint32_t) zv << 16), 0xffffffff);
            n9_de_write(n, DE_XY2, 4 << 16, 0xffffffff);
            n9_de_write(n, DE_XY3, 12 << 16, 0xffffffff);
            n9_de_write(n, 0x0a0, 4, 0xffffffff);
            n9_de_write(n, DE_XY1, 0x00040004, 0xffffffff);
            CHECK(vram_w(n, 0x100 * 5 + 5 * 2) == (on ? 0x7ae7 : 0), "Z test %i, %i: %04X", op, zv, vram_w(n, 0x100 * 5 + 5 * 2));
        }
    }
    n9_de_write(n, 0x018, 0, 0xffffffff);
    n9_de_write(n, DE_CMD, 0x88000c08, 0xffffffff);
    for (int k = 0; k < 3; k++) {
        n9_de_write(n, 0x0cc + k * 12, (k == 1 ? 0x3e : 0x0f) << 16, 0xffffffff);
        n9_de_write(n, 0x0d0 + k * 12, 0, 0xffffffff);
        n9_de_write(n, 0x0d4 + k * 12, 0, 0xffffffff);
    }
    n9_de_write(n, DE_XY2, 4 << 16, 0xffffffff);
    n9_de_write(n, DE_XY3, 12 << 16, 0xffffffff);
    n9_de_write(n, DE_XY1, 0x00040004, 0xffffffff);
    CHECK(vram_w(n, 0x100 * 5 + 5 * 2) != 0x7ae7, "shaded, not FORE");
    CHECK(vram_w(n, 0x100 * 5 + 5 * 2) != 0, "drawn with the Z test off");
    /* 32 bpp: a 32-bit Z buffer, the start value in two registers. */
    for (int zv = 0; zv < 2; zv++) {
        memset(n->svga.vram, 0, 0x1000);
        for (int i = 0; i < 0x1000; i++)
            n->svga.vram[0x10000 + i] = ((i & 3) == 3) ? 0x40 : 0; /* 40000000h */
        n9_de_write(n, DE_BUF_CTRL, 0x02000000, 0xffffffff);
        n9_de_write(n, 0x018, 0x95, 0xffffffff);
        n9_de_write(n, DE_CMD, 0x08000c08, 0xffffffff);
        n9_de_write(n, 0x0c0, 0, 0xffffffff);
        n9_de_write(n, 0x0c8, 0, 0xffffffff);
        n9_de_write(n, 0x0b4, zv ? 0 : 0xffff0000, 0xffffffff);
        n9_de_write(n, 0x0b8, zv ? 0x4000 : 0x3fff, 0xffffffff);
        n9_de_write(n, DE_XY2, 4 << 16, 0xffffffff);
        n9_de_write(n, DE_XY3, 12 << 16, 0xffffffff);
        n9_de_write(n, DE_XY1, 0x00040004, 0xffffffff);
        CHECK(vram_w(n, 0x100 * 5 + 5 * 4) == (zv ? 0 : 0x7ae7), "32-bit Z, %i: %04X", zv, vram_w(n, 0x100 * 5 + 5 * 4));
    }
    memcpy(n->dregs, save, sizeof(save));
    n->dregs[DE_CMD >> 2] = 0;
}

/* ---- the Series 3's own rules (86Box PR 10505, measured on a Revolution 3D there) ---- */
static void     de(uint32_t off, uint32_t v) { n9_de_write(main3, off, v, 0xffffffff); }
static uint32_t rd32(uint32_t a) { return vram_w(main3, a) | (vram_w(main3, a + 2) << 16); }
static uint32_t at(int x, int y) { return rd32((uint32_t) y * 0x400 + (uint32_t) x * 4); }
static void     wr32(uint32_t a, uint32_t v) { for (int i = 0; i < 4; i++) main3->svga.vram[a + i] = v >> (i * 8); }
static const uint32_t s3_tex = 0x14330011; /* an 8x8 texture, 8888, nearest */
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

#define XY(x, y) (((uint32_t) (x) << 16) | ((y) & 0xffff))


/* 32 bpp, 256 pixels a row, the source at 80000h, no clipping, copy. */
static void
s3_state(void)
{
    memset(main3->svga.vram, 0, 0x40000);
    de(DE_BUF_CTRL, 0x02000000);
    de(DE_DORG, 0);
    de(DE_DPTCH, 0x400);
    de(DE_SORG, 0x80000);
    de(DE_SPTCH, 0x400);
    de(DE_MASK, 0xffffffff);
    de(DE_FORE, 0xff102030);
    de(DE_BACK, 0xff405060);
    de(DE_ACNTRL, 0);
    de(DE_CMD_CLP, 0);
    de(DE_CMD_HDF, 0);
    de(DE_CMD_ROP, 0x0c);
    de(DE_CMD_PAT, 0);
    de(DE_CMD_STY, 1);
    de(DE_XY3, 0);
    de(DE_XY0, 0);
}

static void
s3_vertex(int v, float x, float y, float z, uint32_t col, float tu, float tv)
{
    const uint32_t cp = DE_CP0 + (1 + v * 8) * 4;

    main3->dregs[(cp >> 2) + 0] = fbits(x);
    main3->dregs[(cp >> 2) + 1] = fbits(y);
    main3->dregs[(cp >> 2) + 2] = fbits(z);
    main3->dregs[(cp >> 2) + 3] = fbits(1.0f);
    main3->dregs[(cp >> 2) + 4] = col;
    main3->dregs[(cp >> 2) + 5] = 0; /* fog factor 0: all fog */
    main3->dregs[(cp >> 2) + 6] = fbits(tu);
    main3->dregs[(cp >> 2) + 7] = fbits(tv);
}

static void
s3_op(int op)
{
    main3->dregs[DE_CMD_OPC >> 2] = op;
    n9_de_execute(main3);
}

static void
test_s3_2d(void)
{
    const int s3 = (main3->type == N9_T2R);
    uint32_t  g0;
    int       ys[5];

    s3_state();
    /* a line's ties: across when drawing to the right only (0,0)-(4,2) and back */
    for (int back = 0; back < 2; back++) {
        static const int want[2][5] = { { 0, 1, 1, 2, 2 }, { 0, 0, 1, 1, 2 } };

        memset(main3->svga.vram, 0, 0x2000);
        de(DE_XY0, back ? XY(4, 2) : XY(0, 0));
        main3->dregs[DE_XY1 >> 2] = back ? XY(0, 0) : XY(4, 2);
        s3_op(OP_LINE);
        for (int x = 0; x < 5; x++) {
            ys[x] = -1;
            for (int y = 0; y < 4; y++)
                if (at(x, y))
                    ys[x] = y;
        }
        if (s3)
            CHECK(!memcmp(ys, want[0], sizeof(ys)) || (back && (ys[0] == 0) && (ys[4] == 2)), "line %i: %i %i %i %i %i", back, ys[0], ys[1], ys[2], ys[3], ys[4]);
        else
            CHECK((ys[0] == 0) && (ys[4] == 2), "line ends");
        if (s3 && back)
            CHECK(ys[3] == 2 && ys[1] == 1, "a line to the left goes across late: %i %i", ys[1], ys[3]);
    }
    if (s3) {
        /* ELINE: its own error terms; here never across, whatever the end's y */
        memset(main3->svga.vram, 0, 0x2000);
        de(DE_XY0, XY(0, 0));
        de(DE_XY2, XY(-100, 0));
        de(DE_XY3, XY(8, 1));
        main3->dregs[DE_XY1 >> 2] = XY(4, 2);
        s3_op(OP_ELINE);
        CHECK(at(4, 0) && !at(4, 2) && !at(2, 1), "ELINE's terms");
        /* a tie goes across when drawing to the right, whatever the major axis
           (measured on a card for 86Box PR 10559) */
        for (int o = 0; o < 8; o++) {
            const int steep = o & 1;
            const int sx    = (o & 2) ? -1 : 1;
            const int sy    = (o & 4) ? -1 : 1;
            int       bad   = 0;

            memset(main3->svga.vram, 0, 0x4000);
            main3->dregs[DE_XY0 >> 2] = XY(10, 10);
            de(DE_XY2, XY(-8, 0));
            de(DE_XY3, XY(16, 8));
            main3->dregs[DE_XY1 >> 2] = XY(10 + sx * (steep ? 4 : 8), 10 + sy * (steep ? 8 : 4));
            s3_op(OP_ELINE);
            for (int k = 0; k <= 8; k++) {
                const int m = (sx > 0) ? ((k + 1) >> 1) : (k >> 1);

                if (!at(10 + sx * (steep ? m : k), 10 + sy * (steep ? k : m)))
                    bad++;
            }
            CHECK(!bad, "ELINE ties, direction %i: %i off", o, bad);
        }
        de(DE_XY3, 0);
        /* PLINE goes on from where a fill would have read next: x in bytes, seven
           blocks of 16 bytes on; a block write leaves it where it was */
        for (int block = 0; block < 2; block++) {
            const int x = block ? 8 : 112;

            memset(main3->svga.vram, 0, 0x4000);
            de(DE_BUF_CTRL, block ? 0x02800000 : 0x02000000);
            de(DE_XY0, block ? XY(2, 3) : XY(0, 3));
            de(DE_XY2, XY(1, 1));
            main3->dregs[DE_XY1 >> 2] = XY(10, 5);
            s3_op(OP_BITBLT);
            main3->dregs[DE_XY1 >> 2] = XY(x + 3, 3);
            s3_op(OP_PLINE);
            CHECK(!at(x - 1, 3) && at(x, 3) && at(x + 3, 3) && !at(10, 4), "PLINE after a blit, block %i", block);
        }
        de(DE_BUF_CTRL, 0x02000000);
        /* CSTOP ends a line at its first clipped pixel, even before it was inside */
        memset(main3->svga.vram, 0, 0x4000);
        de(DE_CLPTL, XY(2, 0));
        de(DE_CLPBR, XY(5, 9));
        de(DE_XY0, XY(0, 1));
        for (int stop = 0; stop < 2; stop++) {
            memset(main3->svga.vram, 0, 0x4000);
            de(DE_CMD_CLP, stop ? 6 : 2);
            main3->dregs[DE_XY1 >> 2] = XY(9, 1);
            s3_op(OP_LINE);
            CHECK((!!at(2, 1) == !stop) && (!!at(5, 1) == !stop) && !at(6, 1), "CSTOP %i", stop);
        }
        de(DE_CMD_CLP, 0);
        /* the line pattern: taken over with PRST only */
        memset(main3->svga.vram, 0, 0x4000);
        de(DE_CMD_STY, 2);
        de(DE_CMD_PAT, 8);
        de(DE_LPAT, 0x5);
        de(DE_PCTRL, 4);
        de(DE_XY0, XY(0, 0));
        main3->dregs[DE_XY1 >> 2] = XY(5, 0);
        s3_op(OP_LINE);
        CHECK(at(0, 0) && !at(1, 0) && at(2, 0) && !at(3, 0) && at(4, 0) && !at(5, 0), "line pattern");
        de(DE_CMD_PAT, 0);
        de(DE_LPAT, 0);
        de(DE_XY0, XY(0, 1));
        main3->dregs[DE_XY1 >> 2] = XY(3, 1);
        s3_op(OP_LINE);
        CHECK(at(0, 1) && !at(1, 1) && at(2, 1), "line pattern without PRST goes on");
    }

    /* a stipple in the frame buffer: XY0's x in pixels, and SOLID beside it */
    s3_state();
    main3->svga.vram[0x80000 + 2 * 4] = 0x05;
    main3->svga.vram[0x80000 + (2 >> 3)] = 0x00;
    de(DE_XY0, XY(2, 0));
    de(DE_XY2, XY(8, 1));
    for (int solid = 0; solid < 2; solid++) {
        for (int trn = 0; trn < 2; trn++) {
            uint32_t zero;

            memset(main3->svga.vram, 0, 0x1000);
            de(DE_CMD_STY, 0x0c | solid | (trn << 1));
            main3->dregs[DE_XY1 >> 2] = XY(0, 0);
            s3_op(OP_BITBLT);
            zero = trn ? 0 : (solid ? 0xff102030 : 0xff405060);
            if (s3)
                CHECK((at(0, 0) == 0xff102030) && (at(1, 0) == zero) && (at(2, 0) == 0xff102030) && (at(3, 0) == zero),
                      "stipple solid %i transparent %i: %08X %08X", solid, trn, at(0, 0), at(1, 0));
            else if (solid)
                CHECK(at(1, 0) == 0xff102030, "Series 4: SOLID first");
        }
    }
    main3->svga.vram[0x80000 + 2 * 4] = 0;
    if (s3) {
        /* the same from the host */
        s3_state();
        de(DE_CMD_STY, 0x0f);
        de(DE_XY2, XY(8, 1));
        main3->dregs[DE_XY1 >> 2] = XY(0, 0);
        s3_op(OP_WXFER);
        n9_xfer_write(main3, 0x05);
        CHECK(at(0, 0) && !at(1, 0) && at(2, 0) && !main3->xfer.active, "stipple transfer, SOLID and TRNSP");
    }

    if (s3) {
        uint8_t *vram = main3->svga.vram;
        int      n;

        /* an overlapping copy to the right: seven blocks of 16 bytes at a time */
        s3_state();
        de(DE_CMD_STY, 0);
        de(DE_SORG, 0);
        for (int i = 0; i < 40; i++)
            wr32(i * 4, 0x100 + i);
        de(DE_XY2, XY(40, 1));
        main3->dregs[DE_XY1 >> 2] = XY(18, 0);
        s3_op(OP_BITBLT);
        CHECK((at(18, 0) == 0x100) && (at(18 + 27, 0) == 0x100 + 27) && (at(18 + 28, 0) == 0x100 + 10), "copy over itself: %X %X %X",
              at(18, 0), at(18 + 27, 0), at(18 + 28, 0));

        /* right to left: XY0 and XY1 are right corners */
        s3_state();
        de(DE_CMD_STY, 0);
        de(DE_XY3, 2);
        for (int i = 0; i < 8; i++)
            wr32(0x80000 + i * 4, 0x200 + i);
        de(DE_XY0, XY(7, 0));
        de(DE_XY2, XY(4, 1));
        main3->dregs[DE_XY1 >> 2] = XY(9, 0);
        s3_op(OP_BITBLT);
        /* the corners are the rows' last bytes, so three bytes of a pixel shift */
        CHECK((at(5, 0) == 0x200) && (at(6, 0) == 0x204) && (at(8, 0) == 0x206) && (at(9, 0) == 7) && !at(10, 0),
              "copy to the left: %X %X %X %X", at(5, 0), at(6, 0), at(9, 0), at(10, 0));

        /* 8 bpp: the mask goes by the bytes of memory, the key loses its top bit in odd ones */
        s3_state();
        de(DE_BUF_CTRL, 0);
        de(DE_MASK, 0x0000ff00);
        de(DE_FORE, 0x55);
        de(DE_XY2, XY(8, 1));
        main3->dregs[DE_XY1 >> 2] = XY(0, 0);
        s3_op(OP_BITBLT);
        CHECK((rd32(0) == 0x00005500) && (rd32(4) == 0x00005500), "mask at 8 bpp: %08X %08X", rd32(0), rd32(4));
        memset(vram, 0, 16);
        de(DE_MASK, 0xffffffff);
        de(DE_BUF_CTRL, 4);
        de(DE_KEY, 0xd5);
        s3_op(OP_BITBLT);
        CHECK(rd32(0) == 0x00550055, "key at 8 bpp: %08X", rd32(0));

        /* a clip rectangle's right border left of the screen leaves the 16 bytes at each border */
        s3_state();
        de(DE_BUF_CTRL, 0);
        de(DE_FORE, 0x55);
        de(DE_CMD_CLP, 2);
        de(DE_CLPTL, XY(4, 0));
        de(DE_CLPBR, XY(-1, 9));
        de(DE_XY2, XY(64, 1));
        s3_op(OP_BITBLT);
        n = 0;
        for (int i = 0; i < 64; i++)
            n += (vram[i] == 0x55) == ((i >= 4) && (i <= 15));
        CHECK(n == 64, "clip rectangle in two pieces: %i of 64", n);

        /* a block write that leaves out the clip rectangle draws in it, by x only */
        s3_state();
        de(DE_BUF_CTRL, 0x02800000);
        de(DE_CMD_CLP, 3);
        de(DE_CLPTL, XY(4, 1));
        de(DE_CLPBR, XY(7, 1));
        de(DE_XY2, XY(16, 3));
        main3->dregs[DE_XY1 >> 2] = XY(0, 0);
        s3_op(OP_BITBLT);
        CHECK(!at(3, 0) && at(4, 0) && at(7, 2) && !at(8, 1), "block write outside the clip rectangle");

        /* a stipple in video memory ends after 1024 bits: authentic rendering */
        for (int auth = 0; auth < 2; auth++) {
            s3_state();
            memset(&vram[0x80000], 0xff, 200);
            main3->e3d.authentic = auth;
            de(DE_CMD_STY, 8);
            de(DE_XY2, XY(150, 8));
            main3->dregs[DE_XY1 >> 2] = XY(0, 0);
            s3_op(OP_BITBLT);
            CHECK(at(149, 5) && at(59, 6) && (!!at(60, 6) == !auth) && (!!at(0, 7) == !auth), "stipple limit, authentic %i", auth);
            memset(&vram[0x80000], 0, 200);
        }
        main3->e3d.authentic = 0;
        de(DE_CMD_CLP, 0);
    }

    /* the blender behind a fill: half and half by the source alpha */
    s3_state();
    de(DE_FORE, 0x80ff0000);
    de(DE_ACNTRL, 0x400 | 0x54); /* as, 1 - as */
    de(DE_XY2, XY(2, 1));
    wr32(0, 0x000000ff);
    main3->dregs[DE_XY1 >> 2] = XY(0, 0);
    s3_op(OP_BITBLT);
    g0 = at(0, 0) & 0xffffff;
    CHECK(g0 == (s3 ? 0x80007f : 0xff0000), "2D blending: %06X", g0);
    if (s3) {
        /* authentic rendering: factors of five bits, 80h 16/32 and its inverse 15/32 */
        main3->e3d.authentic = 1;
        wr32(0, 0x000000ff);
        s3_op(OP_BITBLT);
        g0 = at(0, 0) & 0xffffff;
        CHECK(g0 == 0x7f0077, "2D blending, authentic: %06X", g0);
        main3->e3d.authentic = 0;
    }

    /* CLP and CLP_INT after a clipped command, and gone with the next */
    s3_state();
    main3->dregs[DE_INTP >> 2] = 0;
    de(DE_CMD_CLP, 2);
    de(DE_CLPTL, XY(0, 0));
    de(DE_CLPBR, XY(3, 3));
    de(DE_XY2, XY(8, 1));
    main3->dregs[DE_XY1 >> 2] = XY(0, 0);
    s3_op(OP_BITBLT);
    CHECK(!!(n9_de_read(main3, DE_FLOW) & 4) == s3, "FLOW after a clipped fill");
    CHECK((main3->dregs[DE_INTP >> 2] & 3) == (s3 ? 3u : 1u), "INTP after a clipped fill");
    de(DE_XY2, XY(2, 1));
    s3_op(OP_BITBLT);
    CHECK(!(n9_de_read(main3, DE_FLOW) & 4), "FLOW after one inside");
    main3->dregs[DE_INTP >> 2] = 0;
    s3_state();
}

static void
test_s3_3d(void)
{
    const int s3 = (main3->type == N9_T2R);

    if (!s3)
        return;
    /* fog and alpha: fogged unless AMSK (26) */
    for (int amsk = 0; amsk < 2; amsk++) {
        s3_state();
        de(DE_CMD_STY, 0);
        main3->dregs[DE_3DCNTRL >> 2]  = 0x09000000 | (amsk ? 0x04000000 : 0);
        main3->dregs[DE_TEXCNTRL >> 2] = 0;
        main3->dregs[DE_FOG_COL >> 2]  = 0x20304050;
        main3->dregs[DE_ACNTRL >> 2]   = 0x01000000;
        s3_vertex(0, 0, 0, 0, 0xc0ffffff, 0, 0);
        s3_vertex(1, 16, 0, 0, 0xc0ffffff, 0, 0);
        s3_vertex(2, 0, 16, 0, 0xc0ffffff, 0, 0);
        s3_op(OP_TRIAN3D);
        CHECK(at(2, 2) == (amsk ? 0xc0304050 : 0x20304050), "fog, AMSK %i: %08X", amsk, at(2, 2));
    }
    /* clipping is told at once */
    de(DE_CMD_CLP, 2);
    de(DE_CLPTL, XY(0, 0));
    de(DE_CLPBR, XY(255, 255));
    s3_op(OP_TRIAN3D);
    CHECK(!(n9_de_read(main3, DE_FLOW) & 4), "a triangle inside");
    de(DE_CLPBR, XY(7, 255));
    s3_op(OP_TRIAN3D);
    CHECK(!!(n9_de_read(main3, DE_FLOW) & 4), "a clipped triangle");
    de(DE_CMD_CLP, 3);
    de(DE_CLPTL, XY(100, 100));
    de(DE_CLPBR, XY(120, 120));
    s3_op(OP_TRIAN3D);
    CHECK(!(n9_de_read(main3, DE_FLOW) & 4), "nothing of it in the excluded part");
    de(DE_CLPTL, XY(2, 2));
    s3_op(OP_TRIAN3D);
    CHECK(!!(n9_de_read(main3, DE_FLOW) & 4), "part of it excluded");
    de(DE_CMD_CLP, 0);

    /* 32-bit Z from CP25: what 24 bits could not tell apart */
    for (int zlo = 0; zlo < 2; zlo++) {
        s3_state();
        de(DE_CMD_STY, 0);
        main3->dregs[DE_ZORG >> 2]     = 0x20000;
        main3->dregs[DE_ZPTCH >> 2]    = 0x400;
        main3->dregs[DE_3DCNTRL >> 2]  = 0x01000001 | (2 << 5) | (zlo ? 4 : 0);
        main3->dregs[DE_TEXCNTRL >> 2] = 0;
        main3->dregs[DE_ACNTRL >> 2]   = 0x01000000;
        for (int i = 0; i < 0x4000; i += 4)
            wr32(0x20000 + i, 0x70000010);
        for (int i = 0; i < 6; i++)
            main3->dregs[(DE_CP25 >> 2) + i] = 0;
        main3->dregs[(DE_CP25 >> 2) + 0] = 0x0000c000; /* 7000000Ch, 32.12 */
        main3->dregs[(DE_CP25 >> 2) + 1] = 0x00000700;
        main3->dregs[(DE_CP25 >> 2) + 2] = 0x00001000; /* 1 a pixel */
        main3->dregs[(DE_CP25 >> 2) + 4] = 0x00001000; /* 1 a row */
        s3_vertex(0, 0, 0, 0.9f, 0xffffffff, 0, 0);
        s3_vertex(1, 32, 0, 0.9f, 0xffffffff, 0, 0);
        s3_vertex(2, 0, 32, 0.9f, 0xffffffff, 0, 0);
        s3_op(OP_TRIAN3D);
        if (!zlo) {
            CHECK(at(3, 0) && !at(4, 0), "32-bit Z along the row: %08X %08X", at(3, 0), at(4, 0));
            CHECK(at(2, 1) && !at(3, 1), "32-bit Z down a row");
            CHECK(rd32(0x20000 + 3 * 4) == 0x7000000f, "32-bit Z stored: %08X", rd32(0x20000 + 3 * 4));
        }
    }
    s3_state();

    /* mirroring (bit 11: every copy turned round, 10: nothing), the second trilinear pass (3) */
    for (int m2 = 0; m2 < 4; m2++) {
        uint32_t l, r;

        s3_state();
        de(DE_CMD_STY, 0);
        for (int i = 0; i < 64; i++)
            wr32(0x30000 + i * 4, (i & 7) < 4 ? 0xffff0000 : 0xff0000ff);
        main3->dregs[DE_LOD0_T2R >> 2] = 0x30000;
        main3->dregs[DE_SPTCH >> 2]    = 32;
        main3->dregs[DE_3DCNTRL >> 2]  = 0x01000000;
        main3->dregs[DE_ACNTRL >> 2]   = 0x01000000;
        main3->dregs[DE_TEXCNTRL >> 2] = s3_tex | (m2 << 10);
        s3_vertex(0, 0, 0, 0, 0xffffffff, 0, 0);
        s3_vertex(1, 8, 0, 0, 0xffffffff, 8, 0);
        s3_vertex(2, 0, 8, 0, 0xffffffff, 0, 8);
        s3_op(OP_TRIAN3D);
        l = at(1, 1);
        r = at(5, 1);
        CHECK((l == ((m2 & 2) ? 0xff0000ffu : 0xffff0000u)) && (r == ((m2 & 2) ? 0xffff0000u : 0xff0000ffu)),
              "mirror bits %i: %08X %08X", m2, l, r);
    }
    for (int i = 0; i < 8; i++)
        for (int x = 0; x < 8; x++)
            wr32((uint32_t) i * 0x400 + x * 4, 0xff00ff00);
    main3->dregs[DE_TEXCNTRL >> 2] = s3_tex | 8;
    s3_op(OP_TRIAN3D);
    CHECK(at(1, 1) == 0xff7f7f00, "second trilinear pass, half and half: %08X", at(1, 1));

    /* LINE_3D: from the floor of its ends, a tie across to the right only, CSTOP */
    for (int back = 0; back < 2; back++) {
        s3_state();
        de(DE_CMD_STY, 1);
        main3->dregs[DE_3DCNTRL >> 2]  = 0;
        main3->dregs[DE_TEXCNTRL >> 2] = 0;
        s3_vertex(1, back ? 8.9f : 4.9f, 2.0f, 0, 0xffffffff, 0, 0);
        s3_vertex(2, back ? 4.0f : 8.0f, 4.9f, 0, 0xffffffff, 0, 0);
        s3_op(OP_LINE3D);
        CHECK(back ? (at(8, 2) && at(7, 2) && at(6, 3) && at(5, 3) && at(4, 4)) : (at(4, 2) && at(5, 3) && at(6, 3) && at(7, 4) && at(8, 4)),
              "3D line, to the left %i", back);
        de(DE_CMD_CLP, 6);
        de(DE_CLPTL, XY(6, 0));
        de(DE_CLPBR, XY(9, 9));
        memset(main3->svga.vram, 0, 0x4000);
        s3_op(OP_LINE3D);
        CHECK(!!at(8, back ? 2 : 4) == back, "3D line, CSTOP, to the left %i", back);
    }
    /* authentic rendering: Z in fixed point, wrapping instead of ending at the top */
    for (int auth = 0; auth < 2; auth++) {
        s3_state();
        main3->e3d.authentic = auth;
        de(DE_BUF_CTRL, 0x03000000);
        de(DE_CMD_STY, 0);
        main3->dregs[DE_ZORG >> 2]     = 0x20000;
        main3->dregs[DE_ZPTCH >> 2]    = 0x400;
        main3->dregs[DE_3DCNTRL >> 2]  = 0x41000001 | (1 << 5);
        main3->dregs[DE_TEXCNTRL >> 2] = 0;
        main3->dregs[DE_ACNTRL >> 2]   = 0x01000000;
        s3_vertex(0, 0, 0, 0.5f, 0xffffffff, 0, 0);
        s3_vertex(1, 16, 0, 1.5f, 0xffffffff, 0, 0);
        s3_vertex(2, 0, 16, 0.5f, 0xffffffff, 0, 0);
        s3_op(OP_TRIAN3D);
        CHECK(((rd32(0x20000) & 0xffff) == (auth ? 0x8000 : 0x7fff)) && ((rd32(0x20000 + 10 * 2) & 0xffff) == (auth ? 0x2000 : 0xffff)),
              "Z above 1, authentic %i: %08X %08X", auth, rd32(0x20000), rd32(0x20000 + 10 * 2));
    }
    main3->e3d.authentic = 0;

    /* LINE_3D: the pattern from the top down */
    s3_state();
    de(DE_CMD_STY, 2);
    de(DE_CMD_PAT, 8);
    de(DE_LPAT, 1);
    de(DE_PCTRL, 8);
    main3->dregs[DE_3DCNTRL >> 2]  = 0x01000000;
    main3->dregs[DE_TEXCNTRL >> 2] = 0;
    main3->dregs[DE_ACNTRL >> 2]   = 0x01000000;
    s3_vertex(1, 3, 6, 0, 0xffffffff, 0, 0);
    s3_vertex(2, 3, 0, 0, 0xffffffff, 0, 0);
    s3_op(OP_LINE3D);
    CHECK(at(3, 0) && !at(3, 1) && !at(3, 6), "3D line pattern: %08X %08X %08X", at(3, 0), at(3, 1), at(3, 6));
    s3_state();
}

static void
test_s3_yuv(void)
{
    n9_mw_t *w = &main3->mw[0];
    uint32_t c;

    if (main3->type != N9_T2R)
        return;
    s3_state();
    main3->wregs[0x04 >> 2] = main3->wregs[0x04 >> 2];
    main3->wregs[0x50 >> 2] = 0;
    for (int i = 0; i < 2; i++) {
        /* U Y0 V Y1 as they are, then YUY2 with the byte swap (HDF 2) */
        const uint32_t ctrl = 0x08100000 | (i ? 0x20000 : 0);
        const uint32_t a    = n9_mw_addr(w, 0);

        main3->wregs[0] = ctrl;
        n9_mw_csc_write(w, 0, i ? 0x80eb8010 : 0xeb801080);
        c = rd32(a) & 0xffffff;
        CHECK(c == 0x101010, "YUV luma 16, order %i: %06X", i, c);
        c = rd32(a + 4) & 0xffffff;
        CHECK(c == 0xebebeb, "YUV luma 235, order %i: %06X", i, c);
        CHECK(n9_mw_addr(w, 0) == a, "the window stays");
    }
    main3->wregs[0x50 >> 2] = 0x10000; /* U and V with a sign: 0 is grey */
    main3->wregs[0]         = 0x08100000;
    n9_mw_csc_write(w, 0, 0x80008000);
    CHECK((rd32(n9_mw_addr(w, 0)) & 0xffffff) == 0x808080, "signed U and V");
    main3->wregs[0x50 >> 2] = 0;
    main3->wregs[0]         = 0;
    CHECK(n9_s3_yuv_table(0) == ((((uint32_t) -357 & 0x3ff) << 16) | ((uint32_t) -351 & 0x3ff)), "table V 0: %08X", n9_s3_yuv_table(0));
    CHECK(n9_s3_yuv_table(0x2ff) == ((171u << 16) | 440u), "table U 255: %08X", n9_s3_yuv_table(0x2ff));
    CHECK(n9_s3_yuv_table(0x203) == ((((uint32_t) -169 & 0x3ff) << 16) | ((uint32_t) -433 & 0x3ff)), "table U 3: %08X", n9_s3_yuv_table(0x203));
    s3_state();
}

/* INT_VCNT: a vertical blank interrupt every n + 1 blanks on the Series 3. */
static void
test_s3_vcnt(void)
{
    const uint32_t old = main3->gregs[G_INT_VCNT >> 2];
    int            n   = 0;

    main3->gregs[G_INT_VCNT >> 2] = 2;
    main3->vb_fields              = 0;
    for (int i = 0; i < 9; i++) {
        main3->gintp = 0;
        n9_vblank_start(sv);
        n += main3->gintp & 1;
    }
    CHECK(n == ((main3->type == N9_T2R) ? 3 : 9), "INT_VCNT 2: %i of 9", n);
    main3->gregs[G_INT_VCNT >> 2] = old;
    main3->vb_fields              = 0;
    main3->gintp                  = 0;
}

/* The command times: how long the engine shows itself busy after each, in us. */
static double
s3_us(void)
{
    return (main3->busy_until > tsc) ? (double) (main3->busy_until - tsc) * 4294967296.0 / (double) TIMER_USEC : 0.0;
}

static void
s3_idle(void)
{
    tsc              = main3->busy_until + 1000;
    main3->spin      = 0;
    main3->list_start = 0;
}

#define DE_CPU(r)       n9_de_read_cpu(main3, (r))
#define TIME(want, what) CHECK(fabs(s3_us() - (want)) < 0.05, "%s: %.3f us, not %.3f", what, s3_us(), (double) (want))

static void
test_s3_time(void)
{
    const uint64_t old_tsc = tsc;
    const uint32_t cp      = DE_CP0 + 4;
    int            c0;

    if (main3->type != N9_T2R)
        return;
    s3_state();
    tsc = 1000000;
    de(DE_XY2, XY(100, 50));
    de(DE_CMD_OPC, OP_BITBLT);
    de(DE_XY1, XY(0, 0));
    CHECK((s3_us() == 0.0) && !(DE_CPU(DE_FLOW) & 0x1b), "option off: busy %f", s3_us());

    main3->e3d.timing = 1;
    /* a fill of 400 bytes a row: between the points at 384 and 512 bytes */
    de(DE_XY1, XY(0, 0));
    TIME(0.31 + 50 * (0.5329 + 16.0 * (0.6658 - 0.5329) / 128.0), "fill");
    CHECK((DE_CPU(DE_FLOW) & 0x1b) == 0x1b, "FLOW while drawing");
    CHECK(!DE_CPU(DE_BUSY) && !(DE_CPU(DE_DL_ADR) & 0x40000000), "ready for the next command");
    CHECK(!(DE_CPU(DE_DL_CNTRL) & 0x80000400), "DL_CNTRL while drawing");
    CHECK(at(99, 49) == 0xff102030, "drawn at once");
    /* a second one waits for it */
    {
        const double one = s3_us();

        de(DE_XY1, XY(0, 0));
        TIME(2 * one, "two fills");
    }
    tsc = main3->busy_until;
    CHECK(!(DE_CPU(DE_FLOW) & 0x1b) && ((DE_CPU(DE_DL_CNTRL) & 0x80000400) == 0x80000400), "idle at the end");

    s3_idle();
    de(DE_BUF_CTRL, 0x02800000);
    de(DE_XY1, XY(0, 0));
    TIME(0.40 + 50 * (0.2209 + 400.0 * (0.2241 - 0.2209) / 1024.0), "block fill");
    de(DE_BUF_CTRL, 0x02000000);
    s3_idle();
    de(DE_CMD_ROP, 0x06);
    de(DE_XY1, XY(0, 0));
    TIME(0.31 + 50 * (1.272 + 12.0 * (1.307 - 1.272) / 44.0), "inverting fill");
    s3_idle();
    de(DE_CMD_STY, 0);
    de(DE_XY1, XY(0, 0));
    TIME(0.34 + 50 * (2.296 + 44.0 * (2.303 - 2.296) / 76.0), "inverting copy");
    s3_idle();
    de(DE_CMD_ROP, 0x0c);
    de(DE_XY1, XY(0, 0));
    TIME(0.34 + 50 * (1.779 + 44.0 * (1.78 - 1.779) / 92.0), "copy");
    s3_idle();
    de(DE_CMD_STY, 0x08);
    de(DE_XY1, XY(0, 0));
    TIME(0.47 + 50 * (0.544 + 144.0 * (0.881 - 0.544) / 256.0), "stipple");
    s3_idle();
    de(DE_CMD_STY, 0x01);
    de(DE_XY2, XY(2000, 1)); /* past the last points */
    de(DE_XY1, XY(0, 0));
    TIME(0.31 + 1.649 + (8000.0 - 1280.0) * (5.283 - 1.649) / (4096.0 - 1280.0), "wide fill");
    s3_idle();
    de(DE_XY2, XY(0, 5));
    de(DE_XY1, XY(0, 0));
    TIME(0.0, "empty fill");

    /* a line: 21 pixels over 10 rows */
    s3_idle();
    de(DE_CMD_OPC, OP_LINE);
    de(DE_XY0, XY(10, 10));
    de(DE_XY1, XY(30, 20));
    TIME(0.39 + 21 * 0.03125 + 10 * 0.0293, "line");

    /* a triangle, 32 rows and 528 or 496 pixels by its edges' rule */
    s3_idle();
    memset(&main3->dregs[cp >> 2], 0, 24 * 4);
    de(DE_TEXCNTRL, 0);
    de(DE_3DCNTRL, 0);
    s3_vertex(0, 0.0f, 0.0f, 0.0f, 0xffffffff, 0.0f, 0.0f);
    s3_vertex(1, 32.0f, 0.0f, 0.0f, 0xffffffff, 8.0f, 0.0f);
    s3_vertex(2, 0.0f, 32.0f, 0.0f, 0xffffffff, 0.0f, 8.0f);
    memset(main3->svga.vram, 0, 0x10000);
    s3_op(OP_TRIAN3D);
    {
        int pixels = 0, rows = 0;

        for (int y = 0; y < 40; y++) {
            int n = 0;

            for (int x = 0; x < 40; x++)
                n += at(x, y) != 0;
            pixels += n;
            rows += n > 0;
        }
        CHECK(pixels > 400, "the triangle: %i pixels", pixels);
        TIME(1.0 + rows * 0.219 + pixels * 0.03125, "triangle");
        s3_idle();
        de(DE_3DCNTRL, 0x21);
        s3_op(OP_TRIAN3D);
        TIME(1.0 + rows * 0.296 + pixels * 0.03125, "triangle with Z");
        s3_idle();
        de(DE_TEXCNTRL, s3_tex);
        s3_op(OP_TRIAN3D);
        TIME(1.0 + rows * 0.635 + pixels * 0.0355, "textured triangle");
        s3_idle();
        de(DE_ACNTRL, 0x400);
        s3_op(OP_TRIAN3D);
        TIME(1.0 + rows * 0.635 + pixels * 0.0395, "blended textured triangle");
        de(DE_ACNTRL, 0);
        s3_idle();
        de(DE_3DCNTRL, 0x01); /* Z never */
        s3_op(OP_TRIAN3D);
        TIME(1.0 + rows * 0.296 + pixels * 0.03125, "never drawn triangle");
    }
    de(DE_TEXCNTRL, 0);
    de(DE_3DCNTRL, 0);
    s3_idle();
    de(DE_CMD_CLP, 2);
    de(DE_CLPTL, XY(4, 4));
    de(DE_CLPBR, XY(7, 5));
    s3_op(OP_TRIAN3D);
    TIME(1.0 + 2 * 0.219 + 8 * 0.03125, "clipped triangle");
    de(DE_CMD_CLP, 0);

    /* A list: three registers, then two fills of 1 row (0.31 + 0.2501 us and more), each with one register. */
    s3_idle();
    de(DE_CMD_OPC, OP_BITBLT);
    de(DE_CMD_STY, 1);
    wr32(0x90000, 0x0c000000 | DE_XY2 | (DE_FORE << 8) | (DE_BACK << 16));
    wr32(0x90004, XY(4, 1));
    wr32(0x90008, 0x11223344);
    wr32(0x9000c, 0);
    wr32(0x90010, 0x04000000 | DE_XY1);
    wr32(0x90014, XY(0, 60));
    wr32(0x90020, 0x04000000 | DE_XY1);
    wr32(0x90024, XY(8, 60));
    de(DE_DL_ADR, 0x90000);
    de(DE_DL_CNTRL, 0x90030);
    {
        const double fill = 0.31 + 0.2501 + 16.0 * 0.001 / 160.0;
        const double regs = (0.245 + 3 * 0.095) + (0.245 + 0.095);

        TIME(regs + 2 * fill, "list");
        CHECK(at(8, 60) == 0x11223344, "the list's fill");
        CHECK(!DE_CPU(DE_BUSY) && !(DE_CPU(DE_DL_ADR) & 0x40000000), "one list runs, none waits");
        de(DE_DL_ADR, 0x90000);
        de(DE_DL_CNTRL, 0x90030);
        TIME(2 * (regs + 2 * fill), "two lists");
        CHECK(DE_CPU(DE_BUSY) && (DE_CPU(DE_DL_ADR) & 0x40000000), "one list waits");
        tsc = main3->list_start;
        CHECK(!DE_CPU(DE_BUSY) && ((DE_CPU(DE_FLOW) & 0x1b) == 0x1b), "the second list runs");
    }

    /* A list that waits for vertical blank takes its time from there. */
    s3_idle();
    wr32(0x90010, 0x84000000 | DE_XY1);
    de(DE_DL_ADR, 0x90000);
    de(DE_DL_CNTRL, 0x90030);
    tsc += 5000000;
    CHECK((DE_CPU(DE_FLOW) & 1) && (s3_us() == 0.0), "waiting for vertical blank");
    n9_vblank_start(sv);
    CHECK((s3_us() > 1.0) && (s3_us() < 2.0) && ((DE_CPU(DE_FLOW) & 0x1b) == 0x1b), "after vertical blank: %f us", s3_us());

    /* A host transfer takes data while the engine's time runs. */
    de(DE_XY2, XY(2, 1));
    de(DE_CMD_OPC, OP_WXFER);
    de(DE_XY1, XY(0, 0));
    CHECK((DE_CPU(DE_FLOW) & 0x1b) == 0x09, "FLOW in a transfer: %X", DE_CPU(DE_FLOW));
    main3->xfer.active = 0;

    /* A waiting loop is moved on after three reads, never past the end. */
    s3_idle();
    main3->busy_until = tsc + 40;
    c0                = cycles;
    for (int i = 0; i < 3; i++)
        DE_CPU(DE_FLOW);
    CHECK(cycles == c0, "three reads cost nothing");
    DE_CPU(DE_FLOW);
    CHECK(cycles == c0 - 40, "the fourth: %i", c0 - cycles);
    DE_CPU(DE_FLOW);
    CHECK(cycles == c0 - 40, "once per time");
    main3->busy_until = tsc + 1000000;
    tsc++;
    c0 = cycles;
    DE_CPU(DE_FLOW);
    CHECK(abs(c0 - cycles - (int) (cpuclock * 5.0e-6)) <= 1, "5 us at most: %i", c0 - cycles);

    /* A part of DL_CNTRL written while busy does not start a list. */
    main3->dregs[DE_DL_CNTRL >> 2] = 0x80000000;
    n9_de_write(main3, DE_DL_CNTRL, 0x1230, 0xffff);
    CHECK(!main3->dl_qn, "a word of DL_CNTRL while busy");

    main3->e3d.timing = 0;
    main3->busy_until = main3->list_start = 0;
    main3->gintp      = 0;
    main3->e3d.us     = 0.0;
    tsc               = old_tsc;
}

static void
test_series3(void)
{
    uint32_t save[0x200 / 4];

    if ((main3->type != N9_T2R) && (main3->type != N9_T2R4))
        return;
    memcpy(save, main3->dregs, sizeof(save));
    test_s3_2d();
    test_s3_3d();
    test_s3_yuv();
    test_s3_vcnt();
    test_s3_time();
    memcpy(main3->dregs, save, sizeof(save));
    main3->e3d.clipped = 0;
    fill_vram();
}

/* The RGB5xx's own choice (Miscellaneous Control 1 bit 5): 3C7h gives the palette address, or the VGA's DAC state. */
static void
test_dac_ports(void)
{
    uint8_t misc1;

    if (s1()) { /* the TVP3025, through the board's own handler */
        const uint32_t c1 = m->config1;

        n9_cfg_write(m, 0x1c, c1 | 1, 0xffffffff);
#define DAC_OUT(p, v) n9_s1_vga_out((p), (v), m)
#define DAC_IN(p)     n9_s1_vga_in((p), m)
        DAC_PORTS_TEST(DAC_OUT, DAC_IN, CHECK, 0);
#undef DAC_OUT
#undef DAC_IN
        n9_cfg_write(m, 0x1c, c1, 0xffffffff);
        return;
    }
    vga_ctrl(VC_VGA_EN | VC_MEM_EN | VC_VID_MUX | VC_MEM_MUX | VC_VDE);
    misc1 = ibm_rgb528_ramdac_get_indexed(sv->ramdac, 0x70);

    for (int state = 0; state < 2; state++) {
        ibm_rgb528_ramdac_out(0x3c9, 1, 0x00, sv->ramdac, sv);
        ibm_rgb528_ramdac_out(0x3c8, 1, 0x70, sv->ramdac, sv);
        ibm_rgb528_ramdac_out(0x3c6, 1, (misc1 & ~0x20) | (state ? 0x20 : 0x00), sv->ramdac, sv);
        DAC_PORTS_TEST(out, in, CHECK, state ? 0 : DAC_PORTS_ADDRESS);
    }
    ibm_rgb528_ramdac_out(0x3c9, 1, 0x00, sv->ramdac, sv);
    ibm_rgb528_ramdac_out(0x3c8, 1, 0x70, sv->ramdac, sv);
    ibm_rgb528_ramdac_out(0x3c6, 1, misc1, sv->ramdac, sv);
    vga_ctrl(0);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("N9_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("N9_SHOW"))
        max_shown = atoi(getenv("N9_SHOW"));
    vga_ob     = n9_vga_out;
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
        BOTH(test_dac_ports());
        test_window_size();
        test_regs();
        test_status();
        test_cache_glyph();
        test_shading();
        test_series3();
        test_own_dac();
        if (!legacy) {
            test_depths();
            test_indirect();
            test_start();
            test_window();
            test_zoom();
            test_cursor();
            test_pictures();
            test_vga();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
