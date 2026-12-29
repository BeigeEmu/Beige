cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(sonicvibes_test_project C)
    enable_testing()
endif()
# The test includes snd_sonicvibes.c and stands in for the few calls its engine makes;
# link-time optimisation drops the rest, so no machine is needed.
add_executable(sonicvibes_tests ../sonicvibes_test.c)
target_include_directories(sonicvibes_tests PRIVATE ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(sonicvibes_tests PRIVATE c_std_11)
target_compile_definitions(sonicvibes_tests PRIVATE RELEASE_BUILD)
set_property(TARGET sonicvibes_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(sonicvibes_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(sonicvibes_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME Sound.sonicvibes COMMAND sonicvibes_tests)
