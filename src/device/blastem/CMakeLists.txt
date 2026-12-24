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
# Authors: Marcos Alves, <xeon4d@gmail.com>
#
#          Copyright 2026 Marcos Alves.
#

# The Teradrive's Mega Drive: BlastEm's processors, video and sound.  Only
# megadrive.h is for the rest of Beige: never add this folder to the include
# paths, its io.h and others have the names of system headers.
add_library(blastem OBJECT
    backend.c
    io.c
    m68k_ctx.c
    m68k_ops0.c
    m68k_ops1.c
    m68k_ops2.c
    m68k_ops3.c
    m68k_table.c
    megadrive.c
    psg.c
    vdp.c
    ym2612.c
    ym_common.c
    z80.c
)
target_compile_definitions(blastem PRIVATE IS_LIB NEW_CORE NEW_Z80)
target_compile_options(blastem PRIVATE
    -include ${CMAKE_CURRENT_SOURCE_DIR}/names.h
    -fno-strict-aliasing -Wno-parentheses -Wno-unused -Wno-unused-value -Wno-uninitialized
)
set_source_files_properties(z80.c PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/z80_util.c)
target_link_libraries(Beige blastem)
