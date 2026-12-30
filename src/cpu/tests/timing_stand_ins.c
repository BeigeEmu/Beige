/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          Weak stand-ins for what the timing models and the recompiler
 *          sources that the instruments here compile in reach besides:
 *          the held prefetch line, the interrupt controllers and a memory
 *          read. None of it has anything to do on the instruments' paths.
 *          The locks and flags are tests/common/cpu_lock_shim.c's.
 */
#include <stdint.h>
#include <beige/beige.h>
#include "cpu.h"
#include <beige/device.h>
#include <beige/chipset.h>
#include <beige/mem.h>
#include <beige/nmi.h>
#include <beige/pic.h>
#include <beige/plat_unused.h>
#include "x86_interrupt.h"

#define WEAK __attribute__((weak))

WEAK int      mem_prefetch_hold;
WEAK int      mem_prefetch_hold_in(UNUSED(uint32_t a)) { return 0; }
WEAK uint32_t mem_prefetch_hold_read(UNUSED(uint32_t a), UNUSED(int n)) { return 0; }
WEAK void     mem_prefetch_hold_end(void) { }
WEAK void     mem_prefetch_hold_leave(void) { }

WEAK uint8_t pic_any_pending(void) { return 0; }
WEAK int     ioapic_external_interrupt_pending(void) { return 0; }
WEAK int     ioapic_pic_fallback_allowed(void) { return 1; }
WEAK int     cpu_lapic_highest_deliverable_irr_index(UNUSED(uint8_t lapic_index), UNUSED(int started)) { return -1; }

WEAK pic_t    pic;
WEAK int      cascade;
WEAK int      nmi_mask;
WEAK uint8_t  ioapic_irq_path_active;
WEAK uint32_t cpu_lapic_irr_live;
WEAK uint8_t  cpu_lapic_extint_live[256];

WEAK uint8_t  readmembl(UNUSED(uint32_t addr)) { return 0xff; }
WEAK uint16_t readmemwl(UNUSED(uint32_t addr)) { return 0xffff; }
WEAK uint32_t readmemll(UNUSED(uint32_t addr)) { return 0xffffffff; }

/* The recompiler's settings, at the values it starts with. */
WEAK int          codegen_fp_rc;
WEAK int          codegen_flags_changed;
WEAK int          codegen_flat_base_jit = 1;
WEAK unsigned int cpu_bus_timestamp_users;
