/* Weak stand-ins for the machine-wide layer that production sources now
   reach from almost everywhere: the big lock and code lock (cpu_lock.c), the
   processors' shared flags, the ACPI bus master request, the XTCE core's
   state, the memory traps, the platform's mutexes and the loggers. A unit
   test runs one thread and one processor, so the locks are counts only and
   every flag is off. A test that observes one of these defines it itself;
   being weak, these give way. Add this file to a test's sources when its
   production code needs them (tests/CMakeLists.txt: BEIGE_TEST_CPU_SHIM). */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define PCLOG_IMPLEMENTATION /* pclog() stays a function in RELEASE_BUILD */
#include <beige/beige.h>
#include <beige/cpu_lock.h>
#include <beige/thread.h>
#include "cpu.h"

#define WEAK __attribute__((weak))

/* cpu_lock.c */
/* Thread-local data cannot be weak on PE (it resolves to nothing): these are
   strong, so a test that links the real cpu_lock.c must not use the shim. */
WEAK int              cpu_lock_active;
CPU_LOCK_TLS int bql_depth;
CPU_LOCK_TLS int bql_owned;
CPU_LOCK_TLS int codegen_lock_depth;
CPU_LOCK_TLS int codegen_lock_owned;
CPU_LOCK_TLS int cpu_lock_in_turn;
WEAK int              cpu_atomic_active;
WEAK cpu_settings_t   cpu_settings;

WEAK void bql_acquire(void) { bql_owned = 1; }
WEAK void bql_release(void) { bql_owned = 0; }
WEAK void codegen_lock_acquire(void) { codegen_lock_owned = 1; }
WEAK void codegen_lock_release(void) { codegen_lock_owned = 0; }
WEAK void cpu_lock_report(int *reported, const char *what, const char *file, int line)
{
    (void) reported;
    (void) what;
    (void) file;
    (void) line;
}
WEAK void codegen_lock_order_check(const char *file, int line)
{
    (void) file;
    (void) line;
}

/* beige.c */
__thread int is_cpu_thread;

/* acpi.c */
WEAK void acpi_bus_master_request(void) { }

/* the XTCE 8088/8086 core: not running */
WEAK bool xtce_active(void) { return false; }

/* mem.c's memory traps: none armed */
WEAK int  mem_traps_armed;
WEAK void mem_trap_recalc(void) { }

/* cpu.c, per CPU class */
WEAK int cpl_override_wp_exempt;
WEAK int is386ex;

/* The platform's mutexes: one thread, nothing to wait for. */
WEAK mutex_t *thread_create_mutex(void) { static int mutex; return &mutex; }
WEAK int      thread_wait_mutex(mutex_t *mutex) { (void) mutex; return 1; }
WEAK int      thread_release_mutex(mutex_t *mutex) { (void) mutex; return 1; }

/* Loggers. */
WEAK void pclog(const char *fmt, ...) { (void) fmt; }
WEAK void always_log(const char *fmt, ...) { (void) fmt; }
WEAK void fatal(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}
