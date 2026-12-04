#
# Beige    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the Beige distribution.
#
#          CMake build script: BIOS identification (bios_id) and the
#          beigebios-scan tool.
#

add_library(bios_id STATIC
    bid_analyze.c
    bid_chipset.c
    bid_index.c
    bid_print.c
    bid_sets.c
    bid_util.c
)
target_include_directories(bios_id PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(beigebios-scan beigebios_scan.c)
target_link_libraries(beigebios-scan PRIVATE bios_id)
# A console tool, whatever CMAKE_WIN32_EXECUTABLE says for Beige.
set_target_properties(beigebios-scan PROPERTIES WIN32_EXECUTABLE OFF)
if(WIN32 AND STATIC_BUILD)
    target_link_options(beigebios-scan PRIVATE -static)
endif()
