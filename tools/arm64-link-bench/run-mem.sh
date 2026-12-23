#!/bin/sh
# Builds the arm64 load, store and REP routines (plain and in x86 order,
# mem_tso.h) with clang and runs them in unicorn: no arm64 host
# needed. Needs MSYS2 ucrt64's clang, a configured build-static (for the
# generated headers) and Python with unicorn (and capstone for -d, which
# disassembles the routine).
#   tools/arm64-link-bench/run-mem.sh [build dir] [-d]
set -e
here=$(cd "$(dirname "$0")" && pwd)
tree=$(cd "$here/../.." && pwd)
build=${1:-$tree/build-static}
out=${TMPDIR:-/tmp}/arm64-mem-bench
mkdir -p "$out"
/c/msys64/ucrt64/bin/clang --target=aarch64-w64-mingw32 -isystem C:/msys64/ucrt64/include \
    -DCMAKE -DUSE_DYNAREC -O1 -std=gnu11 -fno-strict-aliasing -fno-builtin -fno-stack-protector \
    -fno-asynchronous-unwind-tables -fno-unwind-tables -Wno-unused \
    -I"$here" -I"$build/src/include" -I"$tree/src/include" -I"$tree/src/cpu" -I"$tree/src/codegen" \
    -c "$here/mem_harness.c" -o "$out/mem_harness.o"
python "$here/run_mem.py" "$out/mem_harness.o" $2
