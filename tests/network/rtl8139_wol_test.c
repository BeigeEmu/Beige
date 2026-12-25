/* Beige: the RTL8139's wake on LAN, power states and PAUSE frames. The driver is
 * included directly, with the rest of the emulator replaced by stubs. */
#include "../../src/network/net_rtl8139.c"
#include "net_wol_stubs.h"

static RTL8139State *s;

static uint8_t
cfg(int reg)
{
    return rtl8139_pci_read(0, reg, 1, s);
}

static void
cfg_w(int reg, uint8_t val)
{
    rtl8139_pci_write(0, reg, 1, val, s);
}

static void
reg_w(int reg, uint8_t val)
{
    rtl8139_io_writeb(reg, val, s);
}

/* One frame in D3 with PME# enabled: 1 if it woke the machine. */
static int
wakes(int len)
{
    int before = gpe_events;
    int ret;

    cfg_w(0x55, 0x81); /* clear PME_Status */
    cfg_w(0x54, 0x03);
    ret = rtl8139_do_receive(s, frame, len);
    CHECK(ret == len);
    CHECK((gpe_events != before) == ((cfg(0x55) & 0x80) != 0));
    cfg_w(0x54, 0x00);
    return gpe_events != before;
}

/* The checksums as Realtek's drivers compute them, written out bit by bit. */
static uint8_t
driver_crc8(const uint8_t *p, const uint8_t *mask, int len, int whole)
{
    uint8_t crc  = 0xff;
    int     last = 0;

    for (int i = 0; i < len; i++)
        if (mask[i >> 3] & (1 << (i & 7)))
            last = i;
    for (int i = 0; i < len; i++) {
        uint8_t c = p[i];
        uint8_t a;

        if (!(mask[i >> 3] & (1 << (i & 7))))
            continue;
        a = ((((crc & 0x78) ^ (crc >> 1)) >> 3) ^ (c & 0x0f)) | (uint8_t) (crc << 4);
        if ((i == last) && !whole)
            return a;
        crc = ((uint8_t) ((((uint8_t) (c ^ a)) >> 1) ^ (a & 0x78)) >> 3) | (uint8_t) (a << 4);
    }
    return crc;
}

static uint16_t
driver_crc16(const uint8_t *p, const uint8_t *mask, int len)
{
    uint16_t crc = 0xffff;

    for (int i = 0; i < len; i++) {
        if (!(mask[i >> 3] & (1 << (i & 7))))
            continue;
        for (int b = 0; b < 8; b++) {
            int x = (crc >> 15) ^ ((p[i] >> b) & 1);

            if (x)
                crc = ((crc & 0xf7ef) << 1) | ((~crc & 0x0810) << 1) | 1;
            else
                crc <<= 1;
        }
    }
    return crc;
}

static void
set_frame(int n, const uint8_t *mask, int mask_len, uint8_t crc, uint8_t lsb)
{
    for (int i = 0; i < mask_len; i++)
        reg_w(0x8c + (n * 8) + i, mask[i]);
    reg_w(0x84 + n, crc);
    reg_w(0xcc + n, lsb);
}

static void
start(const device_t *dev)
{
    gpe_events = 0;
    s          = nic_init(dev);
    rtl8139_pci_reset(s);
    cfg_w(0x10, 0x00);
    cfg_w(0x11, 0xe0);
    cfg_w(0x04, 0x05);
    rtl8139_set_link_status(s, 0);
    reg_w(0x44, 0x0a); /* own address and broadcasts */
}

static void
test_capability(void)
{
    start(&rtl8139a_device);
    CHECK(cfg(0x06) == 0x80);
    CHECK(cfg(0x34) == 0x00);
    CHECK(cfg(0x50) == 0x00);
    cfg_w(0x54, 0x03);
    CHECK(io_mapped);
    nic_close(s);

    start(&rtl8139c_device);
    CHECK(cfg(0x06) == 0x90);
    CHECK(cfg(0x34) == 0x50);
    CHECK(cfg(0x50) == 0x01);
    CHECK(cfg(0x51) == 0x00);
    CHECK((cfg(0x52) == 0xc2) && (cfg(0x53) == 0xf7));
    CHECK(io_mapped);
    cfg_w(0x54, 0x03);
    CHECK(cfg(0x54) == 0x03);
    CHECK(wake_armed == (cfg(0x55) & 0x01));
    CHECK(!io_mapped); /* only configuration space in D3 */
    cfg_w(0x54, 0x00);
    CHECK(io_mapped);
    /* PMEn off: no capability; a software reset leaves it alone. */
    reg_w(0x50, 0xc0);
    reg_w(0x52, 0x0c);
    reg_w(0x50, 0x00);
    CHECK((cfg(0x34) == 0x00) && (cfg(0x06) == 0x80));
    reg_w(0x37, 0x10);
    CHECK(cfg(0x34) == 0x00);
    nic_close(s);
}

static void
test_magic(void)
{
    start(&rtl8139c_device);
    make_magic(s->phys, s->phys);
    CHECK(!wakes(200)); /* not enabled */
    reg_w(0x50, 0xc0);
    reg_w(0x59, 0x20);
    reg_w(0x50, 0x00);
    CHECK(wakes(200));
    make_magic(bcast, s->phys);
    CHECK(wakes(200));
    make_magic(other, s->phys);
    CHECK(!wakes(200)); /* another station's */
    make_magic(bcast, other);
    CHECK(!wakes(200));
    make_magic(bcast, s->phys);
    CHECK(!wakes(120)); /* cut short */

    /* D0: no wake-up; and without PME_En only the status is set. */
    gpe_events = 0;
    cfg_w(0x55, 0x80);
    cfg_w(0x54, 0x00);
    rtl8139_do_receive(s, frame, 200);
    CHECK(!(cfg(0x55) & 0x80) && !gpe_events);
    cfg_w(0x54, 0x03);
    rtl8139_do_receive(s, frame, 200);
    CHECK((cfg(0x55) & 0x80) && !gpe_events);
    cfg_w(0x55, 0x01); /* enabled with the event pending */
    CHECK(gpe_events == 1);
    CHECK(cfg(0x55) == 0x81);
    /* A PCI reset keeps the event for the system to read, and returns to D0. */
    rtl8139_pci_reset(s);
    CHECK(cfg(0x55) == 0x81);
    CHECK(cfg(0x54) == 0x00);
    nic_close(s);
}

static void
test_frames(void)
{
    uint8_t  mask[16];
    uint16_t c16;

    start(&rtl8139c_device);
    /* An ARP request for an address: type, operation, target IP (offsets 12, 13,
       20, 21, 38-41, so mask bits 0, 1, 8, 9, 26-29). */
    make_frame(bcast, 0x0806);
    memset(mask, 0, sizeof(mask));
    mask[0] = 0x03;
    mask[1] = 0x03;
    mask[3] = 0x3c;
    for (int whole = 0; whole < 2; whole++) {
        for (int n = 0; n < 8; n++) {
            set_frame(n, mask, 8, driver_crc8(&frame[12], mask, 64, whole), frame[41]);
            CHECK(wakes(128));
            CHECK(!wakes(40)); /* ends before the pattern does */
            frame[41] ^= 0x10; /* another address: the last byte differs */
            CHECK(!wakes(128));
            frame[41] ^= 0x10;
            frame[39] ^= 0x01; /* the checksum differs */
            CHECK(!wakes(128));
            frame[39] ^= 0x01;
            frame[30] ^= 0xff; /* a byte outside the mask */
            CHECK(wakes(128));
            frame[30] ^= 0xff;
            set_frame(n, (const uint8_t[8]) { 0 }, 8, 0, 0);
            CHECK(!wakes(128));
        }
    }

    /* The 8139C's long frames: from offset 0, 16-bit checksum; 2 and 3 are one. */
    reg_w(0x50, 0xc0);
    reg_w(0x5a, 0x20);
    reg_w(0x50, 0x00);
    memset(mask, 0, sizeof(mask));
    mask[1]  = 0x30;
    mask[15] = 0x81;
    c16      = driver_crc16(frame, mask, 128);
    set_frame(2, mask, 16, c16 & 0xff, c16 >> 8);
    reg_w(0x87, 0);
    CHECK(wakes(128));
    frame[127] ^= 1;
    CHECK(!wakes(128));
    frame[127] ^= 1;
    CHECK(!wakes(127));
    set_frame(2, (const uint8_t[16]) { 0 }, 16, 0, 0);
    mask[15] = 0;
    mask[7]  = 0x81;
    c16      = driver_crc16(frame, mask, 64);
    set_frame(1, mask, 8, c16 & 0xff, c16 >> 8);
    CHECK(wakes(128));
    nic_close(s);

    /* The 8139B's keep the offset of 12 and the 8-bit checksum. */
    start(&rtl8139b_device);
    make_frame(bcast, 0x0806);
    reg_w(0x50, 0xc0);
    reg_w(0x5a, 0x20);
    reg_w(0x50, 0x00);
    memset(mask, 0, sizeof(mask));
    mask[0]  = 0x03;
    mask[15] = 0x81;
    set_frame(4, mask, 16, driver_crc8(&frame[12], mask, 128, 1), frame[139]);
    CHECK(wakes(200));
    CHECK(!wakes(139));
    nic_close(s);
}

static void
test_config5_link_pause(void)
{
    int before;

    start(&rtl8139c_plus_device);
    make_frame(s->phys, 0x0800);
    CHECK(!wakes(128));
    reg_w(0xd8, 0x10);
    CHECK(wakes(128));
    make_frame(bcast, 0x0800);
    CHECK(!wakes(128));
    reg_w(0xd8, 0x40);
    CHECK(wakes(128));

    /* The link comes back. */
    reg_w(0x50, 0xc0);
    reg_w(0x59, 0x10);
    reg_w(0x50, 0x00);
    cfg_w(0x55, 0x81);
    cfg_w(0x54, 0x03);
    before = gpe_events;
    rtl8139_set_link_status(s, NET_LINK_DOWN);
    CHECK(gpe_events == before);
    rtl8139_set_link_status(s, 0);
    CHECK(gpe_events == before + 1);
    cfg_w(0x54, 0x00);

    /* PAUSE */
    reg_w(0x37, 0x0c);
    make_pause(0x1234);
    CHECK(rtl8139_do_receive(s, frame, 64) == 64);
    CHECK(pause_quanta == 0x1234);
    make_pause(0);
    rtl8139_do_receive(s, frame, 64);
    CHECK(pause_quanta == 0);
    nic_close(s);
}

int
main(void)
{
    test_capability();
    test_magic();
    test_frames();
    test_config5_link_pause();
    printf("RTL8139 wake on LAN: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
