cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(emu10k1_tests C)
    enable_testing()
endif()
# Beige: the tests include snd_emu10k1.c / snd_ac97_codec.c; link-time optimisation
# drops everything but what they call (the audiopci test's scheme), and
# emu10k1_test_stubs.c answers what the codec table's devices still reach.
foreach(t emu10k1_dsp ac97_slots)
    add_executable(${t}_tests ../${t}_test.c ../emu10k1_test_stubs.c)
    target_include_directories(${t}_tests PRIVATE ../../../src/include ../../../src/cpu
        ${PROJECT_BINARY_DIR}/src/include)
    target_compile_features(${t}_tests PRIVATE c_std_11)
    target_compile_definitions(${t}_tests PRIVATE RELEASE_BUILD)
    set_property(TARGET ${t}_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    target_compile_options(${t}_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>)
    target_link_options(${t}_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>)
endforeach()
target_link_libraries(emu10k1_dsp_tests PRIVATE m)
add_test(NAME Sound.emu10k1_dsp COMMAND emu10k1_dsp_tests)
add_test(NAME Sound.ac97_slots COMMAND ac97_slots_tests)
