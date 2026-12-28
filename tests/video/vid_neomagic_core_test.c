/*
 * Beige: tests of the NeoMagic MagicGraph 128ZV (src/video/vid_neomagic.c, NM2093) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real vid_svga.c. With "legacy" as
 * the first argument the card runs on the old code and only the checks that hold for both run. On the core the card
 * also gets a twin on the old code: the same random processor accesses, banked and linear, must leave the same
 * memory, read the same and cost the same, and the modes must have its size and line period. The picture is checked
 * against the memory: the packed depths, the start address, the line step and the split screen, the pointer, the
 * overlay and its key, what the drawing engine wrote, and the panel with its scaling and centring.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#include "../../src/video/vid_neomagic.c"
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
void video_timing_update(video_timing_t *timing)
{
    timing->generation = video_timing_generation;
    timing->write_b = 3;
    timing->write_w = 5;
    timing->write_l = 9;
    timing->read_b  = 13;
    timing->read_w  = 17;
    timing->read_l  = 29;
}
void video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    if (timing) {
        timing->desc = desc;
        video_timing_update(timing);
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
void rom_free(rom_t *rom) { free(rom->rom); rom->rom = NULL; }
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
/* Which ports each card has installed (counted per port, as io.c's list would hold them). */
#define MAX_IO 16
static void   *io_owner[MAX_IO];
static uint8_t io_count[MAX_IO][0x400];

static int
io_slot(void *p)
{
    for (int i = 0; i < MAX_IO; i++)
        if (io_owner[i] == p)
            return i;
    for (int i = 0; i < MAX_IO; i++)
        if (!io_owner[i]) {
            io_owner[i] = p;
            return i;
        }
    return 0;
}

void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    const int k = io_slot(p);

    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        io_count[k][i]++;
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    const int k = io_slot(p);

    (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol;
    for (int i = b; (i < (b + s)) && (i < 0x400); i++)
        if (io_count[k][i])
            io_count[k][i]--;
}


/* Bus master and physical memory: nothing behind them. */
uint8_t mem_readb_phys(uint32_t addr) { (void) addr; return 0xff; }
uint32_t mem_readl_phys(uint32_t addr) { (void) addr; return 0xffffffff; }
void mem_writeb_phys(uint32_t addr, uint8_t val) { (void) addr; (void) val; }
void mem_writel_phys(uint32_t addr, uint32_t val) { (void) addr; (void) val; }

double     pci_timing = 5.0;
unsigned int  cpu_bus_timestamp_users;
uint64_t   cpu_bus_timestamp(void) { return tsc; }
void       sub_cycles(int c) { cycles -= c; }
void       device_set_context(device_context_t *c, const device_t *dev, int inst) { (void) dev; (void) inst; memset(c, 0, sizeof(*c)); }
ini_t         config_get_ini(void) { return NULL; }
ini_section_t ini_find_section(ini_t ini, const char *name) { (void) ini; (void) name; return NULL; }
ini_section_t ini_find_or_create_section(ini_t ini, const char *name) { (void) ini; (void) name; return NULL; }
void          ini_section_set_int(ini_section_t s, const char *name, int val) { (void) s; (void) name; (void) val; }
char         *ini_section_get_string(ini_section_t s, const char *name, char *def) { (void) s; (void) name; return def; }
void          video_wait_for_blit_monitor(monitor_t *monitor) { (void) monitor; }
void          destroy_bitmap(bitmap_t *b) { free(b->dat); free(b); }

bitmap_t *
create_bitmap(int w, int h)
{
    bitmap_t *b = calloc(1, sizeof(*b));

    b->w   = w;
    b->h   = h;
    b->dat = calloc((size_t) w * h, sizeof(uint32_t));
    for (int y = 0; y < h; y++)
        b->line[y] = b->dat + w * y;
    return b;
}

/* ---- harness ---------------------------------------------------------- */

static neomagic_t *m;     /* the card the helpers talk to */
static neomagic_t *main3; /* the card under test */
static neomagic_t *twin;  /* the same card on the old code (core runs only) */
static svga_t     *sv;
static bitmap_t    bmp;
static int         legacy;
static int         failures;
static int         checks;
static uint32_t    t6[256];
static uint32_t    t8[256];
static uint32_t    t332[256];
static uint32_t    t15[65536];
static uint32_t    t16[65536];
static const char *cardname;

#define LFB 0xe0000000u

#define CHECK(cond, ...)                                             \
    do {                                                             \
        checks++;                                                    \
        if (!(cond)) {                                               \
            if (failures++ < 60) {                                   \
                printf("FAIL %s %s:%d: ", cardname, __func__, __LINE__); \
                printf(__VA_ARGS__);                                 \
                printf("\n");                                        \
            }                                                        \
        }                                                            \
    } while (0)

#define BOTH(stmt)       \
    do {                 \
        if (twin) {      \
            use(twin);   \
            stmt;        \
        }                \
        use(main3);      \
        stmt;            \
    } while (0)

static void
use(neomagic_t *c)
{
    m  = c;
    sv = &c->svga;
}

/* What the card keeps between register writes for its access timing agrees with the registers. */
static void
check_kept(const char *when)
{
    if (!sv->vgacore)
        return;
    CHECK(m->core_fast == (sv->chain4 && (sv->gdcreg[8] == 0xff) && !(sv->gdcreg[3] & 0x18) && !sv->gdcreg[1]), "%s: fast %d", when, m->core_fast);
    CHECK(m->core_blanked == ((sv->seqregs[1] & 0x20) || !(sv->crtc[0x17] & 0x80) || !(sv->attraddr & 0x20)), "%s: blanked %d", when,
          m->core_blanked);
}

static void
out(uint16_t p, uint8_t v)
{
    neomagic_out(p, v, m);
    check_kept("after a write");
}

static uint8_t in(uint16_t p) { return neomagic_in(p, m); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
static void    mmio(uint32_t off, uint32_t v) { m->mmio_mapping.write_l(m->mmio_mapping.base + off, v, m->mmio_mapping.priv); }

static uint32_t
pal(int i)
{
    return (t6[i & 63] << 16) | (t6[(i >> 2) & 63] << 8) | t6[(i * 5) & 63];
}

static void
mode_640(int depth)
{
    static const uint8_t cr[0x19] = { 0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0xea, 0x8c, 0xdf, 0x28, 0x00, 0xe7, 0x04, 0xe3, 0xff };
    static const uint8_t bytes[5] = { 0, 1, 2, 2, 3 };

    crtc(0x11, 0x00);
    for (int i = 0; i < 0x19; i++)
        crtc(i, cr[i]);
    gdc(0x0e, 0);
    gdc(0x0f, 0);
    gdc(0x90, depth);
    if (depth) {
        crtc(0x13, 80 * bytes[depth]);
        seq(4, 0x0e);
        gdc(5, 0x40);
    } else {
        seq(4, 0x06);
        gdc(5, 0x00);
    }
}

static void
setup_card(void)
{
    neomagic_pci_write(0, 0x13, 1, LFB >> 24, m);
    neomagic_pci_write(0, 0x04, 1, 0x03, m);
    out(0x3c2, 0xe3);
    gdc(0x09, 0x26);
    seq(0, 3);
    seq(1, 1);
    seq(2, 0x0f);
    seq(4, 0x06);
    gdc(5, 0x00);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    gdc(0x11, 0xc0);
    gdc(0x20, 0x01);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x10, 0x01);
    attr(0x12, 0x0f);
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i & 63);
        out(0x3c9, (i >> 2) & 63);
        out(0x3c9, (i * 5) & 63);
    }
}

static void
fill_vram(void)
{
    for (uint32_t i = 0; i < NM2093_VRAM_SIZE; i++)
        sv->vram[i] = (i * 2654435761u) >> 24;
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static neomagic_t *
make_card(const device_t *d, int old)
{
    neomagic_t *c;

    vga_legacy_core = old;
    c               = d->init(d);
    use(c);
    setup_card();
    fill_vram();
    return c;
}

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

/* A pixel of a packed mode as the memory at byte a holds it. */
static uint32_t
packed(int depth, uint32_t a)
{
    const uint8_t *v = sv->vram + a;

    switch (depth) {
        case 1:
            return pal(v[0]);
        case 2:
            return t15[(v[0] | (v[1] << 8)) & 0x7fff] & 0xffffff;
        case 3:
            return t16[v[0] | (v[1] << 8)] & 0xffffff;
        default:
            return v[0] | (v[1] << 8) | (v[2] << 16);
    }
}

static void
compare_old(const char *what)
{
    vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
    svga_t      *o       = &twin->svga;
    const double newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double oldline = (double) o->dispontime + (double) o->dispofftime;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f", what, newline, oldline);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK(main3->scanout_enabled == twin->scanout_enabled, "%s: scanout %d, the old code %d", what, main3->scanout_enabled,
          twin->scanout_enabled);
    CHECK(abs(main3->scanout_read_fp - twin->scanout_read_fp) <= 2, "%s: scanout read %d, the old code %d", what,
          main3->scanout_read_fp, twin->scanout_read_fp);
    CHECK(abs(main3->scanout_write_fp - twin->scanout_write_fp) <= 2, "%s: scanout write %d, the old code %d", what,
          main3->scanout_write_fp, twin->scanout_write_fp);
}

/* ---- tests ------------------------------------------------------------ */

static void
test_ports(void)
{
    uint8_t v;

    out(0x3c2, 0xe2);
    v = in(0x3ba);
    CHECK(v != 0xff, "mono status read %02X", v);
    out(0x3c2, 0xe3);
    out(0x3c7, 0x41);
    v = in(0x3c9);
    CHECK(v == 1, "palette 41h red %02X", v);
    /* The extended registers and their indexes. */
    out(0x3ce, 0x15);
    out(0x3cf, 0x07);
    CHECK(in(0x3ce) == 0x15, "GDC index %02X", in(0x3ce));
    CHECK(in(0x3cf) == 0x07, "GR15 %02X", in(0x3cf));
    CHECK((sv->read_bank == 0x1c000) && (sv->write_bank == 0x1c000), "GR15 banks %05X/%05X", sv->read_bank, sv->write_bank);
    gdc(0x11, 0xc1);
    gdc(0x16, 0x04);
    CHECK((sv->read_bank == 0x1c000) && (sv->write_bank == 0x10000), "GR15/GR16 banks %05X/%05X", sv->read_bank, sv->write_bank);
    gdc(0x11, 0xc0);
    CHECK(sv->write_bank == 0x1c000, "back to one bank: %05X", sv->write_bank);
    gdc(0x15, 0);
    gdc(0x16, 0);
    out(0x3d4, 0x1a);
    v = in(0x3d5);
    out(0x3d4, 0x33);
    out(0x3d5, 0x5a);
    CHECK(in(0x3d5) == 0x5a, "CR33 %02X", in(0x3d5));
    out(0x3d4, 0x1a);
    CHECK(in(0x3d5) == v, "CR1A changed");
    /* CR11 bit 7 protects CR00-07, and leaves CR07 bit 4. */
    crtc(0x11, 0x00);
    crtc(0x00, 0x5f);
    crtc(0x07, 0x00);
    crtc(0x11, 0x80);
    crtc(0x00, 0x12);
    crtc(0x07, 0xff);
    CHECK((sv->crtc[0] == 0x5f) && (sv->crtc[7] == 0x10), "protected CR00 %02X CR07 %02X", sv->crtc[0], sv->crtc[7]);
    crtc(0x11, 0x00);
    /* 3C8h while the palette is read: the next entry from the start, the one after it from green on. */
    for (int first = 253; first < 256; first += 2) {
        out(0x3c7, first);
        for (int k = 0; k < 7; k++) {
            const int at = in(0x3c8);

            CHECK(at == ((first + 1 + k / 3 + (k % 3 == 2)) & 0xff), "3C8 after 3C7 = %d and %d reads: %d", first, k, at);
            (void) in(0x3c9);
        }
    }
    /* The PCI command's memory bit shuts the window whatever GR06 and Misc say after. */
    neomagic_pci_write(0, 0x04, 1, 0x01, m);
    gdc(6, 0x01);
    gdc(6, 0x05);
    CHECK(!sv->mapping.enable, "the window is open with PCI memory off");
    neomagic_pci_write(0, 0x04, 1, 0x03, m);
    CHECK(sv->mapping.enable, "the window is shut with PCI memory on");
    BOTH(neomagic_reset(m); check_kept("after a reset"); setup_card());
}

static uint32_t rnd_state = 1;

static uint32_t
rnd(void)
{
    rnd_state = rnd_state * 1664525u + 1013904223u;
    return rnd_state >> 8;
}

static uint32_t
access_mem(int wr, int linear, int size, uint32_t off, uint32_t val, int *cost)
{
    mem_mapping_t *mp     = linear ? &m->linear_mapping : &sv->mapping;
    const uint32_t a      = linear ? (LFB + off) : (0xa0000 + (off & 0xffff));
    const int      before = cycles;
    uint32_t       ret    = 0;

    if (wr) {
        if (size == 4)
            mp->write_l(a, val, mp->priv);
        else if (size == 2)
            mp->write_w(a, val, mp->priv);
        else
            mp->write_b(a, val, mp->priv);
    } else
        ret = (size == 4) ? mp->read_l(a, mp->priv) : ((size == 2) ? mp->read_w(a, mp->priv) : mp->read_b(a, mp->priv));
    *cost = before - cycles;
    return ret;
}

/* A packed mode keeps write mode 0, read mode 0 and every plane: the old code passed over them for words but not for
   bytes, the core never does. */
/* The same accesses on both codes: random planar and packed set-ups, banks, windows and sizes. */
static void
test_memory(void)
{
    for (int round = 0; round < 600; round++) {
        const int     packed_mode = rnd() & 1;
        const uint8_t gr1 = (rnd() & 3) ? 0 : (rnd() & 15), gr3 = (rnd() & 3) ? 0 : (rnd() & 0x1f), gr5 = packed_mode ? 0 : (rnd() & 0x0b);
        const uint8_t gr8 = (rnd() & 3) ? 0xff : rnd(), map = (packed_mode || (rnd() & 1)) ? 15 : (rnd() & 15), rd = rnd() & 3;
        const uint8_t bank = (rnd() & 3) ? (rnd() & 0x3f) : (0x44 + (rnd() & 7)), sr = rnd(), cc = rnd() & 15, cdc = rnd() & 15;
        const uint8_t wbank = rnd() & 0x4f, two = !(rnd() & 3);
        const int     oddeven = !packed_mode && !(rnd() & 3);
        /* GR05 bit 4 alone: the reads drop A0, the writes don't. */
        const int     oddread = !packed_mode && !(rnd() & 3);

        BOTH(seq(4, packed_mode ? 0x0e : (oddeven ? 0x02 : 0x06)); seq(2, map); gdc(0, sr & 15); gdc(1, gr1); gdc(2, cc); gdc(3, gr3);
             gdc(4, rd); gdc(5, gr5 | ((oddeven || oddread) ? 0x10 : 0)); gdc(6, oddeven ? 0x07 : 0x05); gdc(7, cdc); gdc(8, gr8); gdc(0x15, bank); gdc(0x16, wbank);
             gdc(0x11, 0xc0 | two));
        /* The old code's word reads leave the latches alone in a packed mode. */
        main3->svga.latch = twin->svga.latch;
        for (int k = 0; k < 60; k++) {
            const int      wr = rnd() & 1, linear = rnd() & 1, any = 1 << (rnd() % 3);
            /* In a packed mode the old code's word and dword writes passed over GR01, GR03 and GR08, its bytes didn't. */
            const int      size = (packed_mode && (gr1 || gr3 || (gr8 != 0xff))) ? 1 : any;
            uint32_t       off = rnd() ^ (rnd() << 12), val = rnd() ^ (rnd() << 16);
            uint32_t       got[2] = { 0, 0 };
            int            cost[2] = { 0, 0 };

            off &= linear ? 0x1fffff : 0xffff;
            if (rnd() & 1)
                off &= ~3u;
            if (!linear && (off > 0xfffc))
                off = 0xfffc;
            /* Round the memory's end; the old code took a packed access that starts before it whole. */
            if (linear && (rnd() & 7) == 0)
                off = packed_mode ? (0x120000 + ((rnd() & 3) - 2) * 4) : (0x48000 - (rnd() & 7));
            if (off > 0x1ffff0)
                off = 0x1ffff0;
            use(twin);
            got[0] = access_mem(wr, linear, size, off, val, &cost[0]);
            use(main3);
            got[1] = access_mem(wr, linear, size, off, val, &cost[1]);
            /* A packed read past the memory's end leaves ones in the core's latches, nothing in the old code's;
               nobody knows which the chip does. */
            if (packed_mode && !wr)
                main3->svga.latch = twin->svga.latch;
            CHECK(got[0] == got[1], "%s %s%d at %06X: %08X, the old code %08X (packed %d oddeven %d/%d GR05 %02X bank %02X)",
                  linear ? "linear" : "banked", "read", size * 8, off, got[1], got[0], packed_mode, oddeven, oddread, gr5, bank);
            CHECK(cost[0] == cost[1], "%s %s%d at %06X costs %d cycles, the old code %d (packed %d)", linear ? "linear" : "banked",
                  wr ? "write" : "read", size * 8, off, cost[1], cost[0], packed_mode);
        }
        if (memcmp(twin->svga.vram, main3->svga.vram, NM2093_VRAM_SIZE)) {
            uint32_t a = 0;

            while (twin->svga.vram[a] == main3->svga.vram[a])
                a++;
            CHECK(0, "round %d: memory differs at %06X: %02X, the old code %02X (packed %d oddeven %d GR05 %02X GR01 %02X GR03 %02X GR08 "
                     "%02X map %X bank %02X/%02X two %d)",
                  round, a, main3->svga.vram[a], twin->svga.vram[a], packed_mode, oddeven, gr5, gr1, gr3, gr8, map, bank, wbank, two);
            memcpy(main3->svga.vram, twin->svga.vram, NM2093_VRAM_SIZE);
        }
    }
    BOTH(gdc(6, 0x05); gdc(0, 0); gdc(1, 0); gdc(3, 0); gdc(8, 0xff); gdc(5, 0); gdc(0x15, 0); gdc(0x16, 0); gdc(0x11, 0xc0); seq(2, 15); fill_vram());
}

/* Graphics that blink (AR10 bit 3; the BIOS's mode Fh: planes 0 and 2 only): pixel bit 3 blinks where plane 3
   is set or left out, and is 1 where it is clear. */
static void
test_graphics_blink(void)
{
    for (int planes = 0; planes < 16; planes++) {
        int seen[2] = { 0, 0 };

        BOTH(mode_640(0));
        attr(0x12, planes);
        attr(0x10, 0x09);
        for (int i = 0; i < 16; i++)
            attr(i, 0x30 | i);
        for (int f = 0; f < 5; f++) {
            const vgacore_t *c = (vgacore_t *) sv->vgacore;
            int              on;

            run_frames(8);
            on = !((c->frame - 1) & 0x10); /* the frame shown was drawn before the last retrace */
            seen[on]++;
            for (int x = 0; x < 64; x++) {
                const uint8_t *m   = sv->vram + (x >> 3) * 4;
                int            v   = 0;
                int            idx;

                for (int p = 0; p < 4; p++)
                    v |= ((m[p] >> (7 - (x & 7))) & 1) << p;
                idx = v & planes & 7;
                if ((planes & 8) && !(v & 8))
                    idx |= 8;
                else if (on)
                    idx |= 8;
                CHECK(pixel(x, 0) == pal(0x30 | idx), "blinking graphics, planes %X, value %X, blink %d: %06X, expected %06X", planes, v, on,
                      pixel(x, 0), pal(0x30 | idx));
            }
        }
        CHECK(seen[0] && seen[1], "both blink phases seen");
    }
    BOTH(attr(0x12, 0x0f); attr(0x10, 0x01); for (int i = 0; i < 16; i++) attr(i, i));
}

static void
test_depths(void)
{
    static const uint8_t bytes[5] = { 0, 1, 2, 2, 3 };
    char                 what[64];

    BOTH(mode_640(0));
    run_frames(2);
    compare_old("640x480x16");
    BOTH(crtc(0x11, 0x00); crtc(0x02, 0x4f));
    compare_old("640x480x16, blanked from the last character");
    for (int depth = 1; depth <= 4; depth++) {
        const int      b     = bytes[depth];
        const uint32_t start = 0x10000 + 0x123; /* 4-byte units, past CR0C/0D */

        BOTH(mode_640(depth));
        {
            const uint8_t dpms = sv->dpms; /* neither the panel nor a monitor is on here */

            sv->dpms = 0;
            WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
            sv->dpms = dpms;
            svga_recalctimings(sv);
            run_frames(2); /* the monitor goes back to sleep, its screen black */
            vgacore_invalidate(sv);
        }
        run_frames(2);
        snprintf(what, sizeof(what), "640x480 depth %d", depth);
        compare_old(what);
        for (int y = 0; y < 480; y += 43)
            for (int x = 0; x < 640; x += 37)
                CHECK(pixel(x, y) == packed(depth, (y * 640 + x) * b), "%s at %d,%d: %06X, expected %06X", what, x, y, pixel(x, y),
                      packed(depth, (y * 640 + x) * b));
        /* The start past 256 KB, and a line of more than 255 units. */
        gdc(0x0e, start >> 16);
        crtc(0x0c, start >> 8);
        crtc(0x0d, start);
        gdc(0x0f, 0x01);
        crtc(0x13, 0x02);
        run_frames(3);
        for (int y = 0; y < 330; y += 43)
            for (int x = 0; x < 640; x += 37) {
                const uint32_t a = start * 4 + y * (0x102 * 8) + x * b;

                if (a < (NM2093_VRAM_SIZE - 4))
                    CHECK(pixel(x, y) == packed(depth, a), "%s started at %d,%d: %06X, expected %06X", what, x, y, pixel(x, y), packed(depth, a));
            }
        gdc(0x0e, 0);
        gdc(0x0f, 0);
        /* The split screen comes from address 0. */
        mode_640(depth);
        crtc(0x0c, 0x40);
        crtc(0x18, 199);
        crtc(0x07, 0x2e);
        crtc(0x09, 0x00);
        run_frames(3);
        CHECK(pixel(9, 199) == packed(depth, 0x10000 + (199 * 640 + 9) * b), "%s: line above the split", what);
        CHECK(pixel(9, 210) == packed(depth, (10 * 640 + 9) * b), "%s: below the split %06X, expected %06X", what, pixel(9, 210),
              packed(depth, (10 * 640 + 9) * b));
    }
    /* Low resolution: the half dot clock and AR10 bit 6 show a pixel as two dots. */
    for (int k = 0; k < 2; k++) {
        BOTH(mode_640(3); seq(1, k ? 0x01 : 0x09); attr(0x10, k ? 0x41 : 0x01));
        run_frames(2);
        for (int y = 0; y < 480; y += 61)
            for (int x = 0; x < 320; x += 37)
                CHECK((pixel(2 * x, y) == packed(3, y * 1280 + x * 2)) && (pixel(2 * x + 1, y) == pixel(2 * x, y)),
                      "%s at %d,%d: %06X %06X, expected %06X", k ? "AR10 bit 6" : "SR01 bit 3", x, y, pixel(2 * x, y), pixel(2 * x + 1, y),
                      packed(3, y * 1280 + x * 2));
        {
            vgacore_t   *c       = (vgacore_t *) main3->svga.vgacore;
            const double newline = (double) c->char_ticks * (double) c->htotal;
            const double oldline = (double) twin->svga.dispontime + (double) twin->svga.dispofftime;

            CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "low resolution %d: line period %.0f, the old code %.0f", k, newline, oldline);
        }
    }
    BOTH(seq(1, 1); attr(0x10, 0x01));
}

static void
test_engine(void)
{
    /* A picture the core has drawn, then a fill in display memory behind its back. */
    mode_640(1);
    run_frames(3);
    memset(sv->vram + 100 * 640, 0x2a, 640);
    neomagic_mark_vram_changed(sv, 100 * 640, 640);
    run_frames(2);
    CHECK(pixel(300, 100) == pal(0x2a), "a line the engine wrote: %06X, expected %06X", pixel(300, 100), pal(0x2a));
    fill_vram();
    run_frames(2);
}

static void
cursor_at(int x, int y)
{
    const uint32_t at = 0x11f800; /* 1150 KB */

    /* Row 0-63: 8 pixels bg (mask and source), 8 fg (mask), 8 inverted (source), 40 clear. */
    memset(sv->vram + at, 0, 1024);
    for (int r = 0; r < 64; r++) {
        sv->vram[at + r * 16 + 0]  = 0xff;
        sv->vram[at + r * 16 + 2]  = 0xff;
        sv->vram[at + r * 16 + 8]  = 0xff;
        sv->vram[at + r * 16 + 9]  = 0xff;
    }
    mmio(NM_CURSOR_X, x);
    mmio(NM_CURSOR_Y, y);
    mmio(NM_CURSOR_BG, 0x0000ff);
    mmio(NM_CURSOR_FG, 0x00ff00);
    mmio(NM_CURSOR_ADDRESS, (((at >> 10) & 0x0f) << 8) | ((at >> 10) >> 4));
    gdc(0x82, 1);
}

static void
test_cursor(void)
{
    mode_640(3);
    cursor_at(200, 150);
    run_frames(3);
    CHECK(sv->hwcursor.ena && (sv->hwcursor.addr == 0x11f800), "pointer at %06X", sv->hwcursor.addr);
    for (int y = 150; y < 214; y += 21) {
        CHECK(pixel(203, y) == 0xff0000, "background colour %06X", pixel(203, y));
        CHECK(pixel(211, y) == 0x00ff00, "foreground colour %06X", pixel(211, y));
        CHECK(pixel(219, y) == (packed(3, (y * 640 + 219) * 2) ^ 0xffffff), "inverted %06X", pixel(219, y));
        CHECK(pixel(230, y) == packed(3, (y * 640 + 230) * 2), "clear %06X", pixel(230, y));
    }
    CHECK(pixel(203, 149) == packed(3, (149 * 640 + 203) * 2), "above the pointer");
    CHECK(pixel(203, 214) == packed(3, (214 * 640 + 203) * 2), "below the pointer");
    cursor_at(636, 470);
    run_frames(3);
    CHECK(pixel(203, 160) == packed(3, (160 * 640 + 203) * 2), "the pointer left a trail");
    CHECK(pixel(637, 475) == 0xff0000, "at the right edge %06X", pixel(637, 475));
    gdc(0x82, 0);
    run_frames(3);
    CHECK(pixel(637, 475) == packed(3, (475 * 640 + 637) * 2), "pointer off %06X", pixel(637, 475));
}

static void
test_overlay(void)
{
    const uint32_t at = 0xa0000;

    mode_640(3);
    /* 565 source of 100 x 50 at 64,80, 1:1, in place and then keyed. */
    for (int y = 0; y < 50; y++)
        for (int x = 0; x < 100; x++) {
            sv->vram[at + y * 256 + x * 2]     = x;
            sv->vram[at + y * 256 + x * 2 + 1] = y;
        }
    gdc(0xb1, 0);
    gdc(0xb2, 64);
    gdc(0xb3, 163);
    gdc(0xb4, 0);
    gdc(0xb5, 80);
    gdc(0xb6, 129);
    gdc(0xb7, (at >> 1) >> 16);
    gdc(0xb8, (at >> 1) >> 8);
    gdc(0xb9, at >> 1);
    gdc(0xba, 0);
    gdc(0xbb, 128);
    gdc(0xbf, 0x02);
    gdc(0xc0, 0x10);
    gdc(0xc1, 0x00);
    gdc(0xc2, 0x10);
    gdc(0xc3, 0x00);
    gdc(0xb0, NM_OVERLAY_ENABLE | NM_OVERLAY_RGB);
    run_frames(3);
    CHECK(sv->overlay.ena, "the overlay is on");
    CHECK(pixel(64, 100) == (t16[(20 << 8) | 0] & 0xffffff), "overlay's left %06X, expected %06X", pixel(64, 100), t16[20 << 8] & 0xffffff);
    CHECK(pixel(100, 100) == (t16[(20 << 8) | 36] & 0xffffff), "overlay %06X, expected %06X", pixel(100, 100), t16[(20 << 8) | 36] & 0xffffff);
    CHECK(pixel(63, 100) == packed(3, (100 * 640 + 63) * 2), "left of the overlay");
    CHECK(pixel(100, 79) == packed(3, (79 * 640 + 100) * 2), "above the overlay");
    CHECK(pixel(100, 130) == packed(3, (130 * 640 + 100) * 2), "below the overlay");
    /* The key: one pixel of the picture has it. */
    sv->vram[(100 * 640 + 90) * 2]     = 0x1f;
    sv->vram[(100 * 640 + 90) * 2 + 1] = 0xf8;
    gdc(0xc5, 0x1f);
    gdc(0xc6, 0x00);
    gdc(0xc7, 0x1f);
    gdc(0xb0, NM_OVERLAY_ENABLE | NM_OVERLAY_RGB | NM_OVERLAY_KEYED);
    run_frames(3);
    CHECK(pixel(90, 100) == (t16[(20 << 8) | 26] & 0xffffff), "on the key %06X, expected %06X", pixel(90, 100), t16[(20 << 8) | 26] & 0xffffff);
    CHECK(pixel(91, 100) == packed(3, (100 * 640 + 91) * 2), "beside the key %06X", pixel(91, 100));
    gdc(0xb0, 0);
    fill_vram();
    run_frames(3);
    CHECK(pixel(100, 100) == packed(3, (100 * 640 + 100) * 2), "overlay off %06X", pixel(100, 100));
}

static uint32_t panel_px(int x, int y) { return m->panel_buf->line[y][x] & 0xffffff; }

static void
test_panel(void)
{
    /* The driver's short vertical total with the panel on: every line shows, at the panel's rate. */
    BOTH(mode_640(1); for (int i = 0x98; i < 0xa0; i++) gdc(i, 0x07); crtc(0x11, 0x0c); gdc(0x20, 0x02); crtc(0x10, 0x03); crtc(0x07, 0x1e); crtc(0x06, 0x0b));
    run_frames(3);
    compare_old("panel, short sync");
    CHECK(pixel(5, 479) == packed(1, 479 * 640 + 5), "last line %06X", pixel(5, 479));
    /* 800 x 600, stretched. */
    main3->panel_id      = 2;
    main3->panel_scaling = 1;
    run_frames(3);
    CHECK(main3->panel_buf != NULL, "no panel picture");
    if (main3->panel_buf) {
        CHECK((test_monitor.mon_xsize == 800) && (test_monitor.mon_ysize == 600), "panel %d x %d", test_monitor.mon_xsize, test_monitor.mon_ysize);
        for (int y = 0; y < 600; y += 57)
            for (int x = 0; x < 800; x += 53)
                CHECK(panel_px(x, y) == packed(1, (y * 480 / 600) * 640 + x * 640 / 800), "stretched at %d,%d: %06X", x, y, panel_px(x, y));
        gdc(0x30, 0x10);
        run_frames(3);
        CHECK(!panel_px(79, 300) && !panel_px(400, 59), "centred: a border");
        CHECK(panel_px(80 + 33, 60 + 44) == packed(1, 44 * 640 + 33), "centred: %06X", panel_px(80 + 33, 60 + 44));
        gdc(0x30, 0x00);
        /* Text in 8-dot cells gets a ninth column of its background. */
        fill_vram();
        BOTH(mode_640(0));
        gdc(6, 0x0e);
        gdc(5, 0x10);
        seq(4, 0x02);
        crtc(0x09, 0x4f);
        crtc(0x17, 0xa3);
        attr(0x10, 0x00);
        for (int r = 0; r < 30; r++)
            for (int k = 0; k < 80; k++) {
                const uint32_t a = (r * 80 + k) * 2;

                sv->vram[a * 4]     = 0;
                sv->vram[a * 4 + 1] = (((r + k) & 15) << 4) | ((r + k) & 15);
            }
        vgacore_invalidate(sv);
        run_frames(3);
        for (int y = 5; y < 600; y += 57)
            for (int x = 0; x < 800; x += 7) {
                const int cell = ((x * 720) / 800) / 9;
                const int row  = (y * 480 / 600) / 16;

                CHECK(panel_px(x, y) == pal((row + cell) & 15), "stretched text at %d,%d: %06X, expected %06X", x, y, panel_px(x, y),
                      pal((row + cell) & 15));
            }
        seq(1, 0x21);
        run_frames(2);
        CHECK(!panel_px(400, 300), "blanked: %06X", panel_px(400, 300));
        seq(1, 0x01);
    }
    main3->panel_scaling = 0;
    BOTH(gdc(0x20, 0x01); gdc(6, 0x05); attr(0x10, 0x01));
}

int
main(int argc, char **argv)
{
    const device_t *devs[2] = { &neomagic_nm2093_device, &neomagic_nm2093_onboard_device };

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy     = (argc > 1) && !strcmp(argv[1], "legacy");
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
    bmp.w = bmp.h = 2048;
    bmp.dat = calloc(2048 * 2048, 4);
    for (int y = 0; y < 2048; y++)
        bmp.line[y] = &bmp.dat[y * 2048];
    test_monitor.target_buffer = &bmp;
    for (int i = 0; i < 2; i++) {
        cardname = i ? "onboard" : "card";
        twin     = legacy ? NULL : make_card(devs[i], 1);
        main3    = make_card(devs[i], legacy);
        CHECK(main3->core == !legacy, "which core");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, DAC_PORTS_GREEN));
        test_ports();
        if (!legacy) {
            test_memory();
            test_depths();
            test_graphics_blink();
            test_engine();
            test_cursor();
            test_overlay();
            test_panel();
            neomagic_close(twin);
        }
        neomagic_close(main3);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
