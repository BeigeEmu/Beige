cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(nsc_fdc_tests C)
    enable_testing()
    set(EMU_BUILD_NUM 0)
    configure_file(../../../src/include/beige/version.h.in
        ${CMAKE_CURRENT_BINARY_DIR}/include/beige/version.h)
endif()
include(../pc98_floppy.cmake)
add_pc98_floppy_test(nsc_fdc nsc_fdc_test.c)
target_compile_options(nsc_fdc_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-O1>)
