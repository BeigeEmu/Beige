/*
 * Beige: unit tests for the ICH (82801AA) and ICH0 (82801AB) variants of
 * src/chipset/intel_ich2.c, and that the ICH2 (82801BA) keeps its own.
 *
 * intel_ich2.c is included whole so its PCI and GPIO handlers can be called
 * directly. What it calls outside (DMA, the IDE, UHCI, SMBus, ACPI and AC'97
 * devices, I/O handlers...) is stubbed in intel_ich_test_stubs.c, which
 * device_add() makes return NULL: these tests look only at the registers
 * the LPC bridge, IDE and SMBus functions keep themselves. The register
 * facts are the ICH/ICH0 datasheet's (290655-003) and its specification
 * update's (290677-014); the ICH2's are from 290687-002.
 */
#include "../../src/chipset/intel_ich2.c"

static int failures;
static int checks;

#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            failures++;                                                  \
            printf("FAIL %s:%d [%s]: %s\n", __func__, __LINE__, name, #c); \
        }                                                                \
    } while (0)

static uint8_t
rd(ich2_t *dev, int f, int a)
{
    return ich2_read(f, a, 1, dev);
}

static void
wr(ich2_t *dev, int f, int a, uint8_t v)
{
    ich2_write(f, a, 1, v, dev);
}

static uint16_t
rd16(ich2_t *dev, int f, int a)
{
    return rd(dev, f, a) | (rd(dev, f, a + 1) << 8);
}

static ich2_t *
make(int type)
{
    static const device_t *devs[3] = { &ich2_device, &ich_device, &ich0_device };

    return (ich2_t *) ich2_init(devs[type]);
}

static void
test_ids(void)
{
    static const char *names[3] = { "ICH2", "ICH", "ICH0" };
    static const uint16_t f0[3] = { 0x2440, 0x2410, 0x2420 };
    static const uint16_t f1[3] = { 0x244b, 0x2411, 0x2421 };
    static const uint16_t f3[3] = { 0x2443, 0x2413, 0x2423 };
    static const uint8_t  rev[3] = { 0x05, 0x02, 0x02 };

    for (int t = 0; t < 3; t++) {
        const char *name = names[t];
        ich2_t     *dev  = make(t);

        CHECK(rd16(dev, 0, 0x00) == 0x8086);
        CHECK(rd16(dev, 0, 0x02) == f0[t]);
        CHECK(rd16(dev, 1, 0x02) == f1[t]);
        CHECK(rd16(dev, 3, 0x02) == f3[t]);
        CHECK(rd(dev, 0, 0x08) == rev[t]);
        CHECK(rd(dev, 1, 0x08) == rev[t]);
        CHECK(rd(dev, 3, 0x08) == rev[t]);
        /* One UHCI on the ICH/ICH0: no function 4. */
        if (t != 0)
            CHECK(rd(dev, 4, 0x00) == 0xff);
        /* FWH_DEC_EN1 80h on the ICH/ICH0 (8.1.30), FFh on the ICH2. */
        CHECK(rd(dev, 0, 0xe3) == ((t == 0) ? 0xff : 0x80));
        /* FWH_SEL2 / FWH_DEC_EN2 / PIRQE-H: the ICH2's alone. */
        CHECK(rd(dev, 0, 0xee) == ((t == 0) ? 0x78 : 0x00));
        CHECK(rd(dev, 0, 0xf0) == ((t == 0) ? 0x0f : 0x00));
        CHECK(rd(dev, 0, 0x68) == ((t == 0) ? 0x80 : 0x00));
        CHECK(rd(dev, 0, 0x60) == 0x80);
        /* GEN_CNTL 31:24: the ICH0's bit 25 reads 1. */
        CHECK(rd(dev, 0, 0xd3) == ((t == 2) ? 0x02 : 0x00));
        /* IDE and SMBus subsystem IDs: read-only 8086h and the own DID on
           the ICH/ICH0 (9.1.10-11, 11.1.11-12). */
        if (t != 0) {
            CHECK(rd16(dev, 1, 0x2c) == 0x8086);
            CHECK(rd16(dev, 1, 0x2e) == f1[t]);
            CHECK(rd16(dev, 3, 0x2c) == 0x8086);
            CHECK(rd16(dev, 3, 0x2e) == f3[t]);
            wr(dev, 1, 0x2c, 0x34);
            CHECK(rd(dev, 1, 0x2c) == 0x86);
        } else {
            wr(dev, 1, 0x2c, 0x34);
            CHECK(rd(dev, 1, 0x2c) == 0x34);
            CHECK(rd(dev, 3, 0x2c) == 0x34); /* the IDE function's */
        }
        ich2_close(dev);
    }
}

static void
test_lpc_masks(void)
{
    static const char *names[3] = { "ICH2", "ICH", "ICH0" };

    for (int t = 0; t < 3; t++) {
        const char *name = names[t];
        ich2_t     *dev  = make(t);

        /* PCICMD PER (6) and PCISTS DPE/DPED: no parity on the ICH0. */
        wr(dev, 0, 0x04, 0xff);
        CHECK(rd(dev, 0, 0x04) == ((t == 2) ? 0x0f : 0x4f));
        /* PIRQE-H: the ICH2's alone. */
        wr(dev, 0, 0x68, 0x05);
        CHECK(rd(dev, 0, 0x68) == ((t == 0) ? 0x05 : 0x00));
        /* GEN_CNTL 7:0: no XAPIC_EN (7) on the ICH/ICH0. */
        wr(dev, 0, 0xd0, 0xff);
        CHECK(rd(dev, 0, 0xd0) == ((t == 0) ? 0xc7 : 0x47));
        /* GEN_CNTL 31:24: HIDE_MISA (24), PCPCIB_SEL (25, not the ICH0's). */
        wr(dev, 0, 0xd3, 0xff);
        CHECK(rd(dev, 0, 0xd3) == ((t == 2) ? 0x03 : 0x03));
        wr(dev, 0, 0xd3, 0x00);
        CHECK(rd(dev, 0, 0xd3) == ((t == 2) ? 0x02 : 0x00));
        /* FUNC_DIS: no USB2 (4) on the ICH/ICH0. */
        wr(dev, 0, 0xf2, 0x10);
        CHECK(rd(dev, 0, 0xf2) == ((t == 0) ? 0x10 : 0x00));
        wr(dev, 0, 0xf2, 0x00);
        /* FWH_SEL2 / FWH_DEC_EN2 / TRP_FWD_EN / TMR: the ICH2's alone. */
        wr(dev, 0, 0xee, 0x12);
        CHECK(rd(dev, 0, 0xee) == ((t == 0) ? 0x12 : 0x00));
        wr(dev, 0, 0xc0, 0xff);
        CHECK(rd(dev, 0, 0xc0) == ((t == 0) ? 0xf0 : 0x00));
        wr(dev, 0, 0xfd, 0xff);
        CHECK(rd(dev, 0, 0xfd) == ((t == 0) ? 0x02 : 0x00));
        /* MON_TRP_RNG / IO_MON_RNG: C4h-C7h everywhere, C8h-CBh and CDh
           only on the ICH2. */
        wr(dev, 0, 0xc6, 0x34);
        CHECK(rd(dev, 0, 0xc6) == 0x34);
        wr(dev, 0, 0xc8, 0x56);
        CHECK(rd(dev, 0, 0xc8) == ((t == 0) ? 0x56 : 0x00));
        wr(dev, 0, 0xcd, 0x07);
        CHECK(rd(dev, 0, 0xcd) == ((t == 0) ? 0x07 : 0x00));
        /* GEN_PMCON_1/2. */
        wr(dev, 0, 0xa0, 0xff);
        CHECK(rd(dev, 0, 0xa0) == ((t == 0) ? 0x7f : 0x20));
        /* GPI_ROUT: GPI 0, 1, 5-9, 11-13 on the ICH/ICH0 (8.8.1.4). */
        wr(dev, 0, 0xb8, 0xff);
        wr(dev, 0, 0xb9, 0xff);
        CHECK(rd(dev, 0, 0xb8) == ((t == 0) ? 0xff : 0x0f));
        CHECK(rd(dev, 0, 0xb9) == ((t == 0) ? 0xff : 0xfc));
        /* GEN_STS 13:12 (D5h 5:4): TOP_SWAP the ICH2's, CPU_BIST_EN not
           the ICH0's. */
        wr(dev, 0, 0xd5, 0x30);
        CHECK((rd(dev, 0, 0xd5) & 0x30) == ((t == 0) ? 0x30 : ((t == 1) ? 0x10 : 0x00)));
        ich2_close(dev);
    }
}

static void
test_ide_smbus(void)
{
    static const char *names[3] = { "ICH2", "ICH", "ICH0" };

    for (int t = 0; t < 3; t++) {
        const char *name = names[t];
        ich2_t     *dev  = make(t);

        /* IDE_CONFIG: ATA/66 and /100 bits by part. */
        wr(dev, 1, 0x54, 0xff);
        wr(dev, 1, 0x55, 0xff);
        wr(dev, 1, 0x56, 0xff);
        CHECK(rd(dev, 1, 0x54) == ((t == 2) ? 0x00 : 0xff));
        CHECK(rd(dev, 1, 0x55) == ((t == 0) ? 0xf4 : 0x04));
        CHECK(rd(dev, 1, 0x56) == ((t == 0) ? 0x0f : 0x00));
        /* PCISTS bit 12 (RTA) is reserved: a write of 1 leaves it. */
        dev->regs[1][0x07] = 0x38;
        wr(dev, 1, 0x07, 0xff);
        CHECK(rd(dev, 1, 0x07) == 0x10);
        /* SMBus PCISTS: STA (11) alone. */
        dev->regs[3][0x07] = 0x0e;
        wr(dev, 3, 0x07, 0xff);
        CHECK(rd(dev, 3, 0x07) == 0x06);
        ich2_close(dev);
    }
}

static void
test_gpio(void)
{
    static const char *names[3] = { "ICH2", "ICH", "ICH0" };
    static const uint32_t use_sel[3] = { 0x1a003180, 0x00e03060, 0x0ce030e0 };
    static const uint32_t gp_lvl[3]  = { 0x1b3f0000, 0x00200000, 0x00200000 };

    for (int t = 0; t < 3; t++) {
        const char *name = names[t];
        ich2_t     *dev  = make(t);

        CHECK(ich2_gpio_get(dev, 0x00) == use_sel[t]);
        CHECK(ich2_gpio_get(dev, 0x04) == 0x0000ffff);
        CHECK(ich2_gpio_get(dev, 0x0c) == gp_lvl[t]);
        CHECK(ich2_gpio_get(dev, 0x18) == ((t == 0) ? 0x00040000 : 0x00000000));
        /* GPIO_USE_SEL masks. */
        for (int i = 0; i < 4; i++)
            ich2_gpio_write(i, 0xff, dev);
        CHECK(ich2_gpio_get(dev, 0x00) == (use_sel[t] | ich_variants[t].gpio_wmask[0]));
        if (t != 0) {
            /* GP_LVL bits 15:0 read 0 on the ICH/ICH0 (8.10.4). */
            CHECK(ich2_gpio_read(0x0c, dev) == 0x00);
            CHECK(ich2_gpio_read(0x0d, dev) == 0x00);
            /* The outputs GPO 16-17, 21-23 and 25-28 are writable. */
            ich2_gpio_write(0x0e, 0x00, dev);
            CHECK(ich2_gpio_read(0x0e, dev) == 0x00);
            ich2_gpio_write(0x0e, 0xff, dev);
            CHECK(ich2_gpio_read(0x0e, dev) == 0xe3);
            /* A wake from S3 puts the core-well outputs back. */
            ich2_gpio_reset(dev, 1);
            CHECK(ich2_gpio_read(0x0e, dev) == 0x20);
        }
        ich2_close(dev);
    }
}

/* PC/PCI DMA routing (90h-91h) with its pins, and HIDE_ISA. */
static void
test_pcpci(void)
{
    for (int t = 0; t < 3; t++) {
        static const char *names[3] = { "ICH2", "ICH", "ICH0" };
        const char        *name     = names[t];
        ich2_t            *dev      = make(t);

        CHECK(pcpci_route_priv == dev);
        for (int i = 0; i < 4; i++)
            ich2_gpio_write(i, 0x00, dev);
        CHECK(!pcpci_route_hook(dev, 1)); /* 00b: reserved, nothing routed */
        wr(dev, 0, 0x90, 0x55);
        wr(dev, 0, 0x91, 0x54);
        CHECK(pcpci_route_hook(dev, 0) && pcpci_route_hook(dev, 1) && pcpci_route_hook(dev, 7));
        CHECK(!pcpci_route_hook(dev, 4));
        wr(dev, 0, 0x90, 0x5d); /* channel 1 to LPC */
        CHECK(!pcpci_route_hook(dev, 1) && pcpci_route_hook(dev, 3));
        wr(dev, 0, 0x90, 0x55);
        ich2_gpio_write(0, 0x01, dev); /* REQ[A]# is GPI0 */
        wr(dev, 0, 0xd3, 0x00);
        CHECK(pcpci_route_hook(dev, 1) == (t == 2)); /* the ICH0's bit 25 reads 1 */
        wr(dev, 0, 0xd3, 0x02);
        CHECK(pcpci_route_hook(dev, 1));
        ich2_gpio_write(0, 0x03, dev);
        CHECK(!pcpci_route_hook(dev, 1));
        CHECK(!ich2_isa_bridge_hidden(dev));
        wr(dev, 0, 0xd3, 0x01);
        CHECK(ich2_isa_bridge_hidden(dev));
        ich2_close(dev);
        CHECK(pcpci_route_hook == NULL);
    }
}

static uint8_t floated[0x10000];

void
io_set_floated(uint16_t base, uint16_t size, int on)
{
    memset(&floated[base], !!on, size);
}

/* Positive decoding (POS_DEC_EN) as the QDI PlatiniX 2I's BIOS sets it: the
   ranges that are not selected float, unless a subtractive PCI-to-ISA bridge
   takes them to its slots. */
static void
test_isa_subtractive(void)
{
    static const char name[] = "ICH2";
    ich2_t           *dev    = make(0);

    memset(floated, 0, sizeof(floated));
    wr(dev, 0, 0xe6, 0x00);
    CHECK(!floated[0x279]);
    wr(dev, 0, 0xd0, 0x01);
    wr(dev, 0, 0xe0, 0x10); /* COMA 3F8h, COMB 2F8h */
    wr(dev, 0, 0xe1, 0x00); /* LPT 378h, FDC 3F0h */
    wr(dev, 0, 0xe6, 0x0f);
    wr(dev, 0, 0xe7, 0x14); /* KBC and 2Eh, not 62h/66h or 4Eh */
    CHECK(floated[0x279] && floated[0x2e8] && floated[0x3bc] && floated[0x370] && floated[0x4e]);
    CHECK(!floated[0x378] && !floated[0x3f8] && !floated[0x3f0] && !floated[0x60]);
    CHECK(ich2_float_hook(0x279, 1, 0x00, dev) == 1);
    /* The bridge on: 279h (ISA Plug and Play), COM, LPT and FDC reach the slots. */
    ich2_set_isa_subtractive(dev, 1);
    CHECK(!floated[0x279] && !floated[0x2e8] && !floated[0x3bc] && !floated[0x370]);
    CHECK(floated[0x4e] && floated[0x62]);
    wr(dev, 0, 0xe6, 0x0b); /* a later register write keeps it so */
    CHECK(!floated[0x279] && !floated[0x378]);
    ich2_set_isa_subtractive(dev, 0);
    CHECK(floated[0x279] && floated[0x378]);
    ich2_close(dev);
}

int
main(void)
{
    test_ids();
    test_lpc_masks();
    test_ide_smbus();
    test_gpio();
    test_pcpci();
    test_isa_subtractive();
    printf("ich: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
