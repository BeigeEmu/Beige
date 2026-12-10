# Beige: give every global symbol libaaruformat defines, but its aaruf_* functions, a name of its own
# (aaru_beige_<name>), so none of its bundled FLAC, LZMA SDK, xxHash or BLAKE3 can meet the program's
# copies. Renaming, not making them local: MinGW's .refptr.<name> stubs are COMDAT, and a local copy
# would still win the COMDAT selection against libsndfile's and leave its references unresolved.
#
#   cmake -DNM=<nm> -DOBJCOPY=<objcopy> -DIN=<relocatable object> -DOUT=<object> -P aaru_hide_symbols.cmake

execute_process(COMMAND ${NM} -g --defined-only ${IN}
                OUTPUT_VARIABLE _syms RESULT_VARIABLE _res)
if(NOT _res EQUAL 0)
    message(FATAL_ERROR "nm failed on ${IN}")
endif()

string(REPLACE "\n" ";" _lines "${_syms}")
set(_map "")
set(_exports 0)
foreach(_line IN LISTS _lines)
    string(REGEX MATCH "[^ ]+$" _name "${_line}")
    if(_name STREQUAL "" OR _line MATCHES ":$")
        continue()
    endif()
    if(_name MATCHES "^aaruf_")
        math(EXPR _exports "${_exports} + 1")
    elseif(_name MATCHES "^\\.refptr\\.(.*)$")
        string(APPEND _map "${_name} .refptr.aaru_beige_${CMAKE_MATCH_1}\n")
    else()
        string(APPEND _map "${_name} aaru_beige_${_name}\n")
    endif()
endforeach()
if(_exports EQUAL 0)
    message(FATAL_ERROR "no aaruf_* function in ${IN}")
endif()

# A .refptr stub of a symbol the library only uses (malloc, ZSTD_*...) is defined here too: renamed with
# it, so the stub still points at the program's symbol, only under a name of its own.
set(_mapfile ${OUT}.syms)
file(WRITE ${_mapfile} "${_map}")
execute_process(COMMAND ${OBJCOPY} --redefine-syms=${_mapfile} ${IN} ${OUT} RESULT_VARIABLE _res)
if(NOT _res EQUAL 0)
    message(FATAL_ERROR "objcopy failed on ${IN}")
endif()
