/*
 * Beige: the 80-bit extended type alone (softfloat_types.h includes it), for
 * cpu.h: the processor's state holds the x87 registers (x87_state.h), and
 * the rest of softfloat_types.h -- float16_t, float32_t, float64_t -- clashes
 * with arm_neon.h, which Qt pulls into every C++ file on ARM hosts.
 */
#ifndef _SOFTFLOAT_EXT80_H_
#define _SOFTFLOAT_EXT80_H_

#include <stdint.h>

/*----------------------------------------------------------------------------
| The format of an 80-bit extended floating-point number in memory.  This
| structure must contain a 16-bit field named 'signExp' and a 64-bit field
| named 'signif'.
*----------------------------------------------------------------------------*/

struct extFloat80M {
  uint64_t signif;
  uint16_t signExp;
};

typedef struct extFloat80M extFloat80_t, floatx80;

#endif
