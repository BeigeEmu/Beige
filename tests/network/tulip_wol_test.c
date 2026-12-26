/* Beige: the 21143-PD's wake on LAN and power management, and that the other chips
 * of the family have none. The driver is included directly, with the rest of the
 * emulator replaced by stubs. */
#include "../../src/network/net_tulip.c"
static int revision;
static int variant;
#define device_get_config_int stub_config_int /* the shared one always gives 0 */
#include "net_wol_stubs.h"
#undef device_get_config_int

/* clang-format off */
int device_get_config_int(const char *s) { return strcmp(s, "revision") ? 0 : revision; }
const char *device_get_config_bios(UNUSED(const char *s)) { return ""; }
uint32_t device_get_bios_local(UNUSED(const device_t *dev), UNUSED(const char *name)) { return variant; }
int rom_init(UNUSED(rom_t *rom), UNUSED(const char *fn), UNUSED(uint32_t addr), UNUSED(int sz), UNUSED(int mask), UNUSED(int off), UNUSED(uint32_t flags)) { return 0; }
uint32_t mem_readl_phys(UNUSED(uint32_t addr)) { return 0; }
void mem_writel_phys(UNUSED(uint32_t addr), UNUSED(uint32_t val)) { }
uint16_t l80225_mii_readw(uint16_t *regs, uint16_t addr) { return (addr == 1) ? 0x782d : regs[addr]; }
void l80225_mii_writew(uint16_t *regs, uint16_t addr, uint16_t val) { regs[addr] = val; }
void pclog(UNUSED(const char *fmt), ...) { }
/* clang-format on */

static TULIPState *dev;

static uint8_t
cfg(int reg)
{
    return tulip_pci_read(0, reg, 1, dev);
}

static void
cfg_w(int reg, uint8_t val)
{
    tulip_pci_write(0, reg, 1, val, dev);
}

static void
wr(int csr, uint32_t val)
{
    tulip_write(CSR(csr), val, dev);
}

static void
start(const device_t *d, int rev)
{
    gpe_events = 0;
    revision   = rev;
    dev        = nic_init(d);
    memcpy(dev->filter[0], &dev->eeprom_data[20], 6);
    dev->csr[6] &= ~CSR6_PR; /* on after a reset */
}

/* As Intel's Windows 2000 driver does before it sleeps. */
static void
program(const uint32_t *filters, uint32_t events)
{
    wr(0, 0xfc000000 | 0x4000);
    for (int i = 0; i < 8; i++)
        wr(1, filters ? filters[i] : 0);
    wr(2, events | 0x70);
    wr(0, 0x4000);
}

static uint32_t
wake_status(int state, int len)
{
    const int before = gpe_events;
    uint32_t  status;

    cfg_w(0xe1, 0x81);
    cfg_w(0xe0, state);
    CHECK(wake_armed);
    CHECK(tulip_receive(dev, frame, len) == 1);
    status = dev->csr2_pm & 0x70;
    CHECK((gpe_events != before) == (status != 0));
    CHECK(((cfg(0xe1) & 0x80) != 0) == (status != 0));
    dev->pmcsr &= ~0x0003; /* D0 without D3's reset, to go on with the same filters */
    dev->csr2_pm &= ~0x70;
    return status;
}

static void
test_pci(void)
{
    start(&dec_tulip_device, 0x41);
    CHECK(cfg(0x08) == 0x41);
    CHECK((cfg(0x06) & 0x10) && (cfg(0x34) == 0xdc));
    CHECK((cfg(0xdc) == 0x01) && (cfg(0xdd) == 0x00) && (cfg(0xde) == 0x01) && (cfg(0xdf) == 0xf6));
    CHECK((dev->eeprom_data[17] & 0x48) == 0x48);
    CHECK(tulip_srom_crc(dev->eeprom_data) == (dev->eeprom_data[126] | (dev->eeprom_data[127] << 8)));

    cfg_w(0x11, 0xd0);
    cfg_w(0x04, 0x07);
    CHECK(io_mapped);
    for (int state = 1; state <= 3; state++) {
        cfg_w(0xe0, state);
        CHECK((cfg(0xe0) == state) && !io_mapped);
        cfg_w(0xe0, 0);
        if (state < 3)
            CHECK(io_mapped && (cfg(0x11) == 0xd0));
    }
    CHECK(!io_mapped && !cfg(0x11) && !cfg(0x04));

    dev->pmcsr = 0x8000;
    cfg_w(0xe1, 0x01);
    CHECK(gpe_events == 1);
    tulip_pci_reset(dev);
    CHECK(cfg(0xe1) == 0x81);
    wr(0, 1); /* nor does a software reset touch it */
    CHECK(cfg(0xe1) == 0x81);
    cfg_w(0xe1, 0x80);
    CHECK(cfg(0xe1) == 0x00);
    nic_close(dev);
}

static void
test_magic(void)
{
    const uint8_t *mac;

    start(&dec_tulip_device, 0x41);
    mac = &dev->eeprom_data[20];
    for (int state = 1; state <= 3; state++) {
        make_magic(bcast, mac);
        program(NULL, 0);
        CHECK(wake_status(state, 200) == 0);
        program(NULL, 2);
        CHECK(wake_status(state, 200) == 0x20);
        CHECK(wake_status(state, 120) == 0);
        make_magic(mac, mac);
        CHECK(wake_status(state, 200) == 0x20);
        make_magic(other, mac); /* not let in by the address filter */
        CHECK(wake_status(state, 200) == 0);
        make_magic(bcast, other);
        CHECK(wake_status(state, 200) == 0);
    }
    CHECK(tulip_read(CSR(15), dev) & 0x4000);
    wr(15, 0x4000);
    CHECK(!(tulip_read(CSR(15), dev) & 0x4000));

    /* The registers of the wake-up address and the password, written in D3 */
    cfg_w(0xe1, 0x81);
    cfg_w(0xe0, 3);
    for (int i = 0; i < 6; i++) {
        cfg_w(0x44 + i, other[i]);
        cfg_w(0x4c + i, 0xe1 + i);
    }
    cfg_w(0x54, 0x02);
    CHECK((cfg(0x44) == 0) && (cfg(0x4c) == 0) && (cfg(0x54) == 0x02));
    make_magic(bcast, other);
    gpe_events = 0;
    for (int i = 0; i < 16; i++) {
        CHECK(!(dev->csr[15] & 0x8000));
        tulip_receive(dev, frame, 200);
    }
    CHECK(!gpe_events && (dev->csr[15] & 0x8000));
    for (int i = 0; i < 6; i++)
        frame[122 + i] = 0xe1 + i;
    tulip_receive(dev, frame, 200);
    CHECK(gpe_events == 1);
    cfg_w(0x55, 0x01); /* locked */
    CHECK((cfg(0x54) == 0xff) && (cfg(0x55) == 0xff));
    cfg_w(0x44, 0xaa);
    tulip_receive(dev, frame, 200);
    CHECK(gpe_events == 2);
    nic_close(dev);
}

/* The examples of the manual's appendix H. */
static void
test_filters(void)
{
    static const uint32_t ipx[8]  = { 0x3, 0xff, 0x3, 0x7, 0x01010101, 0x0e0e0e0c, 0xb3e13620, 0xf7790000 };
    static const uint32_t ipv6[8] = { 0x3, 0xffff, 0, 0, 0x00000d01, 0x0000260c, 0x6f0e7006, 0 };
    static const uint8_t  snap[8] = { 0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x81, 0x37 };
    static const uint8_t  addr[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0x20, 0x0e, 0x8c, 0x6c };
    uint32_t              inverse[8];
    const uint8_t        *mac;

    start(&dec_tulip_device, 0x41);
    mac = &dev->eeprom_data[20];
    program(ipx, 4);
    make_frame(mac, 0x8137);
    CHECK(wake_status(3, 128) == 0x40);
    make_frame(bcast, 0x8137); /* the filters are for unicast */
    CHECK(wake_status(3, 128) == 0);
    make_frame(mac, 0x0800);
    CHECK(wake_status(3, 128) == 0);
    memcpy(&frame[14], snap, 8);
    CHECK(wake_status(3, 128) == 0x40);
    frame[14] = frame[15] = 0xff;
    CHECK(wake_status(3, 128) == 0x40);
    frame[14] = frame[15] = 0xe0;
    CHECK(wake_status(3, 128) == 0x40);
    frame[16] = 4;
    CHECK(wake_status(3, 128) == 0);
    /* a VLAN header moves the pattern by four bytes */
    make_frame(mac, 0x8100);
    frame[16] = 0x81;
    frame[17] = 0x37;
    CHECK(wake_status(3, 128) == 0);
    program(ipx, 0x81000804);
    CHECK(wake_status(3, 128) == 0x40);
    program(ipx, 0); /* wake-up frames off */
    CHECK(wake_status(3, 128) == 0);

    /* two filters as one pattern */
    program(ipv6, 4);
    make_frame(bcast, 0x0800);
    CHECK(wake_status(2, 128) == 0);
    memcpy(&frame[38], addr, 16);
    CHECK(wake_status(2, 128) == 0x40);
    CHECK(wake_status(2, 50) == 0x00);
    frame[13] = 1;
    CHECK(wake_status(2, 128) == 0);

    /* any unicast frame, and the inverse mode */
    program(NULL, 0x204);
    make_frame(mac, 0x0800);
    CHECK(wake_status(1, 128) == 0x40);
    make_frame(bcast, 0x0800);
    CHECK(wake_status(1, 128) == 0);
    memset(inverse, 0, sizeof(inverse));
    inverse[0] = 0x3;
    inverse[4] = 0x07; /* unicast, but not IP */
    inverse[5] = 0x0c;
    inverse[6] = 0x7006;
    program(inverse, 0x204);
    make_frame(mac, 0x0800);
    CHECK(wake_status(1, 128) == 0);
    make_frame(mac, 0x0806);
    CHECK(wake_status(1, 128) == 0x40);
    nic_close(dev);
}

static void
test_link(void)
{
    start(&dec_tulip_device, 0x41);
    tulip_set_link_status(dev, 0);
    for (int state = 1; state <= 3; state++) {
        program(NULL, 1);
        cfg_w(0xe1, 0x81);
        cfg_w(0xe0, state);
        gpe_events = 0;
        tulip_set_link_status(dev, NET_LINK_DOWN);
        CHECK(gpe_events == ((state == 3) ? 0 : 1));
        tulip_set_link_status(dev, 0);
        CHECK(gpe_events == ((state == 3) ? 1 : 2));
        CHECK((dev->csr2_pm & 0x70) == 0x10);
        cfg_w(0xe0, 0);
        /* the status outlives D3's reset, until it is cleared through CSR2-PM */
        wr(0, 0x04000000);
        CHECK((tulip_read(CSR(2), dev) & 0x70) == 0x10);
        wr(2, 0x70);
        CHECK(!(tulip_read(CSR(2), dev) & 0x70));
        wr(0, 0);
    }
    nic_close(dev);
}

/* The PHY: no link while it negotiates, or without a cable */
static void
test_phy(void)
{
    start(&dec_tulip_device, 0x41);
    CHECK((tulip_mii_read(dev, 1, 1) & 0x0024) == 0x0024);
    tulip_mii_write(dev, 1, 0, 0x9200);
    CHECK(tulip_mii_read(dev, 1, 0) == 0x1000);
    timer_enable(&dev->aneg_timer); /* the stub does not start it */
    CHECK(!(tulip_mii_read(dev, 1, 1) & 0x0024));
    timer_disable(&dev->aneg_timer);
    CHECK((tulip_mii_read(dev, 1, 1) & 0x0024) == 0x0024);
    tulip_set_link_status(dev, NET_LINK_DOWN);
    CHECK(!(tulip_mii_read(dev, 1, 1) & 0x0024));
    nic_close(dev);

    start(&dec_tulip_device, 0x20);
    tulip_mii_write(dev, 1, 0, 0x9200);
    CHECK(tulip_mii_read(dev, 1, 0) == 0x9200);
    nic_close(dev);
}

/* The chips without power management */
static void
test_others(const device_t *d, int var, uint8_t rev)
{
    variant = var;
    start(d, 0x20);
    CHECK(cfg(0x08) == rev);
    CHECK((cfg(0x06) == 0x80) && !cfg(0x34) && !cfg(0xdc));
    cfg_w(0x11, 0xd0);
    cfg_w(0x04, 0x07);
    cfg_w(0xe1, 0x01);
    cfg_w(0xe0, 0x03);
    CHECK(io_mapped && !cfg(0xe0) && !cfg(0xe1));
    CHECK(!dev->pmcsr && !dev->onnow);
    wr(0, 0x04000000);
    CHECK(!dev->onnow);
    wr(2, 0x207);
    CHECK(!dev->csr2_pm);
    if (var != 3)
        CHECK(dev->eeprom_data[17] == 0x00);
    make_magic(bcast, &dev->eeprom_data[(var == 3) ? 0 : 20]);
    tulip_receive(dev, frame, 200);
    CHECK(!gpe_events);
    nic_close(dev);
}

int
main(void)
{
    (void) make_pause; /* the 21143 has no flow control */
    test_pci();
    test_magic();
    test_filters();
    test_link();
    test_phy();
    test_others(&dec_tulip_device, 0, 0x20);
    test_others(&dec_tulip_21140_device, 1, 0x20);
    test_others(&dec_tulip_21140_device, 2, 0x20);
    test_others(&dec_tulip_21040_device, 3, 0x20);
    printf("21143 wake on LAN: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
