#ifndef TEST_PC98_PIC_STUBS_H
#define TEST_PC98_PIC_STUBS_H

#include <stdint.h>

#include <beige/cpu_events.h>
#include <beige/plat_unused.h>

/* These fixtures exercise the legacy PIC without ACPI or an I/O APIC. */
int          acpi_sleeping;
uint32_t     cpu_fast_off_flags;
#ifdef cpu_events
/* cpu.h seen: cpu_events is in cpu_state, (*cpu_cur), processor 0 here. */
cpu_state_t cpu_states[1];
#else
cpu_events_t cpu_events;
#endif

void
cpu_fast_off_advance(void)
{
}

void
acpi_irq_resume(UNUSED(uint16_t lines), UNUSED(uint16_t unmasked))
{
}

void
ioapic_legacy_irq(UNUSED(uint16_t mask), UNUSED(int level), UNUSED(int set))
{
}

#endif
