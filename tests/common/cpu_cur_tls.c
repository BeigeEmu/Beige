/* Everywhere but x86-64 Windows, where a fixed TEB slot holds it, cpu_state is
   reached through a thread-local pointer that cpu.c defines (cpu.h, cpu_cur).
   A test that brings its own cpu_states[] and not cpu.c gets the pointer from
   here. In a library of its own, so only tests that ask for it link it, and
   one that defines it itself (or links cpu.c) keeps its own. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <beige/beige.h>
#include "cpu.h"

#if !defined(CPU_CUR_TEB)
/* Weak: with link-time optimisation a test whose uses of cpu_state are all
   dropped still pulls this in, and has no cpu_states[]. */
#    pragma weak cpu_states
CPU_TLS cpu_state_t *cpu_cur_tls = &cpu_states[0];
#endif
