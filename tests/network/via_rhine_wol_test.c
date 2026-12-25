/* Beige: the VIA Rhine's wake on LAN, PAUSE frames and MIB counters. The driver is
 * included directly, with the rest of the emulator replaced by stubs. */
#include "../../src/network/net_via_rhine.c"
#include "net_wol_stubs.h"

static rhine_t *dev;

static uint8_t
cfg(int reg)
{
    return rhine_pci_read(0, reg, 1, dev);
}

static void
cfg_w(int reg, uint8_t val)
{
    rhine_pci_write(0, reg, 1, val, dev);
}

static void
start(const device_t *d)
{
    gpe_events = 0;
    dev        = rhine_init(d);
    rhine_reset(dev);
    rhine_set_link_status(dev, 0);
}

/* One frame in D3 with PME# enabled: the WOL status it left (register 1 above). */
static int
wake_status(int len)
{
    int before = gpe_events;
    int status;

    cfg_w(0x45, 0x81);
    rhine_write8(dev, 0xac, 0xff);
    rhine_write8(dev, 0xad, 0xff);
    cfg_w(0x44, 0x03);
    CHECK(wake_armed);
    CHECK(rhine_receive(dev, frame, len) == 1);
    cfg_w(0x44, 0x00);
    CHECK(!wake_armed);
    status = rhine_read8(dev, 0xa8) | (rhine_read8(dev, 0xa9) << 8);
    CHECK((gpe_events != before) == (status != 0));
    CHECK(((cfg(0x45) & 0x80) != 0) == (status != 0));
    return status;
}

/* A pattern as VIA's Linux driver sets it (rhine_set_wol). */
static void
set_pattern(int n, const uint8_t *mask)
{
    uint8_t  bytes[128];
    int      count = 0;
    uint32_t crc;

    for (int i = 0; i < 128; i++) {
        if (mask[i >> 3] & (1 << (i & 7)))
            bytes[count++] = frame[i];
    }
    crc = rhine_crc32_le(bytes, count);
    if (n >= 4)
        rhine_write8(dev, 0xa3, 0x04);
    for (int i = 0; i < 16; i++)
        rhine_write8(dev, 0xc0 + ((n & 3) * 16) + i, mask[i]);
    for (int i = 0; i < 4; i++)
        rhine_write8(dev, 0xb0 + ((n & 3) * 4) + i, crc >> (24 - (i * 8)));
    rhine_write8(dev, 0xa7, 0x04);
}

static void
test_wake(const device_t *d, int patterns)
{
    static const uint8_t arp_mask[16] = { 0x00, 0x30, 0x20, 0x00, 0xc0, 0x03 };
    static const int     bits[6]      = { 0x01, 0x02, 0x04, 0x08, 0x200, 0x100 };
    const uint8_t       *mac;

    start(d);
    mac = &dev->regs[REG_PAR];
    make_magic(bcast, mac);
    CHECK(wake_status(200) == 0); /* nothing enabled */
    rhine_write8(dev, 0xa0, 0x20);
    CHECK(wake_status(200) == 0x20);
    CHECK(wake_status(120) == 0);
    make_magic(bcast, other);
    CHECK(wake_status(200) == 0);
    rhine_write8(dev, 0xa4, 0x20);
    make_magic(bcast, mac);
    CHECK(wake_status(200) == 0);

    make_frame(mac, 0x0800);
    rhine_write8(dev, 0xa0, 0x10);
    CHECK(wake_status(128) == 0x10);
    make_frame(other, 0x0800);
    CHECK(wake_status(128) == 0);
    rhine_write8(dev, 0xa4, 0xff);

    make_frame(bcast, 0x0806);
    for (int n = 0; n < 6; n++) {
        set_pattern(n, arp_mask);
        CHECK(wake_status(128) == 0); /* not enabled */
        rhine_write8(dev, (n < 4) ? 0xa0 : 0xa2, bits[n] >> ((n < 4) ? 0 : 8));
        CHECK(wake_status(128) == ((n < patterns) ? bits[n] : 0));
        frame[41] ^= 1;
        CHECK(wake_status(128) == 0);
        frame[41] ^= 1;
        CHECK(wake_status(40) == 0);
        rhine_write8(dev, 0xa4, 0xff);
        rhine_write8(dev, 0xa6, 0xff);
    }

    /* Without PME_En only the status; PME_OVR forces PME#. */
    rhine_write8(dev, 0xa0, 0x20);
    make_magic(bcast, mac);
    gpe_events = 0;
    cfg_w(0x45, 0x80);
    cfg_w(0x44, 0x03);
    rhine_receive(dev, frame, 200);
    CHECK((cfg(0x45) == 0x80) && !gpe_events);
    rhine_write8(dev, 0xa3, 0x80);
    rhine_receive(dev, frame, 200);
    CHECK(gpe_events == 1);
    /* The status outlives a PCI reset. */
    rhine_reset(dev);
    CHECK((cfg(0x45) == 0x80) && (cfg(0x44) == 0x00));
    CHECK(rhine_read8(dev, 0xa8) & 0x20);

    /* Link changes */
    cfg_w(0x45, 0x81);
    rhine_write8(dev, 0xac, 0xff);
    rhine_write8(dev, 0xa0, 0xc0);
    cfg_w(0x44, 0x03);
    rhine_set_link_status(dev, NET_LINK_DOWN);
    CHECK(rhine_read8(dev, 0xa8) == 0x80);
    rhine_set_link_status(dev, 0);
    CHECK(rhine_read8(dev, 0xa8) == 0xc0);
    rhine_close(dev);
}

static void
test_pause_mib(void)
{
    start(&via_vt6105m_device);
    rhine_write8(dev, 0x08, 0x0a); /* start, receiver on */
    make_pause(0x0100);
    pause_quanta = -1;
    rhine_receive(dev, frame, 64);
    CHECK(pause_quanta == -1); /* flow control off */
    rhine_write8(dev, 0x99, 0x02);
    rhine_write8(dev, 0x94, 0x10);
    rhine_receive(dev, frame, 64);
    CHECK(pause_quanta == 0x0100);
    make_pause(0);
    rhine_receive(dev, frame, 64);
    CHECK(pause_quanta == 0);
    frame[15] = 9; /* an opcode it does not know */
    rhine_receive(dev, frame, 64);
    for (int i = 0; i < 24; i++) {
        const int val = rhine_read8(dev, 0x96) | (rhine_read8(dev, 0x97) << 8);

        CHECK(val == ((i == 7) ? 1 : (i == 8) ? 2 : 0)); /* cleared as they are read */
    }
    rhine_close(dev);

    /* The Rhine II's bit is in MISC_CR0. */
    start(&via_vt6102_device);
    rhine_write8(dev, 0x08, 0x0a);
    make_pause(5);
    pause_quanta = -1;
    rhine_receive(dev, frame, 64);
    CHECK(pause_quanta == -1);
    rhine_write8(dev, 0x80, 0x08);
    rhine_receive(dev, frame, 64);
    CHECK(pause_quanta == 5);
    rhine_close(dev);
}

int
main(void)
{
    test_wake(&via_vt6102_device, 4);
    test_wake(&via_vt6105_device, 6);
    test_wake(&via_vt6105m_device, 6);
    test_pause_mib();
    printf("VIA Rhine wake on LAN: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
