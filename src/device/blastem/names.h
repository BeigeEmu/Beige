/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Names BlastEm's functions and tables so that they cannot meet
 *          others in Beige (io_*, read_byte, warning).  The build puts this
 *          file before each of its sources; a new global function has to
 *          be added here.
 *
 *          GNU General Public License version 3 or later, see COPYING.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef BLASTEM_NAMES_H
#define BLASTEM_NAMES_H

#define chunk_size                       blastem_chunk_size
#define device_type_names                blastem_device_type_names
#define fatal_error                      blastem_fatal_error
#define find_gamepad                     blastem_find_gamepad
#define find_map_chunk                   blastem_find_map_chunk
#define get_interp_read_16               blastem_get_interp_read_16
#define get_interp_read_8                blastem_get_interp_read_8
#define get_interp_write_16              blastem_get_interp_write_16
#define get_interp_write_8               blastem_get_interp_write_8
#define get_native_pointer               blastem_get_native_pointer
#define get_native_write_pointer         blastem_get_native_write_pointer
#define get_scancode_bytes               blastem_get_scancode_bytes
#define init_68k_context                 blastem_init_68k_context
#define init_m68k_opts                   blastem_init_m68k_opts
#define init_vdp_context                 blastem_init_vdp_context
#define init_vdp_context_int             blastem_init_vdp_context_int
#define init_z80_context                 blastem_init_z80_context
#define init_z80_opts                    blastem_init_z80_opts
#define interp_read_direct_16            blastem_interp_read_direct_16
#define interp_read_direct_8             blastem_interp_read_direct_8
#define interp_read_fixed_16             blastem_interp_read_fixed_16
#define interp_read_fixed_8              blastem_interp_read_fixed_8
#define interp_read_func_16              blastem_interp_read_func_16
#define interp_read_func_8               blastem_interp_read_func_8
#define interp_read_indexed_16           blastem_interp_read_indexed_16
#define interp_read_indexed_8            blastem_interp_read_indexed_8
#define interp_read_map_16               blastem_interp_read_map_16
#define interp_read_map_8                blastem_interp_read_map_8
#define interp_write_direct_16           blastem_interp_write_direct_16
#define interp_write_direct_8            blastem_interp_write_direct_8
#define interp_write_func_16             blastem_interp_write_func_16
#define interp_write_func_8              blastem_interp_write_func_8
#define interp_write_ignored_16          blastem_interp_write_ignored_16
#define interp_write_ignored_8           blastem_interp_write_ignored_8
#define interp_write_indexed_16          blastem_interp_write_indexed_16
#define interp_write_indexed_8           blastem_interp_write_indexed_8
#define interp_write_map_16              blastem_interp_write_map_16
#define interp_write_map_8               blastem_interp_write_map_8
#define io_adjust_cycles                 blastem_io_adjust_cycles
#define io_control_write                 blastem_io_control_write
#define io_data_read                     blastem_io_data_read
#define io_data_write                    blastem_io_data_write
#define io_gamepad_down                  blastem_io_gamepad_down
#define io_gamepad_up                    blastem_io_gamepad_up
#define io_has_keyboard                  blastem_io_has_keyboard
#define io_keyboard_down                 blastem_io_keyboard_down
#define io_keyboard_up                   blastem_io_keyboard_up
#define io_mouse_down                    blastem_io_mouse_down
#define io_mouse_motion_absolute         blastem_io_mouse_motion_absolute
#define io_mouse_motion_relative         blastem_io_mouse_motion_relative
#define io_mouse_up                      blastem_io_mouse_up
#define io_next_interrupt                blastem_io_next_interrupt
#define io_port_gamepad_down             blastem_io_port_gamepad_down
#define io_port_gamepad_up               blastem_io_port_gamepad_up
#define io_run                           blastem_io_run
#define io_rx_read                       blastem_io_rx_read
#define io_sctrl_read                    blastem_io_sctrl_read
#define io_sctrl_write                   blastem_io_sctrl_write
#define io_set_gamepad                   blastem_io_set_gamepad
#define io_tx_write                      blastem_io_tx_write
#define keyoff                           blastem_keyoff
#define keyon                            blastem_keyon
#define lfo_pm_table                     blastem_lfo_pm_table
#define m68k_execute                     blastem_m68k_execute
#define m68k_instruction_fetch           blastem_m68k_instruction_fetch
#define m68k_reset                       blastem_m68k_reset
#define mix_colors                       blastem_mix_colors
#define mode4_address_map                blastem_mode4_address_map
#define mouse_check_ready                blastem_mouse_check_ready
#define mouse_delays                     blastem_mouse_delays
#define multitap_check_ready             blastem_multitap_check_ready
#define psg_adjust_master_clock          blastem_psg_adjust_master_clock
#define psg_free                         blastem_psg_free
#define psg_init                         blastem_psg_init
#define psg_run                          blastem_psg_run
#define psg_write                        blastem_psg_write
#define rate_table                       blastem_rate_table
#define read_byte                        blastem_read_byte
#define read_dma_value                   blastem_read_dma_value
#define read_word                        blastem_read_word
#define render_audio_adjust_clock        blastem_render_audio_adjust_clock
#define render_audio_source              blastem_render_audio_source
#define render_framebuffer_updated       blastem_render_framebuffer_updated
#define render_free_source               blastem_render_free_source
#define render_get_framebuffer           blastem_render_get_framebuffer
#define render_put_stereo_sample         blastem_render_put_stereo_sample
#define start_68k_context                blastem_start_68k_context
#define start_envelope                   blastem_start_envelope
#define store_key_event                  blastem_store_key_event
#define tms_map_color                    blastem_tms_map_color
#define vdp_adjust_cycles                blastem_vdp_adjust_cycles
#define vdp_check_update_sat_byte        blastem_vdp_check_update_sat_byte
#define vdp_control_port_read            blastem_vdp_control_port_read
#define vdp_control_port_write           blastem_vdp_control_port_write
#define vdp_control_port_write_pbc       blastem_vdp_control_port_write_pbc
#define vdp_cycles_to_frame_end          blastem_vdp_cycles_to_frame_end
#define vdp_data_port_read               blastem_vdp_data_port_read
#define vdp_data_port_read_pbc           blastem_vdp_data_port_read_pbc
#define vdp_data_port_write              blastem_vdp_data_port_write
#define vdp_data_port_write_pbc          blastem_vdp_data_port_write_pbc
#define vdp_dma_started                  blastem_vdp_dma_started
#define vdp_force_update_framebuffer     blastem_vdp_force_update_framebuffer
#define vdp_free                         blastem_vdp_free
#define vdp_hv_counter_read              blastem_vdp_hv_counter_read
#define vdp_int_ack                      blastem_vdp_int_ack
#define vdp_latch_hv                     blastem_vdp_latch_hv
#define vdp_next_hint                    blastem_vdp_next_hint
#define vdp_next_nmi                     blastem_vdp_next_nmi
#define vdp_next_vint                    blastem_vdp_next_vint
#define vdp_next_vint_z80                blastem_vdp_next_vint_z80
#define vdp_pbc_pause                    blastem_vdp_pbc_pause
#define vdp_reacquire_framebuffer        blastem_vdp_reacquire_framebuffer
#define vdp_reg_write                    blastem_vdp_reg_write
#define vdp_release_framebuffer          blastem_vdp_release_framebuffer
#define vdp_run_context                  blastem_vdp_run_context
#define vdp_run_context_full             blastem_vdp_run_context_full
#define vdp_run_dma_done                 blastem_vdp_run_dma_done
#define vdp_run_to_vblank                blastem_vdp_run_to_vblank
#define vdp_status                       blastem_vdp_status
#define vdp_test_port_select             blastem_vdp_test_port_select
#define vdp_test_port_write              blastem_vdp_test_port_write
#define warning                          blastem_warning
#define write_byte                       blastem_write_byte
#define write_cram_internal              blastem_write_cram_internal
#define write_word                       blastem_write_word
#define ym_address_write_part1           blastem_ym_address_write_part1
#define ym_address_write_part2           blastem_ym_address_write_part2
#define ym_adjust_cycles                 blastem_ym_adjust_cycles
#define ym_adjust_master_clock           blastem_ym_adjust_master_clock
#define ym_data_write                    blastem_ym_data_write
#define ym_enable_zero_offset            blastem_ym_enable_zero_offset
#define ym_free                          blastem_ym_free
#define ym_init                          blastem_ym_init
#define ym_init_tables                   blastem_ym_init_tables
#define ym_opl_wave                      blastem_ym_opl_wave
#define ym_output_sample                 blastem_ym_output_sample
#define ym_read_status                   blastem_ym_read_status
#define ym_reset                         blastem_ym_reset
#define ym_run                           blastem_ym_run
#define ym_run_envelope                  blastem_ym_run_envelope
#define ym_run_phase                     blastem_ym_run_phase
#define ym_run_timers                    blastem_ym_run_timers
#define ym_sine                          blastem_ym_sine
#define z80_adjust_cycles                blastem_z80_adjust_cycles
#define z80_assert_busreq                blastem_z80_assert_busreq
#define z80_assert_nmi                   blastem_z80_assert_nmi
#define z80_assert_reset                 blastem_z80_assert_reset
#define z80_clear_busreq                 blastem_z80_clear_busreq
#define z80_clear_reset                  blastem_z80_clear_reset
#define z80_clock_divider_updated        blastem_z80_clock_divider_updated
#define z80_execute                      blastem_z80_execute
#define z80_get_busack                   blastem_z80_get_busack
#define z80_invalidate_code_range        blastem_z80_invalidate_code_range
#define z80_io_read8                     blastem_z80_io_read8
#define z80_io_write8                    blastem_z80_io_write8
#define z80_options_free                 blastem_z80_options_free
#define z80_read_8                       blastem_z80_read_8
#define z80_run                          blastem_z80_run
#define z80_sync_cycle                   blastem_z80_sync_cycle
#define z80_write_8                      blastem_z80_write_8

#endif /* BLASTEM_NAMES_H */
