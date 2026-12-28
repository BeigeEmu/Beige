/* Tekram DC-390: the EEPROM's data line shows in the first byte of the PCI
   registers. Tekram's DOS driver reads the card's settings there, also when
   the card's BIOS is off, and passes over a card whose checksum is wrong.
   The plain AMD cards have no EEPROM: their vendor ID must stay. */
#undef NDEBUG
#include "../../src/scsi/scsi_pcscsi.c"

static bool data_line;

bool
nmc93cxx_eeprom_read(UNUSED(nmc93cxx_eeprom_t *dev))
{
    return data_line;
}

static int failures;

static void
check(const char *what, int local, int has_bios, bool line, int len, uint8_t want)
{
    esp_t *dev = calloc(1, sizeof(esp_t));

    dev->local    = local;
    dev->has_bios = has_bios;
    data_line     = line;
    uint8_t got = esp_pci_read(0, 0x00, len, dev);
    if (got != want) {
        printf("%s: BIOS %s, line %d, %d bytes: %02x, not %02x\n", what, has_bios ? "on" : "off", line, len, got, want);
        failures++;
    }
    free(dev);
}

int
main(void)
{
    for (int bios = 0; bios < 2; bios++) {
        check("DC-390", 0, bios, false, 1, 0x00);
        check("DC-390", 0, bios, true, 1, 0x22);
        check("DC-390", 0, bios, false, 4, 0x22); /* the ID read whole */
        check("Am53C974", 1, bios, false, 1, 0x22);
    }
    printf("%d failed\n", failures);
    return failures != 0;
}
