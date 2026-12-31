# Beige: upstream's network tests.  (The SLiRP driver test that drove
# net_slirp.c with Beige ISP's scripted PPP client went with Beige ISP to its
# own project, BeigeEmu/Beige-ISP.)
if(BUILD_TESTING)
    # Upstream's RTL8139 and network queue tests.  Beige: they count on
    # --gc-sections to drop what they do not reach (network.c, the cards),
    # which PE linking does not do, so they do not link on Windows.
    if(NOT WIN32)
    add_executable(rtl8139_timer_tests rtl8139_timer_test.c ../../src/timer.c)
    target_include_directories(rtl8139_timer_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(rtl8139_timer_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(rtl8139_timer_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    beige_test_cpu_shim(rtl8139_timer_tests)
    add_test(NAME rtl8139_timer COMMAND rtl8139_timer_tests)

    add_executable(rtl8139_rx_tests rtl8139_rx_test.c)
    target_include_directories(rtl8139_rx_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(rtl8139_rx_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(rtl8139_rx_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME rtl8139_rx COMMAND rtl8139_rx_tests)

    find_package(PkgConfig REQUIRED)
    pkg_check_modules(NETWORK_TEST_SLIRP REQUIRED IMPORTED_TARGET slirp)
    add_executable(network_queue_tests network_queue_test.c)
    target_include_directories(network_queue_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(network_queue_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(network_queue_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(network_queue_tests PRIVATE PkgConfig::NETWORK_TEST_SLIRP)
    add_test(NAME network_queue COMMAND network_queue_tests)
    endif()

    add_executable(net_i8255x_tests net_i8255x_test.c)

    target_include_directories(net_i8255x_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )

    add_test(NAME net_i8255x COMMAND net_i8255x_tests)

    # The 3C503's interrupt lines and registers
    add_executable(net_3c503_tests net_3c503_test.c)
    target_include_directories(net_3c503_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(net_3c503_tests)
    add_test(NAME net_3c503 COMMAND net_3c503_tests)

    # The 3C501's transmits and receiver
    add_executable(net_3c501_tests net_3c501_test.c)
    target_include_directories(net_3c501_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(net_3c501_tests)
    add_test(NAME net_3c501 COMMAND net_3c501_tests)

    # The CS8900A, on its three boards
    add_executable(net_cs8900_tests net_cs8900_test.c)
    target_include_directories(net_cs8900_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(net_cs8900_tests)
    add_test(NAME net_cs8900 COMMAND net_cs8900_tests)

    # network.c lists every network card, but this test needs none of their code:
    # define an empty device for each name in the list.
    set(network_source ${PROJECT_SOURCE_DIR}/src/network/network.c)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${network_source})
    file(STRINGS ${network_source} network_device_lines REGEX "&[a-z0-9_]+_device")
    set(network_device_names)
    foreach(line IN LISTS network_device_lines)
        string(REGEX MATCH "&([a-z0-9_]+_device)" match "${line}")
        list(APPEND network_device_names ${CMAKE_MATCH_1})
    endforeach()
    list(REMOVE_DUPLICATES network_device_names)
    set(network_devices)
    foreach(name IN LISTS network_device_names)
        string(APPEND network_devices "const device_t ${name};\n")
    endforeach()
    file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/network_reset_devices.h CONTENT "${network_devices}")

    add_executable(network_reset_tests network_reset_test.c)

    target_include_directories(network_reset_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
        ${CMAKE_CURRENT_BINARY_DIR}
    )

    beige_test_cpu_shim(network_reset_tests)
    if(WIN32)
        target_link_libraries(network_reset_tests PRIVATE ws2_32)
    endif()
    add_test(NAME network_reset COMMAND network_reset_tests)

    # Beige: wake on LAN and flow control
    foreach(card rtl8139 via_rhine 3c90x dp83815 tulip)
        add_executable(${card}_wol_tests ${card}_wol_test.c)
        target_include_directories(${card}_wol_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        beige_test_cpu_shim(${card}_wol_tests)
        add_test(NAME ${card}_wol COMMAND ${card}_wol_tests)
    endforeach()

    # Beige: a pocket network card closes its network link once
    add_executable(net_pe2_close_tests net_pe2_close_test.c ../../src/network/net_dp8390.c)
    beige_test_cpu_shim(net_pe2_close_tests)
    add_test(NAME net_pe2_close COMMAND net_pe2_close_tests)
endif()
