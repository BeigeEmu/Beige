/*
 * Beige: tests of the S3 cards (src/video/vid_s3.c: 86C911 to Trio64V2) on the new VGA core.
 *
 * The card is included as C and built on the VGA core (vid_vga_core.c), with the real
 * vid_svga.c, RAMDACs and clock chips; a small bus model stands for the machine. With
 * "legacy" as the first argument the same cards run on the old code, and the checks that
 * hold for both (the CPU's window and banks, the linear aperture, the drawing engine's
 * writes, the DACs' command registers) run there too; the display checks need the core.
 *
 * On the core, every card also gets a twin on the old code with the same registers: the
 * new picture's width, height, line period and line count are compared with what the old
 * code works out for the board (its chip, DAC and clock chip), and the picture with the
 * memory as the S3 data books lay it out (Reports\S3 rules): a byte a dot in 256 colours,
 * CR13 in 8 bytes with CR31 bit 3, the start address with CR31, CR51 and CR69, and so on.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/machine.h>
#ifndef S3_SRC
#    define S3_SRC "../../src/video/vid_s3.c"
#endif
#include S3_SRC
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
static uint16_t pic_lines; /* the ISA interrupt lines that are up */
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state)
{
    (void) level;
    (void) irq_state;
    if (set)
        pic_lines |= num;
    else
        pic_lines &= ~num;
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
void set_screen_size_monitor(int x, int y, monitor_t *monitor) { (void) x; (void) y; (void) monitor; }
void video_lightpen_hsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_vsync(monitor_t *monitor) { (void) monitor; }
void video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    (void) x_offset; (void) y; (void) x_offset_from_hsync; (void) firstline; (void) pix_clock; (void) monitor;
}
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
uint32_t device_get_bios_local(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
uint64_t device_get_bios_flags(const device_t *dev, const char *name) { (void) dev; (void) name; abort(); }
const char *device_get_config_string(const char *name) { (void) name; return ""; }
static int config_memory;
static int config_irq;
int device_get_config_int(const char *name)
{
    if (!strcmp(name, "irq"))
        return config_irq;
    return !strcmp(name, "memory") ? config_memory : (!strcmp(name, "colorkey") ? 1 : 0);
}
void video_clamp_vram(uint64_t flags, int *size) { (void) flags; (void) size; }
uint64_t plat_timer_read(void) { return 0; }

/* The ELSA and V7 Mirage boards' serial EEPROM: its pins. */
const device_t nmc93cxx_device = { 0 };
static int eeprom_do;
static int eeprom_pins; /* CS, SK, DI as bits 2-0 */
bool nmc93cxx_eeprom_read(nmc93cxx_eeprom_t *dev) { (void) dev; return eeprom_do; }
void nmc93cxx_eeprom_write(nmc93cxx_eeprom_t *dev, bool eecs, bool eesk, bool eedi) { (void) dev; eeprom_pins = (eecs << 2) | (eesk << 1) | eedi; }

/* The Trio64V+/V2's LPB video input, decoder and TV parts: none attached. */
void *i2c_eeprom_init(void *i2c, uint8_t addr, uint8_t *data, uint32_t size, uint8_t writable) { (void) i2c; (void) addr; (void) data; (void) size; (void) writable; return NULL; }
void i2c_eeprom_close(void *dev_handle) { (void) dev_handle; }
vinput_t *vinput_init(void) { return NULL; }
vinput_t *vinput_init_port(int pal) { (void) pal; return NULL; }
void vinput_close(vinput_t *vin) { (void) vin; }
void vinput_set_source(vinput_t *vin, vinput_src_t *src) { (void) vin; (void) src; }
double vinput_field_period(const vinput_t *vin) { (void) vin; return 20000.0; }
void vinput_next_field(vinput_t *vin) { (void) vin; }
int vinput_width(const vinput_t *vin) { (void) vin; return 0; }
int vinput_field_lines(const vinput_t *vin) { (void) vin; return 0; }
const uint8_t *vinput_line(const vinput_t *vin, int line) { (void) vin; (void) line; return NULL; }
const uint8_t *vinput_line_hum(const vinput_t *vin, int line, uint8_t *buf) { (void) vin; (void) line; (void) buf; return NULL; }
int vinput_field(const vinput_t *vin) { (void) vin; return 0; }
void *saa711x_init(void *i2c, int type) { (void) i2c; (void) type; return NULL; }
void saa711x_close(void *priv) { (void) priv; }
void saa711x_reset(void *priv) { (void) priv; }
int saa711x_input(void *priv) { (void) priv; return 0; }
int saa711x_input_svideo(void *priv) { (void) priv; return 0; }
int saa711x_output_ready(void *priv) { (void) priv; return 0; }
int saa711x_window(void *priv, struct vpx_window_t *w) { (void) priv; (void) w; return 0; }
void saa711x_set_source(void *priv, vinput_t *src) { (void) priv; (void) src; }
tv_module_t *tv_module_init(const char *name, struct vinput_t *vin, int plan, const char *chan_file, int aout) { (void) name; (void) vin; (void) plan; (void) chan_file; (void) aout; return NULL; }
void tv_module_close(tv_module_t *m) { (void) m; }
void tv_module_reset(tv_module_t *m) { (void) m; }
void tv_module_update(tv_module_t *m, int input) { (void) m; (void) input; }
void tv_module_add_tuner(tv_module_t *m, void *i2c, uint8_t addr, int type) { (void) m; (void) i2c; (void) addr; (void) type; }
void tv_module_add_msp(tv_module_t *m, void *i2c, uint8_t addr, int type) { (void) m; (void) i2c; (void) addr; (void) type; }
int video_set_override(int val) { (void) val; return 0; }
const device_t pc98_wsn_sound_device     = { 0 };
const device_t pc98_wsn_pcm_sound_device = { 0 };
void pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm, uint8_t id, uint8_t pcm) { (void) priv; (void) fm; (void) id; (void) pcm; }
int pc98_gfx_mode(void) { return 0; }
void pc98_gfx_mode_listen(void (*changed)(void *priv), void *priv) { (void) changed; (void) priv; }

int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) fn; (void) address; (void) mask; (void) file_offset; (void) flags;
    rom->rom = calloc(1, size);
    rom->sz  = size;
    return 0;
}

/* The drawing engine's FIFO thread: run what is queued at once, when the card wakes it. */
static int  n_events;
static int  draining;
static s3_t *cards_alive[64];
static int  n_alive;

event_t *thread_create_event(void) { return (event_t *) (intptr_t) (0x1000 + 16 * ++n_events); }
thread_t *thread_create_named(void (*f)(void *param), void *param, const char *name) { (void) f; (void) param; (void) name; return (thread_t *) &dummy_handle; }
void thread_destroy_event(event_t *e) { (void) e; }
int thread_wait(thread_t *t) { (void) t; return 0; }
void thread_reset_event(event_t *e) { (void) e; }
int thread_wait_event(event_t *e, int timeout) { (void) e; (void) timeout; return 0; }

static void
fifo_drain(s3_t *s)
{
    draining = 1;
    while (s->fifo_read_idx != s->fifo_write_idx) {
        fifo_entry_t *f = &s->fifo[s->fifo_read_idx & FIFO_MASK];

        switch (f->addr_type & FIFO_TYPE) {
            case FIFO_WRITE_BYTE:
                s3_accel_write_fifo(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            case FIFO_WRITE_WORD:
                s3_accel_write_fifo_w(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            case FIFO_WRITE_DWORD:
                s3_accel_write_fifo_l(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            case FIFO_OUT_BYTE:
                s3_accel_out_fifo(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            case FIFO_OUT_WORD:
                s3_accel_out_fifo_w(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            case FIFO_OUT_DWORD:
                s3_accel_out_fifo_l(s, f->addr_type & FIFO_ADDR, f->val);
                break;
            default:
                break;
        }
        s->fifo_read_idx++;
        f->addr_type = FIFO_INVALID;
    }
    s->blitter_busy = 0;
    draining        = 0;
}

void
thread_set_event(event_t *e)
{
    if (draining)
        return;
    for (int i = 0; i < n_alive; i++)
        if (cards_alive[i] && (cards_alive[i]->wake_fifo_thread == e))
            fifo_drain(cards_alive[i]);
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
    const char *name;
    int         local;
    int         flags;
    int         memory; /* MB */
} card_t;

static const card_t cards[] = {
    { "911", S3_ORCHID_86C911, DEVICE_ISA, 1 },
    { "924", S3_AMI_86C924, DEVICE_ISA, 1 },
    { "801", S3_SPEA_MIRAGE_86C801, DEVICE_ISA, 2 },
    { "805", S3_PHOENIX_86C805, DEVICE_VLB, 2 },
    { "805i", S3_WINNER1000_805, DEVICE_ISA, 2 },
    { "805miro8S", S3_MIROCRYSTAL8S_805, DEVICE_VLB, 2 },
    { "928", S3_METHEUS_86C928, DEVICE_VLB, 2 },
    { "928PCI", S3_SPEA_MERCURY_LITE_PCI, DEVICE_PCI, 2 },
    { "864", S3_PHOENIX_VISION864, DEVICE_PCI, 2 },
    { "864STG", S3_DEC_VISION864, DEVICE_PCI, 2 },
    { "868", S3_PHOENIX_VISION868, DEVICE_PCI, 2 },
    { "964", S3_DIAMOND_STEALTH64_964, DEVICE_PCI, 4 },
    { "964RGB", S3_ELSAWIN2KPROX_964, DEVICE_PCI, 4 },
    { "968RGB", S3_DIAMOND_STEALTH64_968, DEVICE_PCI, 4 },
    { "968TVP", S3_SPEA_MERCURY_P64V, DEVICE_PCI, 4 },
    { "Trio32", S3_SPEA_TRIO32, DEVICE_PCI, 2 },
    { "Trio64", S3_NUMBER9_9FX, DEVICE_PCI, 2 },
    { "Trio64V+", S3_STB_POWERGRAPH_64_VIDEO, DEVICE_PCI, 4 },
    { "Trio64V2", S3_TRIO64V2_DX, DEVICE_PCI, 4 },
};

static const card_t *card;
static int           legacy;
static s3_t         *s3;    /* the card the helpers talk to */
static s3_t         *main3; /* the card under test */
static s3_t         *twin;  /* the same board on the old code (core runs only) */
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
use(s3_t *s)
{
    s3 = s;
    sv = &s->svga;
}

static mem_mapping_t *
find(uint32_t a)
{
    for (int i = n_mappings - 1; i >= 0; i--)
        if (mappings[i]->enable && mappings[i]->size && (mappings[i]->write_b != NULL) && (a >= mappings[i]->base) &&
            ((a - mappings[i]->base) < mappings[i]->size) && ((mappings[i]->priv == s3) || (mappings[i]->priv == sv)))
            return mappings[i];
    return NULL;
}

static int
wr(uint32_t a, uint32_t v, int n)
{
    mem_mapping_t *m = find(a);

    if (!m)
        return 0;
    if (n == 4)
        m->write_l(a, v, m->priv);
    else if (n == 2)
        m->write_w(a, v, m->priv);
    else
        m->write_b(a, v, m->priv);
    return 1;
}

static uint32_t
rd(uint32_t a, int n)
{
    mem_mapping_t *m = find(a);

    if (!m)
        return 0xffffffffu >> ((4 - n) * 8);
    if (n == 4)
        return m->read_l(a, m->priv);
    return (n == 2) ? m->read_w(a, m->priv) : m->read_b(a, m->priv);
}

static void    out(uint16_t p, uint8_t v) { s3_out(p, v, s3); }
static uint8_t in(uint16_t p) { return s3_in(p, s3); }
static void    crtc(int i, int v) { out(0x3d4, i); out(0x3d5, v); }
static uint8_t crtc_in(int i) { out(0x3d4, i); return in(0x3d5); }
static void    gdc(int i, int v) { out(0x3ce, i); out(0x3cf, v); }
static void    seq(int i, int v) { out(0x3c4, i); out(0x3c5, v); }
static uint8_t seq_in(int i) { out(0x3c4, i); return in(0x3c5); }
static void    attr(int i, int v) { in(0x3da); out(0x3c0, i); out(0x3c0, v); in(0x3da); out(0x3c0, 0x20); }
/* An OUT word as the bus does it: to the ports the card takes words at, a word; else two bytes. */
static void
aout_w(uint16_t p, uint16_t v)
{
    if ((p == 0x9ae8) || (p == 0x9ee8) || (p == 0xe2e8) || ((p == 0xb2e8) && (s3->chip >= S3_86C928)))
        s3_accel_out_w(p, v, s3);
    else {
        s3_accel_out(p, v & 0xff, s3);
        s3_accel_out(p + 1, v >> 8, s3);
    }
}

/* The DAC's command register behind four reads of 3C6h (Sierra, AT&T, S3 GENDAC and SDAC). */
static void
hdr(int v)
{
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, v);
}

/* The STG1700's command register with its extended modes on, and mode m in index 3. */
static void
stg_mode(int m)
{
    hdr(0x18);
    in(0x3c8);
    for (int i = 0; i < 5; i++)
        in(0x3c6);
    out(0x3c6, 3);
    out(0x3c6, 0);
    out(0x3c6, m);
    in(0x3c8);
}

static int
hdr_in(void)
{
    int v;

    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    v = in(0x3c6);
    in(0x3c8);
    return v;
}

/* A DAC register at RS3-RS0 = rs, through CR55 bits 1-0 (RS3, RS2). */
static void
dac_rs(int rs, int v)
{
    static const uint16_t port[4] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };
    const int             cr55    = sv->crtc[0x55];

    crtc(0x55, (cr55 & ~3) | ((rs >> 2) & 3));
    out(port[rs & 3], v);
    crtc(0x55, cr55);
}

/* An IBM RGB528 indexed register (RS2 = 1: 3C8h index low, 3C9h high, 3C6h data). */
static void
rgb528(int idx, int v)
{
    dac_rs(4, idx & 0xff);
    dac_rs(5, idx >> 8);
    dac_rs(6, v);
}

/* A TVP3026 indirect register (index at RS 0000, data at RS 1010). */
static void
tvp(int idx, int v)
{
    dac_rs(0, idx);
    dac_rs(0x0a, v);
}

static void
unlock(void)
{
    crtc(0x38, 0x48);
    crtc(0x39, 0xa5);
}

static uint32_t
pal(int i)
{
    return makecol32(t6[i & 63], t6[(i >> 2) & 63], t6[(i * 5) & 63]) & 0xffffff;
}

static void
setup_regs(void)
{
    out(0x3c2, 0x23);
    unlock();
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
    in(0x3da);
    out(0x3c0, 0x20);
    out(0x3c6, 0xff);
    out(0x3c8, 0);
    for (int i = 0; i < 256; i++) {
        out(0x3c9, i & 63);
        out(0x3c9, (i >> 2) & 63);
        out(0x3c9, (i * 5) & 63);
    }
    crtc(0x40, 0x01); /* the drawing engine's registers */
    crtc(0x53, 0x00); /* no MMIO window over A0000h (the 868/968 PCI boards start with it) */
}

static s3_t *
make_card(const card_t *d, int old)
{
    static device_t dev[2];
    device_t       *dv = &dev[!!old];
    s3_t           *s;

    memset(dv, 0, sizeof(*dv));
    dv->name          = d->name;
    dv->internal_name = "s3test";
    dv->local         = d->local;
    dv->flags         = d->flags;
    config_memory     = d->memory;
    vga_legacy_core   = old;
    s                 = s3_init(dv);
    if (!s)
        return NULL;
    cards_alive[n_alive++] = s;
    use(s);
    if (s->pci) {
        s3_pci_write(0, 0x04, 1, 3, s);
        s3_pci_write(0, 0x13, 1, 0xe0, s);
    }
    setup_regs();
    return s;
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
    vgacore_t *c = (vgacore_t *) sv->vgacore;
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

/* ---- the display ------------------------------------------------------ */

/* A picture of `chars` characters by 64 lines (CR13 = offset, its bits 8-9 in CR51 bits 4-5,
   or CR43 bit 2 for bit 8), the enhanced memory map (CR31 bit 3: doubleword addressing). */
static void
set_timing(int chars, int offset, int ilace)
{
    const int ht = chars + 20;

    crtc(0x11, 0);
    crtc(0x00, (ht - 5) & 0xff);
    crtc(0x01, chars - 1);
    crtc(0x02, chars + 1);
    crtc(0x03, 0x80 | ((chars + 15) & 0x1f));
    crtc(0x04, chars + 5);
    crtc(0x05, (((chars + 15) & 0x20) << 2) | ((chars + 10) & 0x1f));
    crtc(0x06, 320 - 256 - 2);
    crtc(0x12, 63);
    crtc(0x10, 290 - 256);
    crtc(0x15, 284 - 256);
    crtc(0x16, 60);
    crtc(0x07, 0x1d);
    crtc(0x09, 0x40);
    crtc(0x11, 4);
    crtc(0x18, 0xff);
    crtc(0x13, offset & 0xff);
    crtc(0x14, 0x40);
    crtc(0x17, 0xa3);
    crtc(0x08, 0);
    crtc(0x0c, 0);
    crtc(0x0d, 0);
    crtc(0x42, ilace ? 0x20 : 0x00);
    if (s3->chip >= S3_86C928) {
        crtc(0x5d, (((ht - 5) >> 8) & 1) | (((chars - 1) >> 7) & 2) | (((chars + 1) >> 6) & 4) | (((chars + 5) >> 4) & 0x10));
        crtc(0x5e, 0);
        crtc(0x51, (crtc_in(0x51) & 0xcc) | ((offset >> 4) & 0x30));
        crtc(0x43, crtc_in(0x43) & ~0x04);
    } else
        crtc(0x43, (crtc_in(0x43) & ~0x04) | ((offset >> 6) & 0x04));
}

/* The S3's enhanced memory map and 256-colour pixel path: CR31 bit 3, CR3A bit 4, GR06 bit 0,
   4AE8h bit 0. */
static void
enh_on(void)
{
    crtc(0x31, 0x08);
    crtc(0x32, 0x00);
    crtc(0x33, 0x00);
    crtc(0x3a, 0x15);
    crtc(0x69, 0x00);
    aout_w(0x4ae8, 0x0001);
}

/* The DAC (or the chip) at 8, 15, 16, 24 or 32 bits a pixel, as each board does it; 0 when the
   board has no such format here. */
typedef struct {
    int bpp;
    int bytes;
} fmt_t;

static const fmt_t fmts[] = { { 8, 1 }, { 15, 2 }, { 16, 2 }, { 24, 3 }, { 32, 4 } };

static int
set_dac(int bpp)
{
    const int pl = (bpp == 8) ? 0x00 : ((bpp <= 16) ? 0x10 : 0x30); /* CR50 bits 5-4: the engine's pixel */

    crtc(0x50, (crtc_in(0x50) & ~0x30) | ((s3->chip >= S3_86C928) ? pl : 0));
    switch (s3->ramdac_type) {
        case BUILT_IN: {
            /* Trio: CR67 bits 7-4: mode 0, 9, 10, 13 (24 bits in 4 bytes). */
            static const int cr67[] = { 0x00, 0x30, 0x50, -1, 0xd0 };
            const int        i      = (bpp == 8) ? 0 : ((bpp == 15) ? 1 : ((bpp == 16) ? 2 : ((bpp == 24) ? 3 : 4)));

            if (cr67[i] < 0)
                return 0;
            crtc(0x67, cr67[i]);
            return 1;
        }
        case SC1148X: /* 11483: 15 bpp only */
            if ((bpp != 8) && (bpp != 15))
                return 0;
            crtc(0x43, (crtc_in(0x43) & ~0x08) | ((bpp > 8) ? 0x08 : 0));
            hdr((bpp == 15) ? 0xa0 : 0x00);
            return 1;
        case ATT49X:
            if (bpp == 32)
                return 0;
            crtc(0x43, (crtc_in(0x43) & ~0x08) | ((bpp > 8) ? 0x08 : 0));
            hdr((bpp == 8) ? 0x00 : ((bpp == 15) ? 0xa0 : ((bpp == 16) ? 0xc0 : 0xe0)));
            return 1;
        case S3_SDAC:
            if (s3->chip <= S3_86C805I) {
                /* The 801/805's GENDAC (86C708): command bits 7-5. */
                if (bpp == 32)
                    return 0;
                crtc(0x43, (crtc_in(0x43) & ~0x08) | ((bpp > 8) ? 0x08 : 0));
                hdr((bpp == 8) ? 0x00 : ((bpp == 15) ? 0x20 : ((bpp == 16) ? 0x60 : 0x40)));
            } else {
                /* The 864/868's SDAC (86C716): command bits 7-4, with CR67's pixel bus mode. */
                if (bpp == 24)
                    return 0;
                crtc(0x67, (bpp == 8) ? 0x00 : ((bpp == 15) ? 0x30 : ((bpp == 16) ? 0x50 : 0x70)));
                hdr((bpp == 8) ? 0x00 : ((bpp == 15) ? 0x30 : ((bpp == 16) ? 0x50 : 0x70)));
            }
            return 1;
        case STG170X:
            /* As the DEC board's BIOS: CR67 and the DAC's extended mode; 4 is 24-bit colour in two
               clocks of the 16-bit port. */
            if (bpp == 24)
                return 0;
            crtc(0x67, (bpp == 8) ? 0x00 : ((bpp == 32) ? 0x70 : 0x50));
            stg_mode((bpp == 8) ? 0 : ((bpp == 15) ? 2 : ((bpp == 16) ? 3 : 4)));
            return 1;
        case SC1502X:
            /* Table 5's rising-edge modes: 15 and 16 bpp in 2 clocks (A0h, E0h), 24 bpp in 3
               (60h); 40h without the repack bit is not in the table. */
            if (bpp == 32)
                return 0;
            hdr((bpp == 8) ? 0x00 : ((bpp == 15) ? 0xa0 : ((bpp == 16) ? 0xe0 : 0x60)));
            return 1;
        case BT48X:
            if (bpp == 24)
                return 0;
            dac_rs(9, 0x20);    /* command register 2: the pixel port */
            dac_rs(8, (bpp == 8) ? 0x40 : ((bpp == 15) ? 0x20 : ((bpp == 16) ? 0x28 : 0x00)));
            return 1;
        case IBM_RGB:
            if (bpp == 24)
                return 0;
            rgb528(0x71, (bpp == 8) ? 0x00 : 0x01);
            rgb528(0x0c, (bpp == 16) ? 0x02 : 0x00);
            rgb528(0x0a, (bpp == 8) ? 0x03 : ((bpp <= 16) ? 0x04 : 0x06));
            return 1;
        case TVP3026:
            if (bpp == 24)
                return 0;
            tvp(0x19, (bpp == 8) ? 0x98 : 0x5c);
            tvp(0x18, (bpp == 8) ? 0x80 : ((bpp == 15) ? 0x04 : ((bpp == 16) ? 0x05 : 0x06)));
            return 1;
        default:
            return (bpp == 8);
    }
}

/* The line's blanking on the 964 and 968, whose DACs show what BLANK leaves open: 1600x1200 in 256
   colours as Windows' driver sets it on a Stealth 64 Video 3000 (CR00 to CR05), and a Velocity 64's
   1024x768. CR33 bit 5 makes the blanking the display enable's inverse. */
static void
test_mux_blank(void)
{
    static const struct {
        uint8_t cr[6];
        int     chars;
    } m[] = {
        { { 0x7f, 0x64, 0x62, 0x02, 0x68, 0x12 }, 100 },
        { { 0x7e, 0x64, 0x62, 0x01, 0x67, 0x11 }, 100 },
        { { 0x82, 0x64, 0x62, 0x05, 0x68, 0x14 }, 100 },
        { { 0x4f, 0x3f, 0x3e, 0x12, 0x42, 0x0b }, 64 },
        { { 0x5e, 0x4c, 0x4a, 0x00, 0x4f, 0x1b }, 77 }, /* a blank that lasts to the line's end */
    };
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    if ((s3->chip != S3_VISION964) && (s3->chip != S3_VISION968))
        return;
    enh_on();
    set_dac(8);
    for (unsigned i = 0; i < (sizeof(m) / sizeof(m[0])); i++) {
        for (int b = 0; b < 2; b++) {
            const int chars = b ? (m[i].cr[1] + 1) : m[i].chars;
            int       dpc;

            set_timing(100, 0x100, 0);
            for (int r = 0; r < 6; r++)
                crtc(r, m[i].cr[r]);
            crtc(0x5d, 0);
            crtc(0x33, b << 5);
            run_frames(2);
            dpc = c->dots * c->dot_div;
            CHECK(c->hdispend == (chars * c->ext.hmul), "blanking %u, CR33 = %02x: %d characters shown, not %d",
                  i, b << 5, c->hdispend / c->ext.hmul, chars);
            CHECK(c->act_w == ((chars * c->ext.hmul * dpc) / c->out_div), "blanking %u, CR33 = %02x: %d wide", i, b << 5, c->act_w);
        }
    }
    crtc(0x33, 0x00);
}

/* The miroCRYSTAL 8S's clocks for its BIOS's modes 101h and 112h. */
static void
test_miro8s_clocks(void)
{
    static const struct {
        int    sel;
        double hz;
    } k[] = { { 0x0b, 31500000.0 }, { 0x0f, 94500000.0 }, { 0x02, 40000000.0 }, { 0x07, 44900000.0 } };

    if (s3->card_type != S3_MIROCRYSTAL8S_805)
        return;
    CHECK(s3->ramdac_type == ATT49X, "miroCRYSTAL 8S: DAC %d", s3->ramdac_type);
    for (unsigned i = 0; i < (sizeof(k) / sizeof(k[0])); i++) {
        const double hz = sv->getclock(k[i].sel, sv->clock_gen);

        CHECK(fabs(hz - k[i].hz) < 1000.0, "miroCRYSTAL 8S: clock %d is %.0f Hz", k[i].sel, hz);
    }
}

/* The ELSA Winner 1000 VLB's mode 112h, as its BIOS sets it: 640x480, three clocks a pixel, 60 Hz. */
static void
test_elsa_112h(void)
{
    static const card_t  elsa = { "928ELSA", S3_ELSAWIN1K_86C928, DEVICE_VLB, 2 };
    static const uint8_t cr[] = { 0x90, 0x77, 0x78, 0x91, 0x7b, 0x0d, 0x0b, 0x3e, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                  0xe8, 0x0a, 0xdf, 0x00, 0x60, 0xe7, 0x03, 0xab, 0xff };
    static const uint8_t x[][2] = { { 0x31, 0x8f }, { 0x32, 0x00 }, { 0x33, 0x00 }, { 0x34, 0x10 }, { 0x3a, 0x95 }, { 0x3b, 0x82 }, { 0x3c, 0x40 },
                                    { 0x40, 0x50 }, { 0x42, 0x02 }, { 0x43, 0x80 }, { 0x50, 0x00 }, { 0x51, 0x10 }, { 0x54, 0x18 }, { 0x58, 0x18 },
                                    { 0x5c, 0x02 }, { 0x5d, 0x00 }, { 0x5e, 0x00 } };
    int                  w;

    start_card(&elsa);
    enh_on();
    out(0x3c2, 0xef);
    for (unsigned i = 0; i < sizeof(x) / sizeof(x[0]); i++)
        crtc(x[i][0], x[i][1]);
    crtc(0x11, 0x00);
    for (unsigned i = 0; i < sizeof(cr); i++)
        crtc(i, cr[i]);
    in(0x3c8);
    for (int i = 0; i < 4; i++)
        in(0x3c6);
    out(0x3c6, 0x60);
    svga_recalctimings(sv);
    if (!legacy)
        run_frames(2);
    w = legacy ? sv->hdisp : ((vgacore_t *) sv->vgacore)->act_w;
    CHECK(sv->bpp == 24, "ELSA 112h: %d bits", sv->bpp);
    CHECK(w == 640, "ELSA 112h: %d pixels wide", w);
}

static uint32_t
want(int bpp, uint32_t a)
{
    const uint8_t *v = sv->vram;
    const uint32_t m = s3->vram_mask;
    const uint32_t w = v[a & m] | (v[(a + 1) & m] << 8);

    switch (bpp) {
        case 8:
            return pal(v[a & m]);
        case 15:
            return t15[w & 0x7fff] & 0xffffff;
        case 16:
            return t16[w] & 0xffffff;
        default:
            return w | (v[(a + 2) & m] << 16);
    }
}

static void
dump(const char *what)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    if (!getenv("S3_DBG"))
        return;
    printf("  [%s] act %d,%d %dx%d out %dx%d ht %d hd %d hbs %d hbe %d/%x vt %d vd %d vbs %d vbe %d dots %d div %d clk %.0f "
           "pix8 %d hmul %d hic %d skip %d dword %d c4 %d fb %d nob %d spare %d ilace %d bpp %d row_hi %x start_hi %x vis %d,%d %dx%d\n",
           what, c->act_x, c->act_y, c->act_w, c->act_h, c->out_w, c->out_h, c->htotal, c->hdispend, c->hblank_start, c->hblank_end,
           c->hblank_end_mask, c->vtotal, c->vdispend, c->vblank_start, c->vblank_end, c->dots, c->dot_div, c->dot_clock,
           c->ext.pix8, c->ext.hmul, c->ext.hicolor, c->ext.dot_skip, c->ext.dword, c->ext.chain4, c->ext.fb, c->ext.no_border,
           c->ext.spare_disp, c->ext.ilace, sv->bpp, c->ext.row_hi, c->ext.start_hi, c->vis_hstart, c->vis_vstart, c->vis_hchars, c->vis_lines);
    printf("   dac_mask %02x pal_out1 %06x pal_dirty %d cr33 %02x attr10 %02x gdc5 %02x seq1 %02x seq4 %02x\n", sv->dac_mask, c->pal_out[1], c->pal_dirty, sv->crtc[0x33], sv->attrregs[0x10], sv->gdcreg[5], sv->seqregs[1], sv->seqregs[4]);
    printf("   row0:");
    for (int x = 0; x < 12; x++)
        printf(" %06x", pixel(x, 0));
    printf("\n   want:");
    for (int x = 0; x < 12; x++)
        printf(" %06x", pal(sv->vram[x]));
    printf("\n");
}

static int
picture(int bpp, int bytes, uint32_t start, uint32_t pitch, int w, int h, const char *what)
{
    int bad = 0;

    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t e = want(bpp, start + (uint32_t) y * pitch + (uint32_t) x * bytes);

            if ((pixel(x, y) != e) && !bad++) {
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
                dump(what);
            }
        }
    checks++;
    return !bad;
}

/* The core's raster against the old code's for the same registers: the width in pixels, the
   height, the line period and the lines a frame. Where the books say otherwise than the old
   code, book_dots is the DCLKs a line takes by the book (the line period is checked against
   that, at the board's clock for Misc Output's selection) and the old code's period is only
   reported. */
static int book_dots;
static int book_w;
static int skip_bpp; /* the streams: the old code keeps the DAC's bpp in svga->bpp, the core the primary's */

/* A board whose DAC takes several pixels a clock: how many a character clock holds is its
   wiring, which no book gives (the old code's table stands for it). */
static int
mux_board(void)
{
    return (s3->ramdac_type == BT48X) || (s3->ramdac_type == IBM_RGB) || (s3->ramdac_type == TVP3026) ||
           (s3->chip == S3_VISION964) || (s3->chip == S3_VISION968);
}

static void
compare_old(const char *what)
{
    vgacore_t     *c = (vgacore_t *) main3->svga.vgacore;
    svga_t        *o = &twin->svga;
    const double   newline = (double) c->char_ticks * (double) c->htotal + (double) c->line_extra;
    const double   oldline = (double) o->dispontime + (double) o->dispofftime;

    if (book_w) {
        CHECK(c->act_w == book_w, "%s: %d wide, the book's %d", what, c->act_w, book_w);
        if (o->hdisp != book_w)
            printf("note %s %s: the old code is %d wide, the book's %d\n", card->name, what, o->hdisp, book_w);
    } else
        CHECK(c->act_w == o->hdisp, "%s: %d wide, the old code %d", what, c->act_w, o->hdisp);
    CHECK(c->act_h == o->dispend, "%s: %d high, the old code %d", what, c->act_h, o->dispend);
    if (book_dots) {
        const double dclk = sv->getclock((sv->miscout >> 2) & 3, sv->clock_gen);
        const double book = (double) book_dots * cpuclock * 4294967296.0 / dclk;

        CHECK(fabs(newline - book) <= (book * 0.002 + 2.0), "%s: line period %.0f, the book's %.0f (%d DCLKs at %.0f Hz)", what, newline, book, book_dots, dclk);
        if (fabs(newline - oldline) > (oldline * 0.002 + 2.0))
            printf("note %s %s: the old code's line period is %.3f of the book's (%.0f against %.0f)\n", card->name, what, oldline / book, oldline, book);
    } else
        CHECK(fabs(newline - oldline) <= (oldline * 0.002 + 2.0), "%s: line period %.0f, the old code %.0f (dot clock %.0f)", what, newline, oldline, c->dot_clock);
    CHECK(c->vtotal == o->vtotal, "%s: %d lines, the old code %d", what, c->vtotal, o->vtotal);
    if (!skip_bpp)
        CHECK(main3->svga.bpp == o->bpp, "%s: bpp %d, the old code %d", what, main3->svga.bpp, o->bpp);
    if (getenv("S3_DBG"))
        dump(what);
}

/* 256 colours: the picture, the offset's high bits, the start address's high bits. */
static void
test_mode8(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    uint32_t   pitch;
    uint32_t   start;
    const int  lo_bits = (s3->chip <= S3_86C924) ? 2 : ((s3->chip <= S3_86C805I) && (s3->chip != S3_86C928) && (s3->chip != S3_86C928PCI) ? 3 : 4);

    BOTH(enh_on(); set_dac(8); set_timing(40, 40, 0));
    run_frames(2);
    CHECK(((c->act_w == 320) || mux_board()) && (c->act_h == 64), "8 bpp: %dx%d", c->act_w, c->act_h);
    compare_old("8 bpp");
    picture(8, 1, 0, 320, 320, 64, "8 bpp");

    /* CR13 bit 8: CR43 bit 2 (all), or CR51 bits 4-5 for bits 8-9 (928, 80x and later). */
    pitch = 0x1c0;
    BOTH(set_timing(40, pitch, 0));
    run_frames(2);
    picture(8, 1, 0, pitch * 8, 320, 64, "offset bit 8");
    if (s3->chip >= S3_86C928) {
        pitch = 0x2c0;
        BOTH(set_timing(40, pitch, 0));
        run_frames(2);
        picture(8, 1, 0, pitch * 8, 320, 64, "offset bit 9 (CR51 bit 5)");
        /* CR51 bits 4-5 set: CR43 bit 2 does nothing. */
        BOTH(crtc(0x43, crtc_in(0x43) | 0x04));
        run_frames(2);
        picture(8, 1, 0, pitch * 8, 320, 64, "CR43 bit 2 under CR51");
        /* CR51 bits 4-5 clear: CR43 bit 2 is bit 8 again. */
        pitch = 0x1c0;
        BOTH(set_timing(40, pitch, 0); crtc(0x51, crtc_in(0x51) & ~0x30); crtc(0x43, crtc_in(0x43) | 0x04));
        run_frames(2);
        picture(8, 1, 0, pitch * 8, 320, 64, "CR43 bit 2 with CR51 bits 4-5 clear");
        pitch = 0x2c0;
        BOTH(crtc(0x43, crtc_in(0x43) & ~0x04));
    }

    /* The start address in doublewords: CR0C-0D, CR31 bits 4-5 (bits 16-17), CR51 bit 0 (80x:
       bit 18) or bits 0-1 (928 and later: 18-19). */
    pitch = 40;
    BOTH(set_timing(40, pitch, 0));
    start = 0x21234;
    if ((s3->vram_mask + 1) >= (4u << 20))
        start |= (lo_bits >= 4) ? 0x80000 : 0;
    if (((s3->vram_mask + 1) >= (2u << 20)) && (lo_bits >= 3))
        start |= 0x40000;
    BOTH(crtc(0x0c, (start >> 8) & 0xff); crtc(0x0d, start & 0xff); crtc(0x31, 0x08 | ((start >> 12) & 0x30));
         if (s3->chip >= S3_86C928) crtc(0x51, (crtc_in(0x51) & ~0x03) | ((start >> 18) & ((lo_bits >= 4) ? 3 : 1))));
    run_frames(2);
    picture(8, 1, start * 4, pitch * 8, 320, 64, "start (CR31, CR51)");

    /* CR69 (864 and later): bits 16-20 of its own, in place of CR31's and CR51's when not 0. */
    if (s3->chip >= S3_VISION964) {
        const uint32_t s69 = 0x31234 & ((s3->vram_mask >> 2) | 0xffff);

        BOTH(crtc(0x69, s69 >> 16); crtc(0x0c, (s69 >> 8) & 0xff); crtc(0x0d, s69 & 0xff));
        run_frames(2);
        picture(8, 1, s69 * 4, pitch * 8, 320, 64, "start (CR69)");
        BOTH(crtc(0x69, 0));
    }
    BOTH(crtc(0x31, 0x08); crtc(0x51, s3->chip >= S3_86C928 ? (crtc_in(0x51) & ~0x03) : crtc_in(0x51)); crtc(0x0c, 0); crtc(0x0d, 0));

    /* CR31 bit 3 "overrides" the CRTC's word mode, count by 2 and count by 4 (CR17 bits 6 and
       3, CR14 bit 5): the addresses stay doubleword ones (Trio64 book). */
    BOTH(crtc(0x14, 0x20); crtc(0x17, 0xab));
    run_frames(2);
    picture(8, 1, 0, pitch * 8, 320, 64, "CR31 bit 3: doubleword whatever CR14 and CR17 say");
    BOTH(crtc(0x14, 0x40); crtc(0x17, 0xa3));

    /* In the enhanced display the line compare does nothing (4AE8h bit 0): CR18 = 20 splits
       nothing. */
    BOTH(crtc(0x18, 20); crtc(0x07, crtc_in(0x07) & ~0x10); crtc(0x09, crtc_in(0x09) & ~0x40));
    run_frames(2);
    picture(8, 1, 0, pitch * 8, 320, 64, "CR18 with 4AE8h bit 0");
    BOTH(crtc(0x18, 0xff); crtc(0x07, crtc_in(0x07) | 0x10); crtc(0x09, crtc_in(0x09) | 0x40));

    /* The board's clock through CR42 (Misc Output 3:2 = 11b; the Trio's own PLL takes SR12/13
       there): the line period as the old code has it for the same clock chip. */
    BOTH(out(0x3c2, 0x2f); seq(0x08, 0x06); seq(0x12, 0x45); seq(0x13, 0x2a); seq(0x15, 0x02); seq(0x15, 0x00); crtc(0x42, 0x05));
    run_frames(1);
    compare_old("CR42 clock 5");
    BOTH(crtc(0x42, 0x02));
    run_frames(1);
    compare_old("CR42 clock 2");
    BOTH(out(0x3c2, 0x23); crtc(0x42, 0x00));
}

/* 15/16/24/32 bits a pixel as each board's DAC (or the Trio's CR67) sets them. */
static void
test_formats(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    for (unsigned i = 1; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
        const fmt_t *f = &fmts[i];
        char         what[64];
        int          ok = 1;
        int          w;
        int          chars;

        BOTH(enh_on(); ok = set_dac(f->bpp));
        if (!ok) {
            BOTH(set_dac(8));
            continue;
        }
        /* A line of 320 pixels: 8 / B pixels a character on the 8-bit pixel buses (911 to 805,
           and the Trio's and 864/868's modes as their BIOSes program them), so 40 * B characters. */
        chars = 40 * f->bytes;
        if (chars > 160)
            chars = 160;
        BOTH(set_timing(chars, 40 * f->bytes, 0));
        WIDE_LOWRES_TEST(sv, run_frames, CHECK, "320 pixels");
        run_frames(2);
        snprintf(what, sizeof(what), "%d bpp", f->bpp);
        /* The 801/805's DACs take a 24-bit pixel in 3 DCLKs (GENDAC, AT&T 49x, SC1502x sheets):
           a character is 8 DCLKs; the old code also halves the clock there. */
        if ((f->bpp == 24) && (s3->chip >= S3_86C801) && (s3->chip <= S3_86C805I))
            book_dots = (chars + 20) * 8;
        /* The widths the books give: on the 8-bit pixel bus of the 911 to 805 a byte a DCLK with
           the DAC modes set here (2 and 3 rising edges a pixel), so 8 / B pixels a character.
           The Trio's mode 13 (CR67 = Dh) is "1 pixel/VCLK" on PA[23:0], at most 50 MHz DCLK for
           a 50 MHz pixel rate (Trio64 book Table 8-1): 8 pixels a character. */
        if ((s3->chip <= S3_86C805I) && !mux_board())
            book_w = chars * 8 / f->bytes;
        else if ((s3->ramdac_type == BUILT_IN) && (f->bpp == 32))
            book_w = chars * 8;
        compare_old(what);
        book_dots = 0;
        book_w    = 0;
        CHECK(sv->bpp == f->bpp, "%s: svga bpp %d", what, sv->bpp);
        w = c->act_w;
        if (w > 640)
            w = 640;
        picture(f->bpp, f->bytes, 0, 40 * f->bytes * 8, w, 64, what);

        /* A CPU write through the window shows in the next frame (s3_mark / the core's marks). */
        crtc(0x35, 0);
        wr(0xa0000 + 3 * 40 * f->bytes * 8 + 4 * f->bytes, 0xc3a55a, 4);
        CHECK(sv->vram[3 * 40 * f->bytes * 8 + 4 * f->bytes] == 0x5a, "%s: window write", what);
        run_frames(1);
        picture(f->bpp, f->bytes, 0, 40 * f->bytes * 8, w, 64, "after a write");
    }
    BOTH(set_dac(8); enh_on());
}

/* The Trio32's and Trio64V+'s colour mode 12 (SRB = 78h, CR67 bits 7-4 = 0): packed 24 bits over 3 DCLKs a pixel, with
   CR43 bit 7 as ELSA's Trio64V+ BIOS programs 112h. */
static void
test_mode12(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;

    if ((s3->chip != S3_TRIO32) && (s3->chip != S3_TRIO64V))
        return;
    BOTH(enh_on(); set_dac(8); set_timing(60, 120, 0); crtc(0x43, crtc_in(0x43) | 0x80); seq(0x0b, 0x78));
    run_frames(2);
    book_w    = 320;
    book_dots = 80 * 16;
    compare_old("mode 12");
    book_w = book_dots = 0;
    CHECK(twin->svga.hdisp == 320, "mode 12: the old code %d wide", twin->svga.hdisp);
    CHECK(fabs(((double) twin->svga.dispontime + (double) twin->svga.dispofftime) / ((double) c->char_ticks * c->htotal) - 1.0) < 0.002, "mode 12: the old code's line period");
    CHECK(sv->bpp == 24, "mode 12: bpp %d", sv->bpp);
    picture(24, 3, 0, 960, 320, 64, "mode 12");
    BOTH(crtc(0x67, 0x50));
    CHECK(sv->bpp == 16, "mode 12 with CR67 = 50h: bpp %d", sv->bpp);
    BOTH(crtc(0x67, 0x00); seq(0x0b, 0x00); crtc(0x43, crtc_in(0x43) & ~0x80));
    CHECK(sv->bpp == 8, "mode 12 off: bpp %d", sv->bpp);
    BOTH(set_timing(40, 40, 0));
    run_frames(1);
}

/* The card's own write order, both ways round: the pixel format set before the enhanced path
   (CR3A bit 4) is turned on, as the BIOSes do it. */
static void
test_order(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        ok = 1;

    BOTH(crtc(0x3a, 0x05); ok = set_dac(16));
    if (!ok) {
        BOTH(set_dac(8); enh_on());
        return;
    }
    BOTH(set_timing(80, 80, 0); crtc(0x3a, 0x15));
    run_frames(2);
    if ((s3->chip <= S3_86C805I) && !mux_board())
        book_w = 80 * 8 / 2;
    compare_old("16 bpp set before CR3A bit 4");
    book_w = 0;
    CHECK(sv->bpp == 16, "16 bpp set before CR3A bit 4: bpp %d", sv->bpp);
    picture(16, 2, 0, 640, c->act_w > 320 ? 320 : c->act_w, 64, "16 bpp set before CR3A bit 4");
    BOTH(set_dac(8); enh_on());
}

/* The DAC modes that take a 15/16-bit pixel in one clock, a byte on each edge: the AT&T 49x's
   CR[7:5] = 100 ("HICOLOR1") and the SC15025's 80h and C0h ("both edges", Table 5). The S3's CRTC
   still counts the PA bus's bytes (the S3 books; every BIOS's 110h has 160 characters for 640
   pixels, the DEC 805's with CR43 bit 0 and the DAC at 80h too), so 4 pixels a character.
   The DAC sheets alone would give 8: see the S3 report. */
static void
test_dual_edge(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        v;

    if ((s3->ramdac_type != ATT49X) && (s3->ramdac_type != SC1502X))
        return;
    for (int i = 0; i < 2; i++) {
        char what[48];

        if ((s3->ramdac_type == ATT49X) && i)
            break;
        v = (s3->ramdac_type == ATT49X) ? 0x80 : (i ? 0xc0 : 0x80);
        BOTH(enh_on(); crtc(0x50, (crtc_in(0x50) & ~0x30) | ((s3->chip >= S3_86C928) ? 0x10 : 0));
             crtc(0x43, crtc_in(0x43) | 0x08); hdr(v); set_timing(40, 80, 0));
        run_frames(2);
        snprintf(what, sizeof(what), "DAC command %02Xh (both edges)", v);
        book_w = 160; /* the CRTC counts the bus's bytes: 110h's BIOS tables, the DEC 805's with CR43 bit 0 */
        compare_old(what);
        book_w = 0;
        picture((v == 0xc0) ? 16 : 15, 2, 0, 640, c->act_w > 640 ? 640 : c->act_w, 64, what);
    }
    BOTH(set_dac(8); enh_on());
}

/* ---- CPU and engine writes -------------------------------------------- */

/* The A0000h window (CR31 bit 3: 64 KB) and its bank: CR35 bits 0-3, CR51 bits 2-3 (80x: bit 2),
   CR6A on the 864 and later; then the linear aperture (CR58, CR59-5A). */
static void
test_window(void)
{
    const uint32_t vmax  = s3->vram_mask + 1;
    const int      banks = vmax >> 16;

    BOTH(enh_on(); set_dac(8));
    if (!legacy)
        BOTH(set_timing(40, 40, 0));
    if (s3->chip >= S3_VISION964) {
        /* CR31 bit 0 clear turns the bank registers off; set, the bank they hold is back. */
        crtc(0x31, 0x08);
        crtc(0x6a, 1);
        sv->vram[0x2468]           = 0x11;
        sv->vram[0x10000 + 0x2468] = 0x22;
        CHECK(rd(0xa0000 + 0x2468, 1) == 0x11, "CR31 bit 0 clear: bank 0, not %02x", rd(0xa0000 + 0x2468, 1));
        crtc(0x31, 0x09);
        CHECK(rd(0xa0000 + 0x2468, 1) == 0x22, "CR31 bit 0 set: bank 1, not %02x", rd(0xa0000 + 0x2468, 1));
        CHECK(crtc_in(0x6a) == 1, "CR6A reads %02x", crtc_in(0x6a));
        sv->vram[0x2468] = sv->vram[0x10000 + 0x2468] = 0;
    }
    for (int b = 1; b < banks; b += (banks > 16) ? 7 : 3) {
        const uint32_t off = 0x1234 + b * 4;
        uint8_t        v;

        if (s3->chip >= S3_VISION964)
            crtc(0x6a, b);
        else {
            crtc(0x35, b & 0x0f);
            if (s3->chip >= S3_86C928)
                crtc(0x51, (crtc_in(0x51) & ~0x0c) | (((s3->chip >= S3_86C801) && (s3->chip <= S3_86C805I)) ? ((b >> 2) & 4) : ((b >> 2) & 0x0c)));
        }
        v = 0x40 + b;
        wr(0xa0000 + off, v, 1);
        CHECK(sv->vram[(b << 16) + off] == v, "bank %d: the write went elsewhere (%02x)", b, sv->vram[(b << 16) + off]);
        CHECK(rd(0xa0000 + off, 1) == v, "bank %d: read back %02x", b, rd(0xa0000 + off, 1));
        wr(0xa0000 + off + 0x100, 0x11223344, 4);
        CHECK(sv->vram[(b << 16) + off + 0x100] == 0x44 && sv->vram[(b << 16) + off + 0x103] == 0x11, "bank %d: doubleword write", b);
    }
    crtc(0x35, 0);
    crtc(0x6a, 0);
    if (s3->chip >= S3_VISION964)
        crtc(0x31, 0x08);
    if (s3->chip >= S3_86C928)
        crtc(0x51, crtc_in(0x51) & ~0x0c);

    /* A write into the picture through bank 0 shows. */
    if (!legacy) {
        wr(0xa0000 + 7 * 320 + 9, 0x77, 1);
        run_frames(1);
        CHECK(pixel(9, 7) == pal(0x77), "window write: %06x not %06x", pixel(9, 7), pal(0x77));
    }

    /* The linear aperture (928 and later). */
    if (s3->chip >= S3_86C928) {
        uint32_t base;

        if (s3->pci)
            base = (s3->chip >= S3_TRIO64V) ? 0xe0000000 : 0xe0000000;
        else if (s3->vlb)
            base = 0x03000000;
        else
            base = 0x00e00000;
        crtc(0x59, base >> 24);
        crtc(0x5a, (base >> 16) & 0xff);
        crtc(0x58, 0x10 | ((vmax >= (4u << 20)) ? 0x03 : 0x02));
        CHECK(s3->linear_base == base, "linear base %08x not %08x", s3->linear_base, base);
        if (wr(base + 5 * 320 + 11, 0x5a, 1)) {
            CHECK(sv->vram[5 * 320 + 11] == 0x5a, "linear write landed at %02x", sv->vram[5 * 320 + 11]);
            wr(base + vmax - 4, 0xa1b2c3d4, 4);
            CHECK(sv->vram[vmax - 4] == 0xd4 && sv->vram[vmax - 1] == 0xa1, "linear doubleword at the top");
            CHECK(rd(base + vmax - 4, 4) == 0xa1b2c3d4, "linear read %08x", rd(base + vmax - 4, 4));
            wr(base + 6 * 320 + 2, 0x6655, 2);
            CHECK(sv->vram[6 * 320 + 2] == 0x55 && sv->vram[6 * 320 + 3] == 0x66, "linear word write");
            if (!legacy) {
                run_frames(1);
                CHECK(pixel(11, 5) == pal(0x5a), "linear write: %06x not %06x", pixel(11, 5), pal(0x5a));
                CHECK(pixel(2, 6) == pal(0x55) && pixel(3, 6) == pal(0x66), "linear word: %06x %06x", pixel(2, 6), pixel(3, 6));
            }
        } else
            CHECK(0, "no linear mapping at %08x", base);
        crtc(0x58, 0x00);
    }
}

/* The drawing engine: a pixel through s3_accel_write_pixel(), a rectangle fill. */
static void
test_engine(void)
{
    BOTH(enh_on(); set_dac(8));
    if (!legacy)
        BOTH(set_timing(40, 40, 0));
    crtc(0x50, (s3->chip >= S3_86C801) ? 0x40 : 0x00); /* 640 wide for the engine where the chip has it */
    if (!legacy)
        run_frames(1);
    /* The 928 and 80x take the CPU's bytes in chain 4 in the enhanced modes whatever SR04
       says (s3_enh_pixels(): svga->chain4 |= 8). */
    if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I) && !legacy) {
        seq(4, 0x06);
        wr(0xa0000 + 12 * 320 + 5, 0x6d, 1);
        CHECK(sv->vram[12 * 320 + 5] == 0x6d, "SR04 bit 3 clear: a window byte went to %02x", sv->vram[12 * 320 + 5]);
        run_frames(1);
        CHECK(pixel(5, 12) == pal(0x6d), "SR04 bit 3 clear: %06x not %06x", pixel(5, 12), pal(0x6d));
        seq(4, 0x0e);
    }
    /* s3_mark() with a pixel's 4 bytes over a dword boundary (the engine's 24-bit pixels): at
       4 KB - 2, with lines of 1 KB, the last two bytes start line 4, which shows nothing of the
       first dword (the core's blocks of 1-4 KB end there too). */
    if (!legacy) {
        const uint32_t a = 4096 - 2;

        set_timing(40, 128, 0);
        run_frames(2);
        for (int i = 0; i < 4; i++)
            sv->vram[a + i] = 0x71 + i;
        s3_mark(s3, a, 4);
        run_frames(1);
        CHECK(pixel(0, 4) == pal(0x73) && pixel(1, 4) == pal(0x74), "s3_mark over a line: %06x %06x", pixel(0, 4), pixel(1, 4));
        set_timing(40, 40, 0);
        run_frames(1);
    }
    /* A line of the video engine (raw, 16 pixels of 2 bytes, one by one) shows in the next frame. */
    if (!legacy && ((s3->chip == S3_VISION868) || (s3->chip == S3_VISION968))) {
        const uint32_t from = 0x80000;
        const uint32_t to   = 20 * 320 + 32;

        for (int i = 0; i < 32; i++)
            sv->vram[from + i] = 0x81 + i;
        run_frames(2);
        s3_accel_write_fifo_l(s3, 0x18088, 0x00550fef);
        s3_accel_write_fifo_l(s3, 0x1808c, 0x00100000);
        s3_accel_write_fifo_l(s3, 0x18090, 0x00080008);
        s3_accel_write_fifo_l(s3, 0x18094, 16);
        s3_accel_write_fifo_l(s3, 0x18098, from);
        s3_accel_write_fifo_l(s3, 0x1809c, to);
        /* The first source pixel is drawn twice with this starting value. */
        CHECK((sv->vram[to] == 0x81) && (sv->vram[to + 31] == 0x9e), "video engine line: %02x %02x", sv->vram[to], sv->vram[to + 31]);
        run_frames(1);
        CHECK((pixel(32, 20) == pal(0x81)) && (pixel(63, 20) == pal(0x9e)), "video engine line: shows %06x %06x, not %06x %06x",
              pixel(32, 20), pixel(63, 20), pal(0x81), pal(0x9e));
    }
    s3_accel_write_pixel(s3, 10 * 320 + 20, 0x3c);
    CHECK(sv->vram[10 * 320 + 20] == 0x3c || s3_accel_packed4(s3), "engine pixel %02x", sv->vram[10 * 320 + 20]);
    if (!legacy) {
        run_frames(1);
        CHECK(pixel(20, 10) == pal(0x3c), "engine pixel: %06x not %06x", pixel(20, 10), pal(0x3c));
    }

    /* A 16 x 4 rectangle fill at 32, 2 in colour 0x5e, through the engine's ports. A pitch
       of 1024 or 640 (CR50), so the rows go there. */
    {
        const int pw = (s3->chip >= S3_86C801) ? 640 : 1024;

        aout_w(0xbee8, 0xa000); /* PIX_CNTL: the foreground mix */
        aout_w(0xaae8, 0xffff); /* the write mask */
        aout_w(0xbae8, 0x0027); /* FRGD_MIX: the foreground colour, replace */
        aout_w(0xa6e8, 0x005e);
        aout_w(0xbee8, 0x1000); /* the scissors */
        aout_w(0xbee8, 0x2000);
        aout_w(0xbee8, 0x3000 | 0x7ff);
        aout_w(0xbee8, 0x4000 | 0x7ff);
        aout_w(0x86e8, 32);
        aout_w(0x82e8, 2);
        aout_w(0x96e8, 15);
        aout_w(0xbee8, 0x0000 | 3);
        aout_w(0x9ae8, 0x40b1);
        fifo_drain(s3);
        if (!s3_accel_packed4(s3)) {
            int bad = 0;

            for (int y = 2; y < 6; y++)
                for (int x = 32; x < 48; x++)
                    bad += (sv->vram[y * pw + x] != 0x5e);
            CHECK(!bad, "rectangle fill: %d bytes not drawn (pitch %d, %02x)", bad, pw, sv->vram[2 * pw + 32]);
            CHECK(sv->vram[2 * pw + 48] != 0x5e || sv->vram[2 * pw + 31] != 0x5e, "rectangle fill too wide");
            if (!legacy) {
                const uint32_t a = 3 * pw + 40;

                run_frames(1);
                CHECK(pixel(a % 320, a / 320) == pal(0x5e), "rectangle fill not shown at %d,%d: %06x", a % 320, a / 320, pixel(a % 320, a / 320));
            }
        }
    }
    crtc(0x50, 0);
}

/* ---- the pointers ------------------------------------------------------- */

/* The S3's own: the 64 x 64 pattern of AND and XOR words at CR4C-4D * 1 KB. */
static uint32_t
cur_addr(uint32_t base, int row, int px, int remap, int enh8)
{
    const uint32_t o = (uint32_t) row * 16 + (uint32_t) (px >> 4) * 4;

    if (!remap)
        return base + o;
    /* CR45 bit 4: the last 512 bytes of each 2 KB line (256 colours), else the last 256 of each
       1 KB line. */
    if (enh8)
        return (base & ~0xfffu) + (o >> 9) * 2048 + 1536 + (o & 511);
    return (base & ~0xfffu) + (o >> 8) * 1024 + 768 + (o & 255);
}

static void
put_cursor(uint32_t base, int remap, int enh8)
{
    for (int row = 0; row < 64; row++)
        for (int w = 0; w < 4; w++) {
            const uint32_t a = cur_addr(base, row, w * 16, remap, enh8);
            /* AND, XOR as rows and columns change: every combination shows somewhere. */
            const uint16_t and = (row & 4) ? 0x0f0f : ((row & 8) ? 0xffff : 0x00ff);
            const uint16_t xor = (row & 2) ? 0x3333 : ((w & 1) ? 0x5555 : 0x0000);

            sv->vram[a]     = and >> 8;
            sv->vram[a + 1] = and & 0xff;
            sv->vram[a + 2] = xor >> 8;
            sv->vram[a + 3] = xor & 0xff;
        }
    if (sv->vgacore)
        vgacore_invalidate(sv);
}

static void
cursor_bits(uint32_t base, int row, int px, int remap, int enh8, int *and, int *xor)
{
    const uint32_t a  = cur_addr(base, row, px, remap, enh8);
    const int      sh = 15 - (px & 15);

    /* CR43 bit 3 (high colour, up to the 805i): an AND byte, then its XOR byte, for 8 dots each. */
    if (s3->color_16bit && (sv->bpp > 8)) {
        *and = (sv->vram[a + ((px & 8) >> 2)] >> (sh & 7)) & 1;
        *xor = (sv->vram[a + ((px & 8) >> 2) + 1] >> (sh & 7)) & 1;
        return;
    }

    *and = ((((sv->vram[a] << 8) | sv->vram[a + 1])) >> sh) & 1;
    *xor = ((((sv->vram[a + 2] << 8) | sv->vram[a + 3])) >> sh) & 1;
}

/* Checks the pointer over the picture of bpp at pitch: X, Y in pixels, the offsets, the colours. */
static void
check_cursor(const char *what, int bpp, int bytes, uint32_t pitch, int x0, int y0, int xoff, int yoff, int x11, uint32_t fg, uint32_t bg, uint32_t base, int remap, int stretch)
{
    const vgacore_t *c   = (vgacore_t *) sv->vgacore;
    int              bad = 0;
    const int        enh8 = !!(sv->crtc[0x3a] & 0x10);

    for (int y = 0; y < c->act_h; y++)
        for (int x = 0; x < c->act_w; x++) {
            uint32_t e   = want(bpp, (uint32_t) y * pitch + (uint32_t) x * bytes);
            const int px = (x - x0) / stretch + xoff;
            const int py = y - y0 + yoff;

            if ((x >= x0) && (px < 64) && (y >= y0) && (py < 64)) {
                int and;
                int xor;

                cursor_bits(base, py, px, remap, enh8, &and, &xor);
                if (x11) {
                    if (and)
                        e = xor ? fg : bg;
                } else if (!and)
                    e = xor ? fg : bg;
                else if (xor)
                    e ^= 0xffffff;
            }
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), e);
        }
    checks++;
}

static void
cursor_pos(int x, int y, int xoff, int yoff, uint32_t base)
{
    crtc(0x46, x >> 8);
    crtc(0x47, x & 0xff);
    crtc(0x49, y & 0xff);
    crtc(0x4e, xoff);
    crtc(0x4f, yoff);
    crtc(0x4c, (base >> 18) & 0x0f);
    crtc(0x4d, (base >> 10) & 0xff);
    crtc(0x48, y >> 8);
}

static void
cursor_colours(uint32_t fg, uint32_t bg)
{
    crtc_in(0x45);
    for (int i = 0; i < 3; i++)
        crtc(0x4a, (fg >> (i * 8)) & 0xff);
    crtc_in(0x45);
    for (int i = 0; i < 3; i++)
        crtc(0x4b, (bg >> (i * 8)) & 0xff);
}

static void
test_cursor(void)
{
    const uint32_t base = 0x30000;
    uint32_t       fg;
    uint32_t       bg;

    if ((s3->chip == S3_VISION964) || (s3->chip == S3_VISION968))
        return; /* their pointer is the DAC's */
    enh_on();
    set_dac(8);
    set_timing(80, 80, 0);
    put_cursor(base, 0, 1);
    crtc(0x0e, 0x21);
    crtc(0x0f, 0x87);
    cursor_colours(0x000033, 0x0000c4);
    cursor_pos(100, 10, 0, 0, base);
    crtc(0x55, crtc_in(0x55) & ~0x10);
    crtc(0x45, 0x01);
    run_frames(2);
    /* 256 colours: the Trios take the colours from the stacks' first bytes (CR4A, CR4B), the
       older chips from CR0E and CR0F. */
    fg = pal((s3->chip >= S3_TRIO32) ? 0x33 : 0x21);
    bg = pal((s3->chip >= S3_TRIO32) ? 0xc4 : 0x87);
    check_cursor("cursor", 8, 1, 640, 100, 10, 0, 0, 0, fg, bg, base, 0, 1);

    /* The pattern's offsets (CR4E, CR4F) at the top left. */
    cursor_pos(0, 0, 13, 21, base);
    run_frames(2);
    check_cursor("cursor offsets", 8, 1, 640, 0, 0, 13, 21, 0, fg, bg, base, 0, 1);

    /* X11's logic (CR55 bit 4: 80x and later). */
    if (s3->chip >= S3_86C928) {
        crtc(0x55, crtc_in(0x55) | 0x10);
        cursor_pos(300, 30, 0, 0, base);
        run_frames(2);
        check_cursor("X11 cursor", 8, 1, 640, 300, 30, 0, 0, 1, fg, bg, base, 0, 1);
        crtc(0x55, crtc_in(0x55) & ~0x10);
    }

    /* The storage at the lines' ends (CR45 bit 4), the address's low bits 11. */
    if (s3->chip >= S3_86C928) {
        const uint32_t rb = 0x40000 | 0xc00;

        put_cursor(rb, 1, 1);
        cursor_pos(200, 20, 0, 0, rb);
        crtc(0x45, 0x11);
        run_frames(2);
        check_cursor("cursor at the lines' ends", 8, 1, 640, 200, 20, 0, 0, 0, fg, bg, rb, 1, 1);
        crtc(0x45, 0x01);
    } else {
        /* The 911/924 have no such bit: Diamond's 924 driver sets it with the pattern in one piece. */
        cursor_pos(200, 20, 0, 0, base);
        crtc(0x45, 0x11);
        run_frames(2);
        check_cursor("911/924 cursor, CR45 bit 4", 8, 1, 640, 200, 20, 0, 0, 0, fg, bg, base, 0, 1);
        crtc(0x45, 0x01);
    }

    /* A position past the line: nothing of it. Then off. */
    crtc(0x45, 0x00);
    run_frames(2);
    picture(8, 1, 0, 640, 640, 64, "cursor off");

    /* 16 bits a pixel on the Trio and 864: the colours from the stacks, X in pixels. */
    if ((s3->chip == S3_VISION864) || (s3->chip >= S3_TRIO32)) {
        const int w = 320;

        put_cursor(base, 0, 1);
        set_dac(16);
        set_timing(80, 80, 0);
        cursor_colours(0x7c1f, 0x03e0);
        cursor_pos(50, 5, 0, 0, base);
        crtc(0x45, 0x01);
        run_frames(2);
        check_cursor("16 bpp cursor", 16, 2, 640, 50, 5, 0, 0, 0, t16[0x7c1f] & 0xffffff, t16[0x03e0] & 0xffffff, base, 0, 1);
        (void) w;
        crtc(0x45, 0x00);
        set_dac(8);
    }

    /* 32 bits a pixel on the 805i, 864 and 868: X counts the pixel bus's transfers, two a pixel (the
       Trios count pixels). */
    if (s3->chip == S3_86C805I) { /* its SDAC as the 864's */
        crtc(0x67, 0x70);
        hdr(0x70);
    }
    if ((s3->chip == S3_86C805I) || (((s3->chip == S3_VISION864) || (s3->chip == S3_VISION868) || (s3->chip >= S3_TRIO32)) && set_dac(32))) {
        const int two = (s3->chip < S3_TRIO32) ? 2 : 1;

        put_cursor(base, 0, 1);
        set_timing(80, 160, 0);
        cursor_colours(0x123456, 0xfedcba);
        cursor_pos(50 * two, 5, 0, 0, base);
        crtc(0x45, 0x01);
        run_frames(2);
        check_cursor("32 bpp cursor", 32, 4, 1280, 50, 5, 0, 0, 0, 0x123456, 0xfedcba, base, 0, 1);
        crtc(0x45, 0x00);
        if (s3->chip == S3_86C805I)
            crtc(0x67, 0x00);
        set_dac(8);
    }

    /* The 928 and 80x count X in the pixel bus's bytes and stretch a pattern bit over 2 of them
       with CR45 bit 2, for 16 bits a pixel (a byte a dot, two a pixel). */
    if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805) && (s3->chip != S3_86C928PCI) && set_dac(16)) {
        set_timing(80, 80, 0);
        cursor_colours(0x001f, 0xf800);
        cursor_pos(120, 5, 0, 0, base);
        crtc(0x45, 0x05);
        run_frames(2);
        if ((sv->bpp == 16) && (((vgacore_t *) sv->vgacore)->ext.dot_skip == 2)) {
            /* Each pattern bit takes a byte, two make a pixel: pattern pixel 2k and 2k + 1 fall in
               display pixel k + 60. */
            const vgacore_t *c = (vgacore_t *) sv->vgacore;
            int              bad = 0;
            const uint32_t   cfg = s3_core_cursor_rgb(s3, s3->shown.fg, sv->crtc[0x0e]);

            (void) cfg;
            for (int y = 5; y < 64; y++)
                for (int x = 60; x < 92 && x < c->act_w; x++) {
                    int and;
                    int xor;

                    cursor_bits(base, y - 5, (x - 60) * 2 / 2, 0, 1, &and, &xor);
                    if (!and && ((pixel(x, y) == want(16, y * 640 + x * 2))))
                        bad++;
                }
            CHECK(!bad, "stretched cursor: %d pixels without it", bad);
        }
        crtc(0x45, 0x00);
        set_dac(8);
    }

    /* CR43 bit 3's byte order, dot for dot: a pattern bit over a pixel's two bytes. */
    if ((s3->chip <= S3_86C805) && set_dac(15)) {
        set_timing(80, 80, 0);
        crtc(0x43, crtc_in(0x43) | 0x08);
        cursor_colours(0x001f, 0x7c00);
        cursor_pos(120, 5, 0, 0, base);
        crtc(0x45, 0x05);
        run_frames(2);
        if ((sv->bpp == 15) && s3->color_16bit && (((vgacore_t *) sv->vgacore)->ext.dot_skip == 2)) {
            check_cursor("cursor of bytes", 15, 2, 640, 60, 5, 0, 0, 0, s3_core_cursor_rgb(s3, s3->shown.fg, sv->crtc[0x0e]) & 0xffffff,
                         s3_core_cursor_rgb(s3, s3->shown.bg, sv->crtc[0x0f]) & 0xffffff, base, 0, 1);
            printf("%s: cursor of bytes checked\n", s3->chip <= S3_86C924 ? "911/924" : "928/80x");
        }
        crtc(0x45, 0x00);
        crtc(0x43, crtc_in(0x43) & ~0x08);
        set_dac(8);
    }
}

/* The DAC's pointer: the Bt485 (928 with CR55 bit 5, 964), the RGB528 and the TVP3026. */
static void
test_dac_cursor(void)
{
    const vgacore_t *c = (vgacore_t *) sv->vgacore;
    int              size;
    int              x0 = 40;
    int              y0 = 12;
    int              bad = 0;

    if ((s3->ramdac_type != BT48X) && (s3->ramdac_type != IBM_RGB) && (s3->ramdac_type != TVP3026))
        return;
    enh_on();
    set_dac(8);
    set_timing(80, 80, 0);
    if (s3->ramdac_type == BT48X) {
        if (s3->chip == S3_86C928)
            crtc(0x55, (crtc_in(0x55) & ~0x28) | 0x20);
        /* Colour 1: ext palette 1, the pattern plane 0 all ones, plane 1 clear (32 x 32). */
        dac_rs(4, 1);
        dac_rs(5, 63);
        dac_rs(5, 0);
        dac_rs(5, 63);
        dac_rs(0, 0);
        for (int i = 0; i < 256; i++)
            dac_rs(0x0b, (i < 128) ? 0xff : 0x00);
        dac_rs(9, 0x20 | 0x01); /* three colours */
        size = sv->dac_hwcursor.cur_xsize;
        dac_rs(0x0c, (x0 + size) & 0xff);
        dac_rs(0x0d, (x0 + size) >> 8);
        dac_rs(0x0e, (y0 + size) & 0xff);
        dac_rs(0x0f, (y0 + size) >> 8);
    } else if (s3->ramdac_type == TVP3026) {
        tvp(0x06, 0x01); /* three colours, 64 x 64 */
        dac_rs(4, 1);
        dac_rs(5, 63);
        dac_rs(5, 0);
        dac_rs(5, 63);
        dac_rs(0, 0);
        for (int i = 0; i < 1024; i++)
            dac_rs(0x0b, (i < 512) ? 0xff : 0x00);
        size = sv->dac_hwcursor.cur_xsize;
        dac_rs(0x0c, (x0 + size) & 0xff);
        dac_rs(0x0d, (x0 + size) >> 8);
        dac_rs(0x0e, (y0 + size) & 0xff);
        dac_rs(0x0f, (y0 + size) >> 8);
    } else {
        rgb528(0x30, 0x08 | 0x01); /* update on, three colours, 32 x 32 */
        rgb528(0x40, 0xff);
        rgb528(0x41, 0x00);
        rgb528(0x42, 0xff);
        for (int i = 0; i < 256; i++)
            rgb528(0x100 + i, 0x55); /* colour 1 everywhere */
        rgb528(0x35, 0);
        rgb528(0x36, 0);
        rgb528(0x31, x0 & 0xff);
        rgb528(0x32, x0 >> 8);
        rgb528(0x33, y0 & 0xff);
        rgb528(0x34, y0 >> 8);
        size = sv->dac_hwcursor.cur_xsize;
    }
    run_frames(2);
    CHECK(sv->dac_hwcursor.ena && (size == 32 || size == 64), "DAC cursor on %d, size %d", sv->dac_hwcursor.ena, size);
    for (int y = 0; y < c->act_h; y++)
        for (int x = 0; x < c->act_w; x++) {
            const int in_c = (x >= x0) && (x < x0 + size) && (y >= y0) && (y < y0 + size);
            uint32_t  e    = want(8, y * 640 + x);
            const uint32_t p = pixel(x, y);

            if (in_c && (p != 0xff00ff) && (p != 0x3f003f) && !bad++)
                CHECK(0, "DAC cursor at %d,%d: %06x", x, y, p);
            else if (!in_c && (p != e) && !bad++)
                CHECK(0, "DAC cursor: picture at %d,%d: %06x not %06x", x, y, p, e);
        }
    checks++;
    /* The Bt485's pointer doesn't need the 928's CR55 bits 3 and 5 (S3's Windows driver in 16 colours). */
    if ((s3->ramdac_type == BT48X) && (s3->chip == S3_86C928)) {
        crtc(0x55, crtc_in(0x55) & ~0x28);
        run_frames(2);
        CHECK((pixel(x0, y0) == 0xff00ff) || (pixel(x0, y0) == 0x3f003f), "DAC cursor with CR55 bits 3 and 5 clear: %06x", pixel(x0, y0));
        crtc(0x55, crtc_in(0x55) | 0x20);
    }
    /* Off again. */
    if (s3->ramdac_type == BT48X)
        dac_rs(9, 0x20);
    else if (s3->ramdac_type == TVP3026)
        tvp(0x06, 0x00);
    else
        rgb528(0x30, 0x08);
    run_frames(2);
    picture(8, 1, 0, 640, 640, 64, "DAC cursor off");
    if (s3->chip == S3_86C928)
        crtc(0x55, crtc_in(0x55) & ~0x28);
}

/* ---- the rest of the CRTC ------------------------------------------------ */

static void
test_crtc(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    BOTH(enh_on(); set_dac(8); set_timing(40, 40, 0));
    run_frames(2);

    /* CR33 bit 5: blanking is the display enable's inverse, no border. */
    BOTH(attr(0x11, 0x2b); crtc(0x33, 0x20));
    run_frames(2);
    CHECK(c->ext.no_border && (c->hblank_start == c->hdispend), "CR33 bit 5: no border %d, blank at %d (display %d)", c->ext.no_border, c->hblank_start, c->hdispend);
    CHECK(c->act_x == 0 || bmp.line[c->act_y + 5][c->act_x - 1] == 0 || (bmp.line[c->act_y + 5][c->act_x - 1] & 0xffffff) == 0, "CR33 bit 5: a border left of the display");
    picture(8, 1, 0, 320, 320, 64, "CR33 bit 5");
    BOTH(crtc(0x33, 0x00));
    run_frames(2);
    CHECK(!c->ext.no_border, "CR33 bit 5 clear: still no border");
    BOTH(attr(0x11, 0x00));

    /* Blanking: CR02 = CR01 (the BIOSes' way) starts it a character after the display. */
    BOTH(crtc(0x02, 39));
    run_frames(1);
    CHECK(c->hblank_start == c->hdispend, "CR02 = CR01: blanking at %d (display to %d)", c->hblank_start, c->hdispend);
    BOTH(crtc(0x02, 41));

    /* CR42 bit 5: interlaced, the vertical counts a field's, CR13 a line of the picture. */
    BOTH(set_timing(40, 40, 1));
    run_frames(4);
    CHECK(c->ext.ilace && (c->act_h == 128), "CR42 bit 5: interlaced %d, %d lines", c->ext.ilace, c->act_h);
    if (c->ext.ilace)
        picture(8, 1, 0, 320, 320, 128, "interlaced");
    BOTH(set_timing(40, 40, 0));

    /* CR5D and CR5E (928, 80x and later): bit 8 of the horizontal counts, bit 10 of the vertical. */
    if (s3->chip >= S3_86C928) {
        /* A line of 265 characters, 245 shown: CR00 = 260 (bit 8 in CR5D bit 0). */
        /* (A board whose DAC takes 4 pixels a clock would need 1060 characters, past the core's
           512: not done there.) */
        if (!mux_board()) {
            BOTH(set_timing(245, 245, 0); crtc(0x03, 0x80 | (253 & 0x1f)); crtc(0x05, (crtc_in(0x05) & 0x7f) | ((253 & 0x20) << 2)));
            run_frames(1);
            CHECK(c->htotal == 265, "CR5D bit 0: total %d", c->htotal);
            /* (245 characters shown: 1960 dots; with the border the line passes the 2048-dot
               output, which takes border before picture: the old code loses 8 of the picture) */
            book_w = 245 * 8;
            compare_old("CR5D bit 0");
            book_w = 0;
            picture(8, 1, 0, 245 * 8, 640, 64, "CR5D bit 0");
            BOTH(set_timing(40, 40, 0));
        }
        BOTH(crtc(0x5d, 0x00); crtc(0x5e, 0x01));
        run_frames(1);
        CHECK(c->vtotal == (318 + 2 + 1024 - 256 + 256), "CR5E bit 0: %d lines", c->vtotal);
        compare_old("CR5E bit 0");
        BOTH(crtc(0x5e, 0x00));
        BOTH(crtc(0x5e, 0x02));
        run_frames(1);
        CHECK(c->vdispend == 64 + 1024, "CR5E bit 1: display to %d", c->vdispend);
        BOTH(crtc(0x5e, 0x04));
        run_frames(1);
        CHECK(c->vblank_start >= 1024, "CR5E bit 2: blanking from %d", c->vblank_start);
        BOTH(crtc(0x5e, 0x10));
        run_frames(1);
        CHECK(c->vsync_start >= 1024, "CR5E bit 4: sync from %d", c->vsync_start);
        BOTH(crtc(0x5e, 0x00));
        /* (the 964 and 968 show what BLANK leaves open: CR33 bit 5 ties it to the display) */
        BOTH(set_timing(150, 150, 0); crtc(0x33, 0x20); crtc(0x01, 0x10); crtc(0x5d, crtc_in(0x5d) | 0x02));
        run_frames(1);
        CHECK(c->hdispend == 0x111 * c->ext.hmul, "CR5D bit 1: display to %d (x%d)", c->hdispend, c->ext.hmul);
        BOTH(crtc(0x33, 0x00); crtc(0x5d, crtc_in(0x5d) & ~0x02); crtc(0x02, 0x10); crtc(0x5d, crtc_in(0x5d) | 0x04));
        run_frames(1);
        CHECK((c->hblank_start >= 0x110 * c->ext.hmul) && (c->hblank_start <= 0x111 * c->ext.hmul), "CR5D bit 2: blanking from %d (x%d)", c->hblank_start, c->ext.hmul);
        BOTH(crtc(0x5d, crtc_in(0x5d) & ~0x04); crtc(0x04, 0x20); crtc(0x5d, crtc_in(0x5d) | 0x10));
        run_frames(1);
        CHECK((c->hsync_start >= 0x120 * c->ext.hmul) && (c->hsync_start <= 0x121 * c->ext.hmul), "CR5D bit 4: sync from %d (x%d)", c->hsync_start, c->ext.hmul);
        BOTH(set_timing(40, 40, 0));
    }

    /* CR43 bit 7 (928, 80x and later): the horizontal counts doubled, 16 dots a character. */
    if (s3->chip >= S3_86C928) {
        BOTH(set_timing(20, 40, 0); crtc(0x43, crtc_in(0x43) | 0x80));
        run_frames(2);
        CHECK((c->act_w == 320) || mux_board(), "CR43 bit 7: %d wide", c->act_w);
        /* The books: every horizontal count is doubled, the line too (the old code doubles
           the display's width only). */
        if (!((s3->ramdac_type == BT48X) || (s3->ramdac_type == IBM_RGB) || (s3->ramdac_type == TVP3026) || (s3->chip == S3_VISION964) || (s3->chip == S3_VISION968)))
            book_dots = 40 * 16;
        if (!mux_board())
            book_w = 320;
        compare_old("CR43 bit 7");
        book_dots = 0;
        book_w    = 0;
        picture(8, 1, 0, 320, 320, 64, "CR43 bit 7");
        BOTH(crtc(0x43, crtc_in(0x43) & ~0x80); set_timing(40, 40, 0));
    }
}

/* The enhanced modes' own state on the new core (ext.gfx, ext.chain4's banks, SR01 bit 3,
   packed 4 bpp, CR5D bit 3). Old-code twin untouched: everything is put back at the end. */
static void
test_ext(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    uint8_t    gr6;

    BOTH(enh_on(); set_dac(8); set_timing(40, 40, 0));
    run_frames(2);
    out(0x3ce, 0x06);
    gr6 = in(0x3cf);

    /* ext.gfx: CR3A bit 4 shows the pixels whatever GR06 bit 0 says (Windows' VDD leaves 04h). */
    gdc(0x06, gr6 & ~0x01);
    run_frames(2);
    CHECK(c->ext.gfx == 1, "GR06 bit 0 clear in the enhanced mode: ext.gfx %d", c->ext.gfx);
    picture(8, 1, 0, 320, 320, 64, "enhanced with GR06 bit 0 clear");
    gdc(0x06, gr6);

    /* SR01 bit 3 (half dot clock) is not the enhanced 256-colour path. */
    seq(0x01, seq_in(0x01) | 0x08);
    run_frames(1);
    CHECK(!c->ext.gfx && !c->ext.hicolor, "SR01 bit 3: still enhanced (gfx %d)", c->ext.gfx);
    seq(0x01, seq_in(0x01) & ~0x08);
    run_frames(1);
    CHECK(c->ext.gfx == 1, "SR01 bit 3 clear: not enhanced again (gfx %d)", c->ext.gfx);

    /* The Trio's and Vision's BIOS modes end the vertical blanking with CR16 = 0, which blanks
       line 0 by the books' "line minus 1": the core keeps every display line (spare_disp). */
    crtc(0x16, 0x00);
    run_frames(2);
    CHECK(c->ext.spare_disp && (c->act_h == 64), "CR16 = 0: spare_disp %d, %d lines", c->ext.spare_disp, c->act_h);
    picture(8, 1, 0, 320, 320, 64, "CR16 = 0");
    crtc(0x16, 60);
    run_frames(1);

    /* The 928 and 80x take the CPU's bytes in chain 4 in the enhanced modes whatever SR04 says:
       the window's bank is 64 KB, also when the bank was set before the mode (the end of the
       core's timing sets it again). */
    if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I) && ((s3->vram_mask + 1) > 0x10000)) {
        const uint8_t sr4 = seq_in(0x04);
        const uint8_t a   = crtc_in(0x3a);

        crtc(0x3a, a & ~0x10);
        aout_w(0x4ae8, 0x0000); /* else it is packed 4 bpp, in chain 4 too */
        seq(0x04, sr4 & ~0x08);
        crtc(0x35, 1);
        run_frames(1);
        CHECK(sv->write_bank == (1 << 14), "SR04 bit 3 clear, not enhanced: bank %x", sv->write_bank);
        aout_w(0x4ae8, 0x0001);
        crtc(0x3a, a);
        run_frames(1);
        CHECK(c->ext.chain4 && (sv->write_bank == (1 << 16)), "SR04 bit 3 clear, enhanced: chain4 %d, bank %x", c->ext.chain4, sv->write_bank);
        crtc(0x35, 2);
        CHECK(sv->write_bank == (2 << 16) && sv->read_bank == (2 << 16), "SR04 bit 3 clear, enhanced, CR35 = 2: bank %x/%x", sv->write_bank, sv->read_bank);
        wr(0xa0000 + 0x2345, 0x5a, 1);
        CHECK(sv->vram[0x20000 + 0x2345] == 0x5a, "SR04 bit 3 clear, enhanced: the write went elsewhere");
        crtc(0x35, 0);
        seq(0x04, sr4);
        run_frames(1);
    }

    /* Packed 4 bpp (911-80x, the engine's 16-colour modes: CR31 bit 3 and 4AE8h bit 0 without
       CR3A bit 4): two pixels a byte, the first in bits 4-7. */
    if (s3->chip <= S3_86C805I) {
        const uint8_t a = crtc_in(0x3a);

        crtc(0x3a, a & ~0x10);
        run_frames(1);
        if (s3_accel_packed4(s3)) {
            static uint32_t ref[8][320];
            int             bad = 0;

            CHECK((c->ext.pix4p == 2) && (c->ext.gfx == 1), "packed 4 bpp: pix4p %d, gfx %d", c->ext.pix4p, c->ext.gfx);
            run_frames(1);
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 320; x++)
                    ref[y][x] = pixel(x, y);
            /* The pixels themselves: the first of a byte in bits 4-7, to DAC entries 0-15. */
            CHECK((ref[0][0] == pal(sv->vram[0] >> 4)) && (ref[0][1] == pal(sv->vram[0] & 0x0f)),
                  "packed 4 bpp: %06x %06x for byte %02x", ref[0][0], ref[0][1], sv->vram[0]);
            gdc(0x06, gr6 & ~0x01);
            run_frames(1);
            CHECK(c->ext.gfx == 1, "packed 4 bpp, GR06 bit 0 clear: gfx %d", c->ext.gfx);
            /* ... and still graphics, not characters. */
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 320; x++)
                    bad += (pixel(x, y) != ref[y][x]);
            CHECK(!bad, "packed 4 bpp, GR06 bit 0 clear: %d pixels changed", bad);
            gdc(0x06, gr6);
        } else
            CHECK(0, "packed 4 bpp not on (color_16bit %d)", s3->color_16bit);
        crtc(0x3a, a);
        run_frames(1);
    }

    /* CR5D bit 3: the Trios' blanking end bit 6; the 864/868/964/968's EHB+64 (blanking held 64
       DCLKs, 8 character clocks, past its end's match, 4 with CR43 bit 7); nothing before. A line of 80
       characters, 40 shown, blanking from 41 to 50: 30 characters of border before the next
       line's display. */
    if (s3->chip >= S3_86C928) {
        const int ehb   = (s3->chip >= S3_TRIO32) ? 0 : ((s3->chip >= S3_VISION964) ? (8 * c->ext.hmul) : 0); /* as shown */
        int       h0, n0;

        crtc(0x11, 0);
        crtc(0x00, (80 - 5) & 0xff);
        crtc(0x03, 0x80 | (50 & 0x1f));
        crtc(0x05, (crtc_in(0x05) & 0x7f) | ((50 & 0x20) << 2));
        crtc(0x5d, crtc_in(0x5d) & ~0x09);
        crtc(0x11, 4);
        run_frames(1);
        h0 = c->vis_hstart;
        n0 = c->vis_hchars;
        CHECK(c->ext.hblank_more == 0, "CR5D bit 3 clear: hblank_more %d", c->ext.hblank_more);
        crtc(0x5d, crtc_in(0x5d) | 0x08);
        run_frames(1);
        if (s3->chip >= S3_TRIO32) {
            CHECK((c->hblank_end == ((50 | 0x40) * c->ext.hmul)) || (((c->hblank_end & c->hblank_end_mask) / c->ext.hmul) == (50 | 0x40)),
                  "Trio CR5D bit 3: blanking end %d mask %x", c->hblank_end, c->hblank_end_mask);
            CHECK(c->vis_hchars < n0, "Trio CR5D bit 3: %d visible characters, %d without", c->vis_hchars, n0);
            CHECK(c->ext.hblank_more == 0, "Trio CR5D bit 3: hblank_more %d", c->ext.hblank_more);
        } else {
            CHECK(c->ext.hblank_more == ehb, "CR5D bit 3: hblank_more %d not %d", c->ext.hblank_more, ehb);
            CHECK((c->vis_hchars == n0 - ehb) && (c->vis_hstart == ((h0 + ehb) % c->htotal)),
                  "CR5D bit 3: visible from %d, %d characters (%d, %d without)", c->vis_hstart, c->vis_hchars, h0, n0);
            if (ehb && !mux_board()) {
                crtc(0x43, crtc_in(0x43) | 0x80);
                run_frames(1);
                CHECK(c->ext.hblank_more == 8, "CR5D bit 3 with CR43 bit 7: hblank_more %d", c->ext.hblank_more);
                crtc(0x33, 0x20); /* the border select has no part in it */
                run_frames(1);
                CHECK(c->ext.hblank_more == 8, "CR5D bit 3 with CR43 bit 7 and CR33 bit 5: hblank_more %d", c->ext.hblank_more);
                crtc(0x33, 0x00);
                crtc(0x43, crtc_in(0x43) & ~0x80);
            }
        }
        crtc(0x5d, crtc_in(0x5d) & ~0x08);
    }
    set_timing(40, 40, 0);
    run_frames(2);

    /* The 968 with the RGB528 or TVP3026 at 800x600x256 (the BIOS's 52 characters, CR67 = 14h,
       CR5D = 08h): the old code's table cuts 832 dots to 800, and so does the core (fmt.cut). */
    if ((s3->chip == S3_VISION968) && ((s3->ramdac_type == IBM_RGB) || (s3->ramdac_type == TVP3026))) {
        const uint8_t cr67 = crtc_in(0x67);
        const uint8_t misc = in(0x3cc);

        /* The DAC at two pixels a clock (RGB528: Misc 2 bit 0, Misc 1 = 3, Misc Clock 02h;
           TVP3026: Multiplex Control 4Bh and MCLK/Loop Clock bit 0), the VCLK on selection 2. */
        if (s3->ramdac_type == IBM_RGB)
            BOTH(set_dac(8); rgb528(0x70, 0x03); rgb528(0x02, 0x02); rgb528(0x71, 0x01));
        else
            BOTH(set_dac(8); tvp(0x19, 0x4b); tvp(0x39, 0x01));
        BOTH(out(0x3c2, (in(0x3cc) & ~0x0c) | 0x08); set_timing(52, 104, 0); crtc(0x02, 51); crtc(0x67, 0x14); crtc(0x5d, 0x08));
        run_frames(2);
        CHECK(c->act_w == 800, "968 800x600: %d wide (cut %d)", c->act_w, s3->fmt.cut);
        CHECK(s3->fmt.cut == 2, "968 800x600: cut %d characters", s3->fmt.cut);
        /* CR02 = CR01: the blanking a character after the uncut display (bumped before the cut). */
        CHECK(c->hblank_start == c->hdispend + s3->fmt.cut * c->ext.hmul,
              "968 800x600: blanking from %d, display to %d", c->hblank_start, c->hdispend);
        compare_old("968 800x600");
        picture(8, 1, 0, 832, 800, 64, "968 800x600");
        if (s3->ramdac_type == IBM_RGB)
            BOTH(rgb528(0x71, 0x00); rgb528(0x02, 0x00); set_dac(8));
        else
            BOTH(tvp(0x39, 0x00); set_dac(8));
        BOTH(out(0x3c2, misc); crtc(0x67, cr67); crtc(0x5d, 0x00); set_timing(40, 40, 0));
        run_frames(2);
        CHECK(s3->fmt.cut == 0, "968: cut %d left after 800x600", s3->fmt.cut);
    }
}

/* CR43 bit 7 with CR33 bit 5, packed 4 bpp and SR04, the Bt485's own 4 bpp and CR32 bit 6. */
static void
test_vga_port(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;

    BOTH(enh_on(); set_dac(8));
    /* The ELSA Winner 928's 800x600x16 (BIOS 102h) and S3FLAT's 1024x768x16: CR43 bit 7 doubles the
       horizontal counts with CR33 bit 5 set too, which only takes the border away. */
    if (s3->chip >= S3_86C928) {
        const uint8_t a = crtc_in(0x3a);

        double        line;

        BOTH(set_timing(20, 40, 0); crtc(0x33, 0x20); crtc(0x3a, a & ~0x10));
        if (s3->ramdac_type == BT48X)
            BOTH(dac_rs(9, 0x12); dac_rs(8, 0x00)); /* the VGA port */
        run_frames(1);
        line = (double) (twin->svga.dispontime + twin->svga.dispofftime);
        BOTH(crtc(0x43, crtc_in(0x43) | 0x80));
        run_frames(2);
        if (s3->chip < S3_TRIO64V)
            CHECK(fabs((double) (twin->svga.dispontime + twin->svga.dispofftime) / line - 2.0) < 0.01, "CR43 bit 7 with CR33 bit 5: the old code's line takes %.2f times as long, not 2",
                  (double) (twin->svga.dispontime + twin->svga.dispofftime) / line);
        CHECK(c->act_w == 320, "CR43 bit 7 with CR33 bit 5: %d wide", c->act_w);
        if (s3->chip < S3_TRIO64V)
            CHECK(twin->svga.hdisp == 320, "CR43 bit 7 with CR33 bit 5: the old code %d wide", twin->svga.hdisp);
        if (s3->ramdac_type == BT48X) {
            /* S3FLAT's 640x480x256 on the ELSA 928: the table halves for itself, with AR10 bit 6 set too. */
            BOTH(crtc(0x3a, a | 0x10); set_dac(8); attr(0x10, 0x41));
            run_frames(2);
            CHECK(twin->svga.hdisp == c->act_w, "CR43 bit 7 with CR33 bit 5, enhanced: %d wide, the old code %d", c->act_w, twin->svga.hdisp);
            BOTH(attr(0x10, 0x01));
        }
        CHECK(c->ext.no_border, "CR33 bit 5: a border");
        BOTH(crtc(0x43, crtc_in(0x43) & ~0x80); crtc(0x33, 0x00); crtc(0x3a, a); set_dac(8); set_timing(40, 40, 0));
        run_frames(1);
    }

    /* Packed 4 bpp takes the CPU's bytes in chain 4 with SR04 bit 3 clear, on both cores. */
    if ((s3->chip >= S3_86C928) && (s3->chip <= S3_86C805I)) {
        const uint8_t a = crtc_in(0x3a);

        BOTH(crtc(0x3a, a & ~0x10); seq(0x04, 0x06); crtc(0x35, 1));
        for (int k = 0; k < 2; k++) {
            use(k ? main3 : twin);
            svga_recalctimings(sv);
            crtc(0x35, 1);
            wr(0xa0000 + 0x2345, 0x5a, 1);
            CHECK(sv->vram[0x12345] == 0x5a, "packed 4 bpp, SR04 bit 3 clear (%s): %02x at 12345h", k ? "new core" : "old code", sv->vram[0x12345]);
            sv->vram[0x12345] ^= 0xff;
            CHECK(rd(0xa0000 + 0x2345, 1) == 0xa5, "packed 4 bpp, SR04 bit 3 clear (%s): reads %02x", k ? "new core" : "old code", rd(0xa0000 + 0x2345, 1));
        }
        BOTH(crtc(0x35, 0); seq(0x04, 0x0e); crtc(0x3a, a));
        run_frames(1);
    }

    /* The Bt485's pixel port at 4 bits a pixel, 8:1: 64 pixels a character; CR1 bit 7 swaps the two of
       a byte. The pixel clock is the clock chip's. */
    if (s3->ramdac_type == BT48X) {
        set_dac(8);
        set_timing(10, 40, 0);
        for (int swap = 0; swap < 2; swap++) {
            int bad = 0;

            dac_rs(8, swap ? 0xe0 : 0x60);
            run_frames(2);
            CHECK(c->act_w == 640, "Bt485 4 bpp: %d wide", c->act_w);
            CHECK(fabs(c->dot_clock - 25175000.0) < 1.0, "Bt485 4 bpp: %.0f Hz, not the clock chip's 25175000", c->dot_clock);
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 640; x++) {
                    const uint8_t  b = sv->vram[y * 320 + (x >> 1)];
                    const uint32_t e = pal(((x ^ swap) & 1) ? (b & 0x0f) : (b >> 4));

                    if ((pixel(x, y) != e) && !bad++)
                        CHECK(0, "Bt485 4 bpp, swap %d, at %d,%d: %06x not %06x", swap, x, y, pixel(x, y), e);
                }
            checks++;
        }
        set_dac(8);
        set_timing(40, 40, 0);
        run_frames(1);
    }

    /* CR32 bit 6 in the VGA's modes: the picture stays in the 256 KB it starts in, in doubleword, byte
       and word mode; clear, it goes on past them. */
    if (sv->vram_max >= (512 << 10)) {
        const uint8_t a = crtc_in(0x3a);
        const uint8_t r = crtc_in(0x31);

        crtc(0x3a, a & ~0x10);
        crtc(0x31, r & ~0x38);
        attr(0x10, 0x41);
        for (int page = 0; page < 2; page++) {
            for (int m = 0; m < 3; m++) {
                for (int on = 0; on < 2; on++) {
                    uint32_t e;

                    crtc(0x31, (r & ~0x38) | (page << 4));
                    crtc(0x14, (m == 0) ? 0x40 : 0x00);
                    crtc(0x17, (m == 2) ? 0xa3 : 0xe3);
                    crtc(0x32, on ? 0x40 : 0x00);
                    crtc(0x0c, (m == 2) ? 0x7f : 0xff);
                    crtc(0x0d, 0xf0);
                    /* The 16th character is the first past the end of the 64 K addresses (word mode
                       counts them in twos, and has the counter's bit 15 in bit 0). */
                    e = (((uint32_t) page << ((m == 2) ? 17 : 16)) + (on ? 0 : 0x10000) + (m == 2)) & ((sv->vram_max >> 2) - 1);
                    memset(sv->vram, 0, sv->vram_max);
                    memset(&sv->vram[e << 2], 0x3f, 4);
                    vgacore_invalidate(sv);
                    run_frames(2);
                    CHECK((pixel(16 * 8, 0) == pal(0x3f)) && (pixel(15 * 8, 0) == pal(0)) && (pixel(18 * 8, 0) == pal(0)),
                          "CR32 bit 6 = %d, page %d, mode %d: %06x %06x %06x", on, page, m, pixel(15 * 8, 0), pixel(16 * 8, 0), pixel(18 * 8, 0));
                }
            }
        }
        /* Not in the enhanced memory map, nor in the enhanced modes. */
        crtc(0x32, 0x40);
        crtc(0x31, r | 0x08);
        run_frames(1);
        CHECK(!c->ext.ma_wrap, "CR32 bit 6 with CR31 bit 3: wraps");
        crtc(0x31, r & ~0x38);
        crtc(0x3a, a);
        run_frames(1);
        CHECK(!c->ext.ma_wrap, "CR32 bit 6 with CR3A bit 4: wraps");
        fill_vram();
        enh_on();
        crtc(0x31, r);
        set_timing(40, 40, 0);
        run_frames(1);
    }
}

/* The vertical retrace interrupt on the PCI boards: CR32 bit 4 with CR11 bits 4-5. */
static void
test_irq(void)
{
    enh_on();
    set_timing(40, 40, 0);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x20);
    crtc(0x32, 0x10);
    CHECK(!s3->irq_state, "INTA held clear and disabled: %d", s3->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x10);
    run_frames(2);
    CHECK(s3->irq_state == (s3->pci ? 1 : 0), "retrace: INTA %d", s3->irq_state);
    CHECK(s3->core_vint == (s3->pci ? 1 : 0), "retrace: core_vint %d", s3->core_vint);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x00);
    CHECK(!s3->irq_state, "CR11 bit 4 clear left INTA %d", s3->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x10);
    crtc(0x32, 0x00);
    run_frames(2);
    CHECK(!s3->irq_state, "CR32 bit 4 clear: INTA %d", s3->irq_state);
    crtc(0x32, 0x10);
    run_frames(1);
    CHECK(s3->irq_state == (s3->pci ? 1 : 0), "CR32 bit 4 set again: INTA %d", s3->irq_state);
    crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x20);
    crtc(0x32, 0x00);

    /* The enhanced mode's way: 42E8h bits 8-11 enable, a 1 in bits 0-3 clears (Vision864 book p. 18-2). MM8504 is
       the same register: what one way enables, the other shows and disables. */
    if (s3->pci) {
        aout_w(0x42e8, 0x000f);
        run_frames(2);
        CHECK(!s3->irq_state, "42E8h, all disabled: INTA %d", s3->irq_state);
        aout_w(0x42e8, 0x010f);
        CHECK(!s3->irq_state, "42E8h, VSY enabled and cleared: INTA %d", s3->irq_state);
        run_frames(2);
        CHECK(s3->irq_state, "42E8h bit 8: no INTA at the retrace");
        aout_w(0x42e8, 0x0101);
        CHECK(!s3->irq_state, "42E8h bit 0 left INTA %d", s3->irq_state);
        run_frames(2);
        aout_w(0x42e8, 0x0000);
        CHECK(!s3->irq_state, "42E8h bit 8 clear left INTA %d", s3->irq_state);
        if (s3->chip >= S3_VISION964) {
            const uint8_t cr53 = crtc_in(0x53);

            crtc(0x53, cr53 | 0x08);
            s3_accel_write_l(0x8504, 0x010f, s3);
            CHECK(s3_accel_in(0x42e9, s3) == 0x01, "MM8504 enables, 42E9h reads %02x", s3_accel_in(0x42e9, s3));
            aout_w(0x42e8, 0x000f);
            CHECK(s3_accel_read(0x8505, s3) == 0x00, "42E8h disables, MM8505 reads %02x", s3_accel_read(0x8505, s3));
            run_frames(2);
            CHECK(!s3->irq_state, "MM8504 enabled, 42E8h disabled: INTA %d", s3->irq_state);
            crtc(0x53, cr53);
        }
        aout_w(0x42e8, 0x000f);
    }
}

/* The 911 to 805i's interrupt with the board's jumper closed: IRQ 9, from the retrace interrupt
   (CR11, CR32 bit 4) and the drawing engine's (42E8h). */
static void
test_isa_irq(void)
{
    s3_t *was = s3;

    if (s3->pci || (s3->chip == S3_86C928))
        return;
    CHECK(!pic_lines, "jumper open: lines %04x", pic_lines);
    config_irq = 9;
    use(make_card(card, legacy));
    config_irq = 0;
    if (!legacy) {
        enh_on();
        set_timing(40, 40, 0);
        crtc(0x32, 0x10);
        crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x10);
        run_frames(2);
        CHECK(pic_lines == (1 << 9), "retrace: lines %04x", pic_lines);
        crtc(0x11, sv->crtc[0x11] & 0x0f);
        CHECK(!pic_lines, "CR11 bit 4 clear left lines %04x", pic_lines);
        crtc(0x32, 0x00);
        crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x10);
        run_frames(2);
        CHECK(!pic_lines, "CR32 bit 4 clear: lines %04x", pic_lines);
        crtc(0x11, (sv->crtc[0x11] & 0x0f) | 0x20);
    }
    s3_accel_out(0x42e8, 0x0f, s3);
    s3_accel_out(0x42e9, 0x01, s3);
    CHECK(!pic_lines, "42E8h cleared: lines %04x", pic_lines);
    s3_vblank_start(sv);
    CHECK(pic_lines == (1 << 9), "42E8h vertical sync: lines %04x", pic_lines);
    s3_accel_out(0x42e8, 0x01, s3);
    CHECK(!pic_lines, "42E8h vertical sync cleared: lines %04x", pic_lines);
    s3_accel_out(0x42e9, 0x00, s3);
    use(was);
}

/* The window at A0000h with Misc Output bit 1 clear: open with the enhanced mapping (CR31 bit 3),
   as the old code has it always. */
static void
test_ram_enable(void)
{
    enh_on();
    set_timing(40, 40, 0);
    crtc(0x31, sv->crtc[0x31] | 0x08);
    out(0x3c2, 0x23);
    wr(0xa0100, 0x1234, 2);
    out(0x3c2, 0x21);
    wr(0xa0100, 0x5aa5, 2);
    CHECK(rd(0xa0100, 2) == 0x5aa5, "CR31 bit 3, RAM enable clear: reads %04x", rd(0xa0100, 2));
    crtc(0x31, sv->crtc[0x31] & ~0x08);
    if (!legacy)
        CHECK(rd(0xa0100, 2) == 0xffff, "VGA mapping, RAM enable clear: reads %04x", rd(0xa0100, 2));
    out(0x3c2, 0x23);
    crtc(0x31, sv->crtc[0x31] | 0x08);
}

/* 3C7h reads the chip's DAC status, not the RAMDAC's address; with RS2 set (CR55 bit 0) the RAMDAC answers. */
static void
test_dac_state(void)
{
    if ((s3->ramdac_type != BT48X) && (s3->ramdac_type != TVP3026) && (s3->ramdac_type != IBM_RGB))
        return;
    for (int idx = 0; idx < 256; idx += 85) { /* even and odd */
        BOTH(out(0x3c8, idx));
        CHECK(in(0x3c7) == 0, "3C7h is %02x after the write index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == idx, "3C8h is %02x after the write index %02x", in(0x3c8), idx);
        BOTH(out(0x3c7, idx));
        CHECK(in(0x3c7) == 3, "3C7h is %02x after the read index %02x", in(0x3c7), idx);
        CHECK(in(0x3c8) == ((idx + 1) & 0xff), "3C8h is %02x after the read index %02x", in(0x3c8), idx);
        if (s3->ramdac_type != IBM_RGB) {
            crtc(0x55, sv->crtc[0x55] | 0x01);
            CHECK(in(0x3c7) == ((idx + 1) & 0xff), "RS 0111 is %02x after the read index %02x", in(0x3c7), idx);
            crtc(0x55, sv->crtc[0x55] & ~0x01);
        }
    }
    if (s3->ramdac_type == IBM_RGB) { /* RS 111: the index control */
        dac_rs(7, 0x01);
        crtc(0x55, sv->crtc[0x55] | 0x01);
        CHECK(in(0x3c7) == 0x01, "the RGB528's index control reads %02x", in(0x3c7));
        crtc(0x55, sv->crtc[0x55] & ~0x01);
        dac_rs(7, 0x00);
    }
}

/* The V7 Mirages' EEPROM: CR5C bits 7, 6 and 4 are clock, select and data in; 3C8h bit 0 is data
   out, with CR55 bit 2 and CR40 bit 1 on the ISA card and CR5C bit 5 on the VL one (the board
   BIOSes' own use). */
static void
test_mirage_eeprom(void)
{
    if ((s3->card_type != S3_SPEA_MIRAGE_86C801) && (s3->card_type != S3_PHOENIX_86C805))
        return;
    if (s3->card_type == S3_PHOENIX_86C805) {
        s3->card_type = S3_SPEA_MIRAGE_86C805;
        out(0x3c7, 0x20);
        crtc(0x5c, 0x70);
        CHECK(eeprom_pins == 5, "VL select: pins %d", eeprom_pins);
        for (eeprom_do = 1; eeprom_do >= 0; eeprom_do--)
            CHECK((in(0x3c8) & 1) == eeprom_do, "VL 3C8h reads %02x, data out %d", in(0x3c8), eeprom_do);
        eeprom_do = 0;
        crtc(0x5c, 0x00);
        out(0x3c8, 0x05);
        CHECK((in(0x3c8) & 0xfe) == 0x04, "VL: the DAC's 3C8h reads %02x", in(0x3c8));
        s3->card_type = S3_PHOENIX_86C805;
        return;
    }
    crtc(0x5c, 0x40);
    CHECK(eeprom_pins == 4, "select: pins %d", eeprom_pins);
    crtc(0x5c, 0x80);
    CHECK(eeprom_pins == 2, "clock: pins %d", eeprom_pins);
    crtc(0x5c, 0x10);
    CHECK(eeprom_pins == 1, "data in: pins %d", eeprom_pins);
    crtc(0x5c, 0x00);
    out(0x3c7, 0x20);
    crtc(0x55, sv->crtc[0x55] | 0x04);
    crtc(0x40, sv->crtc[0x40] | 0x02);
    for (eeprom_do = 1; eeprom_do >= 0; eeprom_do--)
        CHECK((in(0x3c8) & 1) == eeprom_do, "3C8h reads %02x, data out %d", in(0x3c8), eeprom_do);
    eeprom_do = 0;
    crtc(0x55, sv->crtc[0x55] & ~0x04);
    crtc(0x40, sv->crtc[0x40] & ~0x02);
    out(0x3c8, 0x05);
    CHECK((in(0x3c8) & 0xfe) == 0x04, "the DAC's 3C8h reads %02x", in(0x3c8));
}

/* The MU9C1880's key (data sheet): four reads of the mask in a row, the fourth giving the ID (8Eh);
   the command register from then on, until a write or another register. */
static void
test_mu9c1880(void)
{
    void         *dac  = mu9c1880_ramdac_device.init(&mu9c1880_ramdac_device);
    const uint8_t mask = sv->dac_mask;
    uint8_t       v[6];

    mu9c1880_ramdac_out(0x3c6, 0, 0xff, dac, sv);
    for (int i = 0; i < 4; i++)
        v[i] = mu9c1880_ramdac_in(0x3c6, 0, dac, sv);
    CHECK((v[0] == 0xff) && (v[2] == 0xff) && (v[3] == 0x8e), "MU9C1880 key reads %02x %02x %02x %02x", v[0], v[1], v[2], v[3]);
    mu9c1880_ramdac_out(0x3c6, 0, 0x20, dac, sv);
    CHECK(sv->dac_mask == 0xff, "MU9C1880: the command written to the mask: %02x", sv->dac_mask);
    CHECK(mu9c1880_ramdac_in(0x3c6, 0, dac, sv) == 0xff, "MU9C1880: the key outlives a write");
    mu9c1880_ramdac_in(0x3c8, 0, dac, sv);
    for (int i = 0; i < 6; i++)
        v[i] = mu9c1880_ramdac_in(0x3c6, 0, dac, sv);
    CHECK((v[4] == 0x20) && (v[5] == 0x20), "MU9C1880 command reads %02x %02x", v[4], v[5]);
    mu9c1880_ramdac_in(0x3c8, 0, dac, sv);
    mu9c1880_ramdac_out(0x3c6, 0, mask, dac, sv);
    CHECK(sv->dac_mask == mask, "MU9C1880: the mask after another register: %02x", sv->dac_mask);
    mu9c1880_ramdac_device.close(dac);
    svga_recalctimings(sv);
}

/* ---- the Trio64V+/V2's streams processor ------------------------------- */

static void
streams_w(uint32_t reg, uint32_t v)
{
    s3_accel_write_l(0xa0000 | reg, v, s3);
}

#define TOL 1.01
/* The YUV formats' colours, worked out in floating point from BT.601: studio (Y 16-235, Cb and Cr around 128) or full
   range (Y 0-255, U and V signed). */
static const uint8_t yuv_in[][3] = {
    { 16, 128, 128 }, { 235, 128, 128 }, { 0, 128, 128 }, { 255, 128, 128 }, /* black, white, and past both */
    { 81, 90, 240 }, { 145, 54, 34 }, { 41, 240, 110 },                      /* red, green, blue */
    { 100, 128, 168 }, { 100, 168, 128 }, { 180, 100, 90 },
};

/* (primary x kp + secondary x ks) / 8 for each colour, held to 255. */
static uint32_t
compose(uint32_t p, uint32_t s, int kp, int ks)
{
    uint32_t out = 0;

    for (int sh = 0; sh < 24; sh += 8) {
        int c = (((int) ((p >> sh) & 0xff) * kp) + ((int) ((s >> sh) & 0xff) * ks)) / 8;

        out |= (uint32_t) ((c > 255) ? 255 : c) << sh;
    }
    return out;
}

static int
yuv_near(uint32_t got, int y, int u, int v, int studio)
{
    const double l  = studio ? ((y - 16) * 1.16438) : y;
    const double cb = studio ? (u - 128) : (int8_t) u;
    const double cr = studio ? (v - 128) : (int8_t) v;
    const double e[3] = { l + cr * (studio ? 1.59603 : 1.402),
                          l - cb * (studio ? 0.39176 : 0.34414) - cr * (studio ? 0.81297 : 0.71414),
                          l + cb * (studio ? 2.01723 : 1.772) };

    for (int i = 0; i < 3; i++) {
        const double w = (e[i] < 0.0) ? 0.0 : ((e[i] > 255.0) ? 255.0 : e[i]);
        const double d = (double) ((got >> (16 - i * 8)) & 0xff) - w;

        if ((d > TOL) || (d < -TOL))
            return 0;
    }
    return 1;
}
#define YUV_COLOURS (sizeof(yuv_in) / sizeof(yuv_in[0]))

static void
test_streams(void)
{
    vgacore_t     *c  = (vgacore_t *) sv->vgacore;
    const uint32_t fb = 0x100000;
    const uint32_t ov = 0x300000;
    int            bad = 0;

    if (s3->chip < S3_TRIO64V)
        return;
    BOTH(enh_on(); set_dac(16); set_timing(80, 80, 0);
         crtc(0x67, 0x50 | 0x0c);                    /* full streams */
         streams_w(0x8180, 5u << 24);                /* RGB-16 */
         streams_w(0x81c0, fb); streams_w(0x81c8, 1024); streams_w(0x81cc, 0);
         streams_w(0x81f0, (1u << 16) | 1u);
         streams_w(0x81f4, ((320u - 1) << 16) | 64u);
         streams_w(0x81a0, 0);                       /* secondary over primary */
         streams_w(0x81f8, (0x7ffu << 16) | 0x7ffu); /* far away: no window */
         streams_w(0x81fc, 0));
    run_frames(2);
    compare_old("streams RGB-16");
    CHECK(c->ext.fb && (c->ext.fb_start == fb) && (c->ext.fb_step == 1024), "streams: fb %d at %x step %d", c->ext.fb, c->ext.fb_start, c->ext.fb_step);
    CHECK(c->act_w == 320, "streams: %d wide", c->act_w);
    picture(16, 2, fb, 1024, 320, 64, "primary stream RGB-16");

    /* XRGB-32 primary. */
    BOTH(streams_w(0x8180, 7u << 24));
    run_frames(2);
    skip_bpp = 1;
    compare_old("streams XRGB-32");
    skip_bpp = 0;
    picture(32, 4, fb, 1024, 256, 64, "primary stream XRGB-32");

    /* Stretched by 2 (MM8180 30-28: 1 repeats the pixels, 2 interpolates them; measured on a Trio64V+): the first stored
       line is shown once, the others twice. */
    for (int psfc = 1; psfc <= 2; psfc++) {
        int sbad = 0;

        BOTH(streams_w(0x8180, (7u << 24) | ((uint32_t) psfc << 28)));
        run_frames(2);
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 320; x++) {
                const uint32_t at = fb + (uint32_t) ((y + 1) >> 1) * 1024 + (uint32_t) (x >> 1) * 4;
                uint32_t       e  = *(uint32_t *) &sv->vram[at] & 0xffffff;

                if ((psfc == 2) && (x & 1))
                    e = compose(e, *(uint32_t *) &sv->vram[at + 4] & 0xffffff, 4, 4);
                if ((pixel(x, y) != e) && !sbad++)
                    CHECK(0, "primary stretch %d at %d,%d: %06x not %06x", psfc, x, y, pixel(x, y), e);
            }
        checks++;
    }

    /* The secondary stream: XRGB-32 at 1:1, 64 x 16 at 40, 8, keyed on the primary's colour. */
    streams_w(0x8180, 5u << 24);
    streams_w(0x8190, 7u << 24);          /* XRGB-32, accumulator 0 */
    streams_w(0x8198, (16u << 16) | 16u); /* K1 = K2: a source pixel each output pixel */
    streams_w(0x81e0, 1);
    streams_w(0x81e4, 1);
    streams_w(0x81e8, 0);
    streams_w(0x81d0, ov);
    streams_w(0x81d8, 256);
    streams_w(0x81f8, ((40u + 1) << 16) | (8u + 1));
    streams_w(0x81fc, ((64u - 1) << 16) | 16u);
    streams_w(0x8184, 0);
    streams_w(0x81a0, 0);
    run_frames(2);
    CHECK(sv->overlay.ena, "streams: the window is off");
    if (getenv("S3_DBG")) {
        for (int y = 7; y < 10; y++) {
            printf("  y%d:", y);
            for (int x = 38; x < 44; x++)
                printf(" %06x(p%06x o%06x)", pixel(x, y), want(16, fb + y * 1024 + x * 2), want(32, ov + (y - 8) * 256 + (x - 40) * 4));
            printf("\n");
        }
        printf("  overlay x %d y %d xsize %d ysize %d\n", sv->overlay.x, sv->overlay.y, sv->overlay.cur_xsize, sv->overlay.cur_ysize);
    }
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++) {
            uint32_t e = want(16, fb + y * 1024 + x * 2);

            if ((x >= 40) && (x < 104) && (y >= 8) && (y < 24))
                e = want(32, ov + (y - 8) * 256 + (x - 40) * 4);
            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "secondary stream at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;

    /* Colour key on the primary (MM81A0 mode 101, MM8184 bit 28): the window only where the
       primary's pixel has the key colour. */
    {
        const uint16_t key = 0xf81f;

        for (int y = 8; y < 24; y++)
            for (int x = 40; x < 104; x += 3) {
                sv->vram[fb + y * 1024 + x * 2]     = key & 0xff;
                sv->vram[fb + y * 1024 + x * 2 + 1] = key >> 8;
            }
        vgacore_invalidate(sv);
        streams_w(0x8184, (1u << 28) | (7u << 24) | 0xf800f8); /* F81Fh widened with zeros: the book doesn't say how the low bits are filled */
        streams_w(0x81a0, 5u << 24);
        run_frames(2);
        /* Where the primary is not the key, the primary shows, wherever the window is. */
        bad = 0;
        for (int y = 8; y < 24; y++)
            for (int x = 36; x < 108; x++) {
                const uint32_t p = want(16, fb + y * 1024 + x * 2);

                if ((p != (t16[key] & 0xffffff)) && (pixel(x, y) != p) && !bad++)
                    CHECK(0, "keyed secondary over a primary pixel without the key at %d,%d: %06x not %06x", x, y, pixel(x, y), p);
            }
        checks++;
        /* And where it is, the window's pixel (the book's position). */
        bad = 0;
        for (int y = 8; y < 24; y++)
            for (int x = 40; x < 104; x++) {
                const uint32_t p = want(16, fb + y * 1024 + x * 2);
                uint32_t       e = p;

                if (p == (t16[key] & 0xffffff))
                    e = want(32, ov + (y - 8) * 256 + (x - 40) * 4);
                if ((pixel(x, y) != e) && !bad++)
                    CHECK(0, "keyed secondary at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
            }
        checks++;
    }
    streams_w(0x8184, 0);
    streams_w(0x81a0, 0);
    /* The YUV formats (MM8190 SDIF 1, 2 and 4; the byte orders measured on real cards): a row of one colour each. */
    for (int f = 1; f <= 4; f++) {
        if (f == 3)
            continue;
        streams_w(0x8190, (uint32_t) f << 24);
        for (unsigned i = 0; i < YUV_COLOURS; i++)
            for (int x = 0; x < 64; x += 2) {
                uint8_t *p = &sv->vram[ov + i * 256 + x * 2];

                p[0] = p[2] = yuv_in[i][0];
                p[1]        = yuv_in[i][1];
                p[3]        = yuv_in[i][2];
            }
        vgacore_invalidate(sv);
        run_frames(2);
        for (unsigned i = 0; i < YUV_COLOURS; i++) {
            const uint32_t got = pixel(40 + 20, 8 + i);

            CHECK(yuv_near(got, yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], f == 1), "YUV window, format %d, Y %d U %d V %d: %06x",
                  f, yuv_in[i][0], yuv_in[i][1], yuv_in[i][2], got);
        }
    }
    /* The compose modes (MM81A0 26:24) and the key on the secondary stream, with an XRGB-32 window. */
    {
        const uint32_t pc = t16[0x8410] & 0xffffff; /* the primary: one colour under the window */
        const uint32_t sc = 0x40c020;

        for (int y = 8; y < 24; y++)
            for (int x = 40; x < 104; x++) {
                sv->vram[fb + y * 1024 + x * 2]     = 0x10;
                sv->vram[fb + y * 1024 + x * 2 + 1] = 0x84;
                *(uint32_t *) &sv->vram[ov + (y - 8) * 256 + (x - 40) * 4] = sc;
            }
        vgacore_invalidate(sv);
        streams_w(0x8190, 7u << 24);
        const struct {
            uint32_t blend, key, hi, e;
        } modes[] = {
            { 0, 0, 0, sc },
            { 1u << 24, 0, 0, pc },                                    /* primary on top */
            { (2u << 24) | (3u << 10), 0, 0, compose(pc, sc, 3, 5) },  /* dissolve: Ks is 8 - Kp */
            { 2u << 24, 0, 0, 0 },                                     /* Kp 0: weights 0 and 0 */
            { (3u << 24) | (2u << 10) | (7u << 2), 0, 0, compose(pc, sc, 2, 7) },
            { 4u << 24, 0, 0, pc },
            { 6u << 24, (1u << 28) | (7u << 24) | sc, 0, pc },         /* the secondary is the key: primary */
            { 6u << 24, (1u << 28) | (7u << 24) | (sc ^ 1), 0, sc },
            { 6u << 24, (1u << 28) | (6u << 24) | (sc ^ 1), 0, pc },   /* seven bits compared */
            { 7u << 24, 0, 0, pc }
        };
        for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
            streams_w(0x81a0, modes[i].blend);
            streams_w(0x8184, modes[i].key);
            run_frames(2);
            CHECK(pixel(60, 12) == modes[i].e, "compose %08x key %08x: %06x not %06x", modes[i].blend, modes[i].key, pixel(60, 12), modes[i].e);
        }
        /* Chroma key: the stored Y, U and V within MM8184-MM8194, inclusive. */
        for (int x = 0; x < 64; x += 2) {
            uint8_t *p = &sv->vram[ov + 4 * 256 + x * 2];

            p[0] = p[2] = 100;
            p[1]        = 30;
            p[3]        = 200;
        }
        vgacore_invalidate(sv);
        streams_w(0x8190, 2u << 24);
        streams_w(0x81a0, 6u << 24);
        streams_w(0x8184, (1u << 28) | (100u << 16) | (20u << 8) | 190u);
        streams_w(0x8194, (110u << 16) | (30u << 8) | 200u);
        run_frames(2);
        CHECK(pixel(60, 12) == pc, "chroma key in range: %06x not %06x", pixel(60, 12), pc);
        streams_w(0x8194, (110u << 16) | (29u << 8) | 200u);
        run_frames(2);
        CHECK(pixel(60, 12) != pc, "chroma key out of range still shows the primary");
        streams_w(0x8184, 0);
        streams_w(0x8194, 0);
        streams_w(0x81a0, 0);

        /* 32 source pixels on 64: K1 = W0 - 1, K2 = W0 - W1, the DDA from 2(W0 - 1) - (W1 - 1). Replicated, then
           bi-linear, whose second pixel of a run is half the next one. */
        for (int x = 0; x < 64; x++)
            *(uint32_t *) &sv->vram[ov + 4 * 256 + x * 4] = (uint32_t) (x * 8);
        vgacore_invalidate(sv);
        streams_w(0x8198, ((uint32_t) (-32 & 0x7ff) << 16) | 31u);
        for (int sfc = 0; sfc <= 2; sfc += 2) {
            streams_w(0x8190, (7u << 24) | ((uint32_t) sfc << 28) | 0xfffu);
            run_frames(2);
            for (int x = 0; x < 40; x++) {
                const uint32_t e = (uint32_t) ((x / 2) * 8 + ((sfc && (x & 1)) ? 4 : 0));

                CHECK(pixel(40 + x, 12) == e, "2x window, filter %d, pixel %d: %06x not %06x", sfc, x, pixel(40 + x, 12), e);
            }
        }
        streams_w(0x8198, (16u << 16) | 16u);
    }
    /* A window starting left of the primary's first pixel (MM81F8 x below MM81F0's) is not shown. */
    streams_w(0x81f8, (0u << 16) | (8u + 1));
    run_frames(1);
    CHECK(!sv->overlay.ena, "streams: a window left of the primary is on (x %d)", sv->overlay.x);
    streams_w(0x81f8, (0x7ffu << 16) | 0x7ffu);
    crtc(0x67, 0x00);
    set_dac(8);
}

/* The 868's and 968's video engine fed by the CPU, 4:2:2 (bytes Y0 Cb Y1 Cr) to RGB as measured on a real Vision968
   (s3_visionx68_video_engine_csc()): YCbCr is BT.601 with Cb and Cr held to 16-240, YUV is full range with signed
   U and V. */
static void
test_engine_yuv(void)
{
    for (unsigned i = 0; i < YUV_COLOURS; i++) {
        for (int yuv = 0; yuv < 2; yuv++) {
            const int      y   = yuv_in[i][0];
            const int      cb  = yuv_in[i][1];
            const int      cr  = yuv_in[i][2];
            const int      c[3] = { y, cb, cr };
            int            h[3];

            s3_visionx68_video_engine_csc(yuv, c, h);

            const uint32_t got = (h[0] << 16) | (h[1] << 8) | h[2];

            if (yuv) {
                const double u = (int8_t) cb;
                const double v = (int8_t) cr;
                const double e[3] = { y + (1.402 * v), y - (0.344 * u) - (0.714 * v), y + (1.772 * u) };

                for (int n = 0; n < 3; n++)
                    CHECK(fabs(h[n] - fmin(fmax(e[n], 0.0), 255.0)) <= 3.0, "video engine, YUV %d %d %d: %06x", y, cb, cr, got);
            } else
                CHECK(yuv_near(got, MIN(MAX(y, 16), 235), MIN(MAX(cb, 16), 240), MIN(MAX(cr, 16), 240), 2),
                      "video engine, YCbCr %d %d %d: %06x", y, cb, cr, got);
        }
    }
}

/* ---- plain VGA on an S3 -------------------------------------------------- */

static void
test_vga(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    int        bad = 0;

    aout_w(0x4ae8, 0x0000);
    crtc(0x31, 0x00);
    crtc(0x3a, 0x05);
    set_dac(8);
    crtc(0x50, 0);
    /* Mode 13h: 320 x 200 of a byte two dots, chain 4, doubleword mode. */
    set_timing(40, 40, 0);
    if (s3->chip >= S3_86C928)
        crtc(0x5d, 0);
    run_frames(2);
    CHECK(c->act_w == 320, "mode 13h style: %d wide", c->act_w);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 320; x++)
            if ((pixel(x, y) != pal(sv->vram[y * 320 + x / 2])) && !bad++)
                CHECK(0, "mode 13h at %d,%d: %06x not %06x", x, y, pixel(x, y), pal(sv->vram[y * 320 + x / 2]));
    checks++;

    /* Mode 3: text, 8 dots (SR01 bit 0), a full block in yellow on blue and a blank. */
    seq(4, 0x02);
    seq(1, 0x01);
    gdc(5, 0x10);
    gdc(6, 0x0e);
    attr(0x10, 0x00);
    crtc(0x14, 0x1f);
    crtc(0x17, 0xa3);
    crtc(0x09, 0x0f);
    crtc(0x13, 20);
    for (int r = 0; r < 32; r++) {
        sv->vram[((0xdb * 32 + r) << 2) | 2] = 0xff;
        sv->vram[((0x20 * 32 + r) << 2) | 2] = 0x00;
    }
    for (int i = 0; i < 40; i++) {
        /* Word mode (CR17 bit 6 clear): character i at plane address 2i. */
        sv->vram[(i << 3) | 0] = (i & 1) ? 0x20 : 0xdb;
        sv->vram[(i << 3) | 1] = 0x1e;
    }
    crtc(0x0a, 0x20); /* no text cursor */
    vgacore_invalidate(sv);
    run_frames(2);
    bad = 0;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 32; x++) {
            const uint32_t e = pal(((x >> 3) & 1) ? 0x01 : 0x0e);

            if ((pixel(x, y) != e) && !bad++)
                CHECK(0, "text at %d,%d: %06x not %06x", x, y, pixel(x, y), e);
        }
    checks++;
    seq(4, 0x0e);
    gdc(5, 0x40);
    gdc(6, 0x05);
    attr(0x10, 0x41);
    crtc(0x09, 0x40);
}

/* ---- the registers ------------------------------------------------------- */

/* CR33 and CR35's write locks and the VGA window under the MMIO one, on either core. */
static void
test_locks(void)
{
    const int locks = S3_HAS_CR33_CR35_LOCKS(s3);
    uint8_t   keep[0x19];
    uint8_t   cr33, cr35, cr53, gr6, misc;

    unlock();
    cr33 = sv->crtc[0x33];
    cr35 = sv->crtc[0x35];
    crtc(0x35, cr35 & 0x0f);
    crtc(0x11, sv->crtc[0x11] & 0x7f);
    memcpy(keep, sv->crtc, sizeof(keep));

    /* What each register keeps of its old value under LOCK HTMG (bit 5) and LOCK VTMG (bit 4). */
    for (int bit = 0x10; bit <= 0x20; bit <<= 1) {
        for (int r = 0; r <= 0x18; r++) {
            uint8_t mask = 0;
            uint8_t was;

            if (bit == 0x20)
                mask = (r <= 5) ? 0xff : ((r == 0x17) ? 0x04 : 0x00);
            else if ((r == 0x06) || (r == 0x10) || (r == 0x15) || (r == 0x16))
                mask = 0xff;
            else if ((r == 0x07) || (r == 0x09) || (r == 0x11))
                mask = (r == 0x07) ? 0xad : ((r == 0x09) ? 0x20 : 0x0f);
            if (!locks)
                mask = 0;
            was = sv->crtc[r];
            crtc(0x35, bit);
            crtc(r, was ^ 0x7f);
            CHECK(sv->crtc[r] == (was ^ (0x7f & ~mask)), "CR35 = %02x: CR%02X %02x from %02x", bit, r, sv->crtc[r], was);
            crtc(0x35, 0x00);
            crtc(r, was);
        }
    }

    /* CR33 bit 1 opens CR07 bits 1 and 6 under CR11 bit 7. */
    for (int open = 0; open <= 2; open += 2) {
        const uint8_t bits = 0x10 | ((open && locks) ? 0x42 : 0x00);

        crtc(0x33, open);
        crtc(0x07, 0x00);
        crtc(0x11, keep[0x11] | 0x80);
        crtc(0x07, 0xff);
        CHECK(sv->crtc[0x07] == bits, "CR33 = %02x: CR07 %02x under CR11 bit 7", open, sv->crtc[0x07]);
        crtc(0x11, keep[0x11]);
    }

    /* CR33 bit 6 locks AR00-AR0F, and the flip-flop still turns. */
    for (int lock = 0; lock <= 0x40; lock += 0x40) {
        const uint8_t was = sv->attrregs[5];

        crtc(0x33, lock);
        in(0x3da);
        out(0x3c0, 0x05);
        out(0x3c0, was ^ 0x3f);
        CHECK(sv->attrregs[5] == ((lock && locks) ? was : (was ^ 0x3f)), "CR33 = %02x: AR05 %02x from %02x", lock, sv->attrregs[5], was);
        CHECK(!sv->attrff, "CR33 = %02x: the flip-flop after a palette write", lock);
        crtc(0x33, 0);
        attr(0x05, was);
    }

    for (int r = 0; r < (int) sizeof(keep); r++)
        crtc(r, keep[r]);
    crtc(0x33, cr33);
    crtc(0x35, cr35);

    /* GR06 and Misc Output do not bring the VGA window back under the MMIO one. */
    if (s3->chip >= S3_VISION964) {
        cr53 = sv->crtc[0x53];
        gr6  = sv->gdcreg[6];
        misc = sv->miscout;
        crtc(0x53, (cr53 & ~0x38) | 0x10);
        CHECK(!sv->mapping.enable, "CR53 bit 4: the VGA window is off");
        gdc(6, (gr6 & ~0x0c) | 0x04);
        gdc(6, (gr6 & ~0x0c) | 0x00);
        CHECK(!sv->mapping.enable, "CR53 bit 4: the VGA window after GR06");
        out(0x3c2, misc ^ 0x02);
        out(0x3c2, misc);
        CHECK(!sv->mapping.enable, "CR53 bit 4: the VGA window after Misc Output");
        if (!(sv->crtc[0x31] & 0x08)) {
            gdc(6, (gr6 & ~0x0c) | 0x0c);
            CHECK(sv->mapping.enable && (sv->mapping.base == 0xb8000), "CR53 bit 4: the B8000h window stays");
        }
        gdc(6, gr6);
        crtc(0x53, cr53);
    }
}

static void
test_regs(void)
{
    /* SR index past 4: kept whole (SR08 unlock and the S3's SR registers). */
    seq(0x08, 0x06);
    CHECK(seq_in(0x08) == 0x06, "SR08 reads %02x", seq_in(0x08));
    if (s3->chip >= S3_TRIO32) {
        seq(0x12, 0x45);
        CHECK(seq_in(0x12) == 0x45, "SR12 reads %02x", seq_in(0x12));
        seq(0x13, 0x2a);
        CHECK(seq_in(0x13) == 0x2a, "SR13 reads %02x", seq_in(0x13));
    }
    /* The VGA's CRTC registers through the S3's port. */
    crtc(0x13, 0x55);
    CHECK(crtc_in(0x13) == 0x55, "CR13 reads %02x", crtc_in(0x13));
    CHECK(sv->crtc[0x13] == 0x55, "CR13 in the register file %02x", sv->crtc[0x13]);
    crtc(0x18, 0x7e);
    CHECK(sv->crtc[0x18] == 0x7e, "CR18 %02x", sv->crtc[0x18]);
    crtc(0x18, 0xff);
    /* CR38/39 locks the S3's own. */
    crtc(0x38, 0x00);
    crtc(0x3a, 0x77);
    CHECK(sv->crtc[0x3a] != 0x77, "CR3A written while locked");
    unlock();
    /* The DAC command register reads back where the DAC has one. */
    if ((s3->ramdac_type == ATT49X) || (s3->ramdac_type == SC1502X) || (s3->ramdac_type == S3_SDAC)) {
        hdr(0x00);
        CHECK(hdr_in() == 0x00, "DAC command reads %02x", hdr_in());
    }
    /* The palette reads back at the entry asked for, on from it, and round from 255 to 0
       (the RGB528 keeps its read index one entry further on). */
    for (int n = 0; n < 2; n++) {
        const int first = n ? 255 : 5;

        out(0x3c8, first);
        for (int i = 0; i < 6; i++)
            out(0x3c9, 0x11 + i);
        out(0x3c7, first);
        for (int i = 0; i < 6; i++) {
            const int v = in(0x3c9) & 0x3f;

            CHECK(v == 0x11 + i, "palette %d byte %d reads %02x", first, i, v);
        }
    }
    setup_regs(); /* the palette the pictures are drawn with */
}

/* The secondary stream over a VGA mode (CR67 bits 3-2 = 01), in mode 13h's shape: the window counts dots from the
   picture's first (1, 1), its lines change at the end of a VGA row (measured on a Trio64V+ by 86Box), and the colour key
   takes the 6-bit palette widened with zeros. On both cores: the old code's renderer doesn't run here, so its window is drawn line by line over the picture. */
static uint32_t old_lines[32][320 + 8];
static uint32_t new_lines[32][320];

static uint32_t
vga_bg_want(int x, int y)
{
    return sv->pallook[sv->vram[(y >> 1) * 320 + (x >> 1)]] & 0xffffff;
}

static void
vga_bg_draw_old(void)
{
    svga_t   *o = &twin->svga;
    bitmap_t *t = o->monitor->target_buffer;

    /* The two share a bitmap: keep the new core's picture first. */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 320; x++)
            new_lines[y][x] = pixel(x, y);
    o->overlay_latch = o->overlay;
    for (int y = 0; y < 32; y++) {
        uint32_t *l = (uint32_t *) t->line[y + o->y_add] + o->x_add;

        for (int x = 0; x < 320; x++)
            l[x] = vga_bg_want(x, y);
        if (o->overlay.ena && (y >= o->overlay.y) && (y < (o->overlay.y + o->overlay.cur_ysize)))
            s3_trio64v_overlay_draw(o, y + o->y_add);
        memcpy(old_lines[y], l, 320 * 4);
    }
}

static void
test_streams_vga(void)
{
    const uint32_t ov = 0x100000;

    if (s3->chip < S3_TRIO64V)
        return;
    BOTH(set_dac(8); crtc(0x3a, crtc_in(0x3a) & ~0x10); crtc(0x31, crtc_in(0x31) & ~0x38); seq(0x04, 0x0e);
         set_timing(40, 40, 0); gdc(5, 0x40); gdc(6, 0x05); attr(0x10, 0x41); crtc(0x14, 0x40); crtc(0x17, 0xa3); crtc(0x09, 0x41);
         crtc(0x67, 0x04);
         streams_w(0x8190, 7u << 24); streams_w(0x8198, (16u << 16) | 16u);
         streams_w(0x81cc, 0); streams_w(0x81d0, ov); streams_w(0x81d8, 256);
         streams_w(0x81f0, (9u << 16) | 9u); /* the primary stream's place has no part in it */
         streams_w(0x81f8, ((40u + 1) << 16) | (8u + 1)); streams_w(0x81fc, ((64u - 1) << 16) | 16u);
         streams_w(0x8184, 0); streams_w(0x81a0, 0));
    /* Scale 1 and 2 (K1 = 1, K2 = -1, from -3: a step on every second line), from an even and from an odd line. */
    for (int k = 0; k < 4; k++) {
        const int two = k & 1;
        const int y0  = 8 + (k >> 1);

        BOTH(streams_w(0x81f8, ((40u + 1) << 16) | (uint32_t) (y0 + 1));
             streams_w(0x81e0, 1); streams_w(0x81e4, two ? 0x7ff : 1); streams_w(0x81e8, two ? 0xffd : 0));
        run_frames(3);
        memcpy(twin->svga.vram, sv->vram, sv->vram_max);
        vga_bg_draw_old();
        for (int old = 0; old < 2; old++) {
            int bad  = 0;
            int src  = 0;
            int acc  = two ? -3 : 0;

            CHECK((old ? &twin->svga : sv)->overlay.ena, "window over a VGA mode (old %d): off", old);
            for (int y = 0; y < 32; y++) {
                const int in = (y >= y0) && (y < (y0 + 16));

                for (int x = 0; x < 320; x++) {
                    const uint32_t e   = (in && (x >= 40) && (x < 104)) ? want(32, ov + src * 256 + (x - 40) * 4) : vga_bg_want(x, y);
                    const uint32_t g   = old ? (old_lines[y][x] & 0xffffff) : new_lines[y][x];

                    if ((g != e) && !bad++)
                        CHECK(0, "window over mode 13h (old %d, scale %d, line %d) at %d,%d: %06x not %06x", old, two + 1, y0, x, y, g, e);
                }
                if (in) {
                    acc += 2;
                    if (acc >= 0) {
                        acc += two ? -4 : 0;
                        if (y & 1)
                            src++;
                    }
                }
            }
            checks++;
        }
    }
    /* The colour key (mode 101): only where the VGA's pixel is the key, a 6-bit palette entry widened with zeros. */
    {
        const uint8_t  kc  = sv->vram[(8 >> 1) * 320 + (44 >> 1)];
        const uint32_t key = (sv->vgapal[kc].r << 18) | (sv->vgapal[kc].g << 10) | (sv->vgapal[kc].b << 2);

        BOTH(streams_w(0x81f8, ((40u + 1) << 16) | (8u + 1)); streams_w(0x81e0, 1); streams_w(0x81e4, 1); streams_w(0x81e8, 0);
             streams_w(0x8184, (1u << 28) | (7u << 24) | key); streams_w(0x81a0, 5u << 24));
        run_frames(3);
        vga_bg_draw_old();
        for (int old = 0; old < 2; old++) {
            int bad = 0;
            int hit = 0;

            for (int y = 8; y < 24; y++)
                for (int x = 40; x < 104; x++) {
                    const uint32_t v = vga_bg_want(x, y);
                    const uint32_t e = (v == (sv->pallook[kc] & 0xffffff)) ? want(32, ov + ((y - 8) >> 1) * 256 + (x - 40) * 4) : v;
                    const uint32_t g = old ? (old_lines[y][x] & 0xffffff) : new_lines[y][x];

                    hit += (v == (sv->pallook[kc] & 0xffffff));
                    if ((g != e) && !bad++)
                        CHECK(0, "keyed window over mode 13h (old %d) at %d,%d: %06x not %06x", old, x, y, g, e);
                }
            CHECK(hit, "keyed window over mode 13h: no pixel of the key's colour");
        }
    }
    BOTH(streams_w(0x8184, 0); streams_w(0x81a0, 0); crtc(0x67, 0x00));
    run_frames(2);
    CHECK(!sv->overlay.ena && !twin->svga.overlay.ena, "CR67 = 00: the window stays");
}

/* The VGA ports when the PCI Command register maps them anew. */
static void
test_io_map(void)
{
#define IO_CMD(v)  s3_pci_write(0, 0x04, 1, (v), main3)
#define IO_MISC(v) out(0x3c2, (v))
    const uint8_t misc = sv->miscout;

    if (main3->pci)
        IO_COUNT_TEST(main3, IO_CMD, IO_MISC, misc, main3->core, CHECK);
    IO_MISC(misc);
}

/* The horizontal counts of a line of 100 x n characters, 80 x n shown, written halved with CR43 bit 7. */
static void
x2_counts(int n, int dbl)
{
    const int k  = dbl ? 2 : 1;
    const int ht = 100 * n / k - 5;
    const int hd = 80 * n / k - 1;
    const int bs = 82 * n / k;
    const int be = bs + 16 / k;
    const int hs = 84 * n / k;

    crtc(0x11, 0);
    crtc(0x00, ht & 0xff);
    crtc(0x01, hd & 0xff);
    crtc(0x02, bs & 0xff);
    crtc(0x03, 0x80 | (be & 0x1f));
    crtc(0x04, hs & 0xff);
    crtc(0x05, ((be & 0x20) << 2) | ((hs + 8 / k) & 0x1f));
    crtc(0x5d, ((ht >> 8) & 1) | ((hd >> 7) & 2) | ((bs >> 6) & 4) | ((hs >> 4) & 0x10));
    crtc(0x11, 4);
    crtc(0x43, (crtc_in(0x43) & 0x7f) | (dbl << 7));
}

/* The same line at half the dot clock (SR01 bit 3): half as many characters. */
static void
x2_low(int dbl)
{
    const int k = dbl ? 4 : 2;

    crtc(0x11, 0);
    crtc(0x00, 100 / k - 5);
    crtc(0x01, 80 / k - 1);
    crtc(0x02, 80 / k);
    crtc(0x03, 0x80 | ((96 / k) & 0x1f));
    crtc(0x04, 84 / k);
    crtc(0x05, ((96 / k) & 0x20) << 2);
    crtc(0x11, 4);
}

/* CR43 bit 7 doubles the horizontal counts in every mode, with CR33 bit 5 (no border) and with the streams processor
   too: the raster and the picture are those of the plain mode with counts twice as large. */
static void
test_double(void)
{
    vgacore_t *c = (vgacore_t *) sv->vgacore;
    char       what[96];

    if (s3->chip < S3_86C928)
        return;
#define LINE    ((double) c->char_ticks * (double) c->htotal + (double) c->line_extra)
#define OLDLINE ((double) twin->svga.dispontime + (double) twin->svga.dispofftime)
    for (int b = 0; b < 2; b++) {
        /* The enhanced modes. The 928 with a Bt485 has ELSA's modes of its own (test_vga_port()). */
        for (unsigned f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
            const int bpp = fmts[f].bpp;
            const int n   = (mux_board() || (bpp == 8) || ((s3->ramdac_type == BUILT_IN) && (bpp == 32))) ? 1 : ((fmts[f].bytes == 4) ? 2 : fmts[f].bytes);
            double    line = 0.0;
            int       w    = 0;
            int       wo   = 0; /* the old code's */
            int       ok   = 1;

            if (s3->ramdac_type == BT48X && (s3->chip == S3_86C928))
                break;
            for (int dbl = 0; dbl < 2; dbl++) {
                BOTH(enh_on(); ok = set_dac(bpp));
                if (!ok)
                    break;
                snprintf(what, sizeof(what), "%d bpp, CR33 = %02x, CR43 bit 7 = %d", bpp, b << 5, dbl);
                BOTH(set_timing(40, 160, 0); x2_counts(n, dbl); crtc(0x33, b << 5));
                run_frames(2);
                if (!dbl) {
                    line = LINE;
                    w    = c->act_w;
                    /* (The 928PCI's old table is twice as wide at 24 bpp with the AV9194.) */
                    wo   = ((s3->chip == S3_86C928PCI) && (bpp == 24)) ? twin->svga.hdisp : w;
                }
                CHECK(c->act_w == w, "%s: %d wide, not %d", what, c->act_w, w);
                CHECK(fabs(LINE - line) <= (line * 0.002), "%s: line period %.3f of the plain mode's", what, LINE / line);
                if (dbl) {
                    CHECK(twin->svga.hdisp == wo, "%s: the old code %d wide, not %d", what, twin->svga.hdisp, wo);
                    CHECK(fabs(OLDLINE - line) <= (line * 0.002), "%s: the old code's line period is %.3f of the plain mode's", what, OLDLINE / line);
                }
                picture(bpp, fmts[f].bytes, 0, 1280, w > 1280 / fmts[f].bytes ? 1280 / fmts[f].bytes : w, 64, what);
            }
        }
        BOTH(enh_on(); set_dac(8));
        if (s3->ramdac_type == BT48X)
            BOTH(dac_rs(9, 0x12); dac_rs(8, 0x00)); /* the VGA port */
        BOTH(aout_w(0x4ae8, 0x0000); crtc(0x33, b << 5));
        /* The VGA's own modes: 256 colours at two dots a pixel (as mode 13h), 16 colours, those at half the dot clock
           (SR01 bit 3), and text at 8 and 9 dots. A character clock is 16, 16, 32, 16 and 18 dots. */
        for (int m = 0; m < 5; m++) {
            static const char *const name[5] = { "256 colours", "16 colours", "16 colours, SR01 bit 3", "text, 8 dots", "text, 9 dots" };
            const int                div     = (m == 2) ? 2 : 1;
            const int                dots    = ((m == 4) && !b) ? 9 : 8;
            const int                w       = 80 * dots;
            uint32_t                *ref     = malloc((size_t) w * 64 * 4);
            double                   line    = 0.0;

            for (int dbl = 0; dbl < 2; dbl++) {
                int bad = 0;

                snprintf(what, sizeof(what), "%s, CR33 = %02x, CR43 = %02x", name[m], b << 5, dbl << 7);
                BOTH(set_timing(40, 40 / div, 0); x2_counts(1, dbl));
                if (div == 2)
                    BOTH(x2_low(dbl));
                BOTH(crtc(0x3a, 0x00));
                BOTH(crtc(0x31, 0x00));
                BOTH(seq(1, ((m == 4) ? 0x00 : 0x01) | ((m == 2) ? 0x08 : 0x00)));
                BOTH(gdc(5, (m == 0) ? 0x40 : ((m >= 3) ? 0x10 : 0x00)));
                BOTH(gdc(6, (m >= 3) ? 0x0e : 0x05));
                BOTH(attr(0x10, (m == 0) ? 0x41 : ((m >= 3) ? 0x00 : 0x01)));
                BOTH(crtc(0x09, (m >= 3) ? 0x4f : 0x40));
                BOTH(crtc(0x14, (m == 0) ? 0x40 : 0x00));
                BOTH(crtc(0x17, (m >= 3) ? 0xa3 : 0xe3));
                BOTH(crtc(0x0a, 0x20));
                run_frames(2);
                CHECK(c->act_w == w, "%s: %d wide, not %d", what, c->act_w, w);
                CHECK(twin->svga.hdisp == w, "%s: the old code %d wide, not %d", what, twin->svga.hdisp, w);
                if (!dbl)
                    line = LINE;
                CHECK(fabs(LINE - line) <= (line * 0.002), "%s: line period %.0f, not %.0f", what, LINE, line);
                /* (The old code times CR33 bit 5's characters of 8 dots as 9 when SR01 bit 0 is clear.) */
                CHECK(fabs(OLDLINE - line * ((b && (m == 4)) ? 1.125 : 1.0)) <= (line * 0.002), "%s: the old code's line period is %.3f of it", what, OLDLINE / line);
                for (int y = 0; y < 64; y++)
                    for (int x = 0; x < w; x++) {
                        if (!dbl)
                            ref[y * w + x] = pixel(x, y);
                        else if ((pixel(x, y) != ref[y * w + x]) && !bad++)
                            CHECK(0, "%s at %d,%d: %06x not %06x", what, x, y, pixel(x, y), ref[y * w + x]);
                    }
                checks++;
            }
            free(ref);
        }
        BOTH(seq(1, 0x01); gdc(5, 0x40); gdc(6, 0x05); attr(0x10, 0x41); crtc(0x0a, 0x00));
        BOTH(set_dac(8));
        /* The streams processor: the window's size stays its own, the raster doubles. */
        if (s3->chip >= S3_TRIO64V) {
            double line = 0.0;

            for (int dbl = 0; dbl < 2; dbl++) {
                snprintf(what, sizeof(what), "streams, CR33 = %02x, CR43 bit 7 = %d", b << 5, dbl);
                BOTH(enh_on(); set_dac(32); set_timing(40, 80, 0); x2_counts(1, dbl); crtc(0x33, b << 5); crtc(0x67, 0xd0 | 0x0c);
                     streams_w(0x8180, 7u << 24); streams_w(0x81c0, 0x100000); streams_w(0x81c8, 2560); streams_w(0x81cc, 0);
                     streams_w(0x81f0, (1u << 16) | 1u); streams_w(0x81f4, ((640u - 1) << 16) | 64u); streams_w(0x81a0, 0);
                     streams_w(0x81f8, (0x7ffu << 16) | 0x7ffu); streams_w(0x81fc, 0));
                run_frames(2);
                if (!dbl)
                    line = LINE;
                CHECK((c->act_w == 640) && (twin->svga.hdisp == 640), "%s: %d wide, the old code %d", what, c->act_w, twin->svga.hdisp);
                CHECK(fabs(LINE - line) <= (line * 0.002), "%s: line period %.3f of the plain mode's", what, LINE / line);
                CHECK(fabs(OLDLINE - line) <= (line * 0.002), "%s: the old code's line period is %.3f of the plain mode's", what, OLDLINE / line);
                picture(32, 4, 0x100000, 2560, 640, 64, what);
            }
            BOTH(crtc(0x67, 0x00); set_dac(8));
        }
    }
    BOTH(crtc(0x33, 0x00); crtc(0x43, crtc_in(0x43) & ~0x80); enh_on(); set_dac(8));
    /* The Vision868's BIOSes give 110h (16 bpp) and 112h (32 bpp, CR43 bit 7) the same counts, and 112h twice the clock:
       60 Hz both. So at the same clock 112h's line takes twice as long. */
    if (s3->chip == S3_VISION868) {
        double line;

        BOTH(set_dac(16); set_timing(40, 160, 0); x2_counts(2, 0));
        run_frames(1);
        line = LINE;
        CHECK((c->act_w == 640) && (twin->svga.hdisp == 640), "868, 110h: %d wide, the old code %d", c->act_w, twin->svga.hdisp);
        BOTH(set_dac(32); crtc(0x43, crtc_in(0x43) | 0x80));
        run_frames(1);
        CHECK((c->act_w == 640) && (twin->svga.hdisp == 640), "868, 112h: %d wide, the old code %d", c->act_w, twin->svga.hdisp);
        CHECK(fabs(LINE - line * 2.0) <= (line * 0.002), "868, 112h: line period %.3f of 110h's", LINE / line);
        CHECK(fabs(OLDLINE - line * 2.0) <= (line * 0.002), "868, 112h: the old code's line period is %.3f of 110h's", OLDLINE / line);
        /* Windows' 32 bpp modes: more than 512 characters of 8 a line once doubled, 1056 and 1272 pixels in time. */
        for (int m = 0; m < 2; m++) {
            const int ht = m ? 318 : 264;
            const int hd = m ? 256 : 200;

            BOTH(crtc(0x43, crtc_in(0x43) & ~0x80); crtc(0x11, 0x00); crtc(0x00, (ht - 5) & 0xff); crtc(0x01, hd - 1);
                 crtc(0x02, hd & 0xff); crtc(0x5d, m ? 0x75 : 0x01));
            run_frames(1);
            line = LINE;
            BOTH(crtc(0x43, crtc_in(0x43) | 0x80));
            run_frames(1);
            CHECK(c->act_w == (hd * 4), "868, %dx32: %d wide", hd * 4, c->act_w);
            CHECK(fabs(LINE - line * 2.0) <= (line * 0.002), "868, %dx32: line period %.3f of the undoubled one", hd * 4, LINE / line);
            CHECK(fabs(OLDLINE - LINE) <= (line * 0.002), "868, %dx32: the old code's line period is %.3f of the core's", hd * 4, OLDLINE / LINE);
        }
        BOTH(crtc(0x5d, 0x00); set_timing(40, 80, 0));
        BOTH(crtc(0x43, crtc_in(0x43) & ~0x80); set_dac(8));
    }
#undef LINE
#undef OLDLINE
    BOTH(enh_on(); set_timing(40, 40, 0));
    run_frames(1);
}

/* The clocks of the standard modes as the BIOSes program them: Misc Output 3-2 = 11b, SR12 and SR13, and SR15 bit 1
   held, or a pulse of bit 5 before or after the clock is selected; then back to the two VGA clocks. */
static void
test_mode_clocks(void)
{
    /* 25.2, 28.3, 31.5, 36, 40, 44.9, 50, 65, 75, 78.75, 94.5, 108 and 135 MHz, about: M, N, R */
    static const uint8_t sets[][3] = {
        { 95, 4, 3 }, { 77, 3, 3 }, { 64, 3, 2 }, { 8, 2, 0 }, { 43, 2, 2 }, { 23, 2, 1 }, { 40, 1, 2 },
        { 107, 4, 2 }, { 40, 2, 1 }, { 20, 2, 0 }, { 64, 3, 1 }, { 28, 2, 0 }, { 64, 5, 0 }
    };
    char what[64];

#define DOT(s) ((s)->vgacore ? ((vgacore_t *) (s)->vgacore)->dot_clock : (cpuclock * 4294967296.0 / (double) (s)->clock))
#define DOT_IS(hz)                                                                                                        \
    do {                                                                                                                  \
        CHECK(fabs(DOT(sv) - (hz)) <= ((hz) * 0.001), "%s: the dot clock is %.0f Hz, not %.0f", what, DOT(sv), (hz));       \
        if (twin)                                                                                                         \
            CHECK(fabs(DOT(&twin->svga) - (hz)) <= ((hz) * 0.001), "%s: the old code's is %.0f Hz", what, DOT(&twin->svga)); \
    } while (0)
    BOTH(seq(0x08, 0x06); seq(0x14, 0x00); seq(0x18, 0x00); seq(0x15, 0x00));
    for (int way = 0; way < 3; way++) {
        for (unsigned i = 0; i < sizeof(sets) / sizeof(sets[0]); i++) {
            const int    m  = sets[i][0];
            const int    n  = sets[i][1];
            const int    r  = sets[i][2];
            const double hz = ((double) (m + 2) / ((double) (n + 2) * (double) (1 << r))) * 14318184.0;

            snprintf(what, sizeof(what), "way %d, SR12/13 for %.2f MHz", way, hz / 1000000.0);
            if (way < 2)
                BOTH(out(0x3c2, 0x2f));
            BOTH(seq(0x12, n | (r << 5)); seq(0x13, m));
            if (way == 0)
                BOTH(seq(0x15, 0x02));
            else
                BOTH(seq(0x15, 0x20); seq(0x15, 0x00));
            if (way == 2)
                BOTH(out(0x3c2, 0x2f));
            DOT_IS(hz);
            /* The VGA modes: 28.322 and 25.175 MHz. */
            snprintf(what, sizeof(what), "way %d, the VGA clocks after %.2f MHz", way, hz / 1000000.0);
            BOTH(out(0x3c2, 0x27); if (way) { seq(0x15, 0x20); seq(0x15, 0x00); });
            DOT_IS(28322000.0);
            BOTH(out(0x3c2, 0x23); if (way) { seq(0x15, 0x20); seq(0x15, 0x00); });
            DOT_IS(25175000.0);
        }
        BOTH(seq(0x15, 0x00));
    }
#undef DOT_IS
#undef DOT
}

int
main(int argc, char **argv)
{
    const char *only = getenv("S3_CARD");

    legacy     = (argc > 1) && !strcmp(argv[1], "legacy");
    if (getenv("S3_SHOW"))
        max_shown = atoi(getenv("S3_SHOW"));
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
        if (s3->chip >= S3_TRIO32)
            test_mode_clocks();
        test_regs();
        test_locks();
        test_window();
        test_engine();
        test_dac_state();
        test_mirage_eeprom();
        test_miro8s_clocks();
        if (s3->chip == S3_86C924)
            test_mu9c1880();
        test_isa_irq();
        if (!legacy) {
            fill_vram();
            test_mode8();
            test_formats();
            test_order();
            test_mode12();
            test_dual_edge();
            test_crtc();
            test_mux_blank();
            test_ext();
            test_double();
            test_vga_port();
            test_cursor();
            test_dac_cursor();
            test_irq();
            test_ram_enable();
            test_streams();
            test_streams_vga();
            test_engine_yuv();
            test_vga();
        }
        if (failures != before)
            printf("card %s: %d failed\n", cards[i].name, failures - before);
        twin = NULL;
    }
    if (!only) {
        test_elsa_112h();
        twin = NULL;
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
