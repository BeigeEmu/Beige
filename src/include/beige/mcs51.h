/*
 * Beige  A fork of 86Box with extra features.
 *
 *        An MCS-51 (8051) core for microcontrollers inside emulated
 *        devices: the instruction set, internal RAM, the SFRs every
 *        8051 has, timers 0 and 1 (modes 0-3) and the interrupt
 *        system. Chip-specific SFRs and interrupt sources (the
 *        80C552's I2C unit, ports wired to a board) are the owner's,
 *        through the hooks.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#ifndef BEIGE_MCS51_H
#define BEIGE_MCS51_H

#include <stdint.h>

#define MCS51_SFR_P0   0x80
#define MCS51_SFR_SP   0x81
#define MCS51_SFR_DPL  0x82
#define MCS51_SFR_DPH  0x83
#define MCS51_SFR_PCON 0x87
#define MCS51_SFR_TCON 0x88
#define MCS51_SFR_TMOD 0x89
#define MCS51_SFR_TL0  0x8a
#define MCS51_SFR_TL1  0x8b
#define MCS51_SFR_TH0  0x8c
#define MCS51_SFR_TH1  0x8d
#define MCS51_SFR_P1   0x90
#define MCS51_SFR_P2   0xa0
#define MCS51_SFR_IE   0xa8
#define MCS51_SFR_P3   0xb0
#define MCS51_SFR_IP   0xb8
#define MCS51_SFR_PSW  0xd0
#define MCS51_SFR_ACC  0xe0
#define MCS51_SFR_B    0xf0

typedef struct mcs51_t {
    const uint8_t *code;      /* program memory */
    uint32_t       code_mask; /* its size - 1 (a power of two) */

    uint8_t  iram[256];
    uint8_t  sfr[256]; /* 80h-FFh used */
    uint16_t pc;
    uint64_t cycles; /* machine cycles run */

    /* Interrupts in service: the priority levels (bit 0 low, bit 1 high). */
    uint8_t in_service;

    void *priv;
    /* External data memory (MOVX). */
    uint8_t (*xread)(void *priv, uint16_t addr);
    void    (*xwrite)(void *priv, uint16_t addr, uint8_t val);
    /* SFR hooks: called for every SFR read and write; a read hook returns the
       value read (sfr[] holds what was written), a write hook sees the new
       value after it is stored. Either may be NULL. */
    uint8_t (*sfr_read)(void *priv, uint8_t addr, uint8_t stored);
    void    (*sfr_write)(void *priv, uint8_t addr, uint8_t val);
    /* Chip interrupt sources beyond timers 0/1 and INT0/1: return the vector
       of a pending, enabled one (0 when none) and its priority (0/1). */
    uint16_t (*irq_poll)(void *priv, int *prio);
    /* Called when the core vectors to a chip interrupt (to clear a flag
       hardware clears); may be NULL. */
    void (*irq_ack)(void *priv, uint16_t vector);
} mcs51_t;

extern void mcs51_reset(mcs51_t *cpu);
/* Run at least `cycles` machine cycles; returns how many ran. */
extern int mcs51_run(mcs51_t *cpu, int cycles);

#endif /*BEIGE_MCS51_H*/
