/*
 * Beige: what the parts of vid_oak_spitfire_video.c that vid_oak_spitfire_video_test.c does not run
 * (the capture port, the tuner, the board's I2C parts) call. In a file of its own, without the
 * headers, so that one form does for them all; none may be reached.
 */
#include <stdlib.h>

#define STUB(name) void name(void) { abort(); }

STUB(debug_cmd_set_device_hook)
STUB(device_get_config_int)
STUB(device_get_config_string)
STUB(i2c_gpio_get_bus)
STUB(i2c_removehandler)
STUB(i2c_sethandler)
STUB(pclog)
STUB(saa711x_close)
STUB(saa711x_init)
STUB(saa711x_input)
STUB(saa711x_input_svideo)
STUB(saa711x_output_ready)
STUB(saa711x_set_source)
STUB(spitfire_log)
STUB(spitfire_log_level)
STUB(spitfire_mark)
STUB(spitfire_set_log_level)
STUB(spitfire_update_irq)
STUB(tda8425_close)
STUB(tda8425_init)
STUB(tea6320_close)
STUB(tea6320_init)
STUB(tea6320_output)
STUB(timer_add)
STUB(timer_disable)
STUB(timer_on_auto)
STUB(tv_module_add_tuner)
STUB(tv_module_close)
STUB(tv_module_init)
STUB(tv_module_set_audio_proc)
STUB(tv_module_tuner)
STUB(tv_module_update)
STUB(tvtuner_set_afc_idle)
STUB(vgacore_vretrace)
STUB(vinput_close)
STUB(vinput_field)
STUB(vinput_field_lines)
STUB(vinput_field_period)
STUB(vinput_init_port)
STUB(vinput_is_pal)
STUB(vinput_line)
STUB(vinput_next_field)
STUB(vinput_set_source)
STUB(vinput_width)

/* The Warp 5's 3D engine, which a page flip can start: reached, with nothing to do. */
void
spitfire_3d_flipped(void)
{
}
