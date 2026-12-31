# Console programs on Windows, so that a failed assert goes to stderr and ends the
# test, instead of opening a window that waits for a click.
set(CMAKE_WIN32_EXECUTABLE OFF)

# Weak stand-ins for the big lock, the processors' shared flags and the other
# machine-wide hooks production sources reach (common/cpu_lock_shim.c).
function(beige_test_cpu_shim target)
    target_sources(${target} PRIVATE ${PROJECT_SOURCE_DIR}/tests/common/cpu_lock_shim.c)
    target_include_directories(${target} PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
endfunction()

# The thread-local processor pointer of the hosts without a fixed TEB slot for
# it (common/cpu_cur_tls.c), and libm, which is a library of its own there.
if(NOT WIN32)
    add_library(beige_test_cpu_cur STATIC common/cpu_cur_tls.c)
    target_include_directories(beige_test_cpu_cur PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    link_libraries(beige_test_cpu_cur m)
endif()

add_subdirectory(acpi)
add_subdirectory(cdrom)
add_subdirectory(chipset)
add_subdirectory(cpu)
add_subdirectory(device)
add_subdirectory(disk)
add_subdirectory(video)
add_subdirectory(scsi)
add_subdirectory(mem)
add_subdirectory(usb)
if(BUILD_TESTING)
    add_subdirectory(game)
    add_subdirectory(floppy/pce)
    add_subdirectory(floppy/nsc)
    add_subdirectory(floppy/pc98)
    add_subdirectory(floppy/lifecycle)
    add_subdirectory(floppy/d88)
    add_subdirectory(floppy/imd)
    add_subdirectory(floppy/tape)
    add_subdirectory(machine/pc98)
    add_subdirectory(machine/bios_patch)
    add_subdirectory(machine/ts3x00)
    add_subdirectory(logging)
    add_subdirectory(printer)
    add_subdirectory(config/pc98)
    add_subdirectory(disk/pc98)
    add_subdirectory(disk/removable)
    add_subdirectory(dma/pc98)
    add_subdirectory(cpu/pc98)
    add_subdirectory(sound/pc98)
    add_subdirectory(sound/pc98_118)
    add_subdirectory(sound/ct2720)
    add_subdirectory(sound/sb_dsp_timer)
    add_subdirectory(sound/gus)
    add_subdirectory(sound/imfc)
    add_subdirectory(sound/audiopci)
    add_subdirectory(sound/ds1)
    add_subdirectory(sound/sonicvibes)
    add_subdirectory(sound/emu8k)
    add_subdirectory(sound/emu10k1)
    add_subdirectory(sound/mpu_pc98)
    add_subdirectory(sound/midi_handlers)
    add_subdirectory(sound/loopback)
    add_subdirectory(sound/source_clock)
    add_subdirectory(device/pit_refresh)
    add_subdirectory(vnc)
endif()
add_subdirectory(pcmcia)
add_subdirectory(modem)
add_subdirectory(network)
add_subdirectory(soundcanvas)
add_subdirectory(utils)

if(BUILD_TESTING)
    # The real JX floppy path, compiled as C: drive layer, bitstream engine,
    # IMG format, the uPD765 and its fdd_ctrl_t adapter. Host services are
    # renamed below and supplied by floppy/pcjx_floppy_shim.c (inert ones) and
    # floppy/pcjx_floppy_test.cpp (the ones the tests observe), so they cannot
    # clash with the board test's stubs in the same executable.
    add_library(pcjx_floppy_engine OBJECT
        ../src/floppy/fdd.c
        ../src/floppy/fdc_common_upd765.c
        ../src/floppy/fdc_common_ctrl.c
        floppy/pcjx_floppy_shim.c
        ../src/floppy/fdd_86f.c
        ../src/floppy/fdd_img.c
        ../src/utils/fifo.c
        ../src/utils/crc.c
    )
    target_include_directories(pcjx_floppy_engine PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pcjx_floppy_engine PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_compile_definitions(pcjx_floppy_engine PRIVATE
        tsc=pcjx_floppy_tsc TIMER_USEC=pcjx_floppy_TIMER_USEC
        timer_enable=pcjx_floppy_timer_enable timer_disable=pcjx_floppy_timer_disable
        timer_add=pcjx_floppy_timer_add random_generate=pcjx_floppy_random_generate
        fatal=pcjx_floppy_fatal pclog=pcjx_floppy_pclog pclog_ex=pcjx_floppy_pclog_ex
        plat_fopen=pcjx_floppy_plat_fopen path_get_extension=pcjx_floppy_path_get_extension
        floppy_ioctl_read_sector=pcjx_floppy_floppy_ioctl_read_sector
        floppy_ioctl_write_sector=pcjx_floppy_floppy_ioctl_write_sector
        floppy_ioctl_close=pcjx_floppy_floppy_ioctl_close
        # cpu_state is cpu_states[0] here, never a TLS lookup.
        CPU_FX cpu_states=pcjx_floppy_cpu_states
        timer_target=pcjx_floppy_timer_target
        isa_cycles=pcjx_floppy_isa_cycles is486=pcjx_floppy_is486
        machine=pcjx_floppy_machine machines=pcjx_floppy_machines
        machine_is_pcjx=pcjx_floppy_machine_is_pcjx
        machine_getname=pcjx_floppy_machine_getname
        machine_ps2_8086_init=pcjx_floppy_machine_ps2_8086_init
        machine_at_if386sx_init=pcjx_floppy_machine_at_if386sx_init
        picint_common=pcjx_floppy_picint_common
        dma_set_drq=pcjx_floppy_dma_set_drq dma_get_drq=pcjx_floppy_dma_get_drq
        dma_channel_read=pcjx_floppy_dma_channel_read
        dma_channel_write=pcjx_floppy_dma_channel_write
        dma_mode=pcjx_floppy_dma_mode
        ui_sb_update_icon=pcjx_floppy_ui_sb_update_icon
        ui_sb_update_icon_write=pcjx_floppy_ui_sb_update_icon_write
        ui_sb_update_icon_state=pcjx_floppy_ui_sb_update_icon_state
        ui_sb_update_icon_wp=pcjx_floppy_ui_sb_update_icon_wp
        io_sethandler=pcjx_floppy_io_sethandler
        io_removehandler=pcjx_floppy_io_removehandler
        fdd_tape_present=pcjx_floppy_fdd_tape_present
        fdd_tape_track0=pcjx_floppy_fdd_tape_track0
        fdd_tape_get_flags=pcjx_floppy_fdd_tape_get_flags
        fdd_tape_step=pcjx_floppy_fdd_tape_step
        fdd_tape_init=pcjx_floppy_fdd_tape_init
        fdd_tape_eject=pcjx_floppy_fdd_tape_eject
        fdd_audio_get_seek_time=pcjx_floppy_fdd_audio_get_seek_time
        fdd_audio_set_motor_enable=pcjx_floppy_fdd_audio_set_motor_enable
        fdd_audio_play_multi_track_seek=pcjx_floppy_fdd_audio_play_multi_track_seek
    )
    add_executable(pcjx_tests
        machine/pcjx_test.cpp
        floppy/pcjx_floppy_test.cpp
        ../src/machine/m_pcjx_scancodes.c
        ../src/ppi.c
        ../src/video/video.c
        $<TARGET_OBJECTS:pcjx_floppy_engine>
    )
    target_include_directories(pcjx_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pcjx_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(pcjx_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    # The tests include whole board, video and floppy sources whose unused
    # parts (machine init, image format loaders, the FDC card list...) refer
    # to the rest of the emulator. ELF ld drops them with --gc-sections
    # without a word; PE ld (MinGW) reports their undefined symbols first.
    # Link-time optimisation removes them before the final link, as the PC-98
    # floppy harness does.
    set_property(TARGET pcjx_floppy_engine pcjx_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    target_link_libraries(pcjx_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(pcjx_tests)

    # The FDC Read ID and IMG track tests drive the same engine through a
    # PC/XT and a PC/AT controller (floppy/floppy_engine.h has the renames).
    foreach(floppy_test fdc_read_id img_track fdc_three)
        add_executable(${floppy_test}_tests
            floppy/${floppy_test}_test.cpp
            $<TARGET_OBJECTS:pcjx_floppy_engine>
        )
        target_include_directories(${floppy_test}_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(${floppy_test}_tests PRIVATE
            $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        )
        target_link_options(${floppy_test}_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        set_property(TARGET ${floppy_test}_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        target_link_libraries(${floppy_test}_tests PRIVATE GTest::gtest_main)
        gtest_discover_tests(${floppy_test}_tests)
    endforeach()
endif()
