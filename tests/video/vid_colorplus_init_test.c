/* Beige: a Plantronics ColorPlus as a card of its own shows on the monitor it is
 * given; without one it crashed at the start. */
#include "../../src/video/vid_cga_colorplus.c"

monitor_t *video_monitor_pending;

static monitor_t *informed;

/* The rest of the emulator, as far as the card needs it to start and close. */
/* clang-format off */
cpu_state_t cpu_states[2];
uint64_t       CGACONST;
double         cpuclock;
int            frames;
uint64_t       tsc;
bool           cga_lightpen_enabled;
float          cga_luma_threshold;
const device_t lpt_port_device;
void cga_init(UNUSED(cga_t *cga)) { }
void cga_out(UNUSED(uint16_t addr), UNUSED(uint8_t val), UNUSED(void *priv)) { }
uint8_t cga_in(UNUSED(uint16_t addr), UNUSED(void *priv)) { return 0xff; }
void cga_recalctimings(UNUSED(cga_t *cga)) { }
void cga_poll(UNUSED(void *priv)) { }
bool cga_is_in_lightpen(UNUSED(cga_t *cga), UNUSED(int x), UNUSED(int y)) { return false; }
float cga_sample_luma(UNUSED(bitmap_t *b), UNUSED(uint32_t x), UNUSED(uint32_t y)) { return 0.0f; }
void cga_comp_init(UNUSED(int revision)) { }
uint32_t *Composite_Process(UNUSED(uint8_t cgamode), UNUSED(uint8_t border), UNUSED(uint32_t blocks), uint32_t *line) { return line; }
void *device_add_inst(UNUSED(const device_t *dev), UNUSED(int inst)) { return NULL; }
int device_get_config_int(UNUSED(const char *name)) { return 0; }
void hline(UNUSED(bitmap_t *b), UNUSED(int x1), UNUSED(int y), UNUSED(int x2), UNUSED(uint32_t col)) { }
void io_sethandler(UNUSED(uint16_t base), UNUSED(uint16_t size), UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)), UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)), UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv)) { }
int lpt_get_3bc_used(void) { return 1; }
void lpt_set_3bc_used(UNUSED(int used)) { }
void lpt_port_setup(UNUSED(lpt_t *dev), UNUSED(uint16_t port)) { }
void mem_mapping_add(UNUSED(mem_mapping_t *m), UNUSED(uint32_t base), UNUSED(uint32_t size), UNUSED(uint8_t (*rb)(uint32_t, void *)), UNUSED(uint16_t (*rw)(uint32_t, void *)), UNUSED(uint32_t (*rl)(uint32_t, void *)), UNUSED(void (*wb)(uint32_t, uint8_t, void *)), UNUSED(void (*ww)(uint32_t, uint16_t, void *)), UNUSED(void (*wl)(uint32_t, uint32_t, void *)), UNUSED(uint8_t *exec), UNUSED(uint32_t flags), UNUSED(void *priv)) { }
monitor_t *mouse_get_input_monitor(void) { return NULL; }
void set_screen_size_monitor(UNUSED(int x), UNUSED(int y), UNUSED(monitor_t *m)) { }
void timer_add(UNUSED(pc_timer_t *t), UNUSED(void (*callback)(void *priv)), UNUSED(void *priv), UNUSED(int start_timer)) { }
void timer_enable(UNUSED(pc_timer_t *t)) { }
void video_blit_memtoscreen_monitor(UNUSED(int x), UNUSED(int y), UNUSED(int w), UNUSED(int h), UNUSED(monitor_t *m)) { }
void video_inform_card(UNUSED(video_timing_t *timing), UNUSED(const video_timings_t *desc), UNUSED(int type), monitor_t *m) { informed = m; }
void video_lightpen_check_trigger_strobe(UNUSED(int x_offset), UNUSED(int y), UNUSED(int x_hsync), UNUSED(int firstline), UNUSED(double pix_clock), UNUSED(monitor_t *m)) { }
void video_lightpen_hsync(UNUSED(monitor_t *m)) { }
void video_lightpen_vsync(UNUSED(monitor_t *m)) { }
void video_process_8_monitor(UNUSED(int x), UNUSED(int y), UNUSED(monitor_t *m)) { }
void video_wait_for_buffer_monitor(UNUSED(monitor_t *m)) { }
/* clang-format on */

int
main(void)
{
    static monitor_t monitor;
    colorplus_t     *card;
    int              failures = 0;

    video_monitor_pending = &monitor;
    card                  = colorplus_device.init(&colorplus_device);
    if (card->cga.monitor != &monitor) {
        printf("the card has no monitor\n");
        failures++;
    }
    if (informed != &monitor) {
        printf("the monitor was not told which card it shows\n");
        failures++;
    }
    colorplus_device.close(card);
    printf("%d failures\n", failures);
    return failures != 0;
}
