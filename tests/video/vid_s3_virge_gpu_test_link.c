/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The rest of the emulator, as far as vid_s3_virge_gpu_test.c's
 *          copy of vid_s3_virge.c names it: kept apart from the other
 *          stubs, which include the emulator's headers.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * The rest of the device: vid_s3_virge.c's register, SVGA, PCI and thread
 * code is linked but never run by the test (it drives only the 3D engine's
 * batch functions), so these stand in for the emulator's symbols. A data
 * symbol is a zeroed block; a function says which it is and aborts.
 */
#define STUB_DATA(n) unsigned char n[4096] __attribute__((aligned(64)));
#define STUB_FUNC(n)                                                    \
    void n(void);                                                       \
    void n(void)                                                        \
    {                                                                   \
        fprintf(stderr, "S3 ViRGE GPU test: %s called\n", #n);          \
        abort();                                                        \
    }


void
always_log(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

STUB_DATA(cpu_states)
#ifndef VIRGE_PLAIN_TEST
STUB_DATA(cpuclock)
STUB_DATA(tsc)
#endif
STUB_FUNC(ddc_close)
STUB_FUNC(ddc_init)
STUB_FUNC(debug_cmd_set_device_hook)
STUB_FUNC(device_get_bios_flags)
STUB_FUNC(device_get_bios_local)
STUB_FUNC(device_get_config_bios)
STUB_FUNC(device_get_config_int)
STUB_FUNC(device_get_config_string)
STUB_FUNC(dma_bm_read)
STUB_FUNC(fatal)
STUB_FUNC(i2c_gpio_close)
STUB_FUNC(i2c_gpio_get_bus)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(i2c_gpio_get_scl)
#endif
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(i2c_gpio_get_sda)
#endif
STUB_FUNC(i2c_gpio_init)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(i2c_gpio_set)
#endif
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(io_removehandler)
#endif
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(io_sethandler)
#endif
STUB_FUNC(mem_mapping_add)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(mem_mapping_disable)
#endif
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(mem_mapping_set_addr)
#endif
STUB_FUNC(mem_mapping_set_handler)
STUB_FUNC(mem_mapping_set_write_l_run)
STUB_FUNC(pci_add_card)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(pci_irq)
#endif
STUB_FUNC(rom_init)
STUB_FUNC(rom_present)
STUB_FUNC(svga_close)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(svga_in)
#endif
STUB_FUNC(svga_init)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(svga_out)
#endif
STUB_FUNC(svga_read_linear)
STUB_FUNC(svga_readl_linear)
STUB_FUNC(svga_readw_linear)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(svga_recalctimings)
#endif
STUB_FUNC(svga_render_15bpp_highres)
STUB_FUNC(svga_render_15bpp_lowres)
STUB_FUNC(svga_render_16bpp_highres)
STUB_FUNC(svga_render_16bpp_lowres)
STUB_FUNC(svga_render_24bpp_highres)
STUB_FUNC(svga_render_24bpp_lowres)
STUB_FUNC(svga_render_2bpp_highres)
STUB_FUNC(svga_render_2bpp_lowres)
STUB_FUNC(svga_render_2bpp_s3_highres)
STUB_FUNC(svga_render_2bpp_s3_lowres)
STUB_FUNC(svga_render_32bpp_highres)
STUB_FUNC(svga_render_32bpp_lowres)
STUB_FUNC(svga_render_8bpp_highres)
STUB_FUNC(svga_render_8bpp_lowres)
STUB_FUNC(svga_render_blank)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(svga_set_ramdac_type)
#endif
STUB_FUNC(svga_vert_int_active)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(svga_vert_int_crtc_write)
#endif
STUB_FUNC(svga_write_linear)
STUB_FUNC(svga_writel_linear)
STUB_FUNC(svga_writew_linear)
STUB_FUNC(thread_create_event)
STUB_FUNC(thread_create_named)
STUB_FUNC(thread_destroy_event)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(thread_reset_event)
#endif
STUB_FUNC(thread_wait)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(thread_wait_event)
#endif
STUB_FUNC(timer_add)
STUB_FUNC(timer_disable)
STUB_FUNC(timer_on_auto)
STUB_FUNC(tvp3026_conv_16to32)
#ifndef VIRGE_PLAIN_TEST
STUB_DATA(video_15to32)
#endif
#ifndef VIRGE_PLAIN_TEST
STUB_DATA(video_16to32)
#endif
STUB_FUNC(video_clamp_vram)
#ifndef VIRGE_PLAIN_TEST
STUB_FUNC(video_force_resize_set_monitor)
#endif
STUB_FUNC(video_inform_card)
STUB_FUNC(video_timing_update)
STUB_DATA(video_timing_generation)
STUB_DATA(video_monitor_pending)
STUB_FUNC(vinput_close)
STUB_FUNC(vinput_field_lines)
STUB_FUNC(vinput_field_period)
STUB_FUNC(vinput_init)
STUB_FUNC(vinput_line)
STUB_FUNC(vinput_next_field)
STUB_FUNC(vinput_width)
#ifndef VIRGE_PLAIN_TEST
STUB_DATA(xga_active)
#endif

/* The ViRGE's video decoder (vid_saa711x.c), never reached by the 3D engine. */
STUB_FUNC(saa711x_init_config)
STUB_FUNC(saa711x_set_source)
STUB_FUNC(saa711x_close)
STUB_FUNC(saa711x_reset)
STUB_FUNC(saa711x_output_ready)
STUB_FUNC(saa711x_init)
STUB_FUNC(saa711x_gpsw)
STUB_FUNC(saa711x_input_svideo)
STUB_FUNC(saa7110_width)
STUB_FUNC(saa7110_line)

/* and its TV tuner board (vid_tvmod.c) */
STUB_FUNC(tv_module_init)
STUB_FUNC(tv_module_close)
STUB_FUNC(tv_module_reset)
STUB_FUNC(tv_module_update)
STUB_FUNC(tv_module_add_tuner)
STUB_FUNC(tv_module_set_audio_proc)
STUB_FUNC(tv_module_set_socket)
STUB_FUNC(vinput_init_port)
STUB_FUNC(vinput_line_hum)
STUB_FUNC(vinput_src_open)
STUB_FUNC(vinput_src_close)

/* Beige: the new VGA core (vid_vga_core.c), only reached with virge->core set. */
STUB_FUNC(vgacore_catch_up)
STUB_FUNC(vgacore_char_cell)
STUB_FUNC(vgacore_close)
STUB_FUNC(vgacore_in)
STUB_FUNC(vgacore_init)
STUB_FUNC(vgacore_invalidate)
STUB_FUNC(vgacore_legacy_forced)
STUB_FUNC(vgacore_mark)
STUB_FUNC(vgacore_out)
STUB_FUNC(vgacore_read_at)
STUB_FUNC(vgacore_readl_at)
STUB_FUNC(vgacore_readw_at)
STUB_FUNC(vgacore_set_ramdac_type)
STUB_FUNC(vgacore_take_cycles)
STUB_FUNC(vgacore_write_at)
STUB_FUNC(vgacore_writel_at)
STUB_FUNC(vgacore_writew_at)

/* The PCI clock of the bus, for the reads the STB Velocity 3D charges */
double pci_timing;
