/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Memory access traps: the memory counterpart of io_trap, for the
 *          south bridges' device monitors (PIIX4 DEVRESA/F/H, the VIA
 *          primary activity detect), which see the processor's memory
 *          cycles on the PCI bus and raise an SMI on them.
 *
 *          Nothing is checked on the access path. Arming a trap puts a proxy
 *          mapping in read_mapping[]/write_mapping[] for each 4 KB granule it
 *          covers; the proxy calls the trap and then the mapping it stands
 *          in for. Only granules with no RAM or ROM behind them get a proxy:
 *          those are what reach the PCI bus (DRAM cycles stay on the host
 *          side and never pass the south bridge), and they never go through
 *          the read/write lookup tables, so the proxy sees every access.
 *          mem_mapping_recalc() calls mem_trap_recalc() after rebuilding the
 *          tables, only while a trap is armed.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/plat_unused.h>

#define MEM_TRAP_GRANULES  (MEM_MAPPINGS_NO)
#define MEM_TRAP_BLK_BITS  12
#define MEM_TRAP_BLK_SIZE  (1 << MEM_TRAP_BLK_BITS)
#define MEM_TRAP_BLKS      (MEM_TRAP_GRANULES >> MEM_TRAP_BLK_BITS)

typedef struct mem_trap_t {
    struct mem_trap_t *next;

    uint8_t  enable;
    uint32_t base;
    uint32_t mask;

    void (*func)(uint32_t addr, uint8_t size, uint8_t write, void *priv);
    void *priv;
} mem_trap_t;

int mem_traps_armed = 0;

static mem_trap_t   *mem_traps = NULL;
static mem_mapping_t mem_trap_mapping;
static int           mem_trap_mapping_init = 0;

/* The mapping each proxied granule stands in for, per direction, in blocks
   allocated the first time a trap covers them. */
static mem_mapping_t **mem_trap_real[2][MEM_TRAP_BLKS];

static mem_mapping_t **
mem_trap_real_slot(int write, uint32_t g, int alloc)
{
    mem_mapping_t ***blk = &mem_trap_real[write][g >> MEM_TRAP_BLK_BITS];

    if ((*blk == NULL) && alloc)
        *blk = (mem_mapping_t **) calloc(MEM_TRAP_BLK_SIZE, sizeof(mem_mapping_t *));

    return (*blk == NULL) ? NULL : &(*blk)[g & (MEM_TRAP_BLK_SIZE - 1)];
}

static __inline mem_mapping_t *
mem_trap_real_map(int write, uint32_t addr)
{
    mem_mapping_t **slot = mem_trap_real_slot(write, addr >> MEM_GRANULARITY_BITS, 0);

    return slot ? *slot : NULL;
}

/* Run every armed trap that covers the access. */
static void
mem_trap_hit(uint32_t addr, uint8_t size, uint8_t write)
{
    for (mem_trap_t *trap = mem_traps; trap != NULL; trap = trap->next) {
        if (!trap->enable)
            continue;
        /* Any byte of the access in the range. */
        for (uint8_t i = 0; i < size; i++) {
            if ((((addr + i) ^ trap->base) & ~trap->mask) == 0) {
                trap->func(addr, size, write, trap->priv);
                break;
            }
        }
    }
}

static uint8_t
mem_trap_readb(uint32_t addr, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(0, addr);

    mem_trap_hit(addr, 1, 0);

    return (map && map->read_b) ? map->read_b(addr, map->priv) : 0xff;
}

/* The fallbacks are those of readmemwl()/readmemll(), which would have
   called the mapping itself. */
static uint16_t
mem_trap_readw(uint32_t addr, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(0, addr);

    mem_trap_hit(addr, 2, 0);

    if (map && map->read_w)
        return map->read_w(addr, map->priv);
    if (map && map->read_b)
        return map->read_b(addr, map->priv) | ((uint16_t) map->read_b(addr + 1, map->priv) << 8);

    return 0xffff;
}

static uint32_t
mem_trap_readl(uint32_t addr, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(0, addr);

    mem_trap_hit(addr, 4, 0);

    if (map && map->read_l)
        return map->read_l(addr, map->priv);
    if (map && map->read_w)
        return map->read_w(addr, map->priv) | ((uint32_t) map->read_w(addr + 2, map->priv) << 16);
    if (map && map->read_b)
        return map->read_b(addr, map->priv) | ((uint32_t) map->read_b(addr + 1, map->priv) << 8) |
               ((uint32_t) map->read_b(addr + 2, map->priv) << 16) | ((uint32_t) map->read_b(addr + 3, map->priv) << 24);

    return 0xffffffff;
}

static void
mem_trap_writeb(uint32_t addr, uint8_t val, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(1, addr);

    mem_trap_hit(addr, 1, 1);

    if (map && map->write_b)
        map->write_b(addr, val, map->priv);
}

static void
mem_trap_writew(uint32_t addr, uint16_t val, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(1, addr);

    mem_trap_hit(addr, 2, 1);

    if (map && map->write_w)
        map->write_w(addr, val, map->priv);
    else if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        map->write_b(addr + 1, val >> 8, map->priv);
    }
}

static void
mem_trap_writel(uint32_t addr, uint32_t val, UNUSED(void *priv))
{
    const mem_mapping_t *map = mem_trap_real_map(1, addr);

    mem_trap_hit(addr, 4, 1);

    if (map && map->write_l)
        map->write_l(addr, val, map->priv);
    else if (map && map->write_w) {
        map->write_w(addr, val, map->priv);
        map->write_w(addr + 2, val >> 16, map->priv);
    } else if (map && map->write_b) {
        map->write_b(addr, val, map->priv);
        map->write_b(addr + 1, val >> 8, map->priv);
        map->write_b(addr + 2, val >> 16, map->priv);
        map->write_b(addr + 3, val >> 24, map->priv);
    }
}

/* Put the proxy over one granule, in one direction, unless RAM or ROM is
   behind it there. */
static void
mem_trap_proxy_granule(int write, uint32_t g)
{
    mem_mapping_t **table = write ? write_mapping : read_mapping;
    mem_mapping_t  *map   = table[g];
    mem_mapping_t **slot;

    if ((map == &mem_trap_mapping) || (map && map->exec))
        return;

    slot = mem_trap_real_slot(write, g, 1);
    if (slot == NULL)
        return;

    *slot    = map;
    table[g] = &mem_trap_mapping;
}

/* Give a granule back the mapping the proxy stood in for. */
static void
mem_trap_unproxy_granule(int write, uint32_t g)
{
    mem_mapping_t **table = write ? write_mapping : read_mapping;
    mem_mapping_t **slot;

    if (table[g] != &mem_trap_mapping)
        return;

    slot     = mem_trap_real_slot(write, g, 0);
    table[g] = slot ? *slot : NULL;
    if (slot)
        *slot = NULL;
}

/* Every granule a base/mask range covers: the granule number with the
   masked bits running through all their values. */
static void
mem_trap_walk(const mem_trap_t *trap, void (*func)(int write, uint32_t g))
{
    uint32_t gmask = (trap->mask >> MEM_GRANULARITY_BITS) & (MEM_TRAP_GRANULES - 1);
    uint32_t gbase = (trap->base >> MEM_GRANULARITY_BITS) & ~gmask & (MEM_TRAP_GRANULES - 1);
    uint32_t s     = 0;

    do {
        func(0, gbase | s);
        func(1, gbase | s);
        s = (s - gmask) & gmask;
    } while (s != 0);
}

/* Put the proxy back wherever an armed trap needs it; mem_mapping_recalc()
   has just rebuilt part of the tables. Granules still proxied are left. */
void
mem_trap_recalc(void)
{
    for (mem_trap_t *trap = mem_traps; trap != NULL; trap = trap->next) {
        if (trap->enable)
            mem_trap_walk(trap, mem_trap_proxy_granule);
    }
}

static void
mem_trap_count(void)
{
    mem_traps_armed = 0;

    for (const mem_trap_t *trap = mem_traps; trap != NULL; trap = trap->next) {
        if (trap->enable)
            mem_traps_armed++;
    }
}

void *
mem_trap_add(void (*func)(uint32_t addr, uint8_t size, uint8_t write, void *priv), void *priv)
{
    mem_trap_t *trap = (mem_trap_t *) calloc(1, sizeof(mem_trap_t));

    if (!mem_trap_mapping_init) {
        memset(&mem_trap_mapping, 0x00, sizeof(mem_mapping_t));
        mem_trap_mapping.enable  = 1;
        mem_trap_mapping.mask    = 0xffffffff;
        mem_trap_mapping.read_b  = mem_trap_readb;
        mem_trap_mapping.read_w  = mem_trap_readw;
        mem_trap_mapping.read_l  = mem_trap_readl;
        mem_trap_mapping.write_b = mem_trap_writeb;
        mem_trap_mapping.write_w = mem_trap_writew;
        mem_trap_mapping.write_l = mem_trap_writel;
        mem_trap_mapping_init    = 1;
    }

    trap->func = func;
    trap->priv = priv;
    trap->next = mem_traps;
    mem_traps  = trap;

    return trap;
}

/* Arm (enable) or disarm a trap on the addresses that match base in every
   bit mask leaves clear: mask is size - 1 for an aligned range, and may
   have holes, as the chipsets' decode masks may. */
void
mem_trap_remap(void *handle, uint8_t enable, uint32_t base, uint32_t mask)
{
    mem_trap_t *trap = (mem_trap_t *) handle;

    if (trap == NULL)
        return;

    /* Chipsets recalculate their traps on every power management register
       write; nothing changes most of the time. */
    enable = !!enable;
    if ((trap->enable == enable) && (!enable || ((trap->base == (base & ~mask)) && (trap->mask == mask))))
        return;

    if (trap->enable) {
        trap->enable = 0;
        mem_trap_walk(trap, mem_trap_unproxy_granule);
    }

    trap->enable = enable;
    trap->base   = base & ~mask;
    trap->mask   = mask;

    mem_trap_count();
    /* Another trap may share granules with the one just taken away. */
    mem_trap_recalc();
    flushmmucache_nopc();
}

void
mem_trap_remove(void *handle)
{
    mem_trap_t *trap = (mem_trap_t *) handle;

    if (trap == NULL)
        return;

    mem_trap_remap(trap, 0, 0, 0);

    for (mem_trap_t **p = &mem_traps; *p != NULL; p = &(*p)->next) {
        if (*p == trap) {
            *p = trap->next;
            break;
        }
    }

    free(trap);
}

/* The mapping a processor access to addr reaches, looking through a trap's
   proxy (for code that identifies a mapping by its handlers). */
mem_mapping_t *
mem_trap_cpu_mapping(uint32_t addr, int write)
{
    mem_mapping_t *map = (write ? write_mapping : read_mapping)[addr >> MEM_GRANULARITY_BITS];

    if (map == &mem_trap_mapping)
        map = mem_trap_real_map(write, addr);

    return map;
}
