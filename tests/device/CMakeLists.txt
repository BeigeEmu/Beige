if(BUILD_TESTING)
    add_executable(port_6x_failsafe_tests port_6x_failsafe_test.c)
    target_include_directories(port_6x_failsafe_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME port_6x_failsafe COMMAND port_6x_failsafe_tests)
endif()

if(BUILD_TESTING)
    add_subdirectory(pc98)
    add_executable(cartridge_tests
        cartridge_test.cpp
        ../../src/device/cart_media.c
        ../../src/device/cart_mindset.c
        ../../src/device/cart_pcjr.c
        ../../src/device/cart_teradrive.c
    )

    target_include_directories(cartridge_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(cartridge_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(cartridge_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(cartridge_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(cartridge_tests)
endif()

if(BUILD_TESTING)
    add_executable(mouse_microtouch_tests
        mouse_microtouch_test.cpp
        ../../src/device/mouse_microtouch_touchscreen.c
        ../../src/device/serial_backend.c
        ../../src/device/serial_host.c
        ../../src/utils/fifo8.c
    )
    target_compile_definitions(mouse_microtouch_tests PRIVATE IS_TEST)
    target_include_directories(mouse_microtouch_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(mouse_microtouch_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(mouse_microtouch_tests)
endif()

if(BUILD_TESTING)
    add_executable(kbc_vectra_tests kbc_vectra_test.cpp)
    target_link_libraries(kbc_vectra_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(kbc_vectra_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_sixpak286_tests isamem_sixpak286_test.c)
    target_include_directories(isamem_sixpak286_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_sixpak286 COMMAND isamem_sixpak286_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_everex_tests
        isamem_everex_test.c
        ../../src/mem/nmc93cxx.c
    )
    target_include_directories(isamem_everex_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_everex COMMAND isamem_everex_tests)
endif()

if(BUILD_TESTING)
    add_executable(isamem_iab_tests isamem_iab_test.c)
    add_test(NAME isamem_iab COMMAND isamem_iab_tests)
    add_executable(isamem_iab_glue_tests isamem_iab_glue_test.c)
    target_include_directories(isamem_iab_glue_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME isamem_iab_glue COMMAND isamem_iab_glue_tests)
endif()

if(BUILD_TESTING)
    add_executable(ibm_pc700_power_tests
        ibm_pc700_power_test.cpp
        ../../src/device/ibm_pc700_power.c
    )

    target_include_directories(ibm_pc700_power_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(ibm_pc700_power_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(ibm_pc700_power_tests)
endif()

if(BUILD_TESTING)
    add_executable(mouse_backlog_tests
        mouse_backlog_test.cpp
        ../../src/device/mouse.c
        ../../src/device/mouse_ps2.c
    )
    target_include_directories(mouse_backlog_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(mouse_backlog_tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(mouse_backlog_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    target_link_libraries(mouse_backlog_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(mouse_backlog_tests)
endif()

# Beige: the AT clock's alarm across a sync with the host's clock.
if(BUILD_TESTING)
    add_executable(nvr_alarm_tests nvr_alarm_test.c)
    target_include_directories(nvr_alarm_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Nvr.Alarm COMMAND nvr_alarm_tests)
endif()

if(BUILD_TESTING)
    # SDA of the GPIO I2C host as a master sees it (i2c_gpio.c).
    add_executable(i2c_gpio_tests i2c_gpio_test.c)
    target_include_directories(i2c_gpio_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME I2c.Gpio COMMAND i2c_gpio_tests)
endif()

# The PS/2 mouse's reset command and its self-test (mouse_ps2.c, kbc_at_dev.c).
if(BUILD_TESTING)
    add_executable(mouse_ps2_reset_tests mouse_ps2_reset_test.c)
    target_include_directories(mouse_ps2_reset_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mouse.PS2Reset COMMAND mouse_ps2_reset_tests)
endif()

# The keyboard controller's delayed interrupts, D2h/D3h, and its answer for an
# auxiliary port with nothing on it (kbc_at_ctrl.c).
if(BUILD_TESTING)
    add_executable(kbc_irq_tests kbc_irq_test.c ../../src/timer.c)
    target_include_directories(kbc_irq_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(kbc_irq_tests PRIVATE -O2 -ffunction-sections -fdata-sections)
    target_link_options(kbc_irq_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    add_test(NAME Kbc.Irq COMMAND kbc_irq_tests)
endif()

if(BUILD_TESTING)
    # Whose settings a device's init reads after it added other devices (device.c).
    add_executable(device_context_tests device_context_test.c)
    target_include_directories(device_context_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(device_context_tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(device_context_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    set_property(TARGET device_context_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    add_test(NAME Device.Context COMMAND device_context_tests)
endif()

if(BUILD_TESTING)
    # NAND flash backed by a file (nand.c).
    add_executable(nand_tests nand_test.c)
    target_compile_definitions(nand_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
    target_include_directories(nand_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(nand_tests)
    target_link_libraries(nand_tests PRIVATE minivhd)
    add_test(NAME nand COMMAND nand_tests)
endif()

if(BUILD_TESTING)
    # The M-Systems DiskOnChip (diskonchip.c) and what is in a new one
    # (diskonchip_format.c).
    foreach(DOC_TEST diskonchip diskonchip_format)
        add_executable(${DOC_TEST}_tests ${DOC_TEST}_test.c)
        target_compile_definitions(${DOC_TEST}_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
        target_include_directories(${DOC_TEST}_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        beige_test_cpu_shim(${DOC_TEST}_tests)
        target_link_libraries(${DOC_TEST}_tests PRIVATE minivhd)
        add_test(NAME ${DOC_TEST} COMMAND ${DOC_TEST}_tests)
    endforeach()
endif()

if(BUILD_TESTING)
    # The ISA ROM cards, with ROM files and DiskOnChips (isarom.c). rom.c has
    # more in it than the cards need.
    add_executable(isarom_tests isarom_test.c ${PROJECT_SOURCE_DIR}/src/mem/bios_override.c)
    target_compile_definitions(isarom_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
    target_include_directories(isarom_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(isarom_tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(isarom_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    beige_test_cpu_shim(isarom_tests)
    target_link_libraries(isarom_tests PRIVATE minivhd)
    add_test(NAME isarom COMMAND isarom_tests)
endif()

if(BUILD_TESTING)
    # The PIT without the timer event of a rising edge no counter looks at (pit.c).
    # Relies on the linker leaving out the parts of pit.c it does not call.
    add_executable(pit_edge_tests pit_test.c ../../src/timer.c)
    beige_test_cpu_shim(pit_edge_tests)
    set_target_properties(pit_edge_tests PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
    target_include_directories(pit_edge_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(pit_edge_tests PRIVATE -O2 -ffunction-sections -fdata-sections)
    target_link_options(pit_edge_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    if(UNIX)
        target_link_libraries(pit_edge_tests PRIVATE m)
    endif()
    add_test(NAME Pit.RisingEdge COMMAND pit_edge_tests)
endif()

if(BUILD_TESTING)
    add_executable(alr_panel_load_tests alr_panel_load_test.c)
    target_include_directories(alr_panel_load_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME alr_panel_load COMMAND alr_panel_load_tests)
endif()
