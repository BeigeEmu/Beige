cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ds1_tests C)
    enable_testing()
endif()
# The test includes snd_ds1.c and stands in for the few calls its engine makes;
# link-time optimisation drops the rest, so no machine is needed.
add_executable(ds1_src_tests ../ds1_src_test.c)
target_include_directories(ds1_src_tests PRIVATE ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(ds1_src_tests PRIVATE c_std_11)
target_compile_definitions(ds1_src_tests PRIVATE RELEASE_BUILD)
set_property(TARGET ds1_src_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(ds1_src_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(ds1_src_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME Sound.ds1_src COMMAND ds1_src_tests)
