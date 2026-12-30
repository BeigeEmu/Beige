cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(emu8k_test_project C)
    enable_testing()
endif()
# The test includes snd_emu8k.c and stands in for the few calls its engine makes;
# link-time optimisation drops the rest, so no machine is needed.
add_executable(emu8k_idle_tests ../emu8k_idle_test.c)
target_include_directories(emu8k_idle_tests PRIVATE ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(emu8k_idle_tests PRIVATE c_std_11)
target_compile_definitions(emu8k_idle_tests PRIVATE RELEASE_BUILD)
set_property(TARGET emu8k_idle_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(emu8k_idle_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(emu8k_idle_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME Sound.emu8k_idle COMMAND emu8k_idle_tests)
