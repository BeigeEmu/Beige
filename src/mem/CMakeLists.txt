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
#          Copyright 2024      Jasmine Iwanek.
#

add_library(mem OBJECT
    amd_flash.c
    bios_override.c
    catalyst_flash.c
    ecc.c
    i2c_eeprom.c
    rom_images.c
    intel_flash.c
    intel_flash_e28f0xx.c
    mem.c
    mem_trap.c
    mmu_2386.c
    nmc93cxx.c
    pc98_bios_patch.c
    pc98_rom.c
    rom.c
    row.c
    smram.c
    spd.c
    sst_flash.c
)
