if(BUILD_TESTING)
    add_executable(bios_override_test bios_override_test.c ../../src/mem/bios_override.c)
    target_include_directories(bios_override_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME bios_override_test COMMAND bios_override_test)

    add_executable(rom_images_test rom_images_test.c)
    target_include_directories(rom_images_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME rom_images_test COMMAND rom_images_test)

    add_executable(remap_top_test remap_top_test.c)
    set_property(TARGET remap_top_test PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    beige_test_cpu_shim(remap_top_test)
    target_include_directories(remap_top_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(remap_top_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(remap_top_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME remap_top_test COMMAND remap_top_test)

    add_executable(row_boundary_test row_boundary_test.c)
    target_include_directories(row_boundary_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(row_boundary_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(row_boundary_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    add_test(NAME row_boundary_test COMMAND row_boundary_test)

    add_executable(mmu_translation_tests
        mmu_translation_test.cpp
        ../../src/mem/mem.c
    )
    beige_test_cpu_shim(mmu_translation_tests)
    target_include_directories(mmu_translation_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(mmu_translation_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(mmu_translation_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(mmu_translation_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(mmu_translation_tests)

    find_package(Threads REQUIRED)
    add_executable(phys_read_thread_test phys_read_thread_test.c)
    beige_test_cpu_shim(phys_read_thread_test)
    target_include_directories(phys_read_thread_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(phys_read_thread_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        # The test includes mem.c, where Clang warns that the inline
        # mem_phys_written() calls a static function; the warning is about
        # mem.c's layout, not about the test.
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
    )
    target_link_options(phys_read_thread_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(phys_read_thread_test PRIVATE Threads::Threads)
    add_test(NAME phys_read_thread_test COMMAND phys_read_thread_test)

    add_executable(phys_write_thread_test phys_write_thread_test.c)
    beige_test_cpu_shim(phys_write_thread_test)
    target_include_directories(phys_write_thread_test PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(phys_write_thread_test PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        # As for phys_read_thread_test: the warning is about mem.c's layout.
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-static-in-inline>
    )
    target_link_options(phys_write_thread_test PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    target_link_libraries(phys_write_thread_test PRIVATE Threads::Threads)
    add_test(NAME phys_write_thread_test COMMAND phys_write_thread_test)
endif()
if(BUILD_TESTING)
    # mem.c calls much of the emulator the tests never reach: link-time
    # optimisation drops it (MinGW's ld wants every referenced symbol).
    set_target_properties(mmu_translation_tests phys_read_thread_test phys_write_thread_test
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()
