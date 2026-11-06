#
# Beige    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the Beige distribution.
#
#          Beige (MTTCG phase 4b): the names of the CPU core's second copy
#          (CPU_FX, src/cpu/cpu_fx.c), from the objects of a scan compile of
#          the same sources (cpu_fx_scan).
#
#          Writes OUT_NAMES, forced into every CPU_FX compile: each global
#          function and read-only table the copy defines gets an _fx name
#          there (#define name name_fx), so the copy calls itself and the
#          one-thread build is untouched. Writes OUT_LIST, the pairs
#          cpu_fx.c maps blocks' calls with (CPU_FX_FN / CPU_FX_TAB /
#          CPU_FX_DATA).
#
#          Data must not be copied: the copy shares the slot copy's. So a
#          CPU_FX object that defines writable data is an error -- a global
#          (guard its definition with #ifndef CPU_FX) or a static (share it,
#          or list it in ALLOW when a copy of its own is harmless).
#

# Policies of a 3.16 project (IN_LIST, CMP0057, among them): a -P script has
# none set by default.
cmake_minimum_required(VERSION 3.16)

# MACHO: Mach-O objects (macOS), whose C names nm shows with a leading
# underscore, and whose read-only tables of pointers are in __DATA,__const
# ("S"): those are taken as the copy's tables, and static data is not checked
# there (nm cannot tell writable from constant in other sections; the other
# platforms' builds check it).
# ELF: GCC puts constant tables holding pointers (the opcode tables) in
# .data.rel.ro, which plain nm shows as data ("D"/"d"): nm's System V format,
# which names each symbol's section, is read instead, and a symbol in a
# .rodata or .data.rel.ro section counts as read-only.
if(NOT NM OR NOT OBJS OR NOT OUT_NAMES OR NOT OUT_LIST)
    message(FATAL_ERROR "CpuFxNames.cmake: NM, OBJS, OUT_NAMES and OUT_LIST are needed")
endif()

set(allowed "")
if(ALLOW AND EXISTS "${ALLOW}")
    file(STRINGS "${ALLOW}" allow_lines)
    foreach(line IN LISTS allow_lines)
        string(REGEX REPLACE "#.*$" "" line "${line}")
        string(STRIP "${line}" line)
        if(line)
            list(APPEND allowed "${line}")
        endif()
    endforeach()
endif()

# The tables the CPU core points at (cpu.c): the copy reads its own
# (cpu_fx_sync() keeps them pointing at the copy's tables).
set(pointers
    x86_opcodes x86_opcodes_0f x86_opcodes_REPE x86_opcodes_REPNE x86_opcodes_3DNOW x86_opcodes_0f_f3
    x86_dynarec_opcodes x86_dynarec_opcodes_0f x86_dynarec_opcodes_REPE x86_dynarec_opcodes_REPNE
    x86_dynarec_opcodes_3DNOW x86_dynarec_opcodes_0f_f3)
foreach(e d8 d9 da db dc dd de df)
    foreach(a a16 a32)
        list(APPEND pointers x86_opcodes_${e}_${a} x86_dynarec_opcodes_${e}_${a})
    endforeach()
endforeach()

string(REPLACE "|" ";" OBJS "${OBJS}")
set(fns "")
set(tabs "")
set(errors "")
foreach(obj IN LISTS OBJS)
    if(ELF)
        execute_process(COMMAND "${NM}" --format=sysv "${obj}" OUTPUT_VARIABLE out RESULT_VARIABLE rc)
    else()
        execute_process(COMMAND "${NM}" "${obj}" OUTPUT_VARIABLE out RESULT_VARIABLE rc)
    endif()
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "CpuFxNames.cmake: ${NM} ${obj} failed")
    endif()
    get_filename_component(src "${obj}" NAME)
    string(REGEX REPLACE "\\.(c|cpp)\\.(obj|o)$" "" src "${src}")
    string(REPLACE "\n" ";" lines "${out}")
    foreach(line IN LISTS lines)
        if(ELF)
            # name |value |class |type |size |line |section
            if(NOT line MATCHES "^([^ |]+) *\\|[0-9a-fA-F]* *\\| *([A-Za-z]) *\\|[^|]*\\|[^|]*\\|[^|]*\\| *([^ |]*)")
                continue()
            endif()
            set(name "${CMAKE_MATCH_1}")
            set(type "${CMAKE_MATCH_2}")
            set(section "${CMAKE_MATCH_3}")
            if(section MATCHES "^\\.(rodata|data\\.rel\\.ro)")
                if(type MATCHES "^[DdBbC]$")
                    string(REGEX REPLACE "^[DBC]$" "R" type "${type}")
                    string(REGEX REPLACE "^[db]$" "r" type "${type}")
                endif()
            endif()
        else()
            if(NOT line MATCHES "^[0-9a-fA-F]+ ([A-Za-z]) (.+)$")
                continue()
            endif()
            set(type "${CMAKE_MATCH_1}")
            set(name "${CMAKE_MATCH_2}")
        endif()
        if(MACHO)
            if(NOT name MATCHES "^_")
                continue()
            endif()
            string(SUBSTRING "${name}" 1 -1 name)
        endif()
        if(name MATCHES "^\\.")
            continue()
        endif()
        if(type STREQUAL "T")
            list(APPEND fns "${name}")
        elseif(type STREQUAL "R" OR (MACHO AND type STREQUAL "S"))
            list(APPEND tabs "${name}")
        elseif(MACHO AND type MATCHES "^[bds]$")
            continue()
        elseif(type MATCHES "^[BDC]$")
            list(APPEND errors "${src}: ${name} (global data: #ifndef CPU_FX around its definition)")
        elseif(type MATCHES "^[bd]$")
            # GCC names a function's static "name.N", clang "function.name"
            string(REGEX REPLACE "\\.[0-9]+$" "" base "${name}")
            string(REGEX REPLACE "^.*\\." "" base "${base}")
            if(NOT ("${src}:${base}" IN_LIST allowed) AND NOT ("${base}" IN_LIST allowed))
                list(APPEND errors "${src}: ${name} (static data: share it, or list ${src}:${base} in ${ALLOW})")
            endif()
        endif()
    endforeach()
endforeach()

if(errors)
    list(REMOVE_DUPLICATES errors)
    string(REPLACE ";" "\n  " text "${errors}")
    message(FATAL_ERROR "CPU_FX: the second copy of the CPU core would hold data of its own:\n  ${text}")
endif()

list(REMOVE_DUPLICATES fns)
list(REMOVE_DUPLICATES tabs)
list(SORT fns)
list(SORT tabs)

set(names "/* Generated by cmake/CpuFxNames.cmake: do not edit. */\n#ifndef CPU_FX_NAMES_H\n#define CPU_FX_NAMES_H\n")
set(list "/* Generated by cmake/CpuFxNames.cmake: do not edit. */\n")
foreach(n IN LISTS fns)
    string(APPEND names "#define ${n} ${n}_fx\n")
    string(APPEND list "CPU_FX_FN(${n})\n")
endforeach()
foreach(n IN LISTS tabs)
    string(APPEND names "#define ${n} ${n}_fx\n")
    if(n MATCHES "^dynarec_")
        string(APPEND list "CPU_FX_TAB(${n})\n")
    else()
        string(APPEND list "CPU_FX_DATA(${n})\n")
    endif()
endforeach()
foreach(n IN LISTS pointers)
    string(APPEND names "#define ${n} ${n}_fx\n")
    string(APPEND list "CPU_FX_PTR(${n})\n")
endforeach()
string(APPEND names "#endif\n")

# Only rewritten when they change, so the copy is not rebuilt for nothing.
foreach(pair "OUT_NAMES;names" "OUT_LIST;list")
    list(GET pair 0 var)
    list(GET pair 1 content)
    set(old "")
    if(EXISTS "${${var}}")
        file(READ "${${var}}" old)
    endif()
    if(NOT old STREQUAL "${${content}}")
        file(WRITE "${${var}}" "${${content}}")
    endif()
endforeach()
