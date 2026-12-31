/*
 * Beige: the ITE IT8888F PCI-to-ISA bridge's configuration space
 * (src/chipset/ite_it8888.c, included whole): defaults, read-only bits, the
 * class code that follows subtractive decode, the locked subsystem IDs, and
 * the chipset hiding it.
 */
#include "../../src/chipset/ite_it8888.c"

static int checks, failures, hide;

#define CHECK(c)                                          \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            printf("line %d failed: %s\n", __LINE__, #c); \
        }                                                 \
    } while (0)

void
pci_add_card(uint8_t add_type, uint8_t (*read)(int func, int addr, int len, void *priv),
             void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{
    (void) read;
    (void) write;
    (void) priv;
    (void) slot;
    CHECK(add_type == PCI_ADD_BRIDGE);
}

static int hidden(void *priv) { return *(int *) priv; }

static void subtractive(void *priv, int on) { *(int *) priv = on; }

int
main(void)
{
    static const uint8_t def40[0x20] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00,
        0x20, 0xf0, 0xff, 0x01, 0x3f, 0x3f, 0x00, 0x8c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    int   sub = -1;
    void *dev = it8888_device.init(&it8888_device);
#define RD(a)    it8888_read(0, a, 1, dev)
#define WR(a, v) it8888_write(0, a, 1, v, dev)

    CHECK((RD(0) == 0x83) && (RD(1) == 0x12) && (RD(2) == 0x88) && (RD(3) == 0x88));
    CHECK((RD(4) == 0x07) && (RD(6) == 0x80) && (RD(7) == 0x02) && (RD(8) == 0x03));
    for (int i = 0; i < 0x20; i++)
        CHECK(RD(0x40 + i) == def40[i]);
    WR(0x04, 0x00);
    CHECK(RD(0x04) == 0x07);
    /* As the QDI BIOS programs it; the class code turns into an ISA bridge's. */
    CHECK((RD(0x0b) == 0x06) && (RD(0x0a) == 0x80));
    WR(0x57, RD(0x57) | 0xc0);
    it8888_set_subtractive_hook(dev, subtractive, &sub);
    WR(0x51, RD(0x51));
    CHECK(sub == -1);
    WR(0x50, RD(0x50) | 0x01);
    CHECK(sub == 1);
    CHECK((RD(0x57) == 0xcc) && (RD(0x50) == 0x21) && (RD(0x0a) == 0x01));
    WR(0x4a, 0xff);
    CHECK(RD(0x4a) == 0xfb);
    WR(0x70, 0xff);
    WR(0x73, 0xff);
    CHECK((RD(0x70) == 0xc0) && (RD(0x73) == 0xe7));
    WR(0x2c, 0x12);
    CHECK(RD(0x2c) == 0x00);
    WR(0x56, 0x40);
    WR(0x2c, 0x12);
    CHECK(RD(0x2c) == 0x12);
    CHECK(it8888_read(1, 0, 1, dev) == 0xff);
    /* Hidden: no answer, and writes are lost. */
    it8888_set_hidden_hook(dev, hidden, &hide);
    hide = 1;
    CHECK(RD(0) == 0xff);
    WR(0x50, 0x00);
    hide = 0;
    CHECK(RD(0x50) == 0x21);
    it8888_device.reset(dev);
    CHECK((RD(0x50) == 0x20) && (sub == 0));
    it8888_device.close(dev);
    printf("it8888: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
