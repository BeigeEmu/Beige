/* Stubs for the rest of the card/emulator, not reached by nv3_pci_config_test.c.
 * Kept in a separate translation unit so the signatures need not match the headers. */

long always_log() { return 0; }
__thread void *cpu_cur_tls;
long ddc_close() { return 0; }
long ddc_init() { return 0; }
long debug_cmd_set_device_hook() { return 0; }
long device_get_bios_file() { return 0; }
long device_get_config_bios() { return 0; }
long device_get_config_int() { return 0; }
long dma_bm_read() { return 0; }
long fatal() { return 0; }
long i2c_gpio_close() { return 0; }
long i2c_gpio_get_bus() { return 0; }
long i2c_gpio_get_scl() { return 0; }
long i2c_gpio_get_sda() { return 0; }
long i2c_gpio_init() { return 0; }
long i2c_gpio_set() { return 0; }
long io_removehandler() { return 0; }
long io_sethandler() { return 0; }
long log_close() { return 0; }
long log_open() { return 0; }
long log_open_cyclic() { return 0; }
long mem_mapping_add() { return 0; }
long mem_mapping_disable() { return 0; }
long mem_mapping_enable() { return 0; }
long mem_mapping_set_addr() { return 0; }
long mem_mapping_set_handler() { return 0; }
long nv3_core_in() { return 0; }
long nv3_core_init() { return 0; }
long nv3_core_out() { return 0; }
long nv3_d3d_close() { return 0; }
long nv3_d3d_flush() { return 0; }
long nv3_d3d_init() { return 0; }
long nv3_d3d_reset() { return 0; }
long nv3_d3d_stats() { return 0; }
long nv3_d3d_sync() { return 0; }
long nv3_d3d_tex_dump() { return 0; }
long nv3_d3d_tex_dump_off() { return 0; }
unsigned int nv3_d3d_trace_left;
char nv3_image_fast[512];
unsigned int nv3_kick_trace_left;
unsigned int nv3_m2mf_trace_left;
long nv3_mmio_arbitrate_read() { return 0; }
long nv3_mmio_arbitrate_write() { return 0; }
unsigned int nv3_mmio_trace_hi;
unsigned int nv3_mmio_trace_left;
unsigned int nv3_mmio_trace_lo;
unsigned int nv3_notify_trace_left;
long nv3_pbus_rma_read() { return 0; }
long nv3_pbus_rma_write() { return 0; }
long nv3_pfb_init() { return 0; }
long nv3_pfb_read() { return 0; }
long nv3_pfifo_cache1_next() { return 0; }
long nv3_pfifo_cache1_slot() { return 0; }
long nv3_pfifo_dma_pusher_timer() { return 0; }
long nv3_pgraph_dump_methods() { return 0; }
long nv3_pgraph_init() { return 0; }
long nv3_pmc_clear_interrupts() { return 0; }
long nv3_pmc_init() { return 0; }
long nv3_pramdac_init() { return 0; }
long nv3_pramdac_set_core_clock() { return 0; }
long nv3_pramdac_set_pixel_clock() { return 0; }
long nv3_pstraps_init() { return 0; }
unsigned int nv3_push_trace_left;
long nv3_pvideo_draw() { return 0; }
long nv3_pvideo_init() { return 0; }
long nv3_ramin_read16() { return 0; }
long nv3_ramin_read32() { return 0; }
long nv3_ramin_read8() { return 0; }
long nv3_ramin_write16() { return 0; }
long nv3_ramin_write32() { return 0; }
long nv3_ramin_write8() { return 0; }
long nv3_render_dump_images() { return 0; }
long nv3_render_image_fast_arm() { return 0; }
long nv3_render_image_fast_reset() { return 0; }
long nv3_render_image_word() { return 0; }
unsigned int nv3_swm_trace_left;
int nv_do_log;
long nv_log() { return 0; }
long nv_log_set_device() { return 0; }
long nv_log_verbose_only() { return 0; }
long pci_add_card() { return 0; }
long rivatimer_destroy() { return 0; }
long rom_init() { return 0; }
long rom_present() { return 0; }
long svga_close() { return 0; }
long svga_conv_16to32() { return 0; }
long svga_in() { return 0; }
long svga_init() { return 0; }
long svga_lookup_lut_ram() { return 0; }
long svga_out() { return 0; }
long svga_read() { return 0; }
long svga_readl() { return 0; }
long svga_readw() { return 0; }
long svga_recalctimings() { return 0; }
long svga_render_15bpp_highres() { return 0; }
long svga_render_16bpp_highres() { return 0; }
long svga_render_32bpp_highres() { return 0; }
long svga_render_8bpp_highres() { return 0; }
long svga_render_8bpp_lowres() { return 0; }
long svga_write() { return 0; }
long svga_writel() { return 0; }
long svga_writew() { return 0; }
long timer_add() { return 0; }
long timer_disable() { return 0; }
long vgacore_close() { return 0; }
long vgacore_legacy_forced() { return 0; }
long vgacore_read() { return 0; }
long vgacore_readl() { return 0; }
long vgacore_readw() { return 0; }
long vgacore_write() { return 0; }
long vgacore_writel() { return 0; }
long vgacore_writew() { return 0; }
long video_inform_card() { return 0; }
void *video_monitor_pending;
unsigned int video_timing_generation;
long video_timing_update() { return 0; }
