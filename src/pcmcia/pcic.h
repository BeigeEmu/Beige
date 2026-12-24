/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The 82365SL-compatible (ExCA) socket core of pcic_pd6722.c, as
 *             the controllers built on it use it: the Cirrus CL-PD6722 and
 *             a plain Intel 82365SL (revision 0) on ISA (pcic_pd6722.c
 *             itself), the Intel 82092AA (pcic_i82092aa.c) and the Cirrus
 *             CL-PD6729 (pcic_pd6729.c) on PCI, and the Vadem VG-469
 *             (pcic_vg469.c) on ISA.  One controller per machine.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#ifndef PCMCIA_PCIC_H
#define PCMCIA_PCIC_H

#include <stdint.h>

#define PCIC_CHIP_PD6722   0
#define PCIC_CHIP_I82092AA 1
#define PCIC_CHIP_I82365SL 2 /* the plain 82365SL, ID 82h: no extensions */
#define PCIC_CHIP_PD6729   3
#define PCIC_CHIP_VG469    4 /* Vadem VG-469 */

#define PD6729_REVISION    0x07 /* PCI revision and mask revision */

typedef struct pcic_t pcic_t;

/* A controller of the chip with that many sockets (1-4), its index/data
   ports not decoded yet (pcic_set_ports()) and its memory windows answering.
   NULL when there already is one. */
extern pcic_t *pcic_create(int chip, int sockets);
extern void    pcic_destroy(pcic_t *dev);
/* Every socket register to its reset value: power off, RESET asserted,
   every window closed, nothing pending. */
extern void    pcic_regs_reset(pcic_t *dev);

/* The index port at base, data at base + 1, while on. */
extern void    pcic_set_ports(pcic_t *dev, uint16_t base, int on);
/* Whether the memory windows answer (the PCI command register's memory
   space enable). */
extern void    pcic_set_mem_enable(pcic_t *dev, int on);
/* CL-PD6729: whether the I/O windows answer (the PCI command register's I/O
   space enable). */
extern void    pcic_set_io_enable(pcic_t *dev, int on);
/* CL-PD6729: how its interrupt pins are wired -- each to its ISA IRQ, or only
   IRQ3/INTA# to the slot's INTA# -- and the function that drives INTA#. */
extern void    pcic_set_pd6729_wiring(pcic_t *dev, int isa, void (*inta)(void *priv, int level), void *priv);
/* 82092AA: which interrupts go to INTA# instead of an ISA IRQ -- its PPIRR,
   bit 2s socket s's status change, bit 2s + 1 its card's IREQ -- and the
   function that drives INTA#. */
extern void    pcic_set_pci_route(pcic_t *dev, uint8_t route, void (*inta)(void *priv, int level), void *priv);
/* 82092AA: PCICON bit 5, which lets the memory windows' timing bits be
   written. */
extern void    pcic_set_enhanced_timing(pcic_t *dev, int on);

#endif /*PCMCIA_PCIC_H*/
