cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(joystick_cobra_tests C)
    enable_testing()
endif()

add_executable(joystick_cobra_tests joystick_cobra_test.c)
target_include_directories(joystick_cobra_tests PRIVATE ../../src/include)
target_compile_features(joystick_cobra_tests PRIVATE c_std_11)
add_test(NAME joystick_cobra COMMAND joystick_cobra_tests)

# Beige: changing the joysticks while the machine runs.
add_executable(gameport_live_tests
    gameport_live_test.c
    ../../src/game/joystick_ch_flightstick_pro.c
    ../../src/game/joystick_cobra.c
    ../../src/game/joystick_gravis_grip.c
    ../../src/game/joystick_logitech_adi.c
    ../../src/game/joystick_megadrive.c
    ../../src/game/joystick_standard.c
    ../../src/game/joystick_sw_pad.c
    ../../src/game/joystick_tm_fcs.c
    ../../src/game/joystick_usb.c
    ../../src/usb/usb_gamepad.c
)
if(WIN32)
    target_sources(gameport_live_tests PRIVATE ../common/cpu_cur_tls.c)
endif()
target_include_directories(gameport_live_tests PRIVATE
    ../../src/include
    ../../src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
add_test(NAME Game.gameport_live COMMAND gameport_live_tests)
