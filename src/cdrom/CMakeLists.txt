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
#          Jasmine Iwanek, <jriwanek@gmail.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2024-2026 Jasmine Iwanek.
#

set(WITH_SYSTEM_ZLIB ON)
set(WITH_SYSTEM_ZSTD ON)
add_subdirectory(libchdr)

find_package(PkgConfig REQUIRED)

pkg_check_modules(SNDFILE REQUIRED IMPORTED_TARGET sndfile)

add_library(cdrom OBJECT
    cdrom.c
    cdrom_table.c
    cdrom_aaru.c
    cdrom_image.c
    cdrom_image_dvdram.c
    cdrom_image_viso.c
    cdrom_mitsumi.c
    cdrom_mke.c
    cdrom_hitachi.c
    cdrom_philips.c
    cdrom_sony.c
    cdrom_cm153.c
    cm100.c
    cm100_protocol.c
    cm100_datapath.c
    cm153_uart.c
    cdrom_chd.c
)
target_link_libraries(cdrom chdr-static)

# Beige: libaaruformat linked in (VENDORED-libaaruformat.md). It carries its own FLAC, LZMA SDK, xxHash and
# BLAKE3, and Beige links other copies of FLAC (sndfile) and the LZMA SDK (libchdr), so the library and its
# bundled code are linked into one relocatable object in which every global but the aaruf_* functions gets an
# aaru_beige_ prefix (aaru_hide_symbols.cmake): nothing of it can meet or replace a symbol of the program.
# Zstandard is the program's (system) one.
if(AARU_STATIC)
    set(AARU_BUILD_PACKAGE ON)
    set(AARU_NO_INSTALL ON)
    set(AARU_SYSTEM_ZSTD ON)
    set(_beige_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    add_subdirectory(libaaruformat EXCLUDE_FROM_ALL)
    set(BUILD_SHARED_LIBS ${_beige_shared_libs})
    # The program's warnings and warnings-as-errors (cmake/CompilerFlags.cmake) are not the vendored code's
    foreach(_aaru_target aaruformat xxhash blake3)
        get_target_property(_aaru_opts ${_aaru_target} COMPILE_OPTIONS)
        if(_aaru_opts)
            list(FILTER _aaru_opts EXCLUDE REGEX "-Werror=|-Wall")
            set_target_properties(${_aaru_target} PROPERTIES COMPILE_OPTIONS "${_aaru_opts}")
        endif()
        target_compile_options(${_aaru_target} PRIVATE -w)
    endforeach()

    find_program(BEIGE_OBJCOPY NAMES objcopy ${CMAKE_OBJCOPY} REQUIRED)
    find_program(BEIGE_NM NAMES nm ${CMAKE_NM} REQUIRED)
    set(_aaru_all  ${CMAKE_CURRENT_BINARY_DIR}/aaruformat_all.o)
    set(_aaru_obj  ${CMAKE_CURRENT_BINARY_DIR}/aaruformat_beige.o)
    set(_aaru_hide ${CMAKE_CURRENT_SOURCE_DIR}/aaru_hide_symbols.cmake)
    add_custom_command(
        OUTPUT  ${_aaru_obj}
        COMMAND ${CMAKE_C_COMPILER} -r -nostdlib -o ${_aaru_all}
                -Wl,--whole-archive $<TARGET_FILE:aaruformat> $<TARGET_FILE:xxhash> $<TARGET_FILE:blake3>
                -Wl,--no-whole-archive
        COMMAND ${CMAKE_COMMAND} -DNM=${BEIGE_NM} -DOBJCOPY=${BEIGE_OBJCOPY} -DIN=${_aaru_all} -DOUT=${_aaru_obj}
                -P ${_aaru_hide}
        DEPENDS aaruformat xxhash blake3 ${_aaru_hide}
        COMMENT "Linking libaaruformat into one object, its bundled symbols renamed"
        VERBATIM)
    add_custom_target(aaruformat_beige DEPENDS ${_aaru_obj})

    target_compile_definitions(cdrom PRIVATE USE_AARU_STATIC)
    add_dependencies(Beige aaruformat_beige)
    target_link_libraries(Beige ${_aaru_obj})
endif()
if(NOT WIN32)
	target_include_directories(Beige PRIVATE PkgConfig::SNDFILE)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
	target_include_directories(cdrom PRIVATE /usr/local/include)
endif()
target_link_libraries(Beige PkgConfig::SNDFILE)

if (WIN32 AND STATIC_BUILD)
    # MSYS2
    target_link_libraries(Beige -static ${SNDFILE_STATIC_LIBRARIES})
endif()
