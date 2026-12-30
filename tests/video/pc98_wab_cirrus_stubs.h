/* Link stubs for pc98_wab_cirrus_test.c: the parts of Beige vid_cl54xx.c
 * references outside the scope of the video tests. Included after the device
 * code, so its types are known. */
int         machine;
const machine_t machines[1];
int         machine_at_acera1g_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_advantage40xxd_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_dells333sl_init(const machine_t *m) { (void) m; return 0; }
int         machine_at_sb486pv_init(const machine_t *m) { (void) m; return 0; }
cpu_state_t cpu_states[1]; /* cpu_state is (*cpu_cur): processor 0 here */
double      cpuclock;
int         disable_doubling;
int         xga_active;
uint32_t   *video_6to8, *video_8to32, *video_8togs;
monitor_t  *video_monitor_pending;
uint32_t    video_timing_generation;

void
fatal(const char *fmt, ...)
{
    (void) fmt;
    abort();
}

/* MinGW retains references to other boards in the device tables. */
const device_t pc9821a_e11_device         = { .internal_name = "pc9821a_e11" };
const device_t pc98_wab_b_device          = { .internal_name = "pc98_wab_b" };
const device_t pc98_iodata_ga1280a_device = { .internal_name = "pc98_iodata_ga1280a" };
const device_t pc98_melco_wsn_v2_device   = { .internal_name = "pc98_melco_wsn_v2" };
const device_t pc98_melco_wsn_v4_device   = { .internal_name = "pc98_melco_wsn_v4" };
int machine_get_machine_from_internal_name(const char *name) { (void) name; return -1; }
int rom_present(const char *name) { (void) name; return 0; }

const device_t pc98_wsn_sound_device = { 0 };
void       *device_add(const device_t *dev) { (void) dev; return NULL; }
void        pc98_wsn_snd_set_ctrl(void *priv, uint8_t fm, uint8_t id, uint8_t pcm) { (void) priv, (void) fm, (void) id, (void) pcm; }

uint64_t    device_get_bios_flags(const device_t *d, const char *n) { (void) d, (void) n; return 0; }
uint32_t    device_get_bios_local(const device_t *d, const char *n) { (void) d, (void) n; return 0; }
const char *device_get_config_bios(const char *n) { (void) n; return ""; }
int         rom_init(rom_t *r, const char *fn, uint32_t a, int sz, int m, int o, uint32_t f) { (void) r, (void) fn, (void) a, (void) sz, (void) m, (void) o, (void) f; return 0; }
int         rom_init_interleaved(rom_t *r, const char *l, const char *h, uint32_t a, int sz, int m, int o, uint32_t f) { (void) r, (void) l, (void) h, (void) a, (void) sz, (void) m, (void) o, (void) f; return 0; }
uint8_t     mca_add(uint8_t (*r)(uint16_t, void *), void (*w)(uint16_t, uint8_t, void *), uint8_t (*fb)(void *), void (*rs)(void *), void *p) { (void) r, (void) w, (void) fb, (void) rs, (void) p; return 0; }
void        pci_add_card(uint8_t t, uint8_t (*r)(int, int, int, void *), void (*w)(int, int, int, uint8_t, void *), void *p, uint8_t *slot) { (void) t, (void) r, (void) w, (void) p; *slot = 0; }
void        pci_irq(uint8_t s, uint8_t i, int l, int set, uint8_t *st) { (void) s, (void) i, (void) l, (void) set, (void) st; }
void        timer_disable(pc_timer_t *t) { (void) t; }
void        video_clamp_vram(uint64_t f, int *v) { (void) f, (void) v; }
void        video_inform_card(video_timing_t *t, const video_timings_t *d, int ty, monitor_t *m) { (void) t, (void) d, (void) ty, (void) m; }
void        video_timing_update(video_timing_t *t) { (void) t; }
uint8_t     xga_read_test(uint32_t a, void *p) { (void) a, (void) p; return 0; }
void        xga_write_test(uint32_t a, uint8_t v, void *p) { (void) a, (void) v, (void) p; }

static int  i2c_dummy;
void       *i2c_gpio_init(char *n) { (void) n; return &i2c_dummy; }
void        i2c_gpio_close(void *d) { (void) d; }
void       *i2c_gpio_get_bus(void *d) { return d; }
uint8_t     i2c_gpio_get_scl(void *d) { (void) d; return 1; }
uint8_t     i2c_gpio_get_sda(void *d) { (void) d; return 1; }
void        i2c_gpio_set(void *d, uint8_t c, uint8_t a) { (void) d, (void) c, (void) a; }
void        i2c_removehandler(void *b, uint8_t base, int sz, uint8_t (*st)(void *, uint8_t, uint8_t, void *), uint8_t (*rd)(void *, uint8_t, void *), uint8_t (*wr)(void *, uint8_t, uint8_t, void *), void (*sp)(void *, uint8_t, void *), void *p) { (void) b, (void) base, (void) sz, (void) st, (void) rd, (void) wr, (void) sp, (void) p; }
void       *ddc_init(void *i2c) { return i2c; }
void        ddc_close(void *p) { (void) p; }
void        svga_render_15bpp_highres(svga_t *s) { (void) s; }
void        svga_render_15bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_15bpp_mix_highres(svga_t *s) { (void) s; }
void        svga_render_15bpp_mix_lowres(svga_t *s) { (void) s; }
void        svga_render_16bpp_highres(svga_t *s) { (void) s; }
void        svga_render_16bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_24bpp_highres(svga_t *s) { (void) s; }
void        svga_render_24bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_32bpp_highres(svga_t *s) { (void) s; }
void        svga_render_32bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_8bpp_highres(svga_t *s) { (void) s; }
void        svga_render_8bpp_lowres(svga_t *s) { (void) s; }
void        svga_render_text_40(svga_t *s) { (void) s; }
void        svga_render_text_80(svga_t *s) { (void) s; }

/* Unoptimised builds keep these paths too (Beige: no upstream video input). */
void             timer_add(pc_timer_t *t, void (*cb)(void *), void *p, int s) { (void) t, (void) cb, (void) p, (void) s; }
void             timer_on_auto(pc_timer_t *t, double p) { (void) t, (void) p; }
uint8_t         *svga_debug_ptr_common(uint32_t a, uint8_t l, int w, svga_t *s) { (void) a, (void) l, (void) w, (void) s; return NULL; }
void             i2c_sethandler(void *b, uint8_t base, int sz, uint8_t (*st)(void *, uint8_t, uint8_t, void *), uint8_t (*rd)(void *, uint8_t, void *), uint8_t (*wr)(void *, uint8_t, uint8_t, void *), void (*sp)(void *, uint8_t, void *), void *p) { (void) b, (void) base, (void) sz, (void) st, (void) rd, (void) wr, (void) sp, (void) p; }

/* Beige's own capture chips, which its GD54xx boards carry (vid_cl54xx.c). */
uint64_t         tsc;
vinput_t        *vinput_init(void) { return NULL; }
void             vinput_close(vinput_t *v) { (void) v; }
double           vinput_field_period(const vinput_t *v) { (void) v; return 16683.0; }
void            *saa711x_init_config(void *i2c) { (void) i2c; return NULL; }
void             saa711x_close(void *p) { (void) p; }
void             saa711x_reset(void *p) { (void) p; }
void             saa711x_set_source(void *p, vinput_t *v) { (void) p, (void) v; }
void            *px0002_init(void *i2c, uint8_t id) { (void) i2c, (void) id; return NULL; }
void            *pcf8574_init(void *i2c, uint8_t a) { (void) i2c, (void) a; return NULL; }
tvtuner_t       *tvtuner_init(void *i2c, uint8_t a, int type) { (void) i2c, (void) a, (void) type; return NULL; }
int              vinput_is_pal(const vinput_t *v) { (void) v; return 0; }
void             px0002_close(void *p) { (void) p; }
void             pcf8574_close(void *p) { (void) p; }
void             tvtuner_close(tvtuner_t *t) { (void) t; }

/* The old VGA code: these tests are of the boards around it. The new core's entry points are
   never reached. */
int      vgacore_legacy_forced(void) { return 1; }
void     vgacore_init(svga_t *s, uint32_t f) { (void) s, (void) f; abort(); }
void     vgacore_close(svga_t *s) { (void) s; abort(); }
void     vgacore_reset(svga_t *s) { (void) s; abort(); }
void     vgacore_out(uint16_t a, uint8_t v, svga_t *s) { (void) a, (void) v, (void) s; abort(); }
uint8_t  vgacore_in(uint16_t a, svga_t *s) { (void) a, (void) s; abort(); }
void     vgacore_mark(svga_t *s, uint32_t a) { (void) s, (void) a; abort(); }
void     vgacore_invalidate(svga_t *s) { (void) s; abort(); }
void     vgacore_catch_up(svga_t *s) { (void) s; abort(); }
void     vgacore_set_ramdac_type(svga_t *s, int t) { (void) s, (void) t; abort(); }
void     vgacore_set_border(svga_t *s, int on, uint32_t rgb) { (void) s, (void) on, (void) rgb; abort(); }
uint32_t *vgacore_char_cell(svga_t *s, int k) { (void) s, (void) k; abort(); }
uint32_t vgacore_char_addr(svga_t *s, int k) { (void) s, (void) k; abort(); }
uint32_t vgacore_chain4_addr(svga_t *s, uint32_t o) { (void) s, (void) o; abort(); }
void     vgacore_write_at(svga_t *s, uint32_t o, uint8_t v) { (void) s, (void) o, (void) v; abort(); }
void     vgacore_writew_at(svga_t *s, uint32_t o, uint16_t v) { (void) s, (void) o, (void) v; abort(); }
void     vgacore_writel_at(svga_t *s, uint32_t o, uint32_t v) { (void) s, (void) o, (void) v; abort(); }
uint8_t  vgacore_read_at(svga_t *s, uint32_t o) { (void) s, (void) o; abort(); }
uint16_t vgacore_readw_at(svga_t *s, uint32_t o) { (void) s, (void) o; abort(); }
uint32_t vgacore_readl_at(svga_t *s, uint32_t o) { (void) s, (void) o; abort(); }
