/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Tests of the Cirrus Logic Laguna (GD5462/5464/5465) on the new VGA core
 *          (vid_vga_core.c) against a model of its memory and against the old code (the same
 *          board made with vgacore_legacy_forced(), the "twin"): the extended display modes
 *          (VS_CONTROL EXT_DISP, the format register C0h) at 8 bpp, grey, 15, 16, 24 and 32 bpp,
 *          with start addresses, tiled pitches and the secondary start address; the banked VBE
 *          hi-colour modes (GR5 bit 6 with a format past 8 bpp); CR1E's high counts, CR1B/CR1D's
 *          start and offset bits; the VCLK (the 5465's postscale, the 5462/5464's doubling);
 *          the hardware cursor (E0h-E8h) with its extended palette; the scan line (140h/C4h) and
 *          vertical status (148h/ECh); writes through the linear aperture; VGA modes 3 and 13h.
 *          Run with "legacy" the card is on the old code and is checked against the model alone.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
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
#include "../../src/video/vid_cl_gd546x.c"
#include "cpu.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

static int blits;

static monitor_t mon_main;
static monitor_t mon_twin;
monitor_t       *video_monitor_pending = &mon_main;
monitor_t       *video_primary_monitor = &mon_main;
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
void dma_bm_read(uint32_t addr, uint8_t *data, uint32_t total_size, int transfer_size)
{ (void) addr; (void) transfer_size; memset(data, 0xff, total_size); }

/* The Laguna's outside world: no V-Port source, no decoder, no files. */
char usr_path[1024];
FILE *plat_fopen(const char *path, const char *mode) { return fopen(path, mode); }
void path_append_filename(char *dest, const char *s1, const char *s2) { sprintf(dest, "%s/%s", s1, s2); }
void dma_bm_write(uint32_t addr, const uint8_t *data, uint32_t total_size, int transfer_size)
{ (void) addr; (void) data; (void) total_size; (void) transfer_size; }
int       timer_cb_active = 0;
uint128_t timer_cb_ts     = 0;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { (void) num; (void) level; (void) set; (void) irq_state; }

void timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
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
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return NULL; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int mem_mb = 4;
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return mem_mb;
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
void debug_cmd_set_device_hook(void (*hook)(const char *args)) { (void) hook; }
void bt481_render_24bpp_lowres(svga_t *svga) { (void) svga; abort(); }
void bt481_render_24bpp_highres(svga_t *svga) { (void) svga; abort(); }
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
/* The port handlers as the card installs them, so the ports a test uses must be decoded. */
typedef struct {
    uint16_t base, size;
    uint8_t (*ib)(uint16_t, void *);
    void (*ob)(uint16_t, uint8_t, void *);
    void *p;
} io_h_t;
static io_h_t io_h[64];
static int    n_io_h;

void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) iw; (void) il; (void) ow; (void) ol;
    if (n_io_h < 64)
        io_h[n_io_h++] = (io_h_t) { b, s, ib, ob, p };
}
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{
    (void) iw; (void) il; (void) ow; (void) ol;
    for (int i = 0; i < n_io_h; i++)
        if ((io_h[i].base == b) && (io_h[i].size == s) && (io_h[i].ib == ib) && (io_h[i].ob == ob) && (io_h[i].p == p)) {
            io_h[i] = io_h[--n_io_h];
            return;
        }
}

static io_h_t *
io_find(uint16_t port, void *p)
{
    for (int i = 0; i < n_io_h; i++)
        if ((io_h[i].p == p) && (port >= io_h[i].base) && (port < io_h[i].base + io_h[i].size))
            return &io_h[i];
    return NULL;
}

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
    int             mb; /* the memory, 0: 4 MB */
} card_t;

static const card_t cards[] = {
    { "GD5462", &gd5462_pci_device },
    { "GD5464", &gd5464_pci_device },
    { "GD5465 AGP", &gd5465_agp_device },
    { "GD5465 PCI", &gd5465_pci_device },
    { "GD5465 AGP 8 MB", &gd5465_agp_device, 8 },
};

static const card_t *card;
static int           legacy;
static laguna_t     *v;     /* the card the helpers talk to */
static laguna_t     *main3; /* the card under test */
static laguna_t     *twin;  /* the same board on the old code (core runs only) */
static svga_t       *sv;
static bitmap_t      bmp_main;
static bitmap_t      bmp_twin;
static int           failures;
static int           checks;
static int           max_shown = 60;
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
use(laguna_t *c)
{
    v  = c;
    sv = &c->svga;
}


/* ---- what the card's code calls that this test does not provide -------- */

vinput_t      *vinput_init(void) { return NULL; }
void           vinput_close(vinput_t *vi) { (void) vi; }
int            vinput_width(const vinput_t *vi) { (void) vi; return 720; }
int            vinput_field_lines(const vinput_t *vi) { (void) vi; return 240; }
double         vinput_field_period(const vinput_t *vi) { (void) vi; return 16683.0; }
void           vinput_next_field(vinput_t *vi) { (void) vi; }
int            vinput_field(const vinput_t *vi) { (void) vi; return 0; }
const uint8_t *vinput_line(const vinput_t *vi, int l) { (void) vi; (void) l; return NULL; }
void          *saa711x_init_config(void *i) { (void) i; return NULL; }
void           saa711x_close(void *p) { (void) p; }
void           saa711x_reset(void *p) { (void) p; }
void           saa711x_set_source(void *p, vinput_t *vi) { (void) p; (void) vi; }
int            saa711x_output_ready(void *p) { (void) p; return 1; }

/* ---- helpers ------------------------------------------------------------- */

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
wr(uint32_t a, uint8_t val)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    mp->write_b(a, val, mp->priv);
    return 1;
}

static int      io_missing;
static void
out(uint16_t p, uint8_t val)
{
    const io_h_t *h = io_find(p, v);

    if (h && h->ob)
        h->ob(p, val, h->p);
    else
        io_missing++;
}
static uint8_t
in(uint16_t p)
{
    const io_h_t *h = io_find(p, v);

    if (h && h->ib)
        return h->ib(p, h->p);
    io_missing++;
    return 0xff;
}
static uint16_t crtc_port = 0x3d4;
static void     crtc(int i, int val) { out(crtc_port, i); out(crtc_port + 1, val); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(crtc_port + 6); out(0x3c0, i); out(0x3c0, val); in(crtc_port + 6); out(0x3c0, 0x20); }
static void     reg16(int r, uint16_t val) { laguna_reg_write(v, r, val, 2); }
static void     reg8(int r, uint8_t val) { laguna_reg_write(v, r, val, 1); }
static uint32_t reg_rd(int r, int size) { return laguna_reg_read(v, r, size); }
static int      is65(void) { return v->chip == LAGUNA_5465; }
/* The registers the 5465 moved: the scanline, the secondary start, the multi-buffer control. */
static int      r_scan(void) { return is65() ? 0xc4 : 0x140; }
static int      r_ssa(void) { return is65() ? 0xd8 : 0x144; }
static int      r_mbuf(void) { return is65() ? 0xec : 0x148; }
static void     ext_disp(int on) { laguna_pci_write(0, 0xff, 1, on ? 0x10 : 0x00, v); }

/* The palette (6 bits a colour), scrambled. */
static uint8_t pal_rgb[256][3];

static void
load_pal(void)
{
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = i & 63;
        pal_rgb[i][1] = (i >> 2) & 63;
        pal_rgb[i][2] = (i * 5) & 63;
        for (int k = 0; k < 3; k++)
            out(0x3c9, pal_rgb[i][k]);
    }
    out(0x3c6, 0xff);
}

static uint32_t
pal(int i)
{
    return makecol32(t6[pal_rgb[i][0] & 63], t6[pal_rgb[i][1] & 63], t6[pal_rgb[i][2] & 63]) & 0xffffff;
}

/* The cursor's colours: the extended palette (B0h bit 3), entries 0 and 15. */
static void
load_extpal(void)
{
    reg8(0xb0, 0x08);
    out(0x3c8, 0x00);
    out(0x3c9, 0x3f);
    out(0x3c9, 0x10);
    out(0x3c9, 0x05);
    out(0x3c8, 0x0f);
    out(0x3c9, 0x02);
    out(0x3c9, 0x30);
    out(0x3c9, 0x3c);
    reg8(0xb0, 0x00);
}

static void set_mode13(void);

static laguna_t *
make_card(const card_t *d, int old, monitor_t *mon)
{
    laguna_t *c;

    vga_legacy_core       = old;
    video_monitor_pending = mon;
    c                     = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    /* The frame buffer at E0000000h: BAR 14h on the 5462/5464, BAR 10h on the 5465 (which swaps them). */
    laguna_pci_write(0, (c->chip == LAGUNA_5465) ? 0x13 : 0x17, 1, 0xe0, c);
    laguna_pci_write(0, 0x04, 1, 3, c);
    load_pal();
    load_extpal();
    set_mode13();
    return c;
}

static void
fill_one(laguna_t *c, uint32_t seed)
{
    svga_t *s = &c->svga;

    for (uint32_t i = 0; i < s->vram_max; i++)
        s->vram[i] = ((i + seed) * 2654435761u) >> 24;
    if (s->vgacore)
        vgacore_invalidate(s);
    else
        s->fullchange = 3;
}

static void
fill_vram(uint32_t seed)
{
    if (twin)
        fill_one(twin, seed);
    fill_one(main3, seed);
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
bitmap_make(bitmap_t *b, monitor_t *m)
{
    b->w   = 4096;
    b->h   = 2048;
    b->dat = calloc(4096 * 2048, 4);
    for (int y = 0; y < 2048; y++)
        b->line[y] = &b->dat[y * 4096];
    m->target_buffer = b;
}

static void
core_lines(svga_t *s, int n)
{
    vgacore_t *c = (vgacore_t *) s->vgacore;

    for (int i = 0; i < n; i++) {
        timer_cb_active = 1;
        timer_cb_ts     = c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) c->htotal + (uint128_t) (int128_t) c->line_extra;
        vgacore_poll(s);
        timer_cb_active = 0;
        tsc             = (uint64_t) (c->line_start_full >> 32);
    }
}

static void
core_frames(svga_t *s, int n)
{
    vgacore_t *c     = (vgacore_t *) s->vgacore;
    int        guard = 0;

    do
        core_lines(s, 1);
    while ((c->vc != 0) && (guard++ < 10000));
    core_lines(s, c->vtotal * n);
}

static void
old_frames(svga_t *s, int n)
{
    int wraps = 0;
    int guard = 0;
    int last  = s->vc;

    s->fullchange = 3;
    while ((wraps < (n + 1)) && (guard++ < 2000000)) {
        svga_poll(s);
        if ((s->vc == 0) && (last != 0))
            wraps++;
        last = s->vc;
    }
    if (guard >= 2000000)
        printf("old_frames: no frame end (vc %d, vtotal %d, dispend %d, linepos %d)\n", s->vc, s->vtotal, s->dispend, s->linepos);
}

static void
run_frames(int n)
{
    if (twin)
        old_frames(&twin->svga, n);
    if (main3->core)
        core_frames(&main3->svga, n);
    else
        old_frames(&main3->svga, n);
}

static uint32_t
pix_of(laguna_t *c, int x, int y)
{
    svga_t *s = &c->svga;

    if (c->core) {
        const vgacore_t *k = (vgacore_t *) s->vgacore;

        return bmp_main.line[(k->act_y + y) & 2047][(k->act_x + x) & 4095] & 0xffffff;
    }
    return ((c == twin) ? &bmp_twin : &bmp_main)->line[(s->y_add + y) & 2047][(s->left_overscan + x) & 4095] & 0xffffff;
}

/* ---- the native modes: a model of the memory ------------------------------- */

typedef struct {
    int      bpp;    /* 8, 15, 16, 24, 32; 9 the grey ramp, 17 YUV 4:2:2 */
    uint16_t format; /* C0h */
    uint32_t start;  /* the CRTC start address, in dwords */
    uint32_t base;   /* the byte the picture starts at */
    uint32_t pitch;  /* bytes a line */
    int      w, h;
} native_t;

static int
bytes_of(int bpp)
{
    switch (bpp) {
        case 8:
        case 9:
        case 10:
            return 1;
        case 24:
            return 3;
        case 32:
            return 4;
        default:
            return 2;
    }
}

static uint16_t
format_of(int bpp)
{
    switch (bpp) {
        case 9:
            return 0x0200;
        case 10:
            return 0x0800; /* AccuPak */
        case 15:
            return 0x1600;
        case 16:
            return 0x1000;
        case 17:
            return 0x1a00;
        case 24:
            return 0x2000;
        case 32:
            return 0x3000;
        default:
            return 0x0000;
    }
}

/* 640x480: 100 characters of 8 dots a line, 525 lines; pitch in bytes (a multiple of 8). */
static void
set_native(native_t *n, int bpp, uint32_t pitch, uint32_t start)
{
    const uint32_t row = pitch >> 3;

    n->bpp    = bpp;
    n->format = format_of(bpp);
    n->start  = start;
    n->base   = start << 2;
    n->pitch  = pitch;
    n->w      = 640;
    n->h      = 480;

    ext_disp(0);
    reg16(is65() ? 0x2c4 : 0xea, 0);
    reg8(r_mbuf(), 0);
    out(0x3c2, 0xe3);
    seq(0, 0x03);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(4, 0x0e);
    seq(7, 0x01);
    seq(0x0b, 0x54); /* 14.31818 MHz x 74 / 42 = 25.2275 MHz */
    seq(0x1b, 0x4a);
    gdc(5, 0x40);
    gdc(6, 0x05);
    attr(0x10, 0x41);
    crtc(0x11, 0x0c);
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
    crtc(0x0a, 0x20);
    crtc(0x0c, (start >> 8) & 0xff);
    crtc(0x0d, start & 0xff);
    crtc(0x10, 0xea);
    crtc(0x11, 0x8c);
    crtc(0x12, 0xdf);
    crtc(0x13, row & 0xff);
    crtc(0x14, 0x00);
    crtc(0x15, 0xe7);
    crtc(0x16, 0x04);
    crtc(0x17, 0xe3);
    crtc(0x18, 0xff);
    crtc(0x1a, 0x00);
    crtc(0x1b, 0x02 | ((row & 0x100) ? 0x10 : 0x00) | ((start >> 16) & 0x01) | ((start >> 15) & 0x0c));
    crtc(0x1d, ((row >> 9) & 0x01) | ((start >> 16) & 0x18));
    crtc(0x1e, 0x00);
    reg16(0xc0, n->format);
    ext_disp(1);
}

static uint8_t
vb(uint32_t a)
{
    return sv->vram[a & sv->vram_mask];
}

static uint32_t
model_pix(const native_t *n, int x, int y)
{
    const uint32_t a = n->base + (uint32_t) y * n->pitch + (uint32_t) x * bytes_of(n->bpp);
    uint32_t       w;

    switch (n->bpp) {
        case 8:
            return pal(vb(a));
        case 9:
            return t8[vb(a)] & 0xffffff;
        case 15:
            return t15[vb(a) | (vb(a + 1) << 8)] & 0xffffff;
        case 16:
            return t16[vb(a) | (vb(a + 1) << 8)] & 0xffffff;
        case 10: {
            const uint32_t p  = n->base + (uint32_t) y * n->pitch + ((uint32_t) x & ~3u);
            const uint32_t pk = vb(p) | (vb(p + 1) << 8) | (vb(p + 2) << 16) | ((uint32_t) vb(p + 3) << 24);

            return laguna_yuv_rgb(((pk >> (12 + 5 * (x & 3))) & 0x1f) << 3, (pk >> 4) & 0xfc, (pk << 2) & 0xfc) & 0xffffff;
        }
        case 17: {
            const uint32_t p = n->base + (uint32_t) y * n->pitch + (((uint32_t) x * 2) & ~3u);

            return laguna_yuv_rgb((x & 1) ? vb(p + 3) : vb(p + 1), vb(p), vb(p + 2)) & 0xffffff;
        }
        case 24:
            return vb(a) | (vb(a + 1) << 8) | (vb(a + 2) << 16);
        default:
            w = vb(a) | (vb(a + 1) << 8) | (vb(a + 2) << 16);
            return w;
    }
}

static void
picture_model(laguna_t *c, const native_t *n, const char *what)
{
    int bad = 0;
    int fx = -1, fy = -1;

    for (int y = 0; y < n->h; y++)
        for (int x = 0; x < n->w; x++)
            if (pix_of(c, x, y) != model_pix(n, x, y)) {
                if (!bad++) {
                    fx = x;
                    fy = y;
                }
            }
    CHECK(!bad, "%s (%s): %d pixels differ from the memory, first %d,%d: %06x, not %06x", what,
          (c == twin) ? "the old code" : (c->core ? "the core" : "the old code"), bad, fx, fy,
          (fx >= 0) ? pix_of(c, fx, fy) : 0, (fx >= 0) ? model_pix(n, fx, fy) : 0);
}

static void
picture_twin(int w, int h, const char *what)
{
    int bad = 0;
    int fx = -1, fy = -1;

    if (!twin)
        return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (pix_of(main3, x, y) != pix_of(twin, x, y)) {
                if (!bad++) {
                    fx = x;
                    fy = y;
                }
            }
    CHECK(!bad, "%s: %d pixels differ from the old code, first %d,%d: %06x, the old code %06x", what, bad, fx, fy,
          (fx >= 0) ? pix_of(main3, fx, fy) : 0, (fx >= 0) ? pix_of(twin, fx, fy) : 0);
}

static void
check_timing(const native_t *n, const char *what)
{
    if (main3->core) {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;

        CHECK((c->act_w == n->w) && (c->act_h == n->h), "%s: %dx%d, not %dx%d", what, c->act_w, c->act_h, n->w, n->h);
        CHECK(c->htotal * c->dots == 800, "%s: %d dots a line, not 800", what, c->htotal * c->dots);
        CHECK(c->vtotal == 525, "%s: %d lines, not 525", what, c->vtotal);
    }
    if (twin) {
        const vgacore_t *c = (vgacore_t *) main3->svga.vgacore;
        const svga_t    *o = &twin->svga;

        CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
        CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
        CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    } else if (!main3->core) {
        CHECK((sv->hdisp == n->w) && (sv->dispend == n->h), "%s: the old code %dx%d", what, sv->hdisp, sv->dispend);
    }
}

static void
check_native(const native_t *n, const char *what)
{
    run_frames(2);
    check_timing(n, what);
    picture_model(main3, n, what);
    if (twin) {
        picture_model(twin, n, what);
        picture_twin(n->w, n->h, what);
    }
}

static void
test_native(void)
{
    static const struct {
        int      bpp;
        uint32_t pitch;
        uint32_t start;
    } cases[] = {
        { 8, 640, 0 },       { 8, 1024, 0x100 },  { 8, 2048, 0x12345 }, { 9, 640, 0 },
        { 10, 640, 0 },      { 10, 1024, 0x2001 },
        { 15, 1280, 0 },     { 16, 1280, 0x40 },  { 16, 2048, 0x9a000 }, { 17, 1280, 0 },
        { 24, 1920, 0 },     { 24, 2048, 0x800 }, { 32, 2560, 0 },       { 32, 4096, 0x20000 },
    };
    char     what[96];
    native_t n;

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        snprintf(what, sizeof(what), "%d bpp, pitch %u, start %05x", cases[i].bpp, cases[i].pitch, cases[i].start);
        BOTH(set_native(&n, cases[i].bpp, cases[i].pitch, cases[i].start));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        check_native(&n, what);
    }
    /* The 8 bit DAC (format bit 8): the palette's values are taken whole. */
    BOTH(set_native(&n, 8, 640, 0));
    BOTH(reg16(0xc0, 0x0100));
    run_frames(2);
    {
        int bad = 0;

        for (int x = 0; x < 64; x++) {
            const uint8_t  b = vb((uint32_t) x);
            const uint32_t e = makecol32(pal_rgb[b][0], pal_rgb[b][1], pal_rgb[b][2]) & 0xffffff;

            bad += pix_of(main3, x, 0) != e;
        }
        CHECK(!bad, "8 bit DAC: %d of 64 pixels not the palette's 8-bit values", bad);
    }
    picture_twin(640, 480, "8 bit DAC");
    /* Back to 6 bits: the palette loaded again, as the old code takes 6-bit entries times 4 when
       the DAC's width changes (the core through video_6to8). */
    BOTH(set_native(&n, 8, 640, 0));
    BOTH(load_pal());
}

/* The tiled display: the pitch is the tile row (5462/5464 DTTC EAh, 5465 TILE_CTRL 2C4h). */
static void
test_tiled(void)
{
    static const struct {
        uint16_t tile;
        uint32_t pitch;
    } cases[] = {
        { 0x0880, 1024 },  /* 8 tiles of 128 bytes */
        { 0x05c0, 1280 },  /* 5 tiles of 256 */
        { 0x0ac0, 2560 },  /* 10 tiles of 256 */
    };
    native_t n;
    char     what[64];

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        BOTH(set_native(&n, (cases[i].pitch >= 2560) ? 32 : 16, 1280, 0));
        BOTH(reg16(is65() ? 0x2c4 : 0xea, cases[i].tile));
        n.pitch = cases[i].pitch;
        snprintf(what, sizeof(what), "tiled %04x", cases[i].tile);
        check_native(&n, what);
    }
    /* Not tiled (bit 7 clear): CR13 again. */
    BOTH(set_native(&n, 16, 1280, 0));
    BOTH(reg16(is65() ? 0x2c4 : 0xea, 0x0800));
    check_native(&n, "tile pitch without bit 7");
}

/* The secondary start address (5462/5464 144h/148h, 5465 D8h/ECh): in 1 KB units, used while the
   multi-buffer control's bit 1 is set (not on the 5462). */
static void
test_ssa(void)
{
    native_t n;

    BOTH(set_native(&n, 16, 1280, 0x40));
    BOTH(reg16(r_ssa(), 0x0123));
    BOTH(reg8(r_mbuf(), 0x02));
    if (main3->chip != LAGUNA_5462)
        n.base = 0x123 << 10;
    check_native(&n, "the secondary start address");
    BOTH(reg8(r_mbuf(), 0x00));
    n.base = n.start << 2;
    check_native(&n, "the secondary start address off");
}

/* The 5462/5464 double VCLK with format bit 14 in the extended modes; the 5465 divides it by
   1 << format 15:14 (TRM65 C0h). The core only: the old code doubles on every chip. */
static void
test_clock(void)
{
    native_t n;

    if (!main3->core)
        return;
    for (int sc = 0; sc < 4; sc++) {
        const double base = 14318180.0 * 74.0 / 42.0;
        double       e;

        BOTH(set_native(&n, 8, 640, 0));
        BOTH(reg16(0xc0, (uint16_t) (sc << 14)));
        run_frames(1);
        if (main3->chip == LAGUNA_5465)
            e = base / (double) (1 << sc);
        else
            e = (sc & 1) ? (base * 2.0) : base;
        {
            const vgacore_t *c = (vgacore_t *) sv->vgacore;

            CHECK(fabs(c->dot_clock - e) < 1.0, "format %04x: VCLK %.0f Hz, not %.0f", sc << 14, c->dot_clock, e);
        }
    }
    /* Outside the extended modes the format register does not touch the clock. */
    BOTH(set_native(&n, 8, 640, 0));
    BOTH(reg16(0xc0, 0x4000));
    BOTH(ext_disp(0));
    run_frames(1);
    {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;
        const double     e = 14318180.0 * 74.0 / 42.0;

        CHECK(fabs(c->dot_clock - e) < 1.0, "VGA mode, format 4000h: VCLK %.0f Hz, not %.0f", c->dot_clock, e);
    }
    /* SR0B bit 0: VCLK / 2. */
    BOTH(set_native(&n, 8, 640, 0));
    BOTH(seq(0x0b, 0x55));
    run_frames(1);
    {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;
        const double     e = 14318180.0 * 74.0 / 42.0 / 2.0;

        CHECK(fabs(c->dot_clock - e) < 1.0, "SR0B bit 0: VCLK %.0f Hz, not %.0f", c->dot_clock, e);
    }
}

/* CR1A bits 3-2: a static sync puts the monitor to sleep; both back, the picture is back. */
static void
test_static_sync(void)
{
    BOTH(set_mode13());
    for (int s = 1; s < 4; s++) {
        BOTH(crtc(0x1a, s << 2));
        CHECK(sv->dpms, "CR1A = %02x: no DPMS", s << 2);
        BOTH(crtc(0x1a, 0x00));
        CHECK(!sv->dpms, "CR1A = 00h after %02x: still DPMS", s << 2);
    }
}

/* CR1E: bit 8 of the horizontal counts and bit 10 of the vertical ones. The core only (bit 4,
   the sync start's, is the core's alone). */
static void
test_cr1e(void)
{
    native_t n;
    int      b[8];

    if (!main3->core)
        return;
    for (int cr17 = 0; cr17 < 2; cr17++) {
        const int vmul = cr17 ? 2 : 1;

        for (int bit = -1; bit < 8; bit++) {
            const vgacore_t *c = (vgacore_t *) sv->vgacore;
            int              a[8];

            BOTH(set_native(&n, 8, 640, 0));
            if (cr17)
                BOTH(crtc(0x17, 0xe7));
            if (bit >= 0)
                BOTH(crtc(0x1e, (uint8_t) (1 << bit)));
            run_frames(1);
            c    = (vgacore_t *) sv->vgacore;
            a[0] = c->vsync_start;
            a[1] = c->vblank_start;
            a[2] = c->vdispend;
            a[3] = c->vtotal;
            a[4] = c->hsync_start;
            a[5] = c->hblank_start;
            a[6] = c->hdispend;
            a[7] = c->htotal;
            if (bit < 0) {
                memcpy(b, a, sizeof(b));
                continue;
            }
            for (int k = 0; k < 8; k++) {
                const int e = b[k] + ((k == bit) ? ((k < 4) ? 0x400 * vmul : 0x100) : 0);

                CHECK(a[k] == e, "CR1E bit %d, CR17 bit 2 %d: value %d is %d, not %d", bit, cr17, k, a[k], e);
            }
        }
    }
    BOTH(set_native(&n, 8, 640, 0));
    BOTH(crtc(0x1e, 0x08)); /* the vertical total + 1024: the same on the old code */
    run_frames(1);
    if (twin) {
        const vgacore_t *c = (vgacore_t *) sv->vgacore;

        CHECK(c->vtotal == twin->svga.vtotal, "CR1E bit 3: %d lines, the old code %d", c->vtotal, twin->svga.vtotal);
    }
    BOTH(set_native(&n, 8, 640, 0));
}

/* The start address's high bits (CR1B 0, 3:2, CR1D 4:3: 16, 18:17, 20:19), CR08 6:5's
   doubleword pan, and a start past the memory wrapping. */
static void
test_start_bits(void)
{
    static const uint32_t starts[] = { 0x10000, 0x20000, 0x40000, 0x80000, 0x100000, 0x1ffff0, 0x3ff00 };
    native_t              n;
    char                  what[64];

    for (unsigned i = 0; i < sizeof(starts) / sizeof(starts[0]); i++) {
        snprintf(what, sizeof(what), "start %06x", starts[i]);
        BOTH(set_native(&n, 8, 640, starts[i]));
        n.base &= sv->vram_mask;
        check_native(&n, what);
    }
    for (int pan = 1; pan < 4; pan++) {
        BOTH(set_native(&n, 8, 640, 0x100));
        BOTH(crtc(0x08, (uint8_t) (pan << 5)));
        n.base = (0x100 + pan) << 2;
        snprintf(what, sizeof(what), "CR08 pan %d", pan);
        run_frames(2);
        if (main3->core)
            picture_model(main3, &n, what);
    }
    BOTH(set_native(&n, 8, 640, 0));
}

/* ---- the hardware cursor ------------------------------------------------------- */

static uint32_t cur_base;

/* A 64x64 cursor with every combination of the planes, at a 1 KB-aligned address (E8h bits 14:2,
   in 1 KB units). */
static void
cursor_load(uint32_t addr)
{
    cur_base = addr;
    for (int l = 0; l < 64; l++)
        for (int b = 0; b < 16; b++)
            sv->vram[addr + l * 16 + b] = (uint8_t) (((l * 16 + b) * 0x9e3779b1u) >> 24);
    if (sv->vgacore)
        vgacore_invalidate(sv);
    reg16(0xe8, (uint16_t) ((addr >> 8) & 0x7ffc));
}

static uint32_t
model_cursor(int x, int y, int cx, int cy, int xoff, int yoff, uint32_t under)
{
    const int ix = x - cx + xoff;
    const int iy = y - cy + yoff;
    int       b0;
    int       b1;

    if ((ix < xoff) || (ix >= 64) || (iy < yoff) || (iy >= 64) || (x < cx) || (y < cy))
        return under;
    b0 = (sv->vram[cur_base + iy * 16 + (ix >> 3)] >> (ix & 7)) & 1;
    b1 = (sv->vram[cur_base + iy * 16 + 8 + (ix >> 3)] >> (ix & 7)) & 1;
    switch ((b1 << 1) | b0) {
        case 1:
            return under ^ 0xffffff;
        case 2:
            return v->extpallook[0] & 0xffffff;
        case 3:
            return v->extpallook[0x0f] & 0xffffff;
        default:
            return under;
    }
}

static void
cursor_at(int x, int y, int xoff, int yoff)
{
    reg16(0xe0, (uint16_t) x);
    reg16(0xe2, (uint16_t) y);
    reg16(0xe4, (uint16_t) ((xoff << 8) | yoff));
}

static void
check_cursor(const native_t *n, int cx, int cy, int xoff, int yoff, const char *what)
{
    int bad = 0;
    int fx = -1, fy = -1;

    run_frames(2);
    for (int y = 0; y < n->h; y++)
        for (int x = 0; x < n->w; x++) {
            const uint32_t e = model_cursor(x, y, cx, cy, xoff, yoff, model_pix(n, x, y));

            if (pix_of(main3, x, y) != e) {
                if (!bad++) {
                    fx = x;
                    fy = y;
                }
            }
        }
    CHECK(!bad, "%s: %d pixels differ, first %d,%d: %06x, not %06x", what, bad, fx, fy, (fx >= 0) ? pix_of(main3, fx, fy) : 0,
          (fx >= 0) ? model_cursor(fx, fy, cx, cy, xoff, yoff, model_pix(n, fx, fy)) : 0);
    picture_twin(n->w, n->h, what);
}

static void
test_cursor(void)
{
    static const struct {
        int bpp, x, y, xoff, yoff;
    } cases[] = {
        { 8, 100, 100, 0, 0 },  { 16, 600, 450, 0, 0 }, { 32, 10, 20, 13, 7 },
        { 24, 0, 0, 0, 63 },    { 8, 620, 0, 63, 0 },   { 15, 300, 470, 5, 40 },
    };
    native_t n;
    char     what[80];

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        BOTH(set_native(&n, cases[i].bpp, 2560, 0));
        BOTH(cursor_load(0x3ffc00));
        BOTH(cursor_at(cases[i].x, cases[i].y, cases[i].xoff, cases[i].yoff));
        BOTH(reg16(0xe6, 1));
        snprintf(what, sizeof(what), "cursor %d bpp at %d,%d preset %d,%d", cases[i].bpp, cases[i].x, cases[i].y, cases[i].xoff,
                 cases[i].yoff);
        check_cursor(&n, cases[i].x, cases[i].y, cases[i].xoff, cases[i].yoff, what);
    }
    /* Off: E6h bit 0 clear; a Y preset of 64 or more; outside the extended modes. */
    BOTH(set_native(&n, 16, 2560, 0));
    BOTH(cursor_at(200, 200, 0, 0));
    BOTH(reg16(0xe6, 0));
    check_native(&n, "cursor off (E6h)");
    BOTH(reg16(0xe6, 1));
    BOTH(cursor_at(200, 200, 0, 64));
    check_native(&n, "cursor off (Y preset 64)");
    BOTH(reg16(0xe6, 0));
}

/* The core takes the cursor over once a frame: a move in mid-frame shows from the next. */
static void
test_cursor_latch(void)
{
    native_t   n;
    vgacore_t *c;
    int        bad = 0;

    if (!main3->core)
        return;
    BOTH(set_native(&n, 16, 2560, 0));
    BOTH(cursor_load(0x3ffc00));
    BOTH(cursor_at(100, 300, 0, 0));
    BOTH(reg16(0xe6, 1));
    run_frames(2);
    c = (vgacore_t *) sv->vgacore;
    while (c->vc != 50)
        core_lines(sv, 1);
    BOTH(cursor_at(400, 100, 0, 0));
    while (c->vc != 0)
        core_lines(sv, 1);
    for (int y = 280; y < 380; y++)
        for (int x = 80; x < 180; x++)
            bad += pix_of(main3, x, y) != model_cursor(x, y, 100, 300, 0, 0, model_pix(&n, x, y));
    CHECK(!bad, "cursor moved in mid-frame: %d pixels not the old position's", bad);
    BOTH(reg16(0xe6, 0));
}

/* ---- the CRTC start address ------------------------------------------------------ */

/* CR1A bit 1: a new start address waits for a write to CR0D. */
static void
test_start_hold(void)
{
    native_t n;

    BOTH(set_native(&n, 8, 640, 0x100));
    BOTH(crtc(0x1a, 0x02));
    BOTH(crtc(0x0d, 0x00)); /* the start now 0x100 -> 0x100 with CR0D written last */
    BOTH(crtc(0x0c, 0x10)); /* 0x1000, held until CR0D (the core: the old code never holds) */
    n.start = 0x100;
    n.base  = n.start << 2;
    run_frames(2);
    if (main3->core)
        picture_model(main3, &n, "CR1A bit 1, CR0C written");
    BOTH(crtc(0x0d, 0x00));
    n.start = 0x1000;
    n.base  = n.start << 2;
    check_native(&n, "CR1A bit 1, CR0D written");
    BOTH(crtc(0x1a, 0x00));
}

/* ---- status: the scanline and the multi-buffer control's blank and sync ------------ */

static void
test_status(void)
{
    static const int lines[] = { 0, 1, 100, 300, 478, 479, 480, 481, 489, 490, 491, 492, 500, 524 };
    native_t         n;

    BOTH(set_native(&n, 8, 640, 0));
    run_frames(1);
    if (!main3->core)
        return;
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        const int  l = lines[i];
        vgacore_t *c = (vgacore_t *) sv->vgacore;
        int        guard = 0;
        int        s;
        uint8_t    m;

        while ((c->vc != l) && (guard++ < 5000))
            core_lines(sv, 1);
        tsc = (uint64_t) ((c->line_start_full + ((uint128_t) c->char_ticks << 2)) >> 32);
        s   = (int) (reg_rd(r_scan(), 2) & 0xfff);
        m   = (uint8_t) reg_rd(r_mbuf(), 1);
        CHECK(s == l, "line %d: the scanline register reads %d", l, s);
        CHECK(!!(m & 0x80) == (l >= 480), "line %d: vertical blank bit %d", l, !!(m & 0x80));
        CHECK(!!(in(0x3da) & 0x08) == ((l >= 490) && (l < 492)), "line %d: 3DAh vertical retrace %d", l, !!(in(0x3da) & 0x08));
        tsc = (uint64_t) (c->line_start_full >> 32);
    }
    /* VSYNC (bit 6): once in the sync, then clear until the next. */
    {
        vgacore_t *c     = (vgacore_t *) sv->vgacore;
        int        guard = 0;
        uint8_t    m1;
        uint8_t    m2;

        while ((c->vc != 490) && (guard++ < 5000))
            core_lines(sv, 1);
        tsc = (uint64_t) ((c->line_start_full + ((uint128_t) c->char_ticks << 2)) >> 32);
        m1  = (uint8_t) reg_rd(r_mbuf(), 1);
        m2  = (uint8_t) reg_rd(r_mbuf(), 1);
        CHECK((m1 & 0x40) && !(m2 & 0x40), "the VSYNC bit: %02x then %02x", m1, m2);
        tsc = (uint64_t) (c->line_start_full >> 32);
    }
}

/* The VGA vertical retrace interrupt (CR11 bit 5 clear enables, bit 4 clear clears): 3C2h bit 7
   and INTA#. */
static void
test_vint(void)
{
    native_t   n;
    vgacore_t *c;
    int        guard = 0;

    if (!main3->core)
        return;
    BOTH(set_native(&n, 8, 640, 0));
    crtc(0x11, 0x0c);
    crtc(0x11, 0x1c); /* enabled, the latch released */
    c = (vgacore_t *) sv->vgacore;
    while ((c->vc != 100) && (guard++ < 5000))
        core_lines(sv, 1);
    CHECK(!(in(0x3c2) & 0x80), "3C2h bit 7 before the retrace");
    core_lines(sv, 400);
    CHECK(in(0x3c2) & 0x80, "3C2h bit 7 after the retrace");
    CHECK(main3->core_irq, "no interrupt after the retrace");
    crtc(0x11, 0x0c); /* cleared */
    CHECK(!(in(0x3c2) & 0x80), "3C2h bit 7 after CR11 bit 4 cleared");
    CHECK(!main3->core_irq, "the interrupt stays after CR11 bit 4 cleared");
    crtc(0x11, 0x3c); /* disabled */
    core_lines(sv, 525);
    CHECK(!main3->core_irq, "an interrupt with CR11 bit 5 set");
    crtc(0x11, 0x8c);
}

/* ---- writes through the frame buffer -------------------------------------------------- */

static void
test_writes(void)
{
    native_t       n;
    const uint32_t lin = 0xe0000000;
    uint32_t       a;

    BOTH(set_native(&n, 8, 640, 0));
    run_frames(2);
    a = n.pitch * 100 + 10;
    {
        const uint8_t val = sv->vram[a] ^ 0x5a;

        BOTH(CHECK(wr(lin + a, val), "no frame buffer aperture"));
        run_frames(1);
        CHECK(sv->vram[a] == val, "the frame buffer write went elsewhere");
        CHECK(pix_of(main3, 10, 100) == pal(val), "the frame buffer write: %06x, not %06x", pix_of(main3, 10, 100), pal(val));
        picture_model(main3, &n, "after a frame buffer write");
    }
    for (int i = 0; i < 2000; i++) {
        const uint32_t o = (uint32_t) (i * 151) % (n.pitch * 480);

        BOTH(wr(lin + o, (uint8_t) (i * 7)));
    }
    run_frames(1);
    picture_model(main3, &n, "after 2000 frame buffer writes");
    picture_twin(n.w, n.h, "after 2000 frame buffer writes");
}

/* ---- VGA modes ---------------------------------------------------------------------- */

static void
vga_common(void)
{
    out(0x3c6, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, i);
    attr(0x11, 0x00);
    attr(0x12, 0x0f);
    attr(0x13, 0x00);
    attr(0x14, 0x00);
}

static void
vga_ext_off(void)
{
    ext_disp(0);
    reg16(0xc0, 0);
    reg16(0xe6, 0);
    seq(7, 0x00);
    crtc(0x1a, 0x00);
    crtc(0x1b, 0x00);
    crtc(0x1d, 0x00);
    crtc(0x1e, 0x00);
}

static void
set_mode3(void)
{
    vga_ext_off();
    out(0x3c2, 0x67);
    seq(0, 0x03);
    seq(1, 0x00);
    seq(2, 0x03);
    seq(3, 0x00);
    seq(4, 0x02);
    gdc(0, 0);
    gdc(1, 0);
    gdc(2, 0);
    gdc(3, 0);
    gdc(4, 0);
    gdc(5, 0x10);
    gdc(6, 0x0e);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    vga_common();
    attr(0x10, 0x0c);
    crtc(0x11, 0x00);
    crtc(0x00, 0x5f);
    crtc(0x01, 0x4f);
    crtc(0x02, 0x50);
    crtc(0x03, 0x82);
    crtc(0x04, 0x55);
    crtc(0x05, 0x81);
    crtc(0x06, 0xbf);
    crtc(0x07, 0x1f);
    crtc(0x08, 0x00);
    crtc(0x09, 0x4f);
    crtc(0x0a, 0x20);
    crtc(0x0b, 0x0e);
    crtc(0x0c, 0x00);
    crtc(0x0d, 0x00);
    crtc(0x0e, 0x00);
    crtc(0x0f, 0x00);
    crtc(0x10, 0x9c);
    crtc(0x11, 0x8e);
    crtc(0x12, 0x8f);
    crtc(0x13, 0x28);
    crtc(0x14, 0x1f);
    crtc(0x15, 0x96);
    crtc(0x16, 0xb9);
    crtc(0x17, 0xa3);
    crtc(0x18, 0xff);
}

static void
set_mode13(void)
{
    vga_ext_off();
    out(0x3c2, 0x63);
    seq(0, 0x03);
    seq(1, 0x01);
    seq(2, 0x0f);
    seq(3, 0x00);
    seq(4, 0x0e);
    gdc(0, 0);
    gdc(1, 0);
    gdc(2, 0);
    gdc(3, 0);
    gdc(4, 0);
    gdc(5, 0x40);
    gdc(6, 0x05);
    gdc(7, 0x0f);
    gdc(8, 0xff);
    vga_common();
    attr(0x10, 0x41);
    crtc(0x11, 0x00);
    crtc(0x00, 0x5f);
    crtc(0x01, 0x4f);
    crtc(0x02, 0x50);
    crtc(0x03, 0x82);
    crtc(0x04, 0x54);
    crtc(0x05, 0x80);
    crtc(0x06, 0xbf);
    crtc(0x07, 0x1f);
    crtc(0x08, 0x00);
    crtc(0x09, 0x41);
    crtc(0x0a, 0x00);
    crtc(0x0b, 0x00);
    crtc(0x0c, 0x00);
    crtc(0x0d, 0x00);
    crtc(0x10, 0x9c);
    crtc(0x11, 0x8e);
    crtc(0x12, 0x8f);
    crtc(0x13, 0x28);
    crtc(0x14, 0x40);
    crtc(0x15, 0x96);
    crtc(0x16, 0xb9);
    crtc(0x17, 0xa3);
    crtc(0x18, 0xff);
}

/* Mode 7: monochrome text, the CRTC at 3B4h (Misc Output bit 0 clear). */
static void
set_mode7(void)
{
    static const uint8_t cr[25] = { 0x5f, 0x4f, 0x50, 0x82, 0x55, 0x81, 0xbf, 0x1f, 0x00, 0x4d, 0x0b, 0x0c, 0x00,
                                    0x00, 0x00, 0x00, 0x83, 0x85, 0x5d, 0x28, 0x0d, 0x63, 0xba, 0xa3, 0xff };

    vga_ext_off();
    out(0x3c2, 0xa6);
    crtc_port = 0x3b4;
    seq(0, 0x03);
    seq(1, 0x00);
    seq(2, 0x03);
    seq(3, 0x00);
    seq(4, 0x03);
    gdc(0, 0);
    gdc(1, 0);
    gdc(2, 0);
    gdc(3, 0);
    gdc(4, 0);
    gdc(5, 0x10);
    gdc(6, 0x0a);
    gdc(7, 0x00);
    gdc(8, 0xff);
    out(0x3c6, 0xff);
    for (int i = 0; i < 16; i++)
        attr(i, (i == 0) ? 0x00 : ((i < 8) ? 0x08 : 0x18));
    attr(0x10, 0x0e);
    attr(0x11, 0x00);
    attr(0x12, 0x0f);
    attr(0x13, 0x08);
    attr(0x14, 0x00);
    crtc(0x11, 0x00);
    for (int i = 0; i < 25; i++)
        crtc(i, cr[i]);
}

static void
compare_vga(const char *what, int w, int h)
{
    const vgacore_t *c = (vgacore_t *) main3->svga.vgacore;
    const svga_t    *o = &twin->svga;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK((c->act_w == w) && (c->act_h == h), "%s: %dx%d, not %dx%d", what, c->act_w, c->act_h, w, h);
    picture_twin(w, h, what);
}

/* The extension registers' effect on the VGA modes, as the core is given them (the core only:
   D6, the blanking and the start hold are the core's). */
static void
test_vga_ext(void)
{
    vgacore_t *c = (vgacore_t *) main3->svga.vgacore;

    if (!main3->core)
        return;
    for (int sr7 = 0; sr7 < 2; sr7++)
        for (int b1 = 0; b1 < 2; b1++) {
            BOTH(set_mode13());
            BOTH(seq(7, (uint8_t) sr7));
            BOTH(crtc(0x1b, b1 ? 0x02 : 0x00));
            run_frames(1);
            CHECK(!!(c->flags & VGACORE_PACKED_C4) == sr7, "SR07 %d CR1B %d: packed %d", sr7, b1, !!(c->flags & VGACORE_PACKED_C4));
            if (sr7) {
                CHECK(c->ext.ma_mask == (b1 ? 0xffffffffu : 0xffffu), "SR07 1 CR1B %d: address mask %x", b1, c->ext.ma_mask);
            } else {
                CHECK(c->ext.c4_a16 == b1, "CR1B %d: c4_a16 %d", b1, c->ext.c4_a16);
                CHECK(c->ext.mem_256k == !b1, "CR1B %d: mem_256k %d", b1, c->ext.mem_256k);
            }
        }

    /* CR1B bit 5: blanking by display enable. */
    BOTH(set_mode13());
    BOTH(crtc(0x1b, 0x22));
    run_frames(1);
    CHECK(c->ext.no_border, "CR1B bit 5: a border");
    CHECK(c->hblank_start == c->hdispend + c->skew, "CR1B bit 5: blank starts at %d, the display ends at %d", c->hblank_start, c->hdispend);
    CHECK(c->vblank_start == c->vdispend - 1, "CR1B bit 5: vertical blank starts at %d, display end %d", c->vblank_start, c->vdispend);

    /* CR1B bit 7: CR1A 5:4 and 7:6 extend the blanking ends. */
    BOTH(set_mode13());
    BOTH(crtc(0x1a, 0xf0));
    BOTH(crtc(0x1b, 0x82));
    run_frames(1);
    CHECK((c->hblank_end & 0xc0) == 0xc0, "CR1B bit 7: horizontal blank end %x", c->hblank_end);
    CHECK((c->vblank_end & 0x300) == 0x300, "CR1B bit 7: vertical blank end %x", c->vblank_end);
    BOTH(crtc(0x1b, 0x02));
    run_frames(1);
    CHECK(!(c->hblank_end & 0x80), "CR1B bit 7 clear: horizontal blank end %x", c->hblank_end);

    /* CR1A bit 0: interlace in graphics. */
    BOTH(set_mode13());
    BOTH(crtc(0x1a, 0x01));
    run_frames(1);
    CHECK(c->ext.ilace, "CR1A bit 0: not interlaced");
    BOTH(crtc(0x1a, 0x00));

    /* CR1A bit 1: the start address held until CR0D. */
    BOTH(set_mode13());
    BOTH(crtc(0x1a, 0x02));
    BOTH(crtc(0x0c, 0x10));
    run_frames(1);
    CHECK(c->ext.start_add == -0x1000, "CR1A bit 1: start added %d, not -4096", c->ext.start_add);
    BOTH(crtc(0x0d, 0x00));
    run_frames(1);
    CHECK(c->ext.start_add == 0, "CR1A bit 1, CR0D written: start added %d", c->ext.start_add);
    BOTH(crtc(0x1a, 0x00));
    BOTH(crtc(0x0c, 0x00));

    /* SR07 written after the mode: packed at once. */
    BOTH(set_mode13());
    run_frames(1);
    BOTH(seq(7, 1));
    CHECK(c->flags & VGACORE_PACKED_C4, "SR07 1 written: not packed");

    /* GR09 with 16 KB granules (GR0B bit 5): CPU writes through the new bank. */
    BOTH(set_mode13());
    BOTH(seq(7, 1));
    BOTH(crtc(0x1b, 0x02));
    BOTH(gdc(0x0b, 0x20));
    BOTH(wr(0xa0000, 0x11));
    BOTH(gdc(0x09, 0x02));
    BOTH(wr(0xa0005, 0x5a));
    CHECK(main3->svga.vram[0x8005] == 0x5a, "GR09 2: the write went elsewhere (%02x)", main3->svga.vram[0x8005]);
    if (twin)
        CHECK(twin->svga.vram[0x8005] == 0x5a, "GR09 2: the old code's write went elsewhere");
    BOTH(gdc(0x09, 0x00));
    BOTH(gdc(0x0b, 0x00));

    /* Read back: SR06 (the unlock) 12h; CR19 and up as written. */
    BOTH(out(0x3c4, 0x06));
    CHECK(in(0x3c5) == 0x12, "SR06 reads %02x", in(0x3c5));
    BOTH(crtc(0x19, 0x37));
    BOTH(out(0x3d4, 0x19));
    CHECK(in(0x3d5) == 0x37, "CR19 reads %02x", in(0x3d5));
    BOTH(crtc(0x19, 0x00));
    BOTH(set_mode13());
}

static void
test_vga(void)
{
    native_t n;

    /* The native mode and the cursor programmed: VGA mode shows neither. */
    BOTH(set_native(&n, 16, 1280, 0));
    BOTH(cursor_load(0x3ffc00));
    BOTH(cursor_at(100, 100, 0, 0));
    BOTH(reg16(0xe6, 1));
    BOTH(load_pal());
    BOTH(set_mode3());
    fill_vram(7);
    for (int i = 0; i < 80 * 25; i++) {
        BOTH(wr(0xb8000 + 2 * i, (uint8_t) (i * 7 + (i >> 4))));
        BOTH(wr(0xb8001 + 2 * i, (uint8_t) ((i * 13) & 0x7f)));
    }
    run_frames(2);
    CHECK(main3->svga.bpp == 8, "mode 3: %d bpp", main3->svga.bpp);
    compare_vga("mode 3", 720, 400);
    BOTH(set_mode13());
    for (int i = 0; i < 64000; i++)
        BOTH(wr(0xa0000 + i, (uint8_t) ((i * 2654435761u) >> 24)));
    run_frames(2);
    compare_vga("mode 13h", 640, 400);
    /* The mono ports: the CRTC through 3B4h/3B5h, 3BAh for the attribute flip-flop. */
    BOTH(set_mode7());
    /* The same font in both: mode 13h's chain 4 put its bytes in other plane places on the
       core (IBM's doubleword layout) than in the old code. */
    fill_vram(8);
    /* The underline row past the cell: the old code draws no underline (the core does, IBM's rule). */
    BOTH(crtc(0x14, 0x1f));
    for (int i = 0; i < 80 * 25; i++) {
        BOTH(wr(0xb0000 + 2 * i, (uint8_t) (i * 7 + (i >> 4))));
        BOTH(wr(0xb0001 + 2 * i, (uint8_t) ((i * 13) & 0xff)));
    }
    run_frames(2);
    {
        const vgacore_t *c = (vgacore_t *) main3->svga.vgacore;

        CHECK(c->vtotal == 449, "mode 7: %d lines, not 449", c->vtotal);
    }
    compare_vga("mode 7", 720, 350);
    BOTH(crtc_port = 0x3d4);
    /* The BIOS's banked hi-colour: EXT_DISP clear, GR05 bit 6, the format 16 bpp: linear. */
    BOTH(set_native(&n, 16, 1280, 0));
    BOTH(ext_disp(0));
    run_frames(2);
    picture_model(main3, &n, "banked 16 bpp, EXT_DISP clear");
    /* Not compared with the old code: with these CRTC values it fetches other addresses; the
       BIOS's own modes (VESA 101h-11Ah) are compared on both cores in DOS. */
}

static void
start_card(const card_t *d)
{
    card       = d;
    mem_mb     = d->mb ? d->mb : 4;
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1, &mon_twin);
    main3      = make_card(d, legacy, &mon_main);
    use(main3);
    fill_vram(0);
}

int
main(int argc, char **argv)
{
    const char *only = getenv("LAGUNA_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("LAGUNA_SHOW"))
        max_shown = atoi(getenv("LAGUNA_SHOW"));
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
    bitmap_make(&bmp_main, &mon_main);
    bitmap_make(&bmp_twin, &mon_twin);
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(main3->core == !legacy, "which core");
        if (twin)
            CHECK(!twin->core, "the twin is on the old code");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_native();
        fill_vram(1);
        test_tiled();
        test_ssa();
        test_clock();
        test_static_sync();
        test_cr1e();
        fill_vram(2);
        test_cursor();
        test_cursor_latch();
        test_start_hold();
        test_status();
        test_vint();
        test_writes();
        test_start_bits();
        if (!legacy) {
            test_vga();
            test_vga_ext();
        }
        CHECK(!io_missing, "%d port accesses no handler of the card decoded", io_missing);
        io_missing = 0;
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
