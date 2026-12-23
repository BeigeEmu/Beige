/* The bench builds the arm64 backend's files as one, and src/cpu/x87.h has no
   include guard: this one, found first, has it. */
#ifndef BENCH_X87_H
#define BENCH_X87_H
#include_next "x87.h"
#endif
