#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <math.h>
#ifndef INFINITY
#    define INFINITY (__builtin_inff())
#endif
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/timer.h>
#include "x86.h"
#include "x87_sf.h"
#include "x87.h"
#include <beige/nmi.h>
#include <beige/mem.h>
#include <beige/smram.h>
#include <beige/pic.h>
#include <beige/pit.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/keyboard.h>
#include <beige/timer.h>
#include "x86seg_common.h"
#include "x86seg.h"
#include "386_common.h"
#include "x86_flags.h"



#define MMX_GETREGP(r) fpu_softfloat ? ((MMX_REG *) &fpu_state.st_space[r].signif) : &(cpu_state.MM[r])
void
mmx_init(void)
{
    /* Beige: the registers are found from the running processor's state
       (MMX_GETREGP(), x86_ops_mmx.h), not from a table of pointers. */
    memset(cpu_state.pc_mme, 0xff, sizeof(cpu_state.pc_mme));
}
