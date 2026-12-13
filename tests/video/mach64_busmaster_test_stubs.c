/*
 * Beige: what Beige's Rage Pro code (vid_ati_mach64_ragepro.c) calls outside
 * the card, for the Mach64 bus master test (vid_ati_mach64_busmaster_test.c),
 * which includes it: the debug_cmd "dev" hook goes nowhere.
 */
#include <stddef.h>

void
debug_cmd_set_device_hook(void (*hook)(const char *args))
{
    (void) hook;
}

/* The Rage Pro's GPU lane (vid_ati_mach64_3d.c): never on here. */
struct mach64_t;

void
mach64_3d_gpu_sync(struct mach64_t *mach64)
{
    (void) mach64;
}

void
mach64_3d_gpu_touch(struct mach64_t *mach64, unsigned addr, unsigned len)
{
    (void) mach64;
    (void) addr;
    (void) len;
}

/* The All-in-Wonder's MPP devices (vid_ati_aiw.c): no card on the port. */
unsigned char
ati_aiw_mpp_read(struct mach64_t *mach64)
{
    (void) mach64;
    return 0xff;
}

void
ati_aiw_mpp_write(struct mach64_t *mach64, unsigned char val)
{
    (void) mach64;
    (void) val;
}
