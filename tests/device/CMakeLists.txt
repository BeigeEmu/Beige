if(BUILD_TESTING)
    # Beige: pc98/ (pc98_mouse_tests) is left out. Its test came with upstream PR 9425 and calls
    # pc98_ppi8255_init()/pc98_i8251_init() from src/device/pc98_ppi8255.c and pc98_i8251.c, which Beige's PC-98
    # code (src/machine/m_pc98.c on src/ppi.c) never had; upstream's later version of the test needs its
    # mouse_logibus.c instead. With it listed, a configure with BUILD_TESTING=ON failed on the missing sources.
    # add_subdirectory(pc98)
    add_executable(cartridge_tests
        cartridge_test.cpp
        ../../src/device/cartridge.c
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
