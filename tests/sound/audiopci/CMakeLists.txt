cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(audiopci_tests C)
    enable_testing()
endif()
# The test includes snd_audiopci.c; link-time optimisation drops everything but
# the register handlers it calls, so no machine stubs are needed.
add_executable(audiopci_src_tests ../audiopci_src_test.c)
target_include_directories(audiopci_src_tests PRIVATE ../../../src/include ../../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include)
target_compile_features(audiopci_src_tests PRIVATE c_std_11)
target_compile_definitions(audiopci_src_tests PRIVATE RELEASE_BUILD)
set_property(TARGET audiopci_src_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
target_compile_options(audiopci_src_tests PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
target_link_options(audiopci_src_tests PRIVATE
    $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
    $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
add_test(NAME Sound.audiopci_src COMMAND audiopci_src_tests)
