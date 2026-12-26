#include "../../src/scsi/scsi_ncr53c8xx.c"

#define CARD_READ  ncr53c8xx_pci_read
#define CARD_WRITE ncr53c8xx_pci_write
#define CARD_NEW   card_new

static void *card_new(void);
#include "scsi_pci_regs_test.h"

void
pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), UNUSED(int set), UNUSED(uint8_t *irq_state))
{
}

uint8_t
i2c_gpio_get_scl(UNUSED(void *dev_handle))
{
    return 1;
}

uint8_t
i2c_gpio_get_sda(UNUSED(void *dev_handle))
{
    return 1;
}

static void *
card_new(void)
{
    ncr53c8xx_t *dev = calloc(1, sizeof(ncr53c8xx_t));

    dev->has_bios  = 1;
    dev->bios_mask = 0xffffc000;
    return dev;
}
