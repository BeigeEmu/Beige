#include "../../src/scsi/scsi_pcscsi.c"

#define CARD_READ  esp_pci_read
#define CARD_WRITE esp_pci_write
#define CARD_NEW   card_new

static void *card_new(void);
#include "scsi_pci_regs_test.h"

static void *
card_new(void)
{
    esp_t *dev = calloc(1, sizeof(esp_t));

    dev->local    = 1;
    dev->has_bios = 1;
    return dev;
}
