/* Beige: the DP83815's wake on LAN, power management and PAUSE frames. The driver is
 * included directly, with the rest of the emulator replaced by stubs. */
#include "../../src/network/net_dp83815.c"
#include "net_wol_stubs.h"

static dp83815_t *dev;

static uint8_t
cfg(int reg)
{
    return dp83815_pci_read(0, reg, 1, dev);
}

static void
cfg_w(int reg, uint8_t val)
{
    dp83815_pci_write(0, reg, 1, val, dev);
}

static uint32_t
rd(uint32_t reg)
{
    return dp83815_access_read(dev, reg, 4);
}

static void
wr(uint32_t reg, uint32_t val)
{
    dp83815_access_write(dev, reg, 4, val);
}

static void
filter_ram(uint32_t addr, uint32_t val)
{
    wr(RxFilterAddr, addr);
    wr(RxFilterData, val);
}

static void
start(void)
{
    gpe_events     = 0;
    card.tx_pause  = 0.0;
    dev            = dp83815_init(&dp83815_device);
    dp83815_reset(dev);
    wr(ChipCmd, ChipReset);
}

/* The data sheet's steps into wake-on-LAN mode, one frame in the given state, and
   back: the WCSR status that it left. */
static uint32_t
wake_status(uint32_t enables, uint32_t rfcr, int state, int len)
{
    const int before = gpe_events;
    uint32_t  status;

    wr(ChipCmd, RxOff);
    wr(RxRingPtr, 0);
    wr(ChipCmd, RxOn);
    wr(RxFilterAddr, rfcr);
    wr(WOLCmd, enables);
    rd(WOLCmd);
    cfg_w(0x45, 0x81);
    cfg_w(0x44, state);
    CHECK(wake_armed == (state || (enables & 0x3ff)));
    CHECK(dp83815_receive(dev, frame, len) == 1);
    cfg_w(0x44, 0x00);
    status = rd(WOLCmd) & ~0x7ffu;
    CHECK(!(rd(WOLCmd) & ~0x7ffu)); /* cleared by reading */
    CHECK((gpe_events != before) == ((status & ~0x00100000u) != 0));
    CHECK(((cfg(0x45) & 0x80) != 0) == ((status & ~0x00100000u) != 0));
    CHECK(((rd(ClkRun) & 0x8100) == 0x8100) == ((status & ~0x00100000u) != 0));
    wr(ClkRun, 0x8000); /* the same bits as in PMCSR */
    CHECK(cfg(0x45) == 0x00);
    CHECK(!wake_armed);
    return status;
}

static void
test_pci(void)
{
    start();
    CHECK(cfg(0x06) & 0x10);
    CHECK(cfg(0x34) == 0x40);
    CHECK((cfg(0x40) == 0x01) && (cfg(0x41) == 0x00));
    CHECK((cfg(0x42) == 0x82) && (cfg(0x43) == 0xff));
    CHECK((cfg(0x44) == 0x00) && (cfg(0x45) == 0x00));

    /* Only configuration space answers in D1-D3, and there is no interrupt. */
    cfg_w(0x11, 0xd0);
    cfg_w(0x3c, 0x0b);
    cfg_w(0x04, 0x07);
    CHECK(io_mapped);
    for (int state = 1; state <= 3; state++) {
        cfg_w(0x44, state);
        CHECK(cfg(0x44) == state);
        CHECK(!io_mapped);
        cfg_w(0x44, 0x00);
        if (state < 3)
            CHECK(io_mapped && (cfg(0x11) == 0xd0));
    }
    /* Leaving D3 resets configuration space. */
    CHECK(!io_mapped && !cfg(0x11) && !cfg(0x04) && !cfg(0x3c));

    /* PME# is asserted when it is enabled with an event pending. */
    dev->pmcsr = 0x8000;
    cfg_w(0x45, 0x01);
    CHECK(gpe_events == 1);
    cfg_w(0x45, 0x01);
    CHECK(gpe_events == 1);
    dp83815_reset(dev);
    CHECK(cfg(0x45) == 0x81);
    dp83815_close(dev);
}

static void
test_wake(void)
{
    const uint32_t all = 0xF0000000u; /* filter on, any broadcast, multicast, unicast */
    static const uint8_t mcast[6] = { 0x01, 0x00, 0x5e, 0x01, 0x02, 0x03 };
    const uint8_t       *mac;

    start();
    mac = dev->mac;
    for (int state = 0; state <= 3; state++) {
        make_magic(bcast, mac);
        CHECK(wake_status(0x000, all, state, 200) == 0);
        CHECK(wake_status(0x200, all, state, 200) == 0x80000000u);
        CHECK(wake_status(0x200, all, state, 120) == 0);
        CHECK(wake_status(0x200, 0x80000000u, state, 200) == 0); /* not let in */
        make_magic(bcast, other);
        CHECK(wake_status(0x200, all, state, 200) == 0);

        make_frame(mac, 0x0800);
        CHECK(wake_status(0x002, 0x88000000u, state, 128) == 0x00800000u);
        CHECK(wake_status(0x3fd, 0x88000000u, state, 128) == 0);
        make_frame(mcast, 0x0800);
        CHECK(wake_status(0x004, all, state, 128) == 0x01000000u);
        make_frame(bcast, 0x0800);
        CHECK(wake_status(0x008, all, state, 128) == 0x02000000u);
        CHECK(wake_status(0x010, all, state, 128) == 0);
        make_frame(bcast, 0x0806);
        CHECK(wake_status(0x010, all, state, 128) == 0x04000000u);
        CHECK(wake_status(0x010, 0x80400000u, state, 128) == 0x04000000u); /* accept ARP */
    }

    /* SecureOn */
    make_magic(bcast, mac);
    for (int i = 0; i < 6; i++)
        frame[122 + i] = 0x10 + i;
    filter_ram(0x00a, 0x1110);
    filter_ram(0x00c, 0x1312);
    filter_ram(0x00e, 0x1514);
    CHECK(wake_status(0x600, all, 3, 200) == 0x80000000u);
    CHECK(wake_status(0x600, all, 3, 127) == 0x00100000u);
    frame[127] ^= 1;
    CHECK(wake_status(0x600, all, 3, 200) == 0x00100000u);
    CHECK(wake_status(0x200, all, 3, 200) == 0x80000000u);

    /* The four pattern buffers: 14 bytes, one of them masked. */
    make_frame(bcast, 0x1234);
    for (int n = 0; n < 4; n++) {
        const uint32_t base = ((n < 2) ? 0x280 : 0x300) + ((n & 1) * 2);

        for (int i = 0; i < 14; i += 2)
            filter_ram(base + (i * 2), frame[i] | (frame[i + 1] << 8) | ((i == 6) ? 0x10000 : 0));
        filter_ram(0x006 + ((n >> 1) * 2), (n & 1) ? 0x0e00 : 0x000e);
        CHECK(wake_status(0x020 << n, all, 3, 128) == (0x08000000u << n));
        CHECK(wake_status(0x1e0 & ~(0x020 << n), all, 3, 128) == 0);
        /* the receive filter takes the frame for the pattern alone */
        CHECK(wake_status(0x020 << n, 0x80000000u | (0x00800000u << n), 3, 128) == (0x08000000u << n));
        filter_ram(0x006 + ((n >> 1) * 2), 0x0f0f); /* the odd byte does not count */
        CHECK(wake_status(0x020 << n, all, 3, 128) == (0x08000000u << n));
        frame[6] ^= 0xff;
        CHECK(wake_status(0x020 << n, all, 3, 128) == (0x08000000u << n));
        frame[7] ^= 0xff;
        CHECK(wake_status(0x020 << n, all, 3, 128) == 0);
        frame[7] ^= 0xff;
        frame[6] ^= 0xff;
        wr(RxFilterAddr, base + 12);
        CHECK(rd(RxFilterData) == 0x10000u + frame[6] + (frame[7] << 8));
        filter_ram(0x006 + ((n >> 1) * 2), 0);
    }

    /* The receiver must be on. */
    make_magic(bcast, mac);
    gpe_events = 0;
    wr(WOLCmd, 0x200);
    wr(RxFilterAddr, all);
    wr(ChipCmd, RxOff);
    cfg_w(0x45, 0x81);
    cfg_w(0x44, 0x03);
    dp83815_receive(dev, frame, 200);
    CHECK(!gpe_events);
    dp83815_close(dev);
}

static void
test_link(void)
{
    start();
    wr(RxFilterAddr, 0x80000000u);
    wr(MICR, 0x0002);
    wr(WOLCmd, 0x001);
    cfg_w(0x45, 0x81);
    cfg_w(0x44, 0x03);
    dp83815_set_link_status(dev, NET_LINK_DOWN);
    CHECK((gpe_events == 1) && (cfg(0x45) == 0x81));
    cfg_w(0x44, 0x00);
    CHECK(rd(WOLCmd) == 0x00400001u);
    CHECK(rd(MISR) == 0x8000);
    CHECK(rd(MISR) == 0x0000);
    wr(MISR, 0x4800); /* link and auto-negotiation masked */
    dp83815_set_link_status(dev, 0);
    CHECK(gpe_events == 1);
    wr(MISR, 0x4000);
    dp83815_set_link_status(dev, NET_LINK_DOWN);
    CHECK(gpe_events == 1);
    dp83815_set_link_status(dev, 0); /* auto-negotiation complete */
    CHECK(gpe_events == 2);
    wr(MICR, 0x0000);
    dp83815_set_link_status(dev, NET_LINK_DOWN);
    CHECK(gpe_events == 2);
    dp83815_close(dev);
}

/* The packet that woke the machine is kept, and handed over afterwards. */
static void
test_retained(void)
{
    start();
    make_magic(bcast, dev->mac);
    wr(RxFilterAddr, 0xF0000000u);
    wr(WOLCmd, 0x200);
    wr(ChipCmd, RxOn);
    cfg_w(0x45, 0x81);
    cfg_w(0x44, 0x02);
    dp83815_receive(dev, frame, 200);
    CHECK(dev->wake_len == 200);
    CHECK(!(rd(IntrStatus) & IntrRxDone));
    cfg_w(0x44, 0x00);
    cfg_w(0x45, 0x80);
    wr(ChipCmd, RxOff);
    wr(RxRingPtr, 0x1000);
    CHECK(dev->wake_len == 200);
    wr(ChipCmd, RxOn);
    CHECK(dev->wake_len == 0);
    wr(ChipCmd, ChipReset);
    CHECK(rd(WOLCmd) == 0);

    /* With PME enabled, nothing else gets in, even in D0. */
    wr(RxFilterAddr, 0xF0000000u);
    wr(RxRingPtr, 0x1000);
    wr(ChipCmd, RxOn);
    make_frame(bcast, 0x0800);
    rd(IntrStatus);
    dev->rx_active = true;
    cfg_w(0x45, 0x01);
    dp83815_receive(dev, frame, 128);
    CHECK(!(rd(IntrStatus) & IntrRxIdle));
    cfg_w(0x45, 0x00);
    dp83815_receive(dev, frame, 128);
    CHECK(rd(IntrStatus) & IntrRxIdle); /* reached the (empty) ring */
    dp83815_close(dev);
}

static void
test_pause(void)
{
    start();
    card.byte_period = NET_PERIOD_100M;
    wr(ChipCmd, RxOn);
    wr(ChipConfig, 0x0000E000u);
    make_pause(0x0100);
    pause_quanta = -1;
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == -1); /* off */
    CHECK(!(rd(PauseCmd) & 0x00200000u));
    wr(PauseCmd, 0x40000000u);
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == -1); /* not negotiated */
    wr(PauseCmd, 0x80000000u);
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == -1); /* not to this address */
    wr(PauseCmd, 0xC0000000u);
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == 0x0100);
    CHECK(!(rd(PauseCmd) & 0x00C00000u)); /* the stub does not start the interval */
    card.tx_pause = 0x0100 * 64 * card.byte_period;
    CHECK((rd(PauseCmd) & 0xFFFF0000u) == 0xC0C00000u);
    CHECK((rd(PauseCmd) & 0xFFFF) >= 0x00FF);
    wr(PauseCmd, 0); /* ends it */
    CHECK(pause_quanta == 0);
    card.tx_pause = 0.0;

    wr(PauseCmd, 0x00010123u); /* by hand */
    CHECK(pause_quanta == 0x0123);

    /* Negotiated: advertised here and by the partner, at full duplex. */
    wr(ChipConfig, 0x0001E000u);
    CHECK(rd(PauseCmd) == 0x00200000u);
    wr(PauseCmd, 0x40000000u);
    make_pause(7);
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == 7);
    memcpy(frame, dev->mac, 6);
    frame[17] = 9;
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == 7);
    wr(PauseCmd, 0x20000000u);
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == 9);
    frame[15] = 9; /* an opcode it does not know */
    dp83815_receive(dev, frame, 64);
    CHECK(pause_quanta == 9);
    dp83815_close(dev);
}

/* What the EEPROM loads: Beige's holds the data sheet's defaults. */
static void
test_eeprom(void)
{
    start();
    wr(PCIBusCfg, 0x00000004u);
    CHECK((rd(ChipConfig) & 0x00FFE000u) == 0x0005E000u);
    CHECK(rd(WOLCmd) == 0x0000000Au);
    CHECK(rd(RxFilterAddr) == 0xC8000000u);
    for (int i = 0; i < 6; i += 2) {
        wr(RxFilterAddr, i);
        CHECK(rd(RxFilterData) == (uint32_t) (dev->mac[i] | (dev->mac[i + 1] << 8)));
    }
    /* No power management if it says so. */
    dev->eeprom_words[3] &= 0x7fff;
    dev->eeprom_words[11] = (dp83815_eeprom_checksum(dev->eeprom_words) << 8) | 0x55;
    CHECK(!(cfg(0x06) & 0x10) && !cfg(0x34) && !cfg(0x40));
    cfg_w(0x44, 0x03);
    CHECK(!cfg(0x44) && !(dev->pmcsr & 3));
    dp83815_close(dev);
}

int
main(void)
{
    test_pci();
    test_wake();
    test_link();
    test_retained();
    test_pause();
    test_eeprom();
    printf("DP83815 wake on LAN: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
