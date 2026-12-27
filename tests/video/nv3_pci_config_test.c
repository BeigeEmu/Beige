/*
 * Beige: tests of the NVIDIA RIVA 128 / 128 ZX PCI configuration space
 * (src/video/nv/nv3/nv3_core.c, nv3_core_config.c).
 *
 * The card source is included as C and the rest of the card/emulator is stubbed
 * (nv3_pci_config_stubs.c); only nv3_pci_read()/nv3_pci_write() and the device
 * configuration tables are exercised. The values checked are the ones real
 * hardware shows: production RIVA 128 is revision 10h (Rev B), the RIVA 128 ZX
 * is device 0018h revision 20h (0019h only in the ACPI-strap form), BAR0
 * (registers/FIFO) is non-prefetchable and BAR1 (framebuffer) prefetchable,
 * both 16 MB, and the AGP capability list is present only on the AGP form.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/nv/nv3/nv3_core.c"
#include "../../src/video/nv/nv3/nv3_core_config.c"

static int checks;
static int failures;

#define CHECK_EQ(got, want)                                                    \
    do {                                                                       \
        checks++;                                                              \
        if ((got) != (want)) {                                                 \
            failures++;                                                        \
            fprintf(stderr, "line %d: %s = 0x%02x, want 0x%02x\n", __LINE__,   \
                    #got, (unsigned) (got), (unsigned) (want));                \
        }                                                                      \
    } while (0)

static nv3_t card;

static uint8_t
cfg_read(int addr)
{
    return nv3_pci_read(0, addr, 1, NULL);
}

static uint16_t
cfg_read16(int addr)
{
    return cfg_read(addr) | (cfg_read(addr + 1) << 8);
}

static uint32_t
cfg_read32(int addr)
{
    return cfg_read16(addr) | ((uint32_t) cfg_read16(addr + 2) << 16);
}

static void
setup(int revision, int bus)
{
    memset(&card, 0, sizeof(card));
    nv3                        = &card;
    card.nvbase.gpu_revision   = revision;
    card.nvbase.bus_generation = bus;
}

/* The chip_revision config must exist on the plain RIVA 128 and default to
   the production Rev B; without it nv3_init() always read 0 (Rev A). */
static void
test_chip_revision_config(void)
{
    const device_config_t *cfg = NULL;

    for (int i = 0; nv3_config[i].type != CONFIG_END; i++)
        if (nv3_config[i].name && !strcmp(nv3_config[i].name, "chip_revision"))
            cfg = &nv3_config[i];

    CHECK_EQ(cfg != NULL, 1);
    if (!cfg)
        return;
    CHECK_EQ(cfg->type, CONFIG_SELECTION);
    CHECK_EQ(cfg->default_int, NV3_PCI_CFG_REVISION_B00);
    CHECK_EQ(cfg->selection[0].value, NV3_PCI_CFG_REVISION_A00);
    CHECK_EQ(cfg->selection[1].value, NV3_PCI_CFG_REVISION_B00);
}

static void
test_revision_and_device_id(void)
{
    /* Production RIVA 128: 12D2:0018 revision 10h. */
    setup(NV3_PCI_CFG_REVISION_B00, nv_bus_agp_1x);
    CHECK_EQ(cfg_read16(NV3_PCI_CFG_VENDOR_ID), 0x12D2);
    CHECK_EQ(cfg_read16(NV3_PCI_CFG_DEVICE_ID), 0x0018);
    CHECK_EQ(cfg_read(NV3_PCI_CFG_REVISION), 0x10);

    /* Engineering sample form stays selectable. */
    setup(NV3_PCI_CFG_REVISION_A00, nv_bus_pci);
    CHECK_EQ(cfg_read16(NV3_PCI_CFG_DEVICE_ID), 0x0018);
    CHECK_EQ(cfg_read(NV3_PCI_CFG_REVISION), 0x00);

    /* RIVA 128 ZX: device 0018h revision 20h in its normal (ACPI strap
       disabled) form; 0019h is the ACPI-strap form only. */
    setup(NV3_PCI_CFG_REVISION_C00, nv_bus_agp_2x);
    CHECK_EQ(cfg_read16(NV3_PCI_CFG_DEVICE_ID), 0x0018);
    CHECK_EQ(cfg_read(NV3_PCI_CFG_REVISION), 0x20);
}

static void
test_bars(void)
{
    setup(NV3_PCI_CFG_REVISION_B00, nv_bus_agp_1x);

    /* BAR0 registers/FIFO: non-prefetchable. BAR1 framebuffer: prefetchable. */
    CHECK_EQ(cfg_read(NV3_PCI_CFG_BAR0_L), 0x00);
    CHECK_EQ(cfg_read(NV3_PCI_CFG_BAR1_L), 0x08);

    /* Sizing: all-ones to the writable top byte reads back as a 16 MB window,
       the low bytes stay hardwired. */
    nv3_pci_write(0, NV3_PCI_CFG_BAR0_L + 3, 1, 0xFF, NULL);
    nv3_pci_write(0, NV3_PCI_CFG_BAR1_L + 3, 1, 0xFF, NULL);
    CHECK_EQ(cfg_read32(NV3_PCI_CFG_BAR0_L), 0xFF000000);
    CHECK_EQ(cfg_read32(NV3_PCI_CFG_BAR1_L), 0xFF000008);
}

static void
test_capabilities(void)
{
    /* AGP form: CAP_LIST set, CAP_PTR at the AGP capability (44h). */
    setup(NV3_PCI_CFG_REVISION_B00, nv_bus_agp_1x);
    CHECK_EQ(cfg_read(PCI_REG_STATUS_L) & 0x10, 0x10);
    CHECK_EQ(cfg_read(NV3_AGP_CAPABILITIES_POINTER), NV3_AGP_CAPABILITIES_START);

    /* PCI form: no capability list. */
    setup(NV3_PCI_CFG_REVISION_B00, nv_bus_pci);
    CHECK_EQ(cfg_read(PCI_REG_STATUS_L) & 0x10, 0x00);
    CHECK_EQ(cfg_read(NV3_AGP_CAPABILITIES_POINTER), 0x00);
}

int
main(void)
{
    test_chip_revision_config();
    test_revision_and_device_id();
    test_bars();
    test_capabilities();

    printf("NV3 PCI config tests: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
