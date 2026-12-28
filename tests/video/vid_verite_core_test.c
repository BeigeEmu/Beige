/*
 * Beige: tests of the Rendition Verite boards' display (src/video/vid_verite.c: the V1000 with
 * its Bt485, the V2200 with its integrated palette and its 64x64 cursor in memory) on the new
 * VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c) with the real
 * vid_svga.c, vid_vga.c and the Bt48x RAMDAC; a small bus model stands for the machine, and the
 * RISC (verite/verite_core.c) is a stand-in that keeps the registers the display path reads from
 * it (the Mode register 72h: VGA or native, the bank 74h) and nothing else. With "legacy" as the
 * first argument the cards run on the old code alone and only the checks that hold for it run
 * (the native pictures, timings and cursor against a model of the memory). On the core every
 * card gets a twin on the old code with the same registers and memory, both are run frame by
 * frame (the core through vgacore_poll(), the old code through svga_poll()) and their pictures
 * are compared pixel for pixel, besides each against the model: VGA text mode 3 and mode 13h;
 * the native CRTC (CRTCCtl 84h, CRTCHorz 88h, CRTCVert 8Ch, FrameBase 94h, CRTCOffset 98h) at 8,
 * 15, 16 and 32 bpp with the RISC's byte order, a frame base off a word, pitch padding and line
 * doubling (CRTCCtl bit 17); the V2x00's pixel clock PLL (C0h); the Bt485's and the V2200's
 * cursor; CRTCStatus (9Ch) at several beam positions; VRAM writes through the linear and banked
 * windows showing in the next frame.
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
#include "../../src/video/vid_verite.c"
#include "cpu.h"
#include "vid_dac_ports.h"
#include "vid_wide_lowres.h"

/* ---- the RISC: a stand-in ------------------------------------------------ */

struct verite_core {
    uint8_t regs[256];
};

verite_core *verite_core_new(void) { return calloc(1, sizeof(verite_core)); }
void verite_core_set_v2x00(verite_core *core, const uint8_t *rom, size_t len) { (void) core; (void) rom; (void) len; }
void verite_core_set_flash(verite_core *core, const uint8_t *flash, size_t len) { (void) core; (void) flash; (void) len; }
void verite_core_free(verite_core *core) { free(core); }
void verite_core_trace(verite_core *core, uint64_t count) { (void) core; (void) count; }
void verite_core_dump(const verite_core *core) { (void) core; }
void
verite_core_reset(verite_core *core)
{
    memset(core->regs, 0, sizeof(core->regs));
    core->regs[0x72] = MODE_VGA; /* as the RISC's reset leaves it */
}
uint32_t
verite_core_read(verite_core *core, uint8_t reg, uint8_t len, const uint8_t *vram, size_t size)
{
    uint32_t v = 0;

    (void) vram;
    (void) size;
    for (unsigned i = 0; i < len; i++)
        v |= (uint32_t) core->regs[(uint8_t) (reg + i)] << (8 * i);
    return v;
}
void
verite_core_write(verite_core *core, uint8_t reg, uint32_t value, uint8_t len, uint8_t *vram, size_t size, const verite_board *b,
                  void *opaque)
{
    (void) vram;
    (void) size;
    (void) b;
    (void) opaque;
    for (unsigned i = 0; i < len; i++)
        core->regs[(uint8_t) (reg + i)] = value >> (8 * i);
}
void verite_core_run(verite_core *core, uint64_t now_ns, uint8_t *vram, size_t size, const verite_board *b, void *opaque)
{ (void) core; (void) now_ns; (void) vram; (void) size; (void) b; (void) opaque; }
void verite_core_retrace(verite_core *core) { (void) core; }
void verite_core_vin_field(verite_core *core, int odd) { (void) core; (void) odd; }
uint32_t verite_core_status(verite_core *core) { (void) core; return 0; } /* no IRQ, endian 0 */
uint32_t verite_core_bank(const verite_core *core) { return core->regs[0x74] | (core->regs[0x75] << 8) | (core->regs[0x76] << 16) | ((uint32_t) core->regs[0x77] << 24); }
uint8_t verite_core_mode(const verite_core *core) { return core->regs[0x72]; }

/* ---- the machine ---------------------------------------------------------- */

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

/* The V2200's capture: not fitted (video_decoder 0), never called. */
vinput_t *vinput_init(void) { return NULL; }
void vinput_close(vinput_t *vin) { (void) vin; }
double vinput_field_period(const vinput_t *vin) { (void) vin; return 16683.0; }
vpx3225_t *vpx3225_init(void *i2c, uint8_t addr, vinput_t *vin) { (void) i2c; (void) addr; (void) vin; return NULL; }
void vpx3225_close(vpx3225_t *dev) { (void) dev; }
void vpx3225_next_field(vpx3225_t *dev) { (void) dev; }
int vpx3225_field(const vpx3225_t *dev) { (void) dev; return 0; }
int vpx3225_field_lines(vpx3225_t *dev) { (void) dev; return 0; }
int vpx3225_line_row(vpx3225_t *dev, int l) { (void) dev; (void) l; return -1; }
int vpx3225_line(vpx3225_t *dev, int l, uint8_t *buf) { (void) dev; (void) l; (void) buf; return 0; }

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
static FILE *(*rom_file)(void); /* the ROM file a test makes; none otherwise */
FILE *rom_fopen(const char *fn, char *mode) { (void) fn; (void) mode; return rom_file ? rom_file() : NULL; }
void *device_add(const device_t *dev) { return dev->init ? dev->init(dev) : NULL; }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { (void) dev; (void) inst; (void) params; return NULL; }
int device_get_instance(void) { return 0; }
void pci_irq(uint8_t slot, uint8_t pin, int irq, int set, uint8_t *state) { (void) slot; (void) pin; (void) irq; *state = set; }
void pci_add_card(uint8_t type, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *priv, uint8_t *slot) { (void) type; (void) r; (void) w; (void) priv; *slot = 0; }
const char *device_get_config_bios(const char *name) { (void) name; return ""; }
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; return 0; }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "memory"))
        return 8;
    return 0;
}
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }
uint64_t plat_timer_read(void) { return 0; }

void
rom_free(rom_t *rom)
{
    free(rom->rom);
    rom->rom = NULL;
}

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
void io_sethandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }
void io_removehandler(uint16_t b, uint16_t s, uint8_t (*ib)(uint16_t, void *), uint16_t (*iw)(uint16_t, void *), uint32_t (*il)(uint16_t, void *), void (*ob)(uint16_t, uint8_t, void *), void (*ow)(uint16_t, uint16_t, void *), void (*ol)(uint16_t, uint32_t, void *), void *p)
{ (void) b; (void) s; (void) ib; (void) iw; (void) il; (void) ob; (void) ow; (void) ol; (void) p; }

/* ---- harness ---------------------------------------------------------- */

typedef struct {
    const char     *name;
    const device_t *dev;
} card_t;

static const card_t cards[] = {
    { "V1000", &verite_v1000_device },
    { "V2200", &verite_v2200_device },
};

static const card_t *card;
static int           legacy;
static verite_t     *v;     /* the card the helpers talk to */
static verite_t     *main3; /* the card under test */
static verite_t     *twin;  /* the same board on the old code (core runs only) */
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
use(verite_t *c)
{
    v  = c;
    sv = &c->vga.svga;
}

static int
v2x00(void)
{
    return v->chip != VERITE_V1000;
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
wr(uint32_t a, uint8_t val)
{
    mem_mapping_t *mp = find(a);

    if (!mp)
        return 0;
    mp->write_b(a, val, mp->priv);
    return 1;
}

/* The card's registers: the VGA's through 3C0h-3DFh, its own through the I/O block. */
static void     out(uint16_t p, uint8_t val) { verite_vga_out(p, val, v); }
static uint8_t  in(uint16_t p) { return verite_vga_in(p, v); }
static void     crtc(int i, int val) { out(0x3d4, i); out(0x3d5, val); }
static void     gdc(int i, int val) { out(0x3ce, i); out(0x3cf, val); }
static void     seq(int i, int val) { out(0x3c4, i); out(0x3c5, val); }
static void     attr(int i, int val) { in(0x3da); out(0x3c0, i); out(0x3c0, val); in(0x3da); out(0x3c0, 0x20); }
static void     reg32(int r, uint32_t val) { verite_port_write(r, val, 4, v); }
static void     reg8(int r, uint8_t val) { verite_port_write(r, val, 1, v); }
static uint32_t status_reg(void) { return verite_port_read(CRTC_STATUS, 4, v); }
static void     mode_reg(uint8_t m) { reg8(0x72, m); }
/* The RAMDAC through the card's register block (B0h + RS3:RS0). */
static void     dac(int rs, uint8_t val) { reg8(RAMDAC + rs, val); }

/* The palette (6 bits a colour), scrambled. */
static uint8_t pal_rgb[256][3];

static void
load_pal(void)
{
    dac(0, 0);
    for (int i = 0; i < 256; i++) {
        pal_rgb[i][0] = i & 63;
        pal_rgb[i][1] = (i >> 2) & 63;
        pal_rgb[i][2] = (i * 5) & 63;
        for (int k = 0; k < 3; k++)
            dac(1, pal_rgb[i][k]);
    }
    dac(2, 0xff);
}

static uint32_t
pal(int i)
{
    return makecol32(t6[pal_rgb[i][0] & 63], t6[pal_rgb[i][1] & 63], t6[pal_rgb[i][2] & 63]) & 0xffffff;
}

static void set_mode13(void);

static verite_t *
make_card(const card_t *d, int old, monitor_t *mon)
{
    verite_t *c;

    vga_legacy_core       = old;
    video_monitor_pending = mon;
    c                     = device_add(d->dev);
    if (!c)
        return NULL;
    use(c);
    verite_pci_write(0, 0x13, 1, 0xe0, c); /* the linear aperture at E0000000h */
    verite_pci_write(0, 0x04, 1, 3, c);
    load_pal();
    set_mode13(); /* the BIOS's mode set before a driver takes over (CR17 bit 7 on) */
    return c;
}

static void
fill_one(verite_t *c, uint32_t seed)
{
    svga_t *s = &c->vga.svga;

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
bitmap_make(bitmap_t *b, monitor_t *m)
{
    b->w   = 4096;
    b->h   = 2048;
    b->dat = calloc(4096 * 2048, 4);
    for (int y = 0; y < 2048; y++)
        b->line[y] = &b->dat[y * 4096];
    m->target_buffer = b;
}

/* The core's lines, one at a time, at their time. */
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

/* The old code: svga_poll() is half a line (display, then blanking). */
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
        old_frames(&twin->vga.svga, n);
    if (main3->on_core)
        core_frames(&main3->vga.svga, n);
    else
        old_frames(&main3->vga.svga, n);
}

/* Pixel x, y of a card's picture (its active display). */
static uint32_t
pix_of(verite_t *c, int x, int y)
{
    svga_t *s = &c->vga.svga;

    if (c->on_core) {
        const vgacore_t *k = (vgacore_t *) s->vgacore;

        return bmp_main.line[(k->act_y + y) & 2047][(k->act_x + x) & 4095] & 0xffffff;
    }
    return ((c == twin) ? &bmp_twin : &bmp_main)->line[(s->y_add + y) & 2047][(s->left_overscan + x) & 4095] & 0xffffff;
}

/* ---- the native modes: a model of the memory ------------------------------- */

typedef struct {
    int      bpp;
    uint32_t ctl;
    uint32_t frame;
    uint32_t offset;
    int      w, h;
    uint32_t pitch;
} native_t;

static int
depth_code(int bpp)
{
    switch (bpp) {
        case 8:
            return 1;
        case 15:
            return v2x00() ? 6 : 4;
        case 16:
            return 4;
        default:
            return 12;
    }
}

/* What the CRTC's pitch is: the FIFO's multiple below the line's bytes (one less when the
   frame base is on 8 bytes), plus CRTCOffset, never less than the line. */
static uint32_t
model_pitch(const native_t *n)
{
    const unsigned bytes = n->w * ((n->bpp + 7) / 8);
    const unsigned fifo  = (v2x00() && (n->ctl & 0x800000)) ? 256 : ((n->ctl & 0x10) ? 128 : 64);
    uint32_t       p     = ((bytes - !(n->frame & 7)) / fifo * fifo) + (n->offset & 0xffff);

    return (p < bytes) ? bytes : p;
}

/* Pixel x, y of the native picture: the RISC's words are big-endian, kept byte-swapped in
   memory -- a pixel byte at A is vram[A ^ 3], a 16-bit pixel at A the little-endian pair at A ^ 2,
   a 32-bit one the bytes A..A+2 as blue, green, red. */
static uint32_t
model_pixel(const native_t *n, int x, int y)
{
    const uint8_t *m    = sv->vram;
    const uint32_t mask = v->vram_size - 1;
    const int      row  = (n->ctl & 0x20000) ? (y >> 1) : y;
    const uint32_t a    = n->frame + n->pitch * (uint32_t) row;

    switch (n->bpp) {
        case 8:
            return pal(m[((a + x) & mask) ^ 3]);
        case 15:
        case 16: {
            const uint32_t b = ((a + 2 * x) & mask) ^ 2;
            const uint16_t c = m[b] | (m[(b + 1) & mask] << 8);

            return ((n->bpp == 15) ? t15 : t16)[c] & 0xffffff;
        }
        default: {
            const uint32_t b = (a + 4 * x) & mask;

            return (m[(b + 2) & mask] << 16) | (m[(b + 1) & mask] << 8) | m[b];
        }
    }
}

/* CRTCHorz/CRTCVert for 640x480: 80 + 2 + 12 + 6 characters, 480 + 10 + 2 + 33 lines. */
#define HORZ_640 ((79u) | (1u << 9) | (11u << 16) | (5u << 21))
#define VERT_480 ((479u) | (32u << 11) | (1u << 17) | (9u << 20))
#define HTOTAL   100
#define VTOTAL   525

static void
set_native(native_t *n, int bpp, uint32_t ctl_extra, uint32_t frame, uint32_t offset)
{
    n->bpp    = bpp;
    n->ctl    = 0x1000 | depth_code(bpp) | ctl_extra;
    n->frame  = frame;
    n->offset = offset;
    n->w      = 640;
    n->h      = 480;
    n->pitch  = model_pitch(n);
    if (!v2x00()) {
        /* The Bt485's pixel port as XFree86's driver sets it: CR1 bits 6:5 the depth, bit 3
           5:6:5. */
        dac(8, (bpp == 8) ? 0x40 : (bpp == 32) ? 0x00 : (0x20 | ((bpp == 16) ? 0x08 : 0x00)));
    }
    reg32(CRTC_HORZ, HORZ_640);
    reg32(CRTC_VERT, VERT_480);
    reg32(FRAME_BASE, frame);
    reg32(CRTC_OFFSET, offset);
    reg32(CRTC_CTL, n->ctl);
    mode_reg(0x00); /* native, no A0000h window */
}

/* The picture of card c against the model; 1 if it matches. */
static int
picture_model(verite_t *c, const native_t *n, const char *what)
{
    verite_t *keep = v;
    int       bad  = 0;
    int       fx = 0, fy = 0;
    uint32_t  got = 0, exp = 0;

    use(c);
    for (int y = 0; y < n->h; y++)
        for (int x = 0; x < n->w; x++) {
            const uint32_t e = model_pixel(n, x, y);
            const uint32_t g = pix_of(c, x, y);

            if ((g != e) && !bad++) {
                fx  = x;
                fy  = y;
                got = g;
                exp = e;
            }
        }
    use(keep);
    CHECK(!bad, "%s (%s): %d pixels differ from the memory, first %d,%d: %06x, not %06x", what, c->on_core ? "core" : "old code", bad,
          fx, fy, got, exp);
    return !bad;
}

/* The two cards' pictures, w x h, pixel for pixel. */
static void
picture_twin(int w, int h, const char *what)
{
    int      bad = 0;
    int      fx = 0, fy = 0;
    uint32_t a = 0, b = 0;

    if (!twin)
        return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t pm = pix_of(main3, x, y);
            const uint32_t pt = pix_of(twin, x, y);

            if ((pm != pt) && !bad++) {
                fx = x;
                fy = y;
                a  = pm;
                b  = pt;
            }
        }
    CHECK(!bad, "%s: %d pixels differ between the core and the old code, first %d,%d: %06x, the old code %06x", what, bad, fx, fy, a,
          b);
}

/* The expected refresh: the V1000 runs 60 Hz until its clock chip is loaded (test_v1000_clock());
   the V2x00's PLL 14.318 MHz * M / N / P,
   halved by bit 21, doubled by bit 26, unless that is outside 40-200 Hz. */
static double
model_dot_clock(int total_pixels, int lines)
{
    double hz = 60.0 * total_pixels * lines;

    if (v2x00()) {
        const uint32_t pll = verite_reg(v, PCLK_PLL);
        const unsigned m = pll & 0x1ff, p = (pll >> 9) & 15, n = (pll >> 13) & 63;

        if (m && n && p) {
            double f = 14318180.0 * m / n / p;

            if (pll & 0x200000)
                f /= 2.0;
            if (pll & 0x4000000)
                f *= 2.0;
            if ((f / ((double) total_pixels * lines) >= 40.0) && (f / ((double) total_pixels * lines) <= 200.0))
                hz = f;
        }
    }
    return hz;
}

/* The timing of the native mode on the card(s) against the registers and each other. */
static void
timing_native(const native_t *n, const char *what)
{
    const double hz = model_dot_clock(HTOTAL * 8, VTOTAL);

    if (main3->on_core) {
        const vgacore_t *c       = (vgacore_t *) main3->vga.svga.vgacore;
        const double     refresh = c->dot_clock / ((double) c->htotal * c->dots * c->vtotal);

        CHECK(c->act_w == n->w, "%s: %d wide, not %d", what, c->act_w, n->w);
        CHECK(c->act_h == n->h, "%s: %d high, not %d", what, c->act_h, n->h);
        CHECK(c->htotal * c->dots == HTOTAL * 8, "%s: %d dots a line, not %d", what, c->htotal * c->dots, HTOTAL * 8);
        CHECK(c->vtotal == VTOTAL, "%s: %d lines, not %d", what, c->vtotal, VTOTAL);
        CHECK(fabs(c->dot_clock - hz) < 1.0, "%s: dot clock %.0f Hz, not %.0f", what, c->dot_clock, hz);
        CHECK(fabs(refresh - hz / (HTOTAL * 8.0 * VTOTAL)) < 0.01, "%s: %.3f Hz", what, refresh);
    }
    {
        verite_t     *o = twin ? twin : main3;
        const svga_t *s = &o->vga.svga;
        const double  oldhz = cpuclock * 4294967296.0 / s->clock;

        CHECK(s->hdisp == n->w, "%s: the old code %d wide, not %d", what, s->hdisp, n->w);
        CHECK(s->dispend == n->h, "%s: the old code %d high, not %d", what, s->dispend, n->h);
        CHECK(s->htotal == HTOTAL * 8, "%s: the old code %d dots a line", what, s->htotal);
        CHECK(s->vtotal == VTOTAL, "%s: the old code %d lines", what, s->vtotal);
        CHECK(fabs(oldhz - hz) < hz * 1e-6, "%s: the old code's dot clock %.0f Hz, not %.0f", what, oldhz, hz);
        if (main3->on_core) {
            const vgacore_t *c       = (vgacore_t *) main3->vga.svga.vgacore;
            const double     newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
            const double     oldline = (double) s->dispontime + (double) s->dispofftime;

            CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f", what, newline, oldline);
        }
    }
}

static void
check_native(const native_t *n, const char *what)
{
    CHECK(v->pitch == n->pitch, "%s: pitch %u, the model's %u", what, v->pitch, n->pitch);
    if (twin)
        picture_model(twin, n, what);
    picture_model(main3, n, what);
    picture_twin(n->w, n->h, what);
    timing_native(n, what);
}

static void
test_native(void)
{
    static const struct {
        int      bpp;
        uint32_t ctl;
        uint32_t frame;
        uint32_t offset;
        const char *what;
    } cases[] = {
        { 8, 0, 0, 0, "8 bpp" },
        { 8, 0x10, 0x1001, 0x40, "8 bpp, base 1001h, offset 40h, FIFO 128" },
        { 8, 0x20000, 0x2003, 0, "8 bpp, base 2003h, line doubled" },
        { 8, 0, 0x10006, 0x13, "8 bpp, base 10006h, offset 13h" },
        { 15, 0, 0, 0, "15 bpp" },
        { 15, 0, 0x10002, 0x80, "15 bpp, base 10002h, offset 80h" },
        { 16, 0, 0, 0, "16 bpp" },
        { 16, 0x20000, 0x20402, 0x40, "16 bpp, base 20402h, offset 40h, line doubled" },
        { 32, 0, 0, 0, "32 bpp" },
        { 32, 0, 0x4002, 0x100, "32 bpp, base 4002h, offset 100h" },
        { 32, 0x20000, 0x8000, 0, "32 bpp, line doubled" },
    };
    native_t n;

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        BOTH(set_native(&n, cases[i].bpp, cases[i].ctl, cases[i].frame, cases[i].offset));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        check_native(&n, cases[i].what);
    }
    {
        /* An odd frame base at 16 bpp splits a pixel across the RISC's half-words: no driver sets
           one and neither the old renderer (ram[a ^ 2], ram[(a ^ 2) + 1], so the pair straddles a
           word) nor the core (the word's halves swapped, then the byte pan) is a model of the chip,
           so it is shown, not checked. */
        int diff = 0;

        BOTH(set_native(&n, 16, 0, 0x3001, 0));
        run_frames(2);
        if (twin)
            for (int y = 0; y < 480; y++)
                for (int x = 0; x < 640; x++)
                    diff += pix_of(main3, x, y) != pix_of(twin, x, y);
        if (twin)
            printf("NOTE %s: 16 bpp at the odd base 3001h, %d pixels differ between the core and the old code (not checked)\n",
                   card->name, diff);
    }
    if (!v2x00()) {
        /* CRTCCtl at 1555 with the Bt485 at 5:6:5 (Creative's CGL) shows 1555; the 15 bpp cases
           above have them the other way round (Speedy3D). */
        BOTH(set_native(&n, 15, 0, 0, 0); dac(8, 0x28); reg32(CRTC_CTL, 0x1006));
        run_frames(2);
        check_native(&n, "15 bpp, CRTCCtl 1555 with the Bt485 at 565");
        BOTH(set_native(&n, 15, 0, 0, 0); reg32(CRTC_CTL, 0x1006));
        run_frames(2);
        check_native(&n, "15 bpp, CRTCCtl and the Bt485 at 1555");
    }
    if (v2x00()) {
        /* The 256-byte FIFO (CRTCCtl bit 23, V2x00). */
        BOTH(set_native(&n, 8, 0x800000, 0x1000, 0x20));
        run_frames(2);
        check_native(&n, "8 bpp, FIFO 256");
    }
}

/* ---- the V2x00's pixel clock ---------------------------------------------- */

static void
test_pll(void)
{
    static const struct {
        uint32_t    pll;
        const char *what;
    } cases[] = {
        { 0x00380000 | (1 << 13) | (2 << 9) | 7, "reset value (25.06 MHz)" },
        { (5u << 13) | (5u << 9) | 88, "M 88 N 5 P 5: 50.4 MHz, 120 Hz" },
        { 0x200000 | (5u << 13) | (5u << 9) | 88, "bit 21: halved" },
        { 0x4000000 | (5u << 13) | (5u << 9) | 44, "bit 26: doubled" },
        { (1u << 13) | (1u << 9) | 50, "716 MHz: past 200 Hz, 60 Hz kept" },
        { (63u << 13) | (15u << 9) | 1, "15 kHz: under 40 Hz, 60 Hz kept" },
        { (5u << 13) | (5u << 9) | 0, "M 0: 60 Hz" },
        { (0u << 13) | (5u << 9) | 88, "N 0: 60 Hz" },
    };
    native_t n;

    if (!v2x00())
        return;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        BOTH(set_native(&n, 8, 0, 0, 0));
        BOTH(reg32(PCLK_PLL, cases[i].pll));
        run_frames(1);
        timing_native(&n, cases[i].what);
        {
            const double hz      = model_dot_clock(HTOTAL * 8, VTOTAL);
            const double refresh = hz / (HTOTAL * 8.0 * VTOTAL);
            const int    out     = ((cases[i].pll & 0x1ff) == 50) || ((cases[i].pll & 0x1ff) == 1) || !(cases[i].pll & 0x1ff) ||
                                   !((cases[i].pll >> 13) & 63);

            CHECK(!out || (fabs(refresh - 60.0) < 1e-6), "%s: %.2f Hz, not 60", cases[i].what, refresh);
        }
    }
    BOTH(reg32(PCLK_PLL, 0x00380000 | (1 << 13) | (2 << 9) | 7));
}

/* The V1000's clock chip: 20 bits through C0h, the highest first, then a read to latch them. The words
   and their frequencies are XFree86's table's. */
static void
test_v1000_clock(void)
{
    static const struct {
        uint32_t word;
        int      x2;
        double   mhz; /* 0: 60 Hz */
    } cases[] = {
        { 0x02408, 0, 31.5 }, { 0x1583d, 0, 40.0 }, { 0x14823, 0, 65.0 }, { 0x14414, 0, 108.0 },
        { 0x02408, 1, 63.0 }, { 0x02708, 0, 0.0 },
    };
    native_t n;

    if (v2x00())
        return;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const double total   = HTOTAL * 8.0 * VTOTAL;
        double       refresh = cases[i].mhz * 1e6 / total;

        if ((refresh < 40.0) || (refresh > 200.0))
            refresh = 60.0;
        BOTH(set_native(&n, 8, 0, 0, 0));
        BOTH(dac(6, 0x80)); /* CR0 bit 7: CR3 behind the status register, at address 1 */
        BOTH(dac(0, 1));
        BOTH(dac(10, cases[i].x2 ? 0x08 : 0x00));
        for (int b = 19; b >= 0; b--)
            BOTH(verite_ext_write(v, PCLK_PLL, (cases[i].word >> b) & 1, 1));
        run_frames(1);
        BOTH(verite_ext_read(v, PCLK_PLL, 1));
        run_frames(1);
        {
            const double hz = (double) (cpuclock * (double) (1ULL << 32)) / main3->vga.svga.clock;

            CHECK(fabs(hz / total - refresh) < refresh * 0.002, "clock word %05x%s: %.2f Hz, not %.2f", cases[i].word,
                  cases[i].x2 ? " doubled" : "", hz / total, refresh);
        }
    }
    BOTH(dac(0, 1));
    BOTH(dac(10, 0x00));
    BOTH(dac(6, 0x00));
    BOTH(v->v1k_pll = 0);
    BOTH(svga_recalctimings(&v->vga.svga));
}

/* Debug bit 5 resets the V1000's Bt485, as the BIOS does in every VGA mode set: a driver leaves it with an
   8-bit palette, a pixel port mode, a cursor and the clock doubled. The V2x00's palette is in the chip. */
static void
test_dac_reset(void)
{
    static const uint8_t left[3][2] = { { 6, 0x82 }, { 8, 0x38 }, { 9, 0x22 } };
    uint8_t              debug;

    if (v2x00())
        return;
    BOTH(debug = verite_port_read(0x48, 1, v));
    for (int i = 0; i < 3; i++)
        BOTH(dac(left[i][0], left[i][1]));
    BOTH(dac(0, 1));
    BOTH(dac(10, 0x08));
    CHECK(bt48x_clock_doubled(v->ramdac), "the clock is not doubled");
    BOTH(reg8(0x48, (debug | 0x02) & ~0x20));
    CHECK(bt48x_ramdac_in(0x3c6, 1, 0, v->ramdac, &v->vga.svga) == 0x82, "the DAC was reset without bit 5");
    BOTH(reg8(0x48, debug | 0x22));
    BOTH(reg8(0x48, debug));
    for (int i = 0; i < 3; i++) {
        const uint8_t got = verite_ext_read(v, RAMDAC + left[i][0], 1);

        CHECK(got == 0, "command register %d is %02x after the reset", i, got);
    }
    CHECK(!bt48x_clock_doubled(v->ramdac), "the clock is still doubled");
    CHECK(v->vga.svga.ramdac_type == RAMDAC_6BIT, "the palette is still 8 bits a colour");
    CHECK(!v->vga.svga.dac_hwcursor.ena, "the cursor is still on");
}

/* 3C7h reads the VGA's DAC state; the Bt485's address register stays in the chip's own registers. The
   boards' BIOSes save the state by bit 0 (INT 10h, 1C01h): read mode, and they keep the index less one. */
static void
test_dac_state(void)
{
    for (int idx = 0; idx < 256; idx += 85) { /* even and odd */
        BOTH(out(0x3c8, idx));
        CHECK((in(0x3c7) & 3) == 0, "3C7h is %02x after the write index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == idx, "3C8h is %02x after the write index %02x", in(0x3c8), idx);
        BOTH(out(0x3c7, idx));
        CHECK((in(0x3c7) & 3) == 3, "3C7h is %02x after the read index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == ((idx + 1) & 0xff), "3C8h is %02x after the read index %02x", in(0x3c8), idx);
        if (!v2x00())
            CHECK(verite_ext_read(v, RAMDAC + 3, 1) == ((idx + 1) & 0xff), "the Bt485's address register");
    }
}

/* ---- the cursor --------------------------------------------------------------- */

static uint8_t cur_planes[2][64][8]; /* the cursor as the DAC sees it: plane, row (top first), byte */
static uint32_t cur_clr[4];

static void
cursor_colours(void)
{
    static const uint8_t c[3][3] = { { 0x3f, 0x00, 0x00 }, { 0x00, 0x3f, 0x10 }, { 0x05, 0x0a, 0x3c } };

    dac(4, 1); /* the cursor colours 1-3 */
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++)
            dac(5, c[i][k]);
        cur_clr[i + 1] = makecol32(t6[c[i][0]], t6[c[i][1]], t6[c[i][2]]) & 0xffffff;
    }
}

/* The pattern: the V1000's in the Bt485's cursor RAM (64x64 through CR3 bit 2), the V2200's in its
   memory at CursorBase, bottom line first, each line's two planes 8 bytes each, as the RISC
   addresses them (byte A at vram[A ^ 3]). */
static void
cursor_load(uint32_t base)
{
    for (int p = 0; p < 2; p++)
        for (int r = 0; r < 64; r++)
            for (int k = 0; k < 8; k++)
                cur_planes[p][r][k] = (uint8_t) ((r * 37 + k * 11 + p * 101) ^ (r << 3) ^ (k * 0x45));
    if (!v2x00()) {
        dac(6, 0x80); /* CR0 bit 7: CR3 reachable */
        dac(0, 0x01);
        dac(10, 0x04); /* CR3: 64x64 */
        dac(0, 0x00);
        for (int p = 0; p < 2; p++)
            for (int r = 0; r < 64; r++)
                for (int k = 0; k < 8; k++)
                    dac(11, cur_planes[p][r][k]);
    } else {
        for (int r = 0; r < 64; r++)
            for (int k = 0; k < 8; k++) {
                const uint32_t a = base + 16 * (63 - r) + k;

                sv->vram[(a ^ 3) & (v->vram_size - 1)]       = cur_planes[0][r][k];
                sv->vram[((a + 8) ^ 3) & (v->vram_size - 1)] = cur_planes[1][r][k];
            }
        if (sv->vgacore)
            vgacore_invalidate(sv);
        reg32(CURSOR_BASE, base);
    }
    cursor_colours();
}

static void
cursor_at(int hx, int hy)
{
    dac(12, hx & 0xff);
    dac(13, (hx >> 8) & 0x0f);
    dac(14, hy & 0xff);
    dac(15, (hy >> 8) & 0x0f);
}

/* The native picture with the cursor at x, y (the Bt485's position less 64) in mode m (CR2 1:0). */
static uint32_t
model_cursor_pixel(const native_t *n, int mode, int cx, int cy, int x, int y)
{
    const uint32_t bg = model_pixel(n, x, y);
    const int      r  = y - cy;
    const int      i  = x - cx;
    int            comb;

    if (!mode || (r < 0) || (r >= 64) || (i < 0) || (i >= 64))
        return bg;
    comb = ((cur_planes[0][r][i >> 3] >> (7 - (i & 7))) & 1) | (((cur_planes[1][r][i >> 3] >> (7 - (i & 7))) & 1) << 1);
    switch (mode) {
        case 1:
            return comb ? cur_clr[comb] : bg;
        case 2:
            return (comb < 2) ? cur_clr[comb + 1] : (comb == 3) ? (bg ^ 0xffffff) : bg;
        default:
            return (comb >= 2) ? cur_clr[comb - 1] : bg;
    }
}

static void
picture_cursor(verite_t *c, const native_t *n, int mode, int cx, int cy, const char *what)
{
    verite_t *keep = v;
    int       bad  = 0;
    int       fx = 0, fy = 0;
    uint32_t  got = 0, exp = 0;

    use(c);
    for (int y = 0; y < n->h; y++)
        for (int x = 0; x < n->w; x++) {
            const uint32_t e = model_cursor_pixel(n, mode, cx, cy, x, y);
            const uint32_t g = pix_of(c, x, y);

            if ((g != e) && !bad++) {
                fx  = x;
                fy  = y;
                got = g;
                exp = e;
            }
        }
    use(keep);
    CHECK(!bad, "%s (%s): %d pixels differ from the model, first %d,%d: %06x, not %06x", what, c->on_core ? "core" : "old code", bad, fx,
          fy, got, exp);
}

static void
test_cursor(void)
{
    static const struct {
        int         x, y, mode;
        const char *what;
    } pos[] = {
        { 100, 50, 2, "cursor at 100,50, PM/Windows" },
        { 0, 0, 2, "cursor at 0,0" },
        { 600, 300, 3, "cursor at 600,300 (cut at the right), X-Windows" },
        { 320, 450, 1, "cursor at 320,450 (cut at the bottom), three colours" },
        { -24, 200, 2, "cursor at -24,200 (cut at the left)" },
        { 200, -20, 2, "cursor at 200,-20 (cut at the top)" },
    };
    native_t n;
    char     what[96];

    static const int depths[] = { 8, 16, 32 };

    for (unsigned d = 0; d < 3; d++) {
        const int bpp = depths[d];

        BOTH(set_native(&n, bpp, 0, 0, 0));
        BOTH(cursor_load(0x3ffc00 & (v->vram_size - 1)));
        for (unsigned i = 0; i < sizeof(pos) / sizeof(pos[0]); i++) {
            BOTH(cursor_at(pos[i].x + 64, pos[i].y + 64));
            BOTH(dac(9, pos[i].mode));
            run_frames(2);
            sprintf(what, "%d bpp, %s", bpp, pos[i].what);
            if (twin)
                picture_cursor(twin, &n, pos[i].mode, pos[i].x, pos[i].y, what);
            picture_cursor(main3, &n, pos[i].mode, pos[i].x, pos[i].y, what);
            picture_twin(n.w, n.h, what);
        }
        BOTH(dac(9, 0));
        run_frames(2);
        sprintf(what, "%d bpp, cursor off", bpp);
        picture_model(main3, &n, what);
    }
}

/* ---- the VGA modes -------------------------------------------------------------- */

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
set_mode3(void)
{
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
    crtc(0x0a, 0x20); /* the text cursor off: its blink phase is each core's own */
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

static void
compare_vga(const char *what, int w, int h)
{
    const vgacore_t *c = (vgacore_t *) main3->vga.svga.vgacore;
    const svga_t    *o = &twin->vga.svga;

    CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    CHECK((c->act_w == w) && (c->act_h == h), "%s: %dx%d, not %dx%d", what, c->act_w, c->act_h, w, h);
    picture_twin(w, h, what);
}

static void
test_vga(void)
{
    native_t n;

    /* The native CRTC programmed and the pointer on: VGA mode (Mode bit 1) shows neither. */
    BOTH(set_native(&n, 16, 0, 0, 0));
    BOTH(cursor_load(0x3ffc00 & (v->vram_size - 1)));
    BOTH(cursor_at(100 + 64, 100 + 64));
    BOTH(dac(9, 2));
    BOTH(mode_reg(MODE_VGA));
    BOTH(load_pal());
    BOTH(set_mode3());
    /* The font (plane 2) is the memory's pattern; the text goes through the CPU's window at
       B8000h, as a program writes it (attributes without the blink bit: the blink phase is each
       core's own). */
    fill_vram(7);
    for (int i = 0; i < 80 * 25; i++) {
        BOTH(wr(0xb8000 + 2 * i, (uint8_t) (i * 7 + (i >> 4))));
        BOTH(wr(0xb8001 + 2 * i, (uint8_t) ((i * 13) & 0x7f)));
    }
    run_frames(2);
    CHECK(!main3->core_native, "mode 3: the native CRTC drives the display");
    CHECK(main3->vga.svga.bpp == 8, "mode 3: %d bpp", main3->vga.svga.bpp);
    compare_vga("mode 3, the pointer on", 720, 400);
    BOTH(dac(9, 0));
    run_frames(2);
    compare_vga("mode 3, the pointer off", 720, 400);
    BOTH(set_mode13());
    for (int i = 0; i < 64000; i++)
        BOTH(wr(0xa0000 + i, (uint8_t) ((i * 2654435761u) >> 24)));
    BOTH(dac(9, 2));
    run_frames(2);
    compare_vga("mode 13h, the pointer on", 640, 400);
    {
        /* The same picture with the pointer off: no pointer in VGA mode. */
        static uint32_t before[640 * 400];

        for (int y = 0; y < 400; y++)
            for (int x = 0; x < 640; x++)
                before[y * 640 + x] = pix_of(main3, x, y);
        BOTH(dac(9, 0));
        run_frames(2);
        {
            int bad = 0;

            for (int y = 0; y < 400; y++)
                for (int x = 0; x < 640; x++)
                    bad += before[y * 640 + x] != pix_of(main3, x, y);
            CHECK(!bad, "mode 13h: %d pixels change when the pointer goes off", bad);
        }
        compare_vga("mode 13h, the pointer off", 640, 400);
    }
}

/* ---- CRTCStatus ------------------------------------------------------------ */

/* CRTCStatus as the core has it: 7:0 the characters left in the current horizontal section, 10:9
   its state, 21:11 the lines left in the current vertical section, 23:22 its state; 0 active, 1
   front porch, 3 sync, 2 back porch. 640x480 here: 80 + 6 + 12 + 2 characters, 480 + 10 + 2 + 33
   lines. */
static const int sect_h[4] = { 80, 6, 12, 2 };
static const int sect_v[4] = { 480, 10, 2, 33 };
static const int sect_state[4] = { 0, 1, 3, 2 };

static uint32_t
model_status(int l, int hc)
{
    int i;
    int h = hc;
    int y = l;

    for (i = 0; (i < 3) && (h >= sect_h[i]); i++)
        h -= sect_h[i];
    {
        uint32_t s = ((uint32_t) (sect_h[i] - h) & 0xff) | ((uint32_t) sect_state[i] << 9);

        for (i = 0; (i < 3) && (y >= sect_v[i]); i++)
            y -= sect_v[i];
        return s | (((uint32_t) (sect_v[i] - y) & 0x7ff) << 11) | ((uint32_t) sect_state[i] << 22);
    }
}

static int
st_v(uint32_t s)
{
    return (s >> 22) & 3;
}

static int
st_left(uint32_t s)
{
    return (s >> 11) & 0x7ff;
}

/* The vertical state the model gives line l (any line, going round the frame). */
static int
model_v(int l)
{
    return st_v(model_status((l + VTOTAL) % VTOTAL, 0));
}

/* The core's status at character hc of line l. */
static uint32_t
status_core_at(int l, int hc)
{
    vgacore_t *c     = (vgacore_t *) sv->vgacore;
    int        guard = 0;
    uint32_t   s;

    while ((c->vc != l) && (guard++ < 5000))
        core_lines(sv, 1);
    tsc = (uint64_t) ((c->line_start_full + (uint128_t) c->char_ticks * (uint128_t) hc + ((uint128_t) c->char_ticks >> 1)) >> 32);
    s   = status_reg();
    tsc = (uint64_t) (c->line_start_full >> 32);
    return s;
}

/* The old code's at the start of line l's display (its blanking half just done, vc moved on) and
   in its blanking (after the display half). */
static void
status_old_at(verite_t *o, int l, uint32_t *disp, uint32_t *blank)
{
    verite_t *keep  = v;
    svga_t   *s     = &o->vga.svga;
    int       guard = 0;

    use(o);
    while (!((s->vc == l) && (s->linepos == 0)) && (guard++ < 5000))
        svga_poll(s);
    *disp = status_reg();
    svga_poll(s);
    *blank = status_reg();
    use(keep);
}

/* What the old code models: the vertical state, the lines left in the display, bit 9 for the
   horizontal blanking (or any vertical blanking). The tolerance: its value is the model's at line
   l - 1, l or l + 1, and its lines left within one of the model's. */
static void
check_old_status(int l, uint32_t od, uint32_t ob, const char *who)
{
    const int vok = (st_v(od) == model_v(l - 1)) || (st_v(od) == model_v(l)) || (st_v(od) == model_v(l + 1));
    const int bok = (!!(od & 0x200) == (model_v(l - 1) != 0)) || (!!(od & 0x200) == (model_v(l) != 0)) ||
                    (!!(od & 0x200) == (model_v(l + 1) != 0));

    /* The old code ends the vertical sync at the first line whose number's low 4 bits are VGA
       CR11's (svga_poll()), up to 15 lines past CRTCVert's: its state is not checked there. */
    if ((l < 492) || (l > 492 + 15))
        CHECK(vok, "line %d: %s's vertical state %d, the core's %d (%08x)", l, who, st_v(od), model_v(l), od);
    if (l < 480)
        CHECK(abs(st_left(od) - (480 - l)) <= 1, "line %d: %s's %d lines left, the core's %d", l, who, st_left(od), 480 - l);
    CHECK(bok, "line %d, the display: %s's horizontal blank bit %d (%08x)", l, who, !!(od & 0x200), od);
    CHECK(ob & 0x200, "line %d, the blanking: %s's horizontal blank bit clear (%08x)", l, who, ob);
}

static void
test_status(void)
{
    static const int lines[] = { 0, 1, 100, 300, 478, 479, 480, 481, 485, 489, 490, 491, 492, 493, 500, 523, 524 };
    static const int chars[] = { 0, 1, 40, 79, 80, 83, 85, 86, 90, 97, 98, 99 };
    native_t         n;

    BOTH(set_native(&n, 8, 0, 0, 0));
    BOTH(dac(9, 0));
    run_frames(1);
    for (unsigned i = 0; i < sizeof(lines) / sizeof(lines[0]); i++) {
        const int l = lines[i];

        if (main3->on_core) {
            /* The core: exactly the expected value, at every character. */
            for (unsigned k = 0; k < sizeof(chars) / sizeof(chars[0]); k++) {
                const uint32_t s = status_core_at(l, chars[k]) & 0xffffffu;
                const uint32_t e = model_status(l, chars[k]);

                CHECK(s == e, "line %d character %d: CRTCStatus %06x, expected %06x", l, chars[k], s, e);
            }
            if (twin) {
                uint32_t od, ob;

                status_old_at(twin, l, &od, &ob);
                check_old_status(l, od, ob, "the old code");
            }
        } else {
            uint32_t od, ob;

            status_old_at(main3, l, &od, &ob);
            check_old_status(l, od, ob, "the old code");
        }
    }
}

/* ---- VRAM writes through the windows ------------------------------------------- */

static void
test_writes(void)
{
    native_t       n;
    const uint32_t lin = 0xe0000000;
    uint32_t       a;

    BOTH(set_native(&n, 8, 0, 0, 0));
    BOTH(dac(9, 0));
    run_frames(2);
    picture_model(main3, &n, "before the writes");
    /* The linear aperture: pixel 10 of line 100 (byte A at vram[A ^ 3], the RISC's order; the
       aperture with the RISC's endian setting 0 stores as it is). */
    a = n.pitch * 100 + 10;
    {
        const uint8_t val = sv->vram[a ^ 3] ^ 0x5a;

        BOTH(CHECK(wr(lin + (a ^ 3), val), "no linear aperture"));
        run_frames(1);
        CHECK(sv->vram[a ^ 3] == val, "the linear write went elsewhere");
        CHECK(pix_of(main3, 10, 100) == pal(val), "the linear write: %06x, not %06x", pix_of(main3, 10, 100), pal(val));
        if (twin)
            CHECK(pix_of(twin, 10, 100) == pal(val), "the linear write, the old code: %06x", pix_of(twin, 10, 100));
        picture_model(main3, &n, "after the linear write");
    }
    /* The banked A0000h window: native mode with Mode bit 0, bank 10000h (74h). */
    BOTH(reg32(0x74, 0x10000));
    BOTH(mode_reg(MODE_VESA));
    a = 0x10000 + 0x1234;
    {
        const uint8_t val = sv->vram[a] ^ 0xa5;
        const int     y   = (int) ((a ^ 3) / n.pitch);
        const int     x   = (int) ((a ^ 3) % n.pitch);

        BOTH(CHECK(wr(0xa0000 + 0x1234, val), "no A0000h window with Mode 01h"));
        run_frames(1);
        CHECK(sv->vram[a] == val, "the banked write went elsewhere");
        CHECK(pix_of(main3, x, y) == pal(val), "the banked write at %d,%d: %06x, not %06x", x, y, pix_of(main3, x, y), pal(val));
        if (twin)
            CHECK(pix_of(twin, x, y) == pal(val), "the banked write, the old code: %06x", pix_of(twin, x, y));
        picture_model(main3, &n, "after the banked write");
        picture_twin(n.w, n.h, "after the writes");
    }
    /* The control: a byte the core is not told of (no vgacore_mark()) stays unseen while its line
       is unchanged, so the checks above see the windows' marks at work. Shown, not checked. */
    if (main3->on_core) {
        const uint32_t b    = n.pitch * 200 + 20;
        const uint8_t  keep = sv->vram[b ^ 3];

        sv->vram[b ^ 3] = keep ^ 0xff;
        run_frames(1);
        printf("NOTE %s: an unmarked write %s in the next frame\n", card->name,
               (pix_of(main3, 20, 200) == pal(keep ^ 0xff)) ? "shows (the core redrew the line anyway)" : "does not show (lines are tracked)");
        sv->vram[b ^ 3] = keep;
        vgacore_invalidate(sv);
    }
    /* Many writes over a frame's lines, then one frame. */
    for (int i = 0; i < 2000; i++) {
        const uint32_t o = (uint32_t) (i * 151) % (n.pitch * 480);

        BOTH(wr(lin + o, (uint8_t) (i * 7)));
    }
    run_frames(1);
    picture_model(main3, &n, "after 2000 linear writes");
    picture_twin(n.w, n.h, "after 2000 linear writes");
    BOTH(mode_reg(0x00));
}

static void
start_card(const card_t *d)
{
    card       = d;
    n_mappings = 0;
    twin       = legacy ? NULL : make_card(d, 1, &mon_twin);
    main3      = make_card(d, legacy, &mon_main);
    use(main3);
    fill_vram(0);
}

/* The CT6240's flash image: the smallest one ct6240_load_image() takes, erased but for that. */
static uint8_t flash[CT6240_FLASH];

static FILE *
flash_file(void)
{
    static const uint8_t head[] = { 0x55, 0xaa, ROM_SIZE / 512 };
    static const uint8_t pcir[] = { 'P', 'C', 'I', 'R', 0x63, 0x11, 0x01, 0x00 };
    FILE                *fp     = tmpfile();
    unsigned             sum    = 0;

    memcpy(flash, head, sizeof(head));
    flash[0x18] = 0x20;
    flash[0x19] = 0;
    memcpy(flash + 0x20, pcir, sizeof(pcir));
    memset(flash + CT6240_LOADER, 0, 4);
    flash[ROM_SIZE - 1] = 0;
    for (unsigned i = 0; i < ROM_SIZE; i++)
        sum += flash[i];
    flash[ROM_SIZE - 1] = (uint8_t) -sum;
    if (fp) {
        fwrite(flash, 1, sizeof(flash), fp);
        rewind(fp);
    }
    return fp;
}

/* The board's signature as Creative's drivers read it, byte by byte: Windows 9x's the first
   eight, Windows NT 4.0's all nine. An image with data there keeps it. */
static void
test_ct6240_signature(void)
{
    static const uint8_t at[9] = { 3, 2, 1, 0, 5, 6, 7, 4, 0xb };
    uint8_t             *image;

    card     = &cards[0]; /* named in the failures */
    rom_file = flash_file;
    memset(flash, 0xff, sizeof(flash));
    image = ct6240_load_image();
    CHECK(image != NULL, "an image with no signature loads");
    for (unsigned i = 0; image && (i < sizeof(at)); i++)
        CHECK(image[CT6240_SIGNATURE + at[i]] == (uint8_t) "Kathakali"[i], "the CT6240's signature");
    free(image);
    flash[CT6240_SIGNATURE] = 0x12;
    image                   = ct6240_load_image();
    CHECK(image && (image[CT6240_SIGNATURE] == 0x12) && (image[CT6240_SIGNATURE + 1] == 0xff) &&
              (image[CT6240_SIGNATURE + 0xb] == 0xff),
          "an image with data there keeps it");
    free(image);
    rom_file = NULL;
}

int
main(int argc, char **argv)
{
    const char *only = getenv("VERITE_CARD");

    setvbuf(stdout, NULL, _IONBF, 0);
    legacy = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("VERITE_SHOW"))
        max_shown = atoi(getenv("VERITE_SHOW"));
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
    test_ct6240_signature();
    for (unsigned i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        const int before = failures;

        if (only && strcmp(only, cards[i].name))
            continue;
        start_card(&cards[i]);
        CHECK(main3->on_core == !legacy, "which core");
        if (twin)
            CHECK(!twin->on_core, "the twin is on the old code");
        BOTH(DAC_PORTS_TEST(out, in, CHECK, 0));
        test_native();
        fill_vram(1);
        test_pll();
        test_v1000_clock();
        test_dac_reset();
        test_dac_state();
        test_cursor();
        fill_vram(2);
        test_status();
        test_writes();
        if (!legacy)
            test_vga();
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
