#include "../../src/scsi/scsi_buslogic.c"

#define CARD_READ  BuslogicPCIRead
#define CARD_WRITE BuslogicPCIWrite
#define CARD_NEW   card_new

static void *card_new(void);
#include "scsi_pci_regs_test.h"

void
x54x_io_set(x54x_t *dev, uint32_t base, UNUSED(uint8_t len))
{
    decoder_add(base, dev);
}

void
x54x_io_remove(x54x_t *dev, uint32_t base, UNUSED(uint8_t len))
{
    decoder_remove(base, dev);
}

void
x54x_mem_set_addr(UNUSED(x54x_t *dev), UNUSED(uint32_t base))
{
}

void
x54x_mem_disable(UNUSED(x54x_t *dev))
{
}

static void *
card_new(void)
{
    x54x_t *dev = calloc(1, sizeof(x54x_t));

    dev->ven_data = calloc(1, sizeof(buslogic_card_t));
    ((buslogic_data_t *) dev->ven_data)->has_bios = 1;
    return dev;
}
