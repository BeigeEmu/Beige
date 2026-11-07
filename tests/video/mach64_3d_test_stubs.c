/*
 * Beige: what Beige's Rage Pro additions to vid_ati_mach64_3d.c call outside
 * the engine, for the Mach64 3D test (vid_ati_mach64_3d_test.c), which
 * includes the engine alone: AGP texel reads (dma_bm_read) read zeros, the
 * Rage Pro's GUI master takes no register, and logging goes nowhere.
 */
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

struct mach64_t;

void
dma_bm_read(uint32_t PhysAddress, uint8_t *DataRead, uint32_t TotalSize, int TransferSize)
{
    (void) PhysAddress;
    (void) TransferSize;
    memset(DataRead, 0, TotalSize);
}

int
mach64_ragepro_gui_write(struct mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    (void) mach64;
    (void) addr;
    (void) val;
    (void) type;
    return 0;
}

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}
