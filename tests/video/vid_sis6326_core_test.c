/*
 * Beige: tests of the SiS 6326, 530 (6306) and 5597 VGA (src/video/vid_sis6306.c) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c; its
 * accelerator threads never run (nothing here queues work for them). With "legacy" as the first argument
 * the card runs on the old code and only the checks that hold for both run (the registers, the memory
 * paths). On the core, the card also gets a twin on the old code with the same registers: width, height,
 * line period, line count and depth are compared with what the old code works out, and the picture with
 * the memory as Reports\VGA core - SiS 6326 data-book rules lays it out: the enhanced modes (SR06) at
 * 8/15/16/24 bpp and the 530's 32, SR0B D7's byte order, SR07 D2's palette, the start address (SR27,
 * SR26 on the 530) and the fast page flip (SR2F/SR30-32), SR0A/SR12's extended counts, interlace (SR06
 * D5), SR38 D2's line compare, the cursor, the video window, the A0000h segments and the LFB (the pages
 * the card writes itself reach the core once a frame), the mono ports and INTA#.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_sis6306.c"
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


/* The card's own outside world: no thread ever runs. */
static int dummy_obj;
thread_t *thread_create_named(void (*f)(void *), void *p, const char *n) { (void) f; (void) p; (void) n; return &dummy_obj; }
int thread_wait(thread_t *t) { (void) t; return 0; }
event_t *thread_create_event(void) { return &dummy_obj; }
void thread_set_event(event_t *e) { (void) e; }
void thread_reset_event(event_t *e) { (void) e; }
int thread_wait_event(event_t *e, int t) { (void) e; (void) t; return 0; }
void thread_destroy_event(event_t *e) { (void) e; }
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             memory; /* MB, the 6326 card's setting */
} card_t;

static const card_t cards[] = {
    { "6326", &sis6326_pci_device, 4 },
    { "530", &sis6306_onboard_device, 8 },
    { "5597", &sis5597_onboard_device, 4 },
};

static const card_t *card;
static int           legacy;
static sis6306_t    *m;     /* the card the helpers talk to */
static sis6306_t    *main3; /* the card under test */
static sis6306_t    *twin;  /* the same board on the old code (core runs only) */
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
use(sis6306_t *c)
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

static void    out(uint16_t p, uint8_t v) { sis6306_out(p, v, m); }
static uint8_t in(uint16_t p) { return sis6306_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }

static uint8_t pal_rgb[256][3];

/* A scrambled palette (kind 0) or the identity (kind 1, 8-bit values). */
static void
load_pal(int kind)
{
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = kind ? i : (i & 63);
        pal_rgb[i][1] = kind ? (255 - i) : ((i >> 2) & 63);
        pal_rgb[i][2] = kind ? (i ^ 0x5a) : ((i * 5) & 63);
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
}

/* Entry i as the DAC shows it: 8 bits wide while SR07 D2 has the palette correct high colour. */
static uint32_t
pal(int i, int wide)
{
    if (wide)
        return (uint32_t) ((pal_rgb[i][0] << 16) | (pal_rgb[i][1] << 8) | pal_rgb[i][2]);
    return (t6[pal_rgb[i][0] & 63] << 16) | (t6[pal_rgb[i][1] & 63] << 8) | t6[pal_rgb[i][2] & 63];
}

static void
pci_on(void)
{
    if (m->chip == SIS_CHIP_6326) {
        sis6326_pci_write(0, 0x13, 1, LFB >> 24, m);
        sis6326_pci_write(0, 0x04, 1, 0x03, m);
    } else {
        sis6306_pci_write(0, 0x13, 1, LFB >> 24, m);
        sis6306_pci_write(0, 0x04, 1, 0x03, m);
    }
}

static void
setup_regs(void)
{
    pci_on();
    out(0x3c2, 0x23);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(5, 0x86);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x41);
    attr(0x12, 0x0f);
    load_pal(0);
}

static sis6306_t *
make_card(const card_t *d, int old)
{
    sis6306_t *c;

    config_memory   = d->memory;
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
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what,
          newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("SIS_DBG"))
        printf("  [%s] old htotal %d hdisp %d dispend %d vtotal %d; new htotal %d dots %d div %d vtotal %d w %d h %d\n", what,
               o->htotal, o->hdisp, o->dispend, o->vtotal, c->htotal, c->dots, c->dot_div, c->vtotal, c->act_w, c->act_h);
}

/* ---- modes ------------------------------------------------------------- */

static int mode_pitch; /* bytes a line */
static int mode_bytes; /* bytes a pixel */
static int mode_bpp;

/* The start address in bytes: CR0C/0D, SR27 D[3:0] and (530) SR26 D0 count doublewords. */
static void
start_at(uint32_t s)
{
    s >>= 2;
    crtc(0x0d, s & 0xff);
    crtc(0x0c, (s >> 8) & 0xff);
    seq(0x27, (s >> 16) & 0x0f);
    if (m->chip != SIS_CHIP_6326)
        seq(0x26, (s >> 20) & 0x01);
}

/* An enhanced mode of w x h at bpp as the SiS BIOS programs one (CR02 = CR01, CR14 40h, CR17 A3h):
   SR06 the depth, SR0A/SR12 the counts past the VGA's, SR0A the offset's high bits. */
static void
mode(int w, int h, int bpp)
{
    const int hd    = w / 8;
    const int ht    = hd + 24;
    const int lines = h + 45;
    uint8_t   sr0a  = 0;
    uint8_t   sr12  = 0;
    uint8_t   sr06  = (bpp == 8) ? 0x02 : (bpp == 15) ? 0x06 : (bpp == 16) ? 0x0a : 0x12;
    int       off;

    mode_bpp   = bpp;
    mode_bytes = (bpp + 7) / 8;
    mode_pitch = w * mode_bytes;
    off        = mode_pitch >> 3;
    seq(0x06, sr06);
    seq(0x09, (bpp == 32) ? 0x80 : 0x00);
    gdc(6, 0x05);
    crtc(0x11, 0x00);
    crtc(0x00, (ht - 5) & 0xff);
    sr12 |= ((ht - 5) >> 8) & 1;
    crtc(0x01, (hd - 1) & 0xff);
    sr12 |= (((hd - 1) >> 8) & 1) << 1;
    crtc(0x02, (hd - 1) & 0xff);
    sr12 |= (((hd - 1) >> 8) & 1) << 2;
    crtc(0x03, 0x80 | ((ht - 1) & 0x1f));
    crtc(0x04, (hd + 4) & 0xff);
    sr12 |= (((hd + 4) >> 8) & 1) << 3;
    crtc(0x05, (((ht - 1) & 0x20) << 2) | ((hd + 8) & 0x1f));
    crtc(0x07, (((lines - 2) >> 8) & 1) | ((((h - 1) >> 8) & 1) << 1) | ((((h + 10) >> 8) & 1) << 2) | (((h >> 8) & 1) << 3) |
                   0x10 | ((((lines - 2) >> 9) & 1) << 5) | ((((h - 1) >> 9) & 1) << 6) | ((((h + 10) >> 9) & 1) << 7));
    crtc(0x08, 0x00);
    crtc(0x09, 0x40 | ((h >> 9) & 1) << 5);
    crtc(0x06, (lines - 2) & 0xff);
    sr0a |= ((lines - 2) >> 10) & 1;
    crtc(0x12, (h - 1) & 0xff);
    sr0a |= (((h - 1) >> 10) & 1) << 1;
    crtc(0x10, (h + 10) & 0xff);
    sr0a |= (((h + 10) >> 10) & 1) << 3;
    crtc(0x15, h & 0xff);
    sr0a |= ((h >> 10) & 1) << 2;
    crtc(0x18, 0xff);
    crtc(0x16, (lines - 1) & 0xff);
    crtc(0x13, off & 0xff);
    sr0a |= ((off >> 8) & 0x0f) << 4;
    crtc(0x14, 0x40);
    crtc(0x17, 0xa3);
    seq(0x0a, sr0a);
    seq(0x12, sr12);
    crtc(0x11, 0x0c);
    start_at(0);
}

static uint32_t
vram_at(uint32_t a)
{
    return sv->vram[a & (m->vram_size - 1)];
}

/* The pixel memory gives at x, y for a picture at base. */
static uint32_t
expect(int x, int y, uint32_t base)
{
    const uint32_t a   = base + (uint32_t) y * mode_pitch + (uint32_t) x * mode_bytes;
    const uint32_t b0  = vram_at(a);
    const uint32_t b1  = vram_at(a + 1);
    const uint32_t b2  = vram_at(a + 2);
    const uint16_t v   = b0 | (b1 << 8);
    const int      lut = !!(m->ext_seq[0x07] & 0x04);
    const int      rgb = !(m->ext_seq[0x0b] & 0x80);
    int            ri;
    int            gi;
    int            bi;

    if (mode_bpp == 8)
        return pal(b0, 0);
    if (mode_bpp >= 24) {
        ri = rgb ? b0 : b2;
        gi = b1;
        bi = rgb ? b2 : b0;
        if (!lut)
            return (ri << 16) | (gi << 8) | bi;
    } else if (!lut)
        return ((mode_bpp == 15) ? t15[v] : t16[v]) & 0xffffff;
    else if (mode_bpp == 16) {
        ri = (v >> 8) & 0xf8;
        gi = (v >> 3) & 0xfc;
        bi = (v << 3) & 0xf8;
    } else {
        ri = (v >> 7) & 0xf8;
        gi = (v >> 2) & 0xf8;
        bi = (v << 3) & 0xf8;
    }
    if (mode_bpp < 24) {
        /* Each field widened by repeating its top bits, as the old code's ramp is indexed. */
        ri |= ri >> 5;
        gi |= (mode_bpp == 16) ? (gi >> 6) : (gi >> 5);
        bi |= bi >> 5;
    }
    return (pal(ri, 1) & 0xff0000) | (pal(gi, 1) & 0x00ff00) | (pal(bi, 1) & 0x0000ff);
}

static int
check_picture(const char *what, int w, int h, uint32_t base)
{
    static const int xs[] = { 0, 1, 2, 3, 7, 8, 9, 63, 100, 255, 256, 319 };
    static const int ys[] = { 0, 1, 2, 17, 100, 199 };
    int              bad  = 0;

    for (unsigned j = 0; j < sizeof(ys) / sizeof(ys[0]); j++)
        for (unsigned i = 0; i < sizeof(xs) / sizeof(xs[0]); i++) {
            const int      x    = xs[i] * w / 320;
            const int      y    = ys[j] * h / 200;
            const uint32_t want = expect(x, y, base);
            const uint32_t got  = pixel(x, y);

            if ((got != want) && (bad++ < 4))
                CHECK(0, "%s: pixel %d,%d is %06X, memory gives %06X", what, x, y, got, want);
            checks++;
        }
    return !bad;
}

/* ---- tests ------------------------------------------------------------- */

/* SR05 locks and unlocks the extended sequencer; CR80 the video registers. The indexes keep their bits;
   the mono CRTC answers at 3B4/3B5 with Misc bit 0 clear. */
static void
test_regs(void)
{
    seq(0x05, 0x00);
    CHECK(seq_in(0x05) == 0x21, "SR05 locked reads %02X", seq_in(0x05));
    seq(0x27, 0x05);
    CHECK(seq_in(0x27) == 0x00, "locked SR27 reads %02X", seq_in(0x27));
    seq(0x05, 0x86);
    CHECK(seq_in(0x05) == 0xa1, "SR05 unlocked reads %02X", seq_in(0x05));
    seq(0x27, 0x05);
    CHECK(seq_in(0x27) == 0x05, "SR27 reads %02X", seq_in(0x27));
    seq(0x27, 0x00);
    out(0x3c4, 0x2f);
    CHECK(in(0x3c4) == 0x2f, "3C4 reads %02X", in(0x3c4));
    seq(0x02, 0x0f);
    CHECK(seq_in(0x02) == 0x0f, "SR02 reads %02X", seq_in(0x02));
    crtc(0x80, 0x86);
    crtc(0x81, 0x5a);
    CHECK(crtc_in(0x81) == 0x5a, "CR81 reads %02X", crtc_in(0x81));
    out(0x3d4, 0x81);
    CHECK(in(0x3d4) == 0x81, "3D4 reads %02X", in(0x3d4));
    crtc(0x81, 0x00);
    crtc(0x80, 0x00);
    CHECK(crtc_in(0x80) == 0x21, "CR80 locked reads %02X", crtc_in(0x80));
    CHECK(crtc_in(0x81) == 0x00, "locked CR81 reads %02X", crtc_in(0x81));
    crtc(0x13, 0x28);
    CHECK(crtc_in(0x13) == 0x28, "CR13 reads %02X", crtc_in(0x13));
    /* Mono: the CRTC at 3B4/3B5; 3D5 is not decoded there. */
    out(0x3c2, 0x22);
    out(0x3b4, 0x13);
    out(0x3b5, 0x31);
    out(0x3b4, 0x13);
    CHECK(in(0x3b5) == 0x31, "mono CR13 reads %02X", in(0x3b5));
    out(0x3c2, 0x23);
    CHECK(crtc_in(0x13) == 0x31, "colour CR13 reads %02X", crtc_in(0x13));
    crtc(0x13, 0x28);
}

/* The A0000h window: in the enhanced modes 64 KB segments (3CDh, 3CBh with SR0B D3), in VGA's the
   VGA's paths. */
static void
test_banks(void)
{
    mode(640, 480, 8);
    seq(0x0b, 0x00);
    out(0x3cd, 0x21); /* write segment 2, read segment 1 */
    wr(0xa0010, 0x77, 1);
    CHECK(sv->vram[0x20010] == 0x77, "write segment: vram[20010h] is %02X", sv->vram[0x20010]);
    sv->vram[0x10020] = 0x66;
    CHECK(rd(0xa0020, 1) == 0x66, "read segment: A0020h reads %02X", rd(0xa0020, 1));
    seq(0x0b, 0x08);
    out(0x3cd, 0x03);
    out(0x3cb, 0x02);
    wr(0xa0030, 0x1234, 2);
    CHECK((sv->vram[0x30030] == 0x34) && (sv->vram[0x30031] == 0x12), "dual write segment 3: %02X %02X",
          sv->vram[0x30030], sv->vram[0x30031]);
    sv->vram[0x20040] = 0x55;
    CHECK(rd(0xa0040, 1) == 0x55, "dual read segment 2: A0040h reads %02X", rd(0xa0040, 1));
    seq(0x0b, 0x00);
    out(0x3cd, 0x00);
    /* VGA's mode 13h: chain 4. */
    seq(0x06, 0x00);
    seq(4, 0x0e);
    gdc(5, 0x40);
    wr(0xa0005, 0x9a, 1);
    CHECK(rd(0xa0005, 1) == 0x9a, "chain 4: A0005h reads %02X", rd(0xa0005, 1));
    fill_vram();
}

/* The modes' timing against the old code's. */
static void
test_timing(void)
{
    static const struct {
        int w, h, bpp;
    } ms[] = { { 640, 480, 8 }, { 800, 600, 16 }, { 1024, 768, 15 }, { 640, 480, 24 }, { 1280, 1024, 8 }, { 1600, 1200, 8 } };

    for (unsigned i = 0; i < sizeof(ms) / sizeof(ms[0]); i++) {
        char what[64];

        if ((ms[i].w * ms[i].h * ((ms[i].bpp + 7) / 8)) > (int) m->vram_size)
            continue;
        snprintf(what, sizeof(what), "%dx%dx%d", ms[i].w, ms[i].h, ms[i].bpp);
        BOTH(mode(ms[i].w, ms[i].h, ms[i].bpp));
        run_frames(1);
        compare_old(what);
    }
    /* VGA's mode 12h-like planar: the BIOS's CR02 = CR01 shows all 80 characters. */
    BOTH(seq(0x06, 0x00); seq(0x0a, 0); seq(0x12, 0); gdc(5, 0x00); gdc(6, 0x05); crtc(0x11, 0x00); crtc(0x00, 0x5f);
         crtc(0x01, 0x4f); crtc(0x02, 0x4f); crtc(0x03, 0x83); crtc(0x04, 0x53); crtc(0x05, 0x9f); crtc(0x06, 0x0b);
         crtc(0x07, 0x3e); crtc(0x09, 0x40); crtc(0x10, 0xe9); crtc(0x11, 0x8b); crtc(0x12, 0xdf); crtc(0x13, 0x28);
         crtc(0x14, 0x00); crtc(0x15, 0xe7); crtc(0x16, 0x04); crtc(0x17, 0xe3); attr(0x10, 0x01));
    run_frames(1);
    compare_old("planar 640x480");
    attr(0x10, 0x41);
    if (twin) {
        use(twin);
        attr(0x10, 0x41);
        use(main3);
    }
}

/* SR12 D3 is bit 8 of the horizontal sync start (the old code drops it). */
static void
test_hsync(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    mode(640, 480, 8);
    crtc(0x04, 0x10);
    seq(0x12, 0x08);
    run_frames(1);
    CHECK(c->hsync_start == 0x110, "SR12 D3: sync start %X", c->hsync_start);
    seq(0x12, 0x00);
    run_frames(1);
    CHECK(c->hsync_start == 0x10, "sync start %X", c->hsync_start);
}

/* The depths, the byte order (SR0B D7) and the palette for direct colour (SR07 D2). */
static void
test_depths(void)
{
    static const int bpps[] = { 8, 15, 16, 24, 32 };

    for (unsigned i = 0; i < sizeof(bpps) / sizeof(bpps[0]); i++) {
        char what[64];

        if ((bpps[i] == 32) && (m->chip == SIS_CHIP_6326))
            continue;
        for (int order = 0; order < 2; order++)
            for (int lut = 0; lut < 2; lut++) {
                if ((bpps[i] == 8) && (order || lut))
                    continue;
                if ((bpps[i] < 24) && order)
                    continue;
                mode(640, 480, bpps[i]);
                seq(0x0b, order ? 0x80 : 0x00);
                seq(0x07, lut ? 0x04 : 0x00);
                load_pal(lut);
                WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
                run_frames(2);
                snprintf(what, sizeof(what), "%d bpp%s%s", bpps[i], order ? " BGR" : "", lut ? " palette" : "");
                check_picture(what, 640, 480, 0);
                CHECK(((vgacore_t *) sv->vgacore)->act_w == 640, "%s: %d wide", what, ((vgacore_t *) sv->vgacore)->act_w);
            }
    }
    seq(0x0b, 0x00);
    seq(0x07, 0x00);
    load_pal(0);
}

/* The start address (SR27, the 530's SR26) and the fast page flip (SR2F D4, SR30-32). */
static void
test_start(void)
{
    const uint32_t far = (m->vram_size > (4u << 20)) ? 0x500000u : 0x150000u;

    mode(640, 480, 8);
    start_at(0x12340);
    run_frames(2);
    check_picture("start 12340h", 640, 480, 0x12340);
    start_at(far);
    run_frames(2);
    check_picture("start past 1 MB", 640, 480, far);
    start_at(0);
    seq(0x2f, 0x10);
    seq(0x30, (0x40000 >> 2) & 0xff);
    seq(0x31, ((0x40000 >> 2) >> 8) & 0xff);
    run_frames(2);
    check_picture("flip before SR32", 640, 480, 0);
    seq(0x32, ((0x40000 >> 2) >> 16) & 0x0f);
    run_frames(2);
    check_picture("flip to 40000h", 640, 480, 0x40000);
    seq(0x2f, 0x00);
    run_frames(2);
    check_picture("flip off", 640, 480, 0);
}

/* SR06 D5: interlaced; the offset is the two fields' stride. */
static void
test_interlace(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    mode(1024, 384, 8); /* a field */
    mode_pitch = 1024;
    crtc(0x13, (2048 >> 3) & 0xff);
    seq(0x0a, (seq_in(0x0a) & 0x0f) | (((2048 >> 3) >> 8) << 4));
    seq(0x06, 0x22);
    run_frames(3);
    CHECK(c->ext.ilace && (c->act_h == 768), "interlaced: %d high", c->act_h);
    check_picture("interlaced", 1024, 768, 0);
    seq(0x06, 0x02);
}

/* SR38 D2: no line compare. */
static void
test_line_compare(void)
{
    mode(640, 480, 8);
    start_at(0x40000);
    crtc(0x07, crtc_in(0x07) & ~0x10);
    crtc(0x09, crtc_in(0x09) & ~0x40);
    crtc(0x18, 99);
    run_frames(2);
    CHECK(pixel(10, 100) == expect(10, 0, 0), "line compare: line 100 is %06X, want %06X", pixel(10, 100), expect(10, 0, 0));
    CHECK(pixel(10, 101) == expect(10, 1, 0), "line compare: line 101 is %06X, want %06X", pixel(10, 101), expect(10, 1, 0));
    seq(0x38, 0x04);
    run_frames(2);
    CHECK(pixel(10, 101) == expect(10, 101, 0x40000), "SR38 D2: line 101 is %06X, want %06X", pixel(10, 101),
          expect(10, 101, 0x40000));
    seq(0x38, 0x00);
    crtc(0x18, 0xff);
    start_at(0);
}

/* What the card writes itself (the segments, the LFB) reaches the picture. */
static void
test_writes(void)
{
    mode(640, 480, 8);
    run_frames(2);
    out(0x3cd, 0x00);
    wr(0xa0000 + 5 * 640 + 7, 0x3c, 1);
    run_frames(2);
    CHECK(pixel(7, 5) == pal(0x3c, 0), "segment write: 7,5 is %06X, want %06X", pixel(7, 5), pal(0x3c, 0));
    seq(0x06, 0x82);
    wr(LFB + 300 * 640 + 400, 0x5d, 1);
    run_frames(2);
    CHECK(sv->vram[300 * 640 + 400] == 0x5d, "LFB write: vram is %02X", sv->vram[300 * 640 + 400]);
    CHECK(pixel(400, 300) == pal(0x5d, 0), "LFB write: 400,300 is %06X, want %06X", pixel(400, 300), pal(0x5d, 0));
    /* A page the accelerator marked. */
    sv->vram[200 * 640 + 9] = 0x11;
    sv->changedvram[(200 * 640 + 9) >> 12] = 1;
    run_frames(2);
    CHECK(pixel(9, 200) == pal(0x11, 0), "a marked page: 9,200 is %06X, want %06X", pixel(9, 200), pal(0x11, 0));
    seq(0x06, 0x02);
}

/* The 64x64 cursor: AND, XOR at SR1A-1F, its colours SR14-19. */
static void
test_cursor(void)
{
    uint32_t  base;
    uint32_t  c0;
    uint32_t  c1;
    const int cx = 100;
    const int cy = 60;
    int       bad = 0;

    mode(640, 480, 8);
    seq(0x06, 0x42);
    seq(0x1e, 0x30); /* pattern 3 */
    seq(0x38, 0x30);
    base = sis6306_cursor_choose_base(m);
    for (int r = 0; r < 64; r++)
        for (int g = 0; g < 8; g++) {
            /* 2 bits a pixel, AND then XOR: rows cycle through transparent, colour 0, colour 1, invert. */
            uint16_t bits = 0;

            for (int k = 0; k < 8; k++) {
                const int kind = (r + g * 8 + k) & 3;
                const int a    = (kind == 0) || (kind == 3);
                const int x    = (kind == 2) || (kind == 3);

                bits |= ((a << 1) | x) << (14 - k * 2);
            }
            sv->vram[base + r * 16 + g * 2]     = bits >> 8;
            sv->vram[base + r * 16 + g * 2 + 1] = bits & 0xff;
        }
    seq(0x14, 0x3f);
    seq(0x15, 0x00);
    seq(0x16, 0x00);
    seq(0x17, 0x00);
    seq(0x18, 0x00);
    seq(0x19, 0x3f);
    c0 = 0xff0000;
    c1 = 0x0000ff;
    seq(0x1a, cx & 0xff);
    seq(0x1b, cx >> 8);
    seq(0x1c, 0);
    seq(0x1d, cy & 0xff);
    seq(0x1e, 0x30 | (cy >> 8));
    seq(0x1f, 0);
    run_frames(2);
    for (int r = 0; r < 64; r += 3)
        for (int x = 0; x < 64; x += 5) {
            const int kind = (r + x) & 3;
            uint32_t  want = expect(cx + x, cy + r, 0);

            if (kind == 1)
                want = c0;
            else if (kind == 2)
                want = c1;
            else if (kind == 3)
                want ^= 0xffffff;
            checks++;
            if ((pixel(cx + x, cy + r) != want) && (bad++ < 4))
                CHECK(0, "cursor: %d,%d is %06X, want %06X", cx + x, cy + r, pixel(cx + x, cy + r), want);
        }
    CHECK(pixel(cx - 1, cy) == expect(cx - 1, cy, 0), "left of the cursor");
    CHECK(pixel(cx, cy + 64) == expect(cx, cy + 64, 0), "below the cursor");
    seq(0x06, 0x02);
    run_frames(2);
    CHECK(pixel(cx + 1, cy + 1) == expect(cx + 1, cy + 1, 0), "cursor off: %06X", pixel(cx + 1, cy + 1));
    seq(0x38, 0x00);
    seq(0x1e, 0);
}

/* The video window: RGB565 at 1:1 over a 16-bit picture. */
static void
test_overlay(void)
{
    const int      xs = 100, xe = 260, ys = 50, ye = 130;
    const uint32_t fb = 0x200000 & (m->vram_size - 1) & ~0x3fffu;
    const uint32_t stride = 512;
    int            bad = 0;

    mode(640, 480, 16);
    run_frames(1);
    crtc(0x80, 0x86);
    crtc(0x81, xs & 0xff);
    crtc(0x82, xe & 0xff);
    crtc(0x83, ((xs >> 8) & 7) | (((xe >> 8) & 7) << 4));
    crtc(0x84, ys & 0xff);
    crtc(0x85, ye & 0xff);
    crtc(0x86, ((ys >> 8) & 7) | (((ye >> 8) & 7) << 4));
    crtc(0x89, (m->chip == SIS_CHIP_6326) ? (((fb >> 2) >> 16) << 4) : (((fb >> 2) >> 16) << 3));
    crtc(0x8a, (fb >> 2) & 0xff);
    crtc(0x8b, ((fb >> 2) >> 8) & 0xff);
    crtc(0x8c, (stride >> 2) & 0xff);
    crtc(0x8e, ((stride >> 2) >> 8) & 0x0f);
    crtc(0x92, 0);
    crtc(0x94, 1); /* 64/64: 1:1 */
    crtc(0x93, 0x40); /* RGB565 */
    crtc(0xa7, 0);
    crtc(0xa8, 0);
    crtc(0xa9, 0x0f); /* always */
    crtc(0x98, 0x02);
    run_frames(2);
    for (int y = ys; y < ye; y += 7)
        for (int x = xs; x < xe; x += 9) {
            const uint32_t a    = fb + (uint32_t) (y - ys) * stride + (uint32_t) (x - xs) * 2;
            const uint32_t want = t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff;

            checks++;
            if ((pixel(x, y) != want) && (bad++ < 4))
                CHECK(0, "overlay: %d,%d is %06X, want %06X", x, y, pixel(x, y), want);
        }
    CHECK(pixel(xs - 1, ys) == expect(xs - 1, ys, 0), "left of the window: %06X", pixel(xs - 1, ys));
    CHECK(pixel(xs, ye) == expect(xs, ye, 0), "below the window: %06X", pixel(xs, ye));
    crtc(0x98, 0x00);
    run_frames(2);
    check_picture("overlay off", 640, 480, 0);
    CHECK(pixel(xs + 3, ys + 3) == expect(xs + 3, ys + 3, 0), "overlay off: %06X", pixel(xs + 3, ys + 3));
    crtc(0x80, 0x00);
}

/* The video window's start address (CR8A, CR8B, CR89) is taken over at the vertical retrace: what
   is written in the middle of a frame shows from the next one, and not half written. */
static int
overlay_wrong(uint32_t fb, int xs, int xe, int ys, int ye)
{
    int bad = 0;

    for (int y = ys; y < ye; y++)
        for (int x = xs; x < xe; x++) {
            const uint32_t a = fb + (uint32_t) (y - ys) * 512 + (uint32_t) (x - xs) * 2;

            bad += pixel(x, y) != (t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff);
        }
    return bad;
}

static void
test_overlay_flip(void)
{
    vgacore_t     *c  = (vgacore_t *) sv->vgacore;
    const int      xs = 100, xe = 260, ys = 50, ye = 130;
    const uint32_t f1 = 0x200000 & (m->vram_size - 1) & ~0x3fffu;
    const uint32_t f2 = f1 + 0x40000 + 0x400 + 0x40; /* differs in all three registers */
    const int      hi = (m->chip == SIS_CHIP_6326) ? 4 : 3;

    mode(640, 480, 16);
    run_frames(1);
    crtc(0x80, 0x86);
    crtc(0x81, xs);
    crtc(0x82, xe & 0xff);
    crtc(0x83, (xe >> 8) << 4);
    crtc(0x84, ys);
    crtc(0x85, ye);
    crtc(0x86, 0);
    crtc(0x8a, (f1 >> 2) & 0xff);
    crtc(0x8b, (f1 >> 10) & 0xff);
    crtc(0x89, (f1 >> 18) << hi);
    crtc(0x8c, 512 >> 2);
    crtc(0x8e, 0);
    crtc(0x92, 0);
    crtc(0x94, 1);
    crtc(0x93, 0x40);
    crtc(0xa7, 0);
    crtc(0xa8, 0);
    crtc(0xa9, 0x0f);
    crtc(0x98, 0x02);
    run_frames(2);
    CHECK(!overlay_wrong(f1, xs, xe, ys, ye), "flip: the first buffer, %d pixels wrong", overlay_wrong(f1, xs, xe, ys, ye));
    CHECK(overlay_wrong(f2, xs, xe, ys, ye), "flip: the two buffers look alike");
    /* One register at a time, lines drawn in between. */
    while (c->vc != 60)
        run_lines(1);
    crtc(0x8a, (f2 >> 2) & 0xff);
    run_lines(20);
    crtc(0x8b, (f2 >> 10) & 0xff);
    run_lines(20);
    crtc(0x89, (f2 >> 18) << hi);
    while (c->vc != 200)
        run_lines(1);
    CHECK(!overlay_wrong(f1, xs, xe, ys, ye), "flip inside the window: %d pixels wrong in that frame", overlay_wrong(f1, xs, xe, ys, ye));
    run_frames(2);
    CHECK(!overlay_wrong(f2, xs, xe, ys, ye), "flip: the second buffer, %d pixels wrong", overlay_wrong(f2, xs, xe, ys, ye));
    if (m->chip == SIS_CHIP_6326) {
        /* A retrace between CR8A and CR89 keeps the old address for a frame. */
        while (c->vc != 200)
            run_lines(1);
        crtc(0x8a, (f1 >> 2) & 0xff);
        run_lines(2);
        while (c->vc != 200)
            run_lines(1);
        CHECK(!overlay_wrong(f2, xs, xe, ys, ye), "half a flip over a retrace: %d pixels wrong", overlay_wrong(f2, xs, xe, ys, ye));
        crtc(0x8b, (f1 >> 10) & 0xff);
        crtc(0x89, (f1 >> 18) << hi);
        run_frames(2);
        CHECK(!overlay_wrong(f1, xs, xe, ys, ye), "the flip completed: %d pixels wrong", overlay_wrong(f1, xs, xe, ys, ye));
        /* CR8A alone still arrives, a frame later. */
        crtc(0x8a, (f2 >> 2) & 0xff);
        run_frames(4);
        CHECK(!overlay_wrong(f1 + 0x40, xs, xe, ys, ye), "CR8A alone never arrives");
    }
    crtc(0x98, 0x00);
    crtc(0x80, 0x00);
    run_frames(2);
}

/* The video window in an interlaced mode (SR06 D5) stands in lines of a field: SiS's Windows drivers and
   the X.Org driver halve its top, bottom and height. Both fields show the same source row, so each one
   takes two lines of the picture. RGB565 at 1:1 across; ys and ye are the registers' lines, vf CR93. */
static void
window_regs(uint32_t fb, int xs, int xe, int ys, int ye, uint32_t stride, int vf)
{
    crtc(0x80, 0x86);
    crtc(0x98, 0x00);
    crtc(0x81, xs & 0xff);
    crtc(0x82, xe & 0xff);
    crtc(0x83, ((xs >> 8) & 7) | (((xe >> 8) & 7) << 4));
    crtc(0x84, ys & 0xff);
    crtc(0x85, ye & 0xff);
    crtc(0x86, ((ys >> 8) & 7) | (((ye >> 8) & 7) << 4));
    crtc(0x8a, (fb >> 2) & 0xff);
    crtc(0x8b, (fb >> 10) & 0xff);
    crtc(0x89, (fb >> 18) << ((m->chip == SIS_CHIP_6326) ? 4 : 3));
    crtc(0x8c, (stride >> 2) & 0xff);
    crtc(0x8e, (stride >> 10) & 0x0f);
    crtc(0x92, 0);
    crtc(0x94, 1);
    crtc(0x93, 0x40 | vf);
    crtc(0xa7, 0);
    crtc(0xa8, 0);
    crtc(0xa9, 0x0f);
    crtc(0x98, 0x02);
}

/* The whole old-code picture, each line drawn as svga_poll() would. */
static void
draw_old(int h)
{
    memset(bmp.dat, 0, 2048 * 2048 * 4);
    test_monitor.mon_changeframecount = 2;
    sv->x_add = sv->y_add = 0;
    for (int y = 0; y < h; y += sv->interlace ? 2 : 1) {
        sv->fullchange = 2;
        sv->displine   = y;
        sv->memaddr    = (uint32_t) y * mode_pitch;
        sv->render(sv);
    }
}

static void
check_window(const char *what, int h, uint32_t fb, int xs, int xe, int ys, int ye, uint32_t stride, int vf)
{
    const int lace = !!(m->ext_seq[0x06] & 0x20);
    int       bad  = 0;

    window_regs(fb, xs, xe, ys, ye, stride, vf);
    if (legacy)
        draw_old(h);
    else
        run_frames(4);
    for (int y = 0; y < h; y++)
        for (int x = xs - 8; x < xe + 8; x++) {
            const int      row  = lace ? (y >> 1) : y;
            const int      in   = (x >= xs) && (x < xe) && (row >= ys) && (row < ye);
            const uint32_t a    = fb + (uint32_t) (((row - ys) * (vf ? vf : 64)) >> 6) * stride + (uint32_t) (x - xs) * 2;
            const uint32_t want = in ? (t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff) : expect(x, y, 0);
            const uint32_t got  = legacy ? (bmp.line[y][x] & 0xffffff) : pixel(x, y);

            bad += got != want;
        }
    CHECK(!bad, "%s: %d of %d pixels wrong", what, bad, h * (xe - xs + 16));
    crtc(0x98, 0x00);
}

static void
test_overlay_interlaced(void)
{
    const uint32_t fb = 0x200000 & (m->vram_size - 1) & ~0x3fffu;

    /* Progressive: the lines are the picture's. */
    mode(1024, 768, 16);
    check_window("window 295-535", 768, fb, 100, 260, 295, 535, 704, 0);
    check_window("window 200-680, twice as high", 768, fb, 100, 260, 200, 680, 704, 31);
    /* Interlaced: a field of 384 lines, the offset the two fields' stride. */
    mode(1024, 384, 16);
    crtc(0x13, (4096 >> 3) & 0xff);
    seq(0x0a, (seq_in(0x0a) & 0x0f) | (((4096 >> 3) >> 8) << 4));
    seq(0x06, 0x2a);
    CHECK(sv->interlace, "not interlaced");
    /* The registers as the Windows driver writes them for lines 295-535 of the picture: half the lines, twice the pitch. */
    check_window("interlaced, window 295-535", 768, fb, 100, 260, 295 >> 1, (535 >> 1) + 1, 1408, 0);
    check_window("interlaced, window 200-680, twice as high", 768, fb, 100, 260, 100, 340, 704, 63);
    check_window("interlaced, window at the top", 768, fb, 100, 260, 0, 120, 1408, 0);
    check_window("interlaced, window to the bottom", 768, fb, 100, 260, 264, 384, 1408, 0);
    seq(0x06, 0x0a);
    crtc(0x80, 0x00);
}

/* The video window's keys, on all three chips: the colour key (the picture's memory against CR95-97 and CRA1-A3, 8 bpp
   the first byte, 15 and 16 bpp the first two, by component), the chroma key (the video against CR9A-9C and CRA4-A6)
   and the sixteen operations of CRA9, on RGB565, packed YUV and planar YUV video. */
#define KX 100
#define KY 40
#define KW 144
#define KH 48

enum { VID_RGB = 0, VID_YUV, VID_PLANAR };

/* What stands at a place: nine graphics values around the key's range in turn, each in or out of it. */
static int
key_place(int x, int y)
{
    return ((x / 3) + y) % 9;
}

static void
check_keys(int bpp, int vid, int yuv_key, int blend)
{
    /* The fields of a pixel, blue first, and the key's range in each. */
    static const int w15[] = { 5, 5, 5 }, w16[] = { 5, 6, 5 }, w24[] = { 8, 8, 8 }, w8[] = { 8, 0, 0 };
    static const int flo[] = { 9, 17, 6 }, fhi[] = { 14, 21, 19 };
    const int       *fw   = (bpp == 8) ? w8 : (bpp == 15) ? w15 : (bpp == 16) ? w16 : w24;
    const int        n    = (bpp == 8) ? 1 : 3;
    const int        bytes = (bpp + 7) / 8;
    const uint32_t   fb   = 0x180000;
    const uint32_t   up   = fb + 0x20000;
    const uint32_t   vp   = fb + 0x30000;
    const uint32_t   stride = 512;
    static const uint8_t vk_lo[2][3] = { { 0x20, 0x18, 0x30 }, { 0x40, 0x50, 0x48 } };
    static const uint8_t vk_hi[2][3] = { { 0xd0, 0xe0, 0xf0 }, { 0xc0, 0xd0, 0xb8 } };
    uint32_t         lo   = 0;
    uint32_t         hi   = 0;

    mode(640, 480, bpp);
    for (int i = 0, sh = 0; i < n; sh += fw[i++]) {
        lo |= (uint32_t) flo[i] << sh;
        hi |= (uint32_t) fhi[i] << sh;
    }
    for (int y = 0; y < KH; y++)
        for (int x = 0; x < KW; x++) {
            const int k = key_place(x, y);
            uint32_t  v = 0;

            /* 0: low end, 1: high end, 2: between, 3-8: one field just out. */
            for (int i = 0, sh = 0; i < n; sh += fw[i++]) {
                int f = (k == 0) ? flo[i] : (k == 1) ? fhi[i] : (flo[i] + fhi[i]) / 2;

                if ((k >= 3) && (((k - 3) / 2) % n == i))
                    f = ((k - 3) & 1) ? (fhi[i] + 1) : (flo[i] - 1);
                v |= (uint32_t) f << sh;
            }
            if (bpp == 15)
                v |= (uint32_t) (x & 1) << 15; /* no part of the colour */
            if (bpp == 32)
                v |= 0xa5000000u;
            for (int i = 0; i < bytes; i++)
                sv->vram[(KY + y) * mode_pitch + (KX + x) * bytes + i] = v >> (i * 8);
        }
    window_regs(fb, KX, KX + KW, KY, KY + KH, stride, 0);
    crtc(0x98, 0x00);
    if (vid != VID_RGB)
        crtc(0x93, 0x80); /* YUYV */
    crtc(0xb6, (vid == VID_PLANAR) ? 0x04 : 0x00);
    crtc(0xb7, (up >> 2) & 0xff);
    crtc(0xb8, (up >> 10) & 0xff);
    crtc(0xba, (vp >> 2) & 0xff);
    crtc(0xbb, (vp >> 10) & 0xff);
    crtc(0xb9, ((up >> 18) & 0x0f) | (((vp >> 18) & 0x0f) << 4));
    crtc(0xbe, ((up >> 22) & 1) << 1 | ((vp >> 22) & 1) << 2);
    crtc(0xbc, (stride / 2) >> 2);
    crtc(0xbd, 0);
    /* The bytes a depth has no use for are set so that they would match nothing. */
    crtc(0x95, lo & 0xff);
    crtc(0x96, (bytes > 1) ? ((lo >> 8) & 0xff) : 0xff);
    crtc(0x97, (bytes > 2) ? ((lo >> 16) & 0xff) : 0xff);
    crtc(0xa1, hi & 0xff);
    crtc(0xa2, (bytes > 1) ? ((hi >> 8) & 0xff) : 0x00);
    crtc(0xa3, (bytes > 2) ? ((hi >> 16) & 0xff) : 0x00);
    for (int i = 0; i < 3; i++) {
        crtc(0x9a + i, vk_lo[yuv_key][i]);
        crtc(0xa4 + i, vk_hi[yuv_key][i]);
    }
    crtc(0x9d, yuv_key ? 0x04 : 0x00);
    crtc(0xa7, blend ? 0x70 : 0x00);
    crtc(0xa8, blend ? 0x80 : 0xf8); /* the driver's "video alone" */
    crtc(0x98, (vid == VID_RGB) ? 0x02 : 0x42);
    for (int op = 0; op < 16; op++) {
        int bad = 0, shown = 0;

        crtc(0xa9, op);
        if (legacy)
            draw_old(480);
        else
            run_frames(2);
        for (int y = -2; y < KH + 2; y++)
            for (int x = -2; x < KW + 2; x++) {
                const int      in  = (x >= 0) && (x < KW) && (y >= 0) && (y < KH);
                const uint32_t g   = expect(KX + x, KY + y, 0);
                const uint32_t got = legacy ? (bmp.line[KY + y][KX + x] & 0xffffff) : pixel(KX + x, KY + y);
                uint32_t       want = g;

                if (in) {
                    const int ck = key_place(x, y) < 3;
                    int       chk = 1;
                    uint32_t  v, a;
                    uint8_t   c[3];

                    if (vid == VID_RGB) {
                        a = fb + y * stride + x * 2;
                        v = t16[vram_at(a) | (vram_at(a + 1) << 8)] & 0xffffff;
                    } else {
                        if (vid == VID_YUV) {
                            a    = fb + y * stride + (x >> 1) * 4;
                            c[0] = vram_at(a + (x & 1) * 2);
                            c[1] = vram_at(a + 1);
                            c[2] = vram_at(a + 3);
                        } else {
                            c[0] = vram_at(fb + y * stride + x);
                            c[1] = vram_at(up + (y >> 1) * (stride / 2) + (x >> 1));
                            c[2] = vram_at(vp + (y >> 1) * (stride / 2) + (x >> 1));
                        }
                        v = sis6306_overlay_yuv_to_rgb(c[0], c[1], c[2]);
                    }
                    if (!yuv_key) {
                        c[0] = v;
                        c[1] = v >> 8;
                        c[2] = v >> 16;
                    }
                    for (int i = 0; i < 3; i++)
                        chk &= (c[i] >= vk_lo[yuv_key][i]) && (c[i] <= vk_hi[yuv_key][i]);
                    if (blend) {
                        uint32_t o = 0;

                        for (int i = 0; i < 24; i += 8)
                            o |= ((((g >> i) & 0xff) * 7 + ((v >> i) & 0xff) * 8) / 15) << i;
                        v = o;
                    }
                    if ((op & 1 && ck && chk) || (op & 2 && ck && !chk) || (op & 4 && !ck && chk) || (op & 8 && !ck && !chk)) {
                        want = v;
                        shown++;
                    }
                }
                bad += got != want;
            }
        CHECK(!bad, "%d bpp, %s video, %s chroma key%s, CRA9 %Xh: %d of %d pixels wrong", bpp,
              (vid == VID_RGB) ? "RGB" : (vid == VID_YUV) ? "YUV" : "planar", yuv_key ? "YUV" : "RGB", blend ? ", blended" : "",
              op, bad, (KW + 4) * (KH + 4));
        CHECK(op ? ((shown > 0) || bad) : !shown, "CRA9 %Xh: %d pixels of video", op, shown);
    }
    crtc(0x98, 0x00);
    crtc(0xa7, 0);
    crtc(0xa8, 0);
    crtc(0x9d, 0);
    crtc(0xb6, 0);
    crtc(0x80, 0x00);
}

static void
test_overlay_keys(void)
{
    static const int bpps[] = { 8, 15, 16, 24, 32 };

    seq(0x0b, 0x80); /* true colour as blue, green, red */
    for (unsigned i = 0; i < sizeof(bpps) / sizeof(bpps[0]); i++) {
        if ((bpps[i] == 32) && (m->chip == SIS_CHIP_6326))
            continue;
        check_keys(bpps[i], VID_RGB, 0, 0);
        check_keys(bpps[i], VID_YUV, 0, 0);
        check_keys(bpps[i], VID_YUV, 1, 0);
        check_keys(bpps[i], VID_PLANAR, 1, 0);
    }
    check_keys(16, VID_YUV, 0, 1);
    seq(0x0b, 0x00);
}

/* Planar video (CRB6 D2): Y, U and V each from their own address, U and V with their own offset and at half the size
   both ways.  The window is 160x100 of 1:1 video at 80,30. */
static void
plane_regs(uint32_t up, uint32_t vp)
{
    crtc(0xb7, (up >> 2) & 0xff);
    crtc(0xb8, (up >> 10) & 0xff);
    crtc(0xba, (vp >> 2) & 0xff);
    crtc(0xbb, (vp >> 10) & 0xff);
    crtc(0xb9, ((up >> 18) & 0x0f) | (((vp >> 18) & 0x0f) << 4));
}

static void
y_regs(uint32_t fb)
{
    crtc(0x8a, (fb >> 2) & 0xff);
    crtc(0x8b, (fb >> 10) & 0xff);
    crtc(0x89, (fb >> 18) << ((m->chip == SIS_CHIP_6326) ? 4 : 3));
}

static int
planes_wrong(uint32_t fb, uint32_t up, uint32_t vp, uint32_t stride, uint32_t uvs, int packed, int twos)
{
    int bad = 0;

    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 160; x++) {
            const uint32_t got = legacy ? (bmp.line[30 + y][80 + x] & 0xffffff) : pixel(80 + x, 30 + y);
            const uint32_t p   = fb + y * stride + (x >> 1) * 4;
            uint8_t        yy  = packed ? vram_at(p + (x & 1) * 2) : vram_at(fb + y * stride + x);
            uint8_t        uu  = packed ? vram_at(p + 1) : vram_at(up + (y >> 1) * uvs + (x >> 1));
            uint8_t        vv  = packed ? vram_at(p + 3) : vram_at(vp + (y >> 1) * uvs + (x >> 1));

            bad += got != sis6306_overlay_yuv_to_rgb(yy, uu ^ (twos ? 0x80 : 0), vv ^ (twos ? 0x80 : 0));
        }
    return bad;
}

static void
planes_show(int frames)
{
    if (legacy) {
        for (int i = 0; i < frames; i++)
            sis6306_overlay_vsync(sv);
        draw_old(480);
    } else
        run_frames(frames);
}

static void
test_overlay_planes(void)
{
    static const struct {
        const char *what;
        uint32_t    y, u, v; /* the planes, above 1.5 MB */
        uint32_t    stride, uvs;
        int         twos;
    } t[] = {
        { "YV12 (V before U)", 0x00000, 0x18000, 0x14000, 512, 256, 0 },
        { "I420 (U before V)", 0x00000, 0x14000, 0x18000, 512, 256, 0 },
        { "U and V in other 256 KB parts", 0x00000, 0xc1234, 0x85678, 512, 256, 0 },
        { "an offset of its own for U and V", 0x04000, 0x44004, 0x80008, 768, 1020, 0 },
        { "two's complement U and V", 0x00000, 0x18000, 0x14000, 512, 256, 1 },
    };
    const uint32_t org = 0x180000;
    int            bad;

    mode(640, 480, 16);
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        window_regs(org + t[i].y, 80, 240, 30, 130, t[i].stride, 0);
        crtc(0x98, 0x00);
        crtc(0x93, 0x80);
        crtc(0xb6, 0x05); /* the drivers' value */
        crtc(0x9d, t[i].twos ? 0x02 : 0x00);
        crtc(0xa8, 0xf8);
        plane_regs(org + t[i].u, org + t[i].v);
        crtc(0xbc, (t[i].uvs >> 2) & 0xff);
        /* CRBD is no register of the 5597's, CRBE's address bits only the 530's. */
        crtc(0xbd, m->sis5597 ? 0x0f : 0x00);
        crtc(0xbe, (m->chip == SIS_CHIP_530) ? 0x00 : 0x06);
        crtc(0x98, 0x42);
        planes_show(2);
        bad = planes_wrong(org + t[i].y, org + t[i].u, org + t[i].v, t[i].stride, t[i].uvs, 0, t[i].twos);
        CHECK(!bad, "planar, %s: %d of 16000 pixels wrong", t[i].what, bad);
        /* D2 off: the same Y registers, packed. */
        crtc(0xb6, 0x01);
        planes_show(2);
        bad = planes_wrong(org + t[i].y, 0, 0, t[i].stride, 0, 1, t[i].twos);
        CHECK(!bad, "packed after planar, %s: %d of 16000 pixels wrong", t[i].what, bad);
        crtc(0x98, 0x00);
    }
    if (!m->sis5597) {
        /* CRBD: the offset's bits 8 and up. */
        window_regs(org, 80, 240, 30, 130, 512, 0);
        crtc(0x98, 0x00);
        crtc(0x93, 0x80);
        crtc(0x9d, 0x00);
        crtc(0xb6, 0x05);
        plane_regs(org + 0x20000, org + 0x40000);
        crtc(0xbc, 0x20);
        crtc(0xbd, 0x01);
        crtc(0xbe, 0x00);
        crtc(0x98, 0x42);
        planes_show(2);
        bad = planes_wrong(org, org + 0x20000, org + 0x40000, 512, 0x480, 0, 0);
        CHECK(!bad, "planar, CRBD: %d of 16000 pixels wrong", bad);
        crtc(0x98, 0x00);
    }
    if (m->chip == SIS_CHIP_6326) {
        /* The driver's flip writes U and V, then Y; X.Org's Y, then U and V.  A retrace in the middle shows no mixed
           picture, and a program that flips in every frame still gets its pictures. */
        const uint32_t f1 = org, f2 = org + 0x30000;

        window_regs(f1, 80, 240, 30, 130, 512, 0);
        crtc(0x98, 0x00);
        crtc(0x93, 0x80);
        crtc(0x9d, 0x00);
        crtc(0xbd, 0x00);
        crtc(0xbe, 0x00);
        crtc(0xbc, 256 >> 2);
        crtc(0xb6, 0x05);
        plane_regs(f1 + 0x18000, f1 + 0x14000);
        crtc(0x98, 0x42);
        planes_show(2);
        bad = planes_wrong(f1, f1 + 0x18000, f1 + 0x14000, 512, 256, 0, 0);
        CHECK(!bad, "planar flip, first buffer: %d of 16000 pixels wrong", bad);
        plane_regs(f2 + 0x18000, f2 + 0x14000);
        planes_show(1);
        bad = planes_wrong(f1, f1 + 0x18000, f1 + 0x14000, 512, 256, 0, 0);
        CHECK(!bad, "half a planar flip over a retrace: %d of 16000 pixels wrong", bad);
        y_regs(f2);
        planes_show(2);
        bad = planes_wrong(f2, f2 + 0x18000, f2 + 0x14000, 512, 256, 0, 0);
        CHECK(!bad, "planar flip, second buffer: %d of 16000 pixels wrong", bad);
        for (int i = 0; i < 6; i++) {
            const uint32_t f = (i & 1) ? f2 : f1;

            y_regs(f);
            plane_regs(f + 0x18000, f + 0x14000);
            sis6306_overlay_vsync(sv);
        }
        CHECK(m->ov_y == f2, "Y before U and V, a flip in every frame: %06X shown, not %06X", m->ov_y, f2);
        crtc(0x98, 0x00);
    }
    crtc(0xb6, 0);
    crtc(0x9d, 0);
    crtc(0xa8, 0);
    crtc(0xbc, 0);
    crtc(0xbd, 0);
    crtc(0xbe, 0);
    crtc(0x80, 0x00);
}

/* The 6326's engine: a ternary ROP, bit by bit. */
static uint8_t
rop3(uint8_t rop, uint8_t p, uint8_t s, uint8_t d)
{
    uint8_t r = 0;

    for (int i = 0; i < 8; i++)
        r |= ((rop >> ((((p >> i) & 1) << 2) | (((s >> i) & 1) << 1) | ((d >> i) & 1))) & 1) << i;
    return r;
}

/* A 16 bpp pattern: 8x8 from 128 bytes (8287h D1) or 4x8 from 64. */
static void
test_pattern(void)
{
    const uint32_t dst = 0x40000, pitch = 1280;

    mode(640, 480, 16);
    for (int i = 0; i < 128; i++)
        m->accel_regs[SIS6326_2D_PATTERN + i] = (uint8_t) (i * 37 + 11);
    for (int wide = 0; wide < 2; wide++) {
        int            bad = 0;
        const uint32_t da  = dst + 3 * pitch + 10; /* pixel 5 of a line that is not a pattern's first */
        const uint32_t row = da / pitch, col = (da % pitch) / 2;

        memset(&sv->vram[dst], 0, 32 * pitch);
        m->accel_bpp = 16;
        *(uint32_t *) &m->accel_regs[0x8284] = da | (wide ? (1u << 25) : 0);
        *(uint16_t *) &m->accel_regs[0x828a] = pitch;
        *(uint16_t *) &m->accel_regs[0x828c] = 2 * 21 - 1;
        *(uint16_t *) &m->accel_regs[0x828e] = 17 - 1;
        m->accel_regs[0x8293]                = 0xf0;
        sis6326_engine_execute(m, 0x38); /* pattern registers, both directions up */
        for (uint32_t y = 0; y < 17; y++)
            for (uint32_t x = 0; x < 42; x++) {
                const uint32_t px = col + x / 2, py = (row + y) & 7;
                const uint32_t i  = wide ? ((py * 8 + (px & 7)) * 2 + (x & 1)) : ((py * 4 + (px & 3)) * 2 + (x & 1));

                bad += sv->vram[da + y * pitch + x] != (uint8_t) (i * 37 + 11);
            }
        CHECK(!bad, "16 bpp pattern, %d pixels wide: %d bytes wrong", wide ? 8 : 4, bad);
    }
}

/* SR0B D0: what the CPU writes to the frame buffer is the BitBlt's source. */
static void
test_cpu_blt(void)
{
    static const uint8_t rops[] = { 0x88, 0x66, 0xee, 0x33, 0xb8, 0xca, 0x5a, 0x00, 0xcc };
    const uint8_t        sr0b   = seq_in(0x0b);
    const uint32_t       fg = 0x3a5cc7, pitch = 1920;

    for (int depth = 8; depth <= 24; depth += 8) {
        const int bpp = depth / 8;

        mode(640, 480, 8);
        seq(0x06, 0x82); /* the linear frame buffer */
        m->accel_bpp = depth;
        for (unsigned k = 0; k < sizeof(rops); k++)
            for (int n = 1; n <= 4; n <<= 1) {
                const uint32_t a = 0x30000 / pitch * pitch + 12 * bpp;
                uint8_t        old[24];
                int            bad = 0;

                for (int i = 0; i < 24; i++)
                    old[i] = sv->vram[a + i] = (uint8_t) (i * 91 + k * 13 + 5);
                *(uint32_t *) &m->accel_regs[0x8284] = 0;
                *(uint32_t *) &m->accel_regs[0x8290] = fg;
                *(uint16_t *) &m->accel_regs[0x828a] = pitch;
                m->accel_regs[0x8293]                = rops[k];
                m->accel_regs[0x82aa]                = 0x37; /* CPU source, foreground as pattern */
                m->accel_regs[0x82ab]                = 0;
                seq(0x0b, sr0b | 1);
                for (int i = 0; i < 24; i += n)
                    wr(LFB + a + i, 0x9d3e71c4u + i * 0x01030507u, n);
                seq(0x0b, sr0b & ~1);
                for (int i = 0; i < 24; i++) {
                    const uint32_t v = 0x9d3e71c4u + (i / n * n) * 0x01030507u;
                    const uint8_t  s = v >> ((i % n) * 8);

                    bad += sv->vram[a + i] != rop3(rops[k], fg >> ((i % bpp) * 8), s, old[i]);
                }
                CHECK(!bad, "CPU BitBlt, %d bpp, ROP %02X, %d bytes a write: %d of 24 wrong", depth, rops[k], n, bad);
            }
        /* D0 clear again, or another source: plain writes. */
        wr(LFB + 0x30000, 0x12345678, 4);
        CHECK(*(uint32_t *) &sv->vram[0x30000] == 0x12345678, "SR0B D0 clear: a plain write");
        m->accel_regs[0x82aa] = 0x36;
        seq(0x0b, sr0b | 1);
        wr(LFB + 0x30000, 0x9abcdef0, 4);
        CHECK(*(uint32_t *) &sv->vram[0x30000] == 0x9abcdef0, "video memory source: a plain write");
        /* Clipping: the inside, pixels 14-15 of the lines the write is on. */
        if (bpp == 1) {
            const uint32_t l = 0x30000 / pitch;

            memset(&sv->vram[l * pitch], 0x55, 64);
            *(uint16_t *) &m->accel_regs[0x82a0] = 14;
            *(uint16_t *) &m->accel_regs[0x82a2] = l;
            *(uint16_t *) &m->accel_regs[0x82a4] = 15;
            *(uint16_t *) &m->accel_regs[0x82a6] = l;
            m->accel_regs[0x8293]                = 0x33;
            m->accel_regs[0x82aa]                = 0xf7;
            wr(LFB + l * pitch + 12, 0x01020304, 4);
            CHECK(*(uint32_t *) &sv->vram[l * pitch + 12] == 0xfefd5555, "clipped: %08X", *(uint32_t *) &sv->vram[l * pitch + 12]);
            /* Through the segment at A0000h. */
            m->accel_regs[0x82aa] = 0x37;
            seq(0x06, 0x02);
            out(0x3cd, 0x00);
            sv->vram[700] = 0x0f;
            wr(0xa0000 + 700, 0x35, 1);
            CHECK(sv->vram[700] == 0xca, "through the segment: %02X", sv->vram[700]);
        }
        m->accel_regs[0x82aa] = 0;
        seq(0x0b, sr0b);
        seq(0x06, 0x02);
    }
    fill_vram();
}

/* CR11's vertical retrace interrupt: INTA# on the 6326 and 5597, nothing on the 530. */
static void
test_irq(void)
{
    vgacore_t *c    = (vgacore_t *) sv->vgacore;
    int        seen = 0;

    mode(640, 480, 8);
    run_frames(1);
    crtc(0x11, 0x0c);
    crtc(0x11, 0x1c);
    for (int i = 0; i < c->vtotal + 2; i++) {
        run_lines(1);
        seen |= pci_irq_level;
    }
    CHECK(seen == (m->chip == SIS_CHIP_6326), "INTA# %s", seen ? "raised" : "not raised");
    crtc(0x11, 0x0c);
    CHECK(!pci_irq_level, "INTA# still out after CR11 bit 4 cleared");
    pci_irq_level = 0;
}

int
main(int argc, char **argv)
{
    const char *only = getenv("SIS_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("SIS_SHOW"))
        max_shown = atoi(getenv("SIS_SHOW"));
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
        if (m->chip == SIS_CHIP_6326) {
            test_pattern();
            test_cpu_blt();
        }
        test_overlay_interlaced();
        test_overlay_keys();
        test_overlay_planes();
        if (!legacy) {
            test_timing();
            test_hsync();
            test_depths();
            test_start();
            test_interlace();
            test_line_compare();
            test_writes();
            test_cursor();
            test_overlay();
            test_overlay_flip();
            test_irq();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
