/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Test of the GeForce 256's channel reference counter (PFIFO's
 *          method 50h): queued 3D work that reads system memory is
 *          submitted before the counter shows its new value, since the
 *          driver may reuse that memory as soon as it reads it.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/nv/nv4/subsystems/nv4_pfifo.c"

static nv4_t   *nv4;
static int      failures, notifies, methods;
static uint32_t ref_at_notify;

#define CHECK(cond)                                                   \
    do {                                                              \
        if (!(cond)) {                                                \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                               \
        }                                                             \
    } while (0)

/* What the FIFO reaches outside itself */
cpu_state_t cpu_states[1];
double      cpuclock;
uint64_t    TIMER_USEC;
uint64_t    tsc;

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

void
timer_add(pc_timer_t *timer, void (*callback)(void *priv), void *priv, int start_timer)
{
    (void) timer;
    (void) callback;
    (void) priv;
    (void) start_timer;
}

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}

void
nv4_pmc_update_irq(nv4_t *dev)
{
    (void) dev;
}

uint32_t
nv4_ramin_read32(nv4_t *dev, uint32_t off)
{
    (void) dev;
    (void) off;
    return 0;
}

void
nv4_ramin_write32(nv4_t *dev, uint32_t off, uint32_t val)
{
    (void) dev;
    (void) off;
    (void) val;
}

int
nv4_dma_read(nv4_t *dev, uint32_t inst, uint32_t offset, uint8_t *buf, uint32_t len)
{
    (void) dev;
    (void) inst;
    (void) offset;
    memset(buf, 0, len);
    return NV4_DMA_OK;
}

void
nv4_dma_note(nv4_t *dev, const char *use, uint32_t inst)
{
    (void) dev;
    (void) use;
    (void) inst;
}

uint32_t
nv4_dma_limit(nv4_t *dev, uint32_t inst)
{
    (void) dev;
    (void) inst;
    return 0;
}

uint32_t
nv4_dma_page_left(nv4_t *dev, uint32_t inst, uint32_t offset)
{
    (void) dev;
    (void) inst;
    return 4096 - (offset & 4095);
}

nv4_mthd_result_t
nv4_pgraph_method(nv4_t *dev, int chid, int subc, uint32_t mthd, uint32_t data)
{
    (void) dev;
    (void) chid;
    (void) subc;
    (void) mthd;
    (void) data;
    methods++;
    return NV4_MTHD_DONE;
}

void
nv4_3d_notify(nv4_t *dev)
{
    notifies++;
    ref_at_notify = dev->pfifo.c1_ref;
}

static int
pull(uint32_t method, uint32_t data)
{
    uint32_t engines = 0x11111111, pull0 = 0, pull1 = 0, hash = 0;

    return nv4_pull_one(nv4, 0, &engines, &pull0, &pull1, &hash, method, data);
}

int
main(void)
{
    nv4       = calloc(1, sizeof(nv4_t));
    nv4->chip = NV4_CHIP_NV10;

    nv4->pfifo.c1_ref = 41;
    CHECK(pull(0x50, 42) == 1);
    CHECK(notifies == 1);
    CHECK(ref_at_notify == 41);
    CHECK(nv4->pfifo.c1_ref == 42);
    CHECK(methods == 0);
    /* the same on another subchannel */
    CHECK(pull((5 << 13) | 0x50, 43) == 1);
    CHECK((notifies == 2) && (ref_at_notify == 42) && (nv4->pfifo.c1_ref == 43));
    /* the TNT has no such counter */
    nv4->chip = NV4_CHIP_TNT;
    pull(0x50, 44);
    CHECK((notifies == 2) && (nv4->pfifo.c1_ref == 43));
    free(nv4);
    if (failures)
        return 1;
    printf("NV10 reference counter tests passed\n");
    return 0;
}
