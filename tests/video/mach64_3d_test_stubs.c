/*
 * Beige: what Beige's Rage Pro additions to vid_ati_mach64_3d.c call outside
 * the engine, for the Mach64 3D test (vid_ati_mach64_3d_test.c), which
 * includes the engine alone: the Rage Pro's GUI master takes no register.
 * (The test defines dma_bm_read() and pclog() itself since upstream PR 8661.)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

struct mach64_t;

int
mach64_ragepro_gui_write(struct mach64_t *mach64, uint32_t addr, uint32_t val, uint32_t type)
{
    (void) mach64;
    (void) addr;
    (void) val;
    (void) type;
    return 0;
}

/* The GPU lane's out-of-memory stop */
void
fatal(const char *fmt, ...)
{
    fprintf(stderr, "fatal: %s", fmt);
    exit(1);
}

/* The new VGA core's dirty marks (vid_ati_mach64.c, vid_vga_core.c): the card here is not on the core. */
void
mach64_core_mark(void *mach64, uint32_t a, uint32_t n)
{
    (void) mach64;
    (void) a;
    (void) n;
}

void
vgacore_mark(void *svga, uint32_t addr)
{
    (void) svga;
    (void) addr;
}
