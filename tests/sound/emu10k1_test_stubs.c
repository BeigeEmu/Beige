/* Beige: stubs for the EMU10K1 and AC'97 tests (see emu10k1/CMakeLists.txt): what
   the codec table's devices reach and link-time optimisation cannot drop. Only
   pci_irq(), io_trap_remap() and mpu401_write() are called, by the interrupt test. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct pc_timer_t pc_timer_t;

uint64_t TIMER_USEC = 1;
uint64_t tsc        = 0;

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    (void) timer;
    (void) callback;
    (void) priv;
    (void) start_timer;
}

void
timer_enable(pc_timer_t *timer)
{
    (void) timer;
}

void
timer_disable(pc_timer_t *timer)
{
    (void) timer;
}

int
device_get_config_int(const char *name)
{
    (void) name;
    return 0;
}

void
fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

void
pci_irq(uint8_t slot, uint8_t pci_int, int level, int set, uint8_t *irq_state)
{
    (void) slot;
    (void) pci_int;
    (void) level;
    (void) set;
    (void) irq_state;
}

void
io_trap_remap(void *handle, uint8_t enable, uint16_t port, uint16_t size)
{
    (void) handle;
    (void) enable;
    (void) port;
    (void) size;
}

void
mpu401_write(uint16_t addr, uint8_t val, void *priv)
{
    (void) addr;
    (void) val;
    (void) priv;
}
