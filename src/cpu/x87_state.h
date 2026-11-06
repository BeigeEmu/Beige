/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The softfloat FPU's register file, part of each processor's
 *          cpu_state (cpu.h).
 */
#ifndef EMU_X87_STATE_H
#define EMU_X87_STATE_H

/* The 80-bit type alone: the rest of softfloat_types.h clashes with
   arm_neon.h in C++ files on ARM hosts (Qt includes it). */
#include "softfloat3e/softfloat_ext80.h"

typedef struct {
    uint16_t      cwd;
    uint16_t      swd;
    uint16_t      tag;
    uint16_t      foo;
    uint32_t      fip;
    uint32_t      fdp;
    uint16_t      fcs;
    uint16_t      fds;
    floatx80      st_space[8];
    unsigned char tos;
    unsigned char align1;
    unsigned char align2;
    unsigned char align3;
} fpu_state_t;

#endif /*EMU_X87_STATE_H*/
