#
# Beige    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the Beige distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2021-2026 Jasmine Iwanek.
#

cmake_minimum_required(VERSION 3.16)

cmake_policy(SET CMP0091 NEW)
cmake_policy(SET CMP0079 NEW)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)

set(CMAKE_CONFIGURATION_TYPES "Debug;Release;UltraDebug;Optimized" CACHE STRING "")

if(NOT DEFINED QT OR QT)
    list(APPEND VCPKG_MANIFEST_FEATURES "qt-ui")
endif()

# OpenAL is always built; the old OPENAL option is obsolete and ignored.
list(APPEND VCPKG_MANIFEST_FEATURES "openal")

project(Beige
    VERSION 0.3.8
    DESCRIPTION "Emulator of x86-based systems"
    HOMEPAGE_URL "https://beige.net"
    LANGUAGES C CXX)

if (NOT (CMAKE_SIZEOF_VOID_P STREQUAL "8"))
    message(FATAL_ERROR "Only 64-bit builds are supported.")
endif()

if (CMAKE_C_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    message(FATAL_ERROR "Big-endian builds are not supported.")
endif()

# Make the build directory ignore itself in git, regardless of its name
if(NOT CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR AND NOT EXISTS "${CMAKE_BINARY_DIR}/.gitignore")
    file(WRITE "${CMAKE_BINARY_DIR}/.gitignore" "*\n")
endif()

include(CPack)
include(CMakeDependentOption)
include(FetchContent)

# Basic build options
if(VCPKG_TOOLCHAIN)
    # For vcpkg builds we have to respect the linking method used by the
    # specified triplet.
    set(NO_STATIC_OPTION ON)
    if(VCPKG_TARGET_TRIPLET MATCHES "-static$")
        # `-static` triplet, use static linking
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        set(STATIC_BUILD ON)
    elseif(VCPKG_TARGET_TRIPLET MATCHES "-static-md$")
        # `-static-md` triplet, use static linking with dynamic CRT
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        set(STATIC_BUILD ON)
    else()
        # Regular triplet, use dynamic linking
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        set(STATIC_BUILD OFF)
    endif()
endif()

if(WIN32)
    # Prefer static builds on Windows
    set(PREFER_STATIC ON)

    # Default value for the `WIN32` target property, which specifies whether
    # to build the application for the Windows GUI or console subsystem
    option(CMAKE_WIN32_EXECUTABLE "Build a Windows GUI executable" ON)
else()
    # Prefer dynamic builds everywhere else
    set(PREFER_STATIC OFF)
endif()

if(APPLE)
    option(CMAKE_MACOSX_BUNDLE "Build a macOS bundle (.app)" ON)
endif()

if(NOT NO_STATIC_OPTION)
    if(PREFER_STATIC)
        option(STATIC_BUILD "Static build" ON)
    else()
        option(STATIC_BUILD "Static build" OFF)
    endif()
endif()

# zlib 1.4+ ships a CMake config package in which ZLIB::ZLIB is the shared
# library and ZLIB::ZLIBSTATIC the static one. With config mode preferred,
# every find_package(ZLIB) (ours and the ones inside FindPNG etc.) would
# then link libz-1.dll. Define ZLIB::ZLIB up front as the static library;
# the zlib config and FindZLIB both leave an existing ZLIB::ZLIB alone.
if(STATIC_BUILD AND MINGW)
    # Beige: CONFIG only. With zlib 1.3 (no config package, MSYS2 today) a plain
    # find_package() fell back to FindZLIB here, before the static library
    # suffixes are set, and cached libz.dll.a for every later find_package(ZLIB).
    find_package(ZLIB CONFIG COMPONENTS static QUIET)
    if(TARGET ZLIB::ZLIBSTATIC AND NOT TARGET ZLIB::ZLIB)
        add_library(ZLIB::ZLIB INTERFACE IMPORTED)
        target_link_libraries(ZLIB::ZLIB INTERFACE ZLIB::ZLIBSTATIC)
    endif()
endif()

include(DetectTargetArch)
include(CompilerFlags)

# Optional features
#
#      Option       Description                                                  Def.
#      ------       -----------                                                  ----
option(RELEASE      "Release build"                                              OFF)
option(DYNAREC      "Dynamic recompiler"                                         ON)
option(RTMIDI       "RtMidi"                                                     ON)
option(FLUIDSYNTH   "FluidSynth"                                                 ON)
option(SOUNDCANVAS  "Roland Sound Canvas (88emu)"                                ON)
# Beige: libaaruformat built in (src/cdrom/libaaruformat); off, it is loaded at run time as before
option(AARU_STATIC  "Link libaaruformat (Aaru images) into the program"           ${WIN32})
option(VNC          "VNC renderer"                                               OFF)
option(MINITRACE    "Enable Chrome tracing using the modified minitrace library" OFF)
option(GDBSTUB      "Enable GDB stub server for debugging"                       OFF)
option(AUTOMATION   "Enable the automation control socket"                       OFF)
option(DEV_BRANCH   "Development branch"                                         OFF)
# Beige: TV/capture channel sources from media files, streams and capture devices
option(VINPUT_FFMPEG "TV channel sources through FFmpeg (files, IPTV, capture devices)" ON)
set(FFMPEG_ROOT "" CACHE PATH "FFmpeg install prefix to use first (a minimal static build: tools/build-ffmpeg-min.sh)")
option(DISCORD      "Discord Rich Presence support"                              ON)
option(ENABLE_PC98_LOG "Enable PC-98 diagnostics in logging builds"                OFF)
option(LIBASAN      "Enable compilation with the addresss sanitizer"             OFF)
option(QT           "Use the Qt-based user interface"                            ON)
if(HAIKU)
    option(HAIKU_NATIVE "Use the native Haiku (Be API) user interface"           OFF)
    if(HAIKU_NATIVE)
        set(QT OFF CACHE BOOL "Use the Qt-based user interface" FORCE)
    endif()
endif()
option(SDL2         "Use SDL2 instead of SDL3"                                   OFF)
option(SDL_UI       "SDL frontend: build the ImGui UI (status bar, later menus)" OFF)
option(TIMING_TESTS "Build the headless CPU timing instruments and run them with ctest" OFF)
option(BUILD_TESTING "Build the unit test suite"                                  OFF)
option(BEIGE_BUILD_BIOS_TESTER "BIOS identification and beigebios-scan"          ON)
option(BUILD_BENCHMARKS "Build performance benchmarks"                            OFF)

if(DEV_BRANCH)
    add_compile_definitions(PC98_EXPERIMENTAL)
endif()
option(POWERVR_PCX_DEV "PowerVR PCX: developer/test settings in the device" OFF)
option(ENABLE_VORTEX2_LOG "Enable Aureal Vortex 2 logging"                  OFF)

if(BUILD_TESTING)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)
endif()
if(BUILD_BENCHMARKS)
    find_package(benchmark CONFIG REQUIRED)
endif()
if(BUILD_TESTING OR BUILD_BENCHMARKS)
    add_subdirectory(tests)
endif()

# Optional sound backends, built when the platform provides them.
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|NetBSD|OpenBSD|FreeBSD|DragonFly)$")
    include(CheckIncludeFile)
    check_include_file("sys/audioio.h" HAVE_SYS_AUDIOIO_H)
    option(AUDIO4 "Use audio(4) as sound backend" ${HAVE_SYS_AUDIOIO_H})

    find_package(PkgConfig QUIET)
    set(SNDIO_DEFAULT OFF)
    if(PkgConfig_FOUND)
        pkg_check_modules(SNDIO_PROBE QUIET sndio)
        if(SNDIO_PROBE_FOUND)
            set(SNDIO_DEFAULT ON)
        endif()
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
        set(SNDIO_DEFAULT ON)
    endif()
    option(SNDIO "Use sndio as sound backend" ${SNDIO_DEFAULT})
else()
    set(AUDIO4 OFF)
    set(SNDIO OFF)
endif()

if(WIN32)
    option(CPPTHREADS "C++11 threads" OFF)
else()
    option(CPPTHREADS "C++11 threads" ON)
endif()

if(WIN32 AND NOT QT)
    # Force console subsystem when building the SDL frontend
    set(CMAKE_WIN32_EXECUTABLE OFF CACHE BOOL "Build a Windows GUI executable" FORCE)
endif()

if(WIN32 AND GDBSTUB)
    # Force console subsystem when building with GDBSTUB
    set(CMAKE_WIN32_EXECUTABLE OFF CACHE BOOL "Build a Windows GUI executable" FORCE)
endif()

if(WIN32 AND NOT CMAKE_WIN32_EXECUTABLE)
    add_compile_definitions(WIN_CONSOLE_LOG=1)
endif()

if(GDBSTUB)
    set(DYNAREC OFF CACHE BOOL "Dynamic Recompiler" FORCE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "OpenBSD")
    SET(CMAKE_EXE_LINKER_FLAGS "-Wl,-z,wxneeded")
endif()

# Development branch features
#
#                      Option         Description                                Def.  Condition     Otherwise
#                      ------         -----------                                ----  ------------  ---------
cmake_dependent_option(ISAMEM_RAMPAGE "AST Rampage"                              ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(ISAMEM_IAB     "Intel Above Board"                        ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(ISAMEM_BRAT    "BocaRAM/AT"                               ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(SIO_DETECT     "Super I/O Detection Helper"               ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(WACOM          "Wacom Input Devices"                      ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(VFIO           "Virtual Function I/O"                     ON    "DEV_BRANCH"  OFF)
cmake_dependent_option(SOFTMODEM      "AC'97 Softmodem"                          ON    "DEV_BRANCH"  OFF)

# Beige: the Productiva G100 is built by default (2026-12-08, branch rrg: the Rainbow Runner G
# add-on targets it); -DG100=OFF leaves it out
option(G100 "Matrox Productiva G100" ON)

# Defaults to DEV_BRANCH like the options above, but can also be enabled on its own
option(RAGE128_MAXX "ATI Rage Fury MAXX" ${DEV_BRANCH})

# Ditto but for Qt
if(QT)
    # Beige: Qt 6 only.
    if(DEFINED USE_QT6 AND NOT USE_QT6)
        message(FATAL_ERROR "Qt 5 is not supported: USE_QT6 is gone, builds are Qt 6 only")
    endif()
    if(APPLE)
        option(MOLTENVK "Use MoltenVK libraries for Vulkan support on macOS. Requires a Vulkan-enabled QT." OFF)
    endif()

    option(LIBRASHADER "Build with librashader support" ON)

    if(LIBRASHADER)
        option(LIBRASHADER_STATIC "Statically link with librashader" OFF)
        if(LIBRASHADER_STATIC)
            option(LIBRASHADER_STATIC_FIND_LIB "Find static librashader library instead of building." OFF)
            if (NOT LIBRASHADER_STATIC_FIND_LIB)
                set(FETCHCONTENT_QUIET 0)
                FetchContent_Declare(librashader
                                    GIT_REPOSITORY https://github.com/SnowflakePowered/librashader.git
                                    GIT_TAG f810cdf6e856e5a5215b1e84a21c978bc3367f23 GIT_SUBMODULES "" GIT_PROGRESS 1)
                                    
                FetchContent_Declare(corrosion
                                    GIT_REPOSITORY https://github.com/corrosion-rs/corrosion.git
                                    GIT_TAG c4786e7ae2d5ade784aca29448df362c874ed04e)

                FetchContent_MakeAvailable(librashader corrosion)            
                FetchContent_GetProperties(librashader SOURCE_DIR LIBRASHADER_SOURCE_DIR)
                corrosion_import_crate(MANIFEST_PATH ${LIBRASHADER_SOURCE_DIR}/librashader-capi/Cargo.toml NO_DEFAULT_FEATURES FEATURES runtime-vulkan CRATE_TYPES staticlib)
            endif()
        endif()
    endif()
endif()

# Determine the build type
set(RELEASE_BUILD   OFF)
set(BETA_BUILD      OFF)
set(ALPHA_BUILD     OFF)

string(TOLOWER "${BUILD_TYPE}" BUILD_TYPE_LOWER)
if(BUILD_TYPE_LOWER STREQUAL "release")
    # Release build
    set(RELEASE_BUILD ON)
    add_compile_definitions(RELEASE_BUILD)
elseif(BUILD_TYPE_LOWER STREQUAL "beta")
    # Beta build
    set(BETA_BUILD ON)
    add_compile_definitions(BETA_BUILD)
elseif(BUILD_TYPE_LOWER STREQUAL "alpha")
    # Alpha build
    set(ALPHA_BUILD ON)
    add_compile_definitions(ALPHA_BUILD)
endif()

# Versioning variables
if(NOT CMAKE_PROJECT_VERSION_PATCH)
    set(CMAKE_PROJECT_VERSION_PATCH 0)
endif()
if(NOT EMU_BUILD_NUM)
    set(EMU_BUILD_NUM 0)
endif()
if(NOT EMU_COPYRIGHT_YEAR)
    set(EMU_COPYRIGHT_YEAR 2026)
endif()

# Libasan
if(LIBASAN)
    add_compile_options(-fsanitize=address)
    add_link_options(-fsanitize=address)
endif()

set(CMAKE_TOP_LEVEL_PROCESSED TRUE)

if(ENABLE_PC98_LOG)
    add_compile_definitions(ENABLE_PC98_LOG=1)
endif()

# The headless CPU timing instruments in src/cpu/tests. They drive the timing
# models' codegen_timing_t entry points directly and link no emulator object,
# so they need the recompiler's headers but not the recompiler.
if(TIMING_TESTS)
    if(NOT DYNAREC)
        message(FATAL_ERROR "TIMING_TESTS needs DYNAREC: the timing models are not built without it")
    endif()
    enable_testing()
endif()

add_subdirectory(src)

# Beige: LatestVersions/ (repository root, git-ignored) always holds an
# archive of the newest Beige, remade after every build
# (cmake/LatestVersions.cmake).  On by default for the builds that are handed
# around: Qt builds on Linux, static Qt builds on Windows -- not a dynamic
# Windows build (its DLLs are not packed) nor a test tree (no Qt).
if(QT AND NOT APPLE AND (NOT WIN32 OR STATIC_BUILD))
    set(LATEST_VERSIONS_DEFAULT ON)
else()
    set(LATEST_VERSIONS_DEFAULT OFF)
endif()
option(LATEST_VERSIONS "Archive the newest builds in LatestVersions/" ${LATEST_VERSIONS_DEFAULT})
if(LATEST_VERSIONS)
    if(WIN32)
        set(LATEST_VERSIONS_SUFFIX win64)
        set(LATEST_VERSIONS_FORMAT zip)
    else()
        string(TOLOWER "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}" LATEST_VERSIONS_SUFFIX)
        set(LATEST_VERSIONS_FORMAT gnutar)
    endif()
    add_custom_target(latest_versions ALL
        COMMAND ${CMAKE_COMMAND}
                -DOUT=${CMAKE_CURRENT_SOURCE_DIR}/LatestVersions
                -DSTAGE=${CMAKE_CURRENT_BINARY_DIR}/latest-versions-stage
                -DSRC=${CMAKE_CURRENT_SOURCE_DIR}
                -DEMU=$<TARGET_FILE:Beige>
                -DCOPYING=${CMAKE_CURRENT_SOURCE_DIR}/COPYING
                -DHEADER=${CMAKE_CURRENT_BINARY_DIR}/src/include/beige/next_build.h
                -DSTRIP=${CMAKE_STRIP}
                -DSUFFIX=${LATEST_VERSIONS_SUFFIX}
                -DFORMAT=${LATEST_VERSIONS_FORMAT}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/LatestVersions.cmake
        VERBATIM
    )
    add_dependencies(latest_versions Beige)
endif()
