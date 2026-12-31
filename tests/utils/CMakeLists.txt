if(BUILD_TESTING)
    add_executable(ini_tests
        ini_test.cpp
        ../../src/utils/ini.c
    )

    target_include_directories(ini_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(ini_tests PRIVATE GTest::gtest_main)

    # Beige: the microcode updates BeigeBIOS finds in an image.
    file(GLOB BIOS_ID_SOURCES ${PROJECT_SOURCE_DIR}/src/bios_id/bid_*.c)
    add_executable(bios_id_microcode_tests bios_id_microcode_test.cpp ${BIOS_ID_SOURCES})
    target_include_directories(bios_id_microcode_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/bios_id)
    target_link_libraries(bios_id_microcode_tests PRIVATE GTest::gtest_main)

    # Beige: the speed light's estimate alone.
    add_executable(hostspeed_estimate_tests
        hostspeed_estimate_test.cpp
        ../../src/hostspeed_estimate.c
    )
    target_include_directories(hostspeed_estimate_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(hostspeed_estimate_tests PRIVATE GTest::gtest_main)
    add_executable(path_tests path_test.cpp)
    target_include_directories(path_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include)
    target_link_libraries(path_tests PRIVATE GTest::gtest_main)

    add_executable(pc_block_tests
        pc_block_test.cpp
    )

    target_include_directories(pc_block_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
    )
    target_link_libraries(pc_block_tests PRIVATE GTest::gtest_main)

    add_executable(runctl_pacing_tests
        runctl_pacing_test.c
        ../../src/runctl.c
    )
    target_include_directories(runctl_pacing_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Runctl.SmallToLargeBlocks COMMAND runctl_pacing_tests small)
    add_test(NAME Runctl.LargeToSmallBlocks COMMAND runctl_pacing_tests large)
    add_test(NAME Runctl.SyncNesting COMMAND runctl_pacing_tests sync)
    add_test(NAME Runctl.AutomationClaim COMMAND runctl_pacing_tests claim)

    add_executable(nvr_weekday_tests nvr_weekday_test.c)
    target_include_directories(nvr_weekday_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Nvr.Weekday COMMAND nvr_weekday_tests)

    add_executable(media_tests
        media_test.c
        ../../src/media.c
        ../../src/utils/media_series.c
    )
    target_include_directories(media_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Media.Dispatch COMMAND media_tests)

    add_executable(media_series_tests
        media_series_test.c
        ../../src/utils/media_series.c
    )
    target_include_directories(media_series_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Media.Series COMMAND media_series_tests)

    # Beige: the port handler lists of io.c, the file itself with stand-ins.
    add_executable(io_handlers_tests io_handlers_test.c)
    beige_test_cpu_shim(io_handlers_tests)
    add_test(NAME Io.Handlers COMMAND io_handlers_tests)
    set_tests_properties(Io.Handlers PROPERTIES TIMEOUT 60)

    add_executable(random_tests
        random_test.cpp
        ../../src/utils/random.c
    )

    target_include_directories(random_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
    )
    target_link_libraries(random_tests PRIVATE GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(bios_id_microcode_tests)
    gtest_discover_tests(hostspeed_estimate_tests)
    gtest_discover_tests(ini_tests)
    gtest_discover_tests(path_tests)
    gtest_discover_tests(pc_block_tests)
    gtest_discover_tests(random_tests)
endif()
