/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          NV3 PMC - Master control for the chip
 *
 *
 *
 * Authors: Connor Hyde, <mario64crashed@gmail.com> I need a better email address ;^)
 *          Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2024-2025 starfrost
 *          Copyright 2026 Marcos Alves
 */

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h> // DEPENDENT!!!
#include <beige/video.h>
#include <beige/nv/vid_nv.h>
#include <beige/nv/vid_nv3.h>

void nv3_pmc_init(void)
{
    nv_log("Initialising PMC...\n");

    if (nv3->nvbase.gpu_revision == NV3_PCI_CFG_REVISION_A00)
        nv3->pmc.boot = NV3_BOOT_REG_REV_A00;
    else if (nv3->nvbase.gpu_revision == NV3_PCI_CFG_REVISION_B00)
        nv3->pmc.boot = NV3_BOOT_REG_REV_B00;
    else
        nv3->pmc.boot = NV3_BOOT_REG_REV_C00;

    /* INTR_EN_0 resets to INTA_DISABLED; the resman turns it on */
    nv3->pmc.intr_en = 0;

    nv_log("Initialising PMC: Done\n");
}

void nv3_pmc_clear_interrupts(void)
{
    nv_log_verbose_only("Clearing IRQs\n");
    pci_clear_irq(nv3->nvbase.pci_slot, PCI_INTA, &nv3->nvbase.pci_irq_state);
}

/* INTA is driven by the ORed hardware interrupts (bits 30:0 of INTR_0) when INTR_EN_0 is
   INTA_HARDWARE (1), by the SOFTWARE bit (31) when it is INTA_SOFTWARE (2), and not at all when it
   is INTA_DISABLED (0). The field is taken bit by bit (envytools: bit 0 hardware, bit 1 software). */
static bool nv3_pmc_inta_asserted(void)
{
    uint32_t intr = (uint32_t) nv3->pmc.intr;

    return ((nv3->pmc.intr_en & NV3_PMC_INTR_EN_HARDWARE) && (intr & 0x7FFFFFFF))
        || ((nv3->pmc.intr_en & NV3_PMC_INTR_EN_SOFTWARE) && (intr & 0x80000000));
}

// Handle hardware interrupts
// We only clear when we need to, in other functions...
uint32_t nv3_pmc_handle_interrupts(bool send_now)
{
    // TODO: Real-Mode Compatibility Interrupts

    uint32_t new_intr_value = 0x00;

    // set the new interrupt value

    // the registers are designed to line up so you can enable specific interrupts

    // Check Mediaport interrupts
    if (nv3->pme.intr & nv3->pme.intr_en)
        new_intr_value |= (NV3_PMC_INTERRUPT_PMEDIA_PENDING << NV3_PMC_INTERRUPT_PMEDIA);

    // Check FIFO interrupts
    if (nv3->pfifo.intr & nv3->pfifo.intr_en)
        new_intr_value |= (NV3_PMC_INTERRUPT_PFIFO_PENDING << NV3_PMC_INTERRUPT_PFIFO);

    // PFB interrupt is VBLANK PGRAPH interrupt...what nvidia...
    if (nv3->pgraph.intr_0 & (1 << 8)
    && nv3->pgraph.intr_en_0 & (1 << 8))
        new_intr_value |= (NV3_PMC_INTERRUPT_PFB_PENDING << NV3_PMC_INTERRUPT_PFB);

    if (nv3->pgraph.intr_0 & nv3->pgraph.intr_en_0 & ~(1 << 8)) // otherwise PGRAPH-0 interrupt
        new_intr_value |= (NV3_PMC_INTERRUPT_PGRAPH0_PENDING << NV3_PMC_INTERRUPT_PGRAPH0);

    /* PDMA (PGRAPH's DMA engine) is PMC bit 13; PGRAPH's INVALID register reaches PMC through INTR_0 bit 0 */
    if (nv3->pgraph.intr_dma & nv3->pgraph.intr_en_dma)
        new_intr_value |= (NV3_PMC_INTERRUPT_PGRAPH1_PENDING << NV3_PMC_INTERRUPT_PGRAPH1);

    // check video overlay interrupts
    if (nv3->pvideo.intr & nv3->pvideo.intr_en)
        new_intr_value |= (NV3_PMC_INTERRUPT_PVIDEO_PENDING << NV3_PMC_INTERRUPT_PVIDEO);

    // check PIT interrupts
    if (nv3->ptimer.intr & nv3->ptimer.intr_en)
        new_intr_value |= (NV3_PMC_INTERRUPT_PTIMER_PENDING << NV3_PMC_INTERRUPT_PTIMER);

    // check bus interrupts
    if (nv3->pbus.intr & nv3->pbus.intr_en)
        new_intr_value |= (NV3_PMC_INTERRUPT_PBUS_PENDING << NV3_PMC_INTERRUPT_PBUS);

    /* SOFTWARE (31) is a plain register bit: it stays as the host last wrote it */
    new_intr_value |= (uint32_t) nv3->pmc.intr & 0x80000000;

    nv3->pmc.intr = new_intr_value;

    /* INTR_0 shows what is pending whatever INTR_EN_0 says; the pin follows INTR_EN_0. A read
       (send_now false) only refreshes the value. */
    if (send_now)
    {
        if (nv3_pmc_inta_asserted())
        {
            nv_log_verbose_only("Firing interrupt NV3_PMC_INTR_0=0x%08x (INTR_EN_0=%d)\n", nv3->pmc.intr, nv3->pmc.intr_en);
            pci_set_irq(nv3->nvbase.pci_slot, PCI_INTA, &nv3->nvbase.pci_irq_state);
        }
        else
            nv3_pmc_clear_interrupts();
    }

    return nv3->pmc.intr;
}

//
// ****** Read/Write functions start ******
//

uint32_t nv3_pmc_read(uint32_t address)
{
    uint32_t ret = 0x00;

    switch (address)
    {
        case NV3_PMC_BOOT:
            ret = nv3->pmc.boot;
            break;
        case NV3_PMC_INTR:
            /* Reading has no side effects: the line follows the pending, enabled sources */
            ret = nv3_pmc_handle_interrupts(false);
            break;
        case NV3_PMC_INTR_EN:
            ret = nv3->pmc.intr_en;
            break;
        /* INTR_READ_0: the INTA pin's level. It is active low: 0 (LOW) while the interrupt is asserted. */
        case NV3_PMC_INTR_READ:
            nv3_pmc_handle_interrupts(false);
            ret = nv3_pmc_inta_asserted() ? 0 : 1;
            break;
        case NV3_PMC_ENABLE:
            ret = nv3->pmc.enable;
            break;
    }

    return ret;
}

void nv3_pmc_write(uint32_t address, uint32_t value)
{
    switch (address)
    {
        /* Bits 30:0 are read only (each comes from its unit's INTR/INTR_EN); SOFTWARE (31) is
           read/write and asserts INTA when INTR_EN_0 is INTA_SOFTWARE */
        case NV3_PMC_INTR:
            nv3->pmc.intr = (nv3->pmc.intr & 0x7FFFFFFF) | (value & 0x80000000);
            nv3_pmc_handle_interrupts(true);
            break;
        case NV3_PMC_INTR_EN:
            nv3->pmc.intr_en = value & 0x03;
            nv3_pmc_handle_interrupts(true);
            break;
        case NV3_PMC_ENABLE:
            nv3->pmc.enable = value;
            break;
    }
}
