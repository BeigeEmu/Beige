/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Stubs shared by the S3 tests, for what vid_s3.c calls from
 *          code the tests never run: the device init and close, and the
 *          RAMDACs and clock chips the cards add.
 *
 *          The Linux linker drops that code with --gc-sections, and its
 *          references with it. The Windows linker reports them anyway.
 *
 * Authors: Andreas Zdziarstek, <https://github.com/gmcn42>
 *
 *          Copyright 2026 Andreas Zdziarstek.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/nmc93cxx.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/i2c.h>
#include <beige/vid_ddc.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga_core.h>

/* The new VGA core: these tests build the cards on the old code (s3->core is 0). */
// clang-format off
void vgacore_close(svga_t *svga) { abort(); }
void vgacore_catch_up(svga_t *svga) { abort(); }
uint8_t vgacore_in(uint16_t addr, svga_t *svga) { abort(); }
void vgacore_out(uint16_t addr, uint8_t val, svga_t *svga) { abort(); }
void vgacore_invalidate(svga_t *svga) { abort(); }
void vgacore_mark(svga_t *svga, uint32_t a) { abort(); }
void vgacore_take_cycles(int n) { abort(); }
uint8_t vgacore_read_at(svga_t *svga, uint32_t off) { abort(); }
uint16_t vgacore_readw_at(svga_t *svga, uint32_t off) { abort(); }
uint32_t vgacore_readl_at(svga_t *svga, uint32_t off) { abort(); }
void vgacore_write_at(svga_t *svga, uint32_t off, uint8_t val) { abort(); }
void vgacore_writew_at(svga_t *svga, uint32_t off, uint16_t val) { abort(); }
void vgacore_writel_at(svga_t *svga, uint32_t off, uint32_t val) { abort(); }
uint32_t *vgacore_char_cell(svga_t *svga, int k) { abort(); }
int vgacore_legacy_forced(void) { return 1; }
/* As the core does: its window at A0000h is on. */
void vgacore_init(svga_t *svga, uint32_t flags)
{
    svga->vgacore = calloc(1, sizeof(vgacore_t));
    mem_mapping_set_addr(&svga->mapping, 0xa0000, 0x20000);
}
int bt48x_clock_doubled(const void *priv) { abort(); }
int bt48x_port4(const void *priv) { abort(); }
void bt48x_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w) { abort(); }
void ibm_rgb528_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w) { abort(); }
void tvp3026_cursor_line(const svga_t *svga, int row, int x, uint32_t *p, int w) { abort(); }
// clang-format on

uint8_t      edatlookup[4][4];
dbcs_font_t *fontdatksc5601;
dbcs_font_t *fontdatksc5601_user;

const device_t att490_ramdac_device     = { 0 };
const device_t att491_ramdac_device     = { 0 };
const device_t att492_ramdac_device     = { 0 };
const device_t att498_ramdac_device     = { 0 };
const device_t bt481_ramdac_device      = { 0 };
const device_t bt485_ramdac_device      = { 0 };
const device_t ch9204_device            = { 0 };
const device_t gendac_ramdac_device     = { 0 };
const device_t ibm_rgb525_ramdac_device = { 0 };
const device_t ibm_rgb528_ramdac_device = { 0 };
const device_t mu9c1880_ramdac_device   = { 0 };
const device_t nmc93cxx_device          = { 0 };
const device_t sc11483_ramdac_device    = { 0 };
const device_t sc1502x_ramdac_device    = { 0 };
const device_t sdac_ramdac_device       = { 0 };
const device_t stg1700_ramdac_device    = { 0 };
const device_t tvp3026_ramdac_device    = { 0 };

// clang-format off
void *device_add(const device_t *dev) { abort(); }
void *device_add_inst_params(const device_t *dev, int inst, void *params) { abort(); }
uint64_t device_get_bios_flags(const device_t *dev, const char *internal_name) { abort(); }
uint32_t device_get_bios_local(const device_t *dev, const char *internal_name) { abort(); }
const char *device_get_config_bios(const char *name) { abort(); }
int device_get_instance(void) { abort(); }

/* Enough for s3_init() of a card with no ROM and no external RAMDAC (S3.Accel's init_io test):
   2 MB of VRAM, everything else off. */
static event_t *dummy;
void picint_common(uint16_t num, int level, int set, uint8_t *irq_state) { abort(); } /* no interrupt jumper */
int device_get_config_int(const char *name) { return strcmp(name, "memory") ? 0 : 2; }
void mem_mapping_add(mem_mapping_t *map, uint32_t base, uint32_t size,
                     uint8_t (*read_b)(uint32_t addr, void *priv),
                     uint16_t (*read_w)(uint32_t addr, void *priv),
                     uint32_t (*read_l)(uint32_t addr, void *priv),
                     void (*write_b)(uint32_t addr, uint8_t val, void *priv),
                     void (*write_w)(uint32_t addr, uint16_t val, void *priv),
                     void (*write_l)(uint32_t addr, uint32_t val, void *priv),
                     uint8_t *exec, uint32_t flags, void *priv) { map->base = base; map->size = size; map->priv = priv; }
void mem_mapping_set_p(mem_mapping_t *map, void *priv) { map->priv = priv; }
void pci_add_card(uint8_t add_type, uint8_t (*read)(int func, int addr, int len, void *priv),
                  void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot) { *slot = 0; }
event_t *thread_create_event(void) { return (event_t *) &dummy; }
thread_t *thread_create_named(void (*thread_func)(void *param), void *param, const char *name) { return (thread_t *) &dummy; }
void *i2c_gpio_init(char *bus_name) { return &dummy; }
void *i2c_gpio_get_bus(void *dev_handle) { return &dummy; }
void *ddc_init(void *i2c) { return &dummy; }
int svga_init(const device_t *info, svga_t *svga, void *priv, int memsize,
              void (*recalctimings_ex)(struct svga_t *svga),
              uint8_t (*video_in)(uint16_t addr, void *priv),
              void (*video_out)(uint16_t addr, uint8_t val, void *priv),
              void (*hwcursor_draw)(struct svga_t *svga, int displine),
              void (*overlay_draw)(struct svga_t *svga, int displine))
{
    svga->priv        = priv;
    svga->vram        = calloc(1, memsize);
    svga->changedvram = calloc(1, memsize >> 12);
    svga->vram_max    = memsize;
    svga->vram_mask   = memsize - 1;
    svga->decode_mask = memsize - 1;
    return 0;
}
void video_clamp_vram(uint64_t bios_flags, int *vram) { }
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

int rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags) { abort(); }
void thread_destroy_event(event_t *arg) { abort(); }
int thread_wait(thread_t *arg) { abort(); }
void i2c_gpio_close(void *dev_handle) { abort(); }
void ddc_close(void *eeprom) { abort(); }
void svga_close(svga_t *svga) { abort(); }
void svga_set_override(svga_t *svga, int val) { svga->override = val; }
int video_set_override(int val) { abort(); }
void video_force_resize_set_monitor(uint8_t res, monitor_t *monitor) { abort(); }
void bt481_ramdac_out(uint16_t addr, int rs2, uint8_t val, void *priv, svga_t *svga) { abort(); }
uint8_t bt481_ramdac_in(uint16_t addr, int rs2, void *priv, svga_t *svga) { abort(); }
void bt481_recalctimings(void *priv, svga_t *svga) { abort(); }
void bt481_ramdac_set_6_8(void *priv, svga_t *svga, int high) { abort(); }
uint8_t *svga_debug_ptr_common(uint32_t addr, uint8_t linear, int write, svga_t *svga) { abort(); }

float ch9204_getclock(int clock, void *priv) { abort(); }
float ibm_rgb528_getclock(int clock, void *priv) { abort(); }
void ibm_rgb528_hwcursor_draw(svga_t *svga, int displine) { abort(); }

const device_t pc98_wsn_sound_device     = { 0 };
const device_t pc98_wsn_pcm_sound_device = { 0 };
void pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm, uint8_t id, uint8_t pcm) { (void) priv; (void) fm; (void) id; (void) pcm; }
int pc98_gfx_mode(void) { return 0; }
void pc98_gfx_mode_listen(void (*changed)(void *priv), void *priv) { (void) changed; (void) priv; }
void ibm_rgb528_ramdac_set_ref_clock(void *priv, svga_t *svga, float ref_clock) { abort(); }
float sdac_getclock(int clock, void *priv) { abort(); }
void sdac_set_ref_clock(void *priv, float ref_clock) { abort(); }
uint32_t tvp3026_conv_16to32(svga_t *svga, uint16_t color, uint8_t bpp) { abort(); }
float tvp3026_getclock(int clock, void *priv) { abort(); }
void tvp3026_hwcursor_draw(svga_t *svga, int displine) { abort(); }
// clang-format on

monitor_t *video_monitor_pending;

/* vid_s3.c's video capture (the Trio64V2/DX's LPB and the TV boards) and
   the timers that pace it: never reached by these tests, which call no
   card init. Weak, as each test links only what its copy of vid_s3.c
   still names after dead code goes. */
/* The LPB video input, decoder and TV parts: the init/reset/close path is inert
   (no vin_source, so no input, as by default); the rest is never reached. */
#define S3_STUB_WEAK __attribute__((weak))
// clang-format off
S3_STUB_WEAK void timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer) { (void) timer; (void) callback; (void) priv; (void) start_timer; }
S3_STUB_WEAK void timer_disable(pc_timer_t *timer) { (void) timer; }
S3_STUB_WEAK void timer_on_auto(pc_timer_t *timer, double period) { (void) timer; (void) period; }
S3_STUB_WEAK const char *device_get_config_string(const char *name) { (void) name; return ""; }
S3_STUB_WEAK void *i2c_eeprom_init(void *i2c, uint8_t addr, uint8_t *data, uint32_t size, uint8_t writable) { abort(); }
S3_STUB_WEAK void i2c_eeprom_close(void *dev_handle) { abort(); }
S3_STUB_WEAK void *vinput_init(void) { return NULL; } /* no vin_source: no video input */
S3_STUB_WEAK void *vinput_init_port(int pal) { abort(); }
S3_STUB_WEAK void vinput_close(void *vin) { (void) vin; }
S3_STUB_WEAK void vinput_set_source(void *vin, void *src) { abort(); }
S3_STUB_WEAK double vinput_field_period(const void *vin) { abort(); }
S3_STUB_WEAK void vinput_next_field(void *vin) { abort(); }
S3_STUB_WEAK int vinput_width(const void *vin) { abort(); }
S3_STUB_WEAK int vinput_field_lines(const void *vin) { abort(); }
S3_STUB_WEAK const uint8_t *vinput_line(const void *vin, int line) { abort(); }
S3_STUB_WEAK int vinput_field(const void *vin) { abort(); }
S3_STUB_WEAK const uint8_t *vinput_line_hum(const void *vin, int line, uint8_t *buf) { abort(); }
S3_STUB_WEAK void *saa711x_init(void *i2c, int type) { (void) i2c; (void) type; return NULL; }
S3_STUB_WEAK void saa711x_close(void *priv) { (void) priv; }
S3_STUB_WEAK void saa711x_reset(void *priv) { (void) priv; }
S3_STUB_WEAK int saa711x_input(void *priv) { abort(); }
S3_STUB_WEAK int saa711x_input_svideo(void *priv) { abort(); }
S3_STUB_WEAK int saa711x_output_ready(void *priv) { abort(); }
S3_STUB_WEAK int saa711x_window(void *priv, void *w) { abort(); }
S3_STUB_WEAK void saa711x_set_source(void *priv, void *src) { (void) priv; (void) src; }
S3_STUB_WEAK void *tv_module_init(const char *name, void *vin, int plan, const char *chan_file, int aout) { abort(); }
S3_STUB_WEAK void tv_module_close(void *m) { (void) m; }
S3_STUB_WEAK void tv_module_reset(void *m) { (void) m; }
S3_STUB_WEAK void tv_module_update(void *m, int input) { abort(); }
S3_STUB_WEAK void tv_module_add_tuner(void *m, void *i2c, uint8_t addr, int type) { abort(); }
S3_STUB_WEAK void tv_module_add_msp(void *m, void *i2c, uint8_t addr, int type) { abort(); }
// clang-format on

