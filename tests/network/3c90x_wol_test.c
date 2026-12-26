/* Beige: the 3Com EtherLink XL's remote wake-up, power states and PAUSE frames.
 * The driver is included directly, with the rest of the emulator replaced by stubs. */
#include "../../src/network/net_3c90x.c"
#include <stdbool.h>
#include <beige/nmc93cxx.h>
#define dma_bm_read  stub_dma_bm_read
#define dma_bm_write stub_dma_bm_write
#define network_tx   stub_network_tx
#include "net_wol_stubs.h"
#undef dma_bm_read
#undef dma_bm_write
#undef network_tx

static uint8_t  mem[0x4000];
static uint8_t  sent[2048];
static int      sent_len;
static tc90x_t *dev;

/* clang-format off */
void dma_bm_read(uint32_t addr, uint8_t *data, uint32_t size, UNUSED(int unit)) { memcpy(data, &mem[addr & 0x3fff], size); }
void dma_bm_write(uint32_t addr, const uint8_t *data, uint32_t size, UNUSED(int unit)) { memcpy(&mem[addr & 0x3fff], data, size); }
void network_tx(UNUSED(netcard_t *c), uint8_t *buf, int len) { memcpy(sent, buf, len); sent_len = len; }
int rom_present(UNUSED(const char *fn)) { return 0; }
int rom_init(UNUSED(rom_t *rom), UNUSED(const char *fn), UNUSED(uint32_t address), UNUSED(int size), UNUSED(int mask), UNUSED(int file_offset), UNUSED(uint32_t flags)) { return 0; }
/* clang-format on */

static uint8_t
cfg(int reg)
{
    return tc90x_pci_read(0, reg, 1, dev);
}

static void
cfg_w(int reg, uint8_t val)
{
    tc90x_pci_write(0, reg, 1, val, dev);
}

static void
command(uint16_t val)
{
    tc90x_reg_write(dev, 0x0e, val, 2);
}

static void
put32(uint32_t addr, uint32_t val)
{
    for (int i = 0; i < 4; i++)
        mem[addr + i] = val >> (i * 8);
}

/* What the system does: the base addresses, and I/O, memory and bus mastering on. */
static void
configure(void)
{
    cfg_w(0x10, 0x00);
    cfg_w(0x11, 0x60);
    cfg_w(0x04, 0x07);
}

static void
start(const device_t *d)
{
    gpe_events = 0;
    wake_armed = 0;
    dev        = tc90x_init(d);
    configure();
    command(0x8007); /* SetRxFilter: station, multicast, broadcast */
    command(0x2000); /* RxEnable */
}

/* PowerMgmtEvent, in window 7 */
static void
pme_w(uint16_t val)
{
    command(0x0807);
    tc90x_reg_write(dev, 0x0c, val, 2);
}

static uint16_t
pme_r(void)
{
    command(0x0807);
    return tc90x_reg_read(dev, 0x0c, 2);
}

/* One frame in a power state with pmeEn set: the events it left. */
static int
wake_in(int state, int len)
{
    int before = gpe_events;
    int events;

    tc90x_rx_flush(dev); /* one still there would count again */

    cfg_w(0xe1, 0x81);
    cfg_w(0xe0, state);
    CHECK((cfg(0xe0) & 0x03) == state);
    CHECK(wake_armed == ((state != 0) && ((dev->pme_event & 7) != 0) && !dev->is_900b));
    CHECK(io_mapped == (state == 0));
    CHECK(tc90x_rx(dev, frame, len) == 1);
    CHECK((gpe_events != before) == ((cfg(0xe1) & 0x80) != 0));
    cfg_w(0xe1, 0x80); /* the system: pmeStatus cleared, pmeEn off */
    CHECK(!(cfg(0xe1) & 0x81));
    cfg_w(0xe0, 0x00);
    CHECK(!wake_armed);
    if (state == 3)
        CHECK((cfg(0x04) == 0) && (cfg(0x11) == 0)); /* lost, coming from D3 */
    configure();
    events = pme_r();
    CHECK((pme_r() & 0x70) == 0); /* cleared by reading */
    CHECK((gpe_events != before) == ((events & 0x70) != 0));
    return events & 0x70;
}

/* The patterns downloaded as the reference says: TxReset, then one DPD with rndupDefeat. */
static void
download(const uint8_t *pat, int len)
{
    command(0x5800);
    memcpy(&mem[0x200], pat, len);
    put32(0x100, 0);
    put32(0x104, 0x10000000);
    put32(0x108, 0x200);
    put32(0x10c, 0x80000000 | len);
    tc90x_reg_write(dev, 0x24, 0x100, 4);
    tc90x_engine(dev);
    CHECK(dev->tx_q_count == 1);
}

static void
make_arp(void)
{
    static const uint8_t ip[4] = { 157, 55, 199, 72 };

    make_frame(bcast, 0x0806);
    frame[20] = 0;
    frame[21] = 1;
    memcpy(&frame[38], ip, 4);
}

/* The example of the technical reference: an ARP request for one IP address. */
static const uint8_t arp_pattern[9] = { 0xc2, 0x71, 0xf4, 0x10, 0x00, 0xf3, 0x19, 0x08, 0xd7 };

static void
test_wake(void)
{
    uint8_t  two[32];
    uint32_t crc;

    start(&threec905b_device);
    CHECK((cfg(0x06) & 0x10) && (cfg(0x34) == 0xdc) && (cfg(0xdc) == 0x01));
    CHECK((cfg(0xde) == 0x01) && (cfg(0xdf) == 0x76)); /* D1, D2, PME# from D1, D2 and D3hot */

    make_magic(bcast, dev->station_addr);
    for (int st = 0; st < 4; st++) {
        pme_w(0);
        CHECK(wake_in(st, 200) == 0); /* nothing enabled */
        pme_w(0x02);
        CHECK(wake_in(st, 200) == (st ? 0x20 : 0)); /* no effect in D0 */
        tc90x_rx_flush(dev);
    }
    CHECK(wake_in(3, 200) == 0x20);
    CHECK(dev->rx_count == 1); /* the frame waits for the driver */
    tc90x_rx_flush(dev);
    CHECK(wake_in(3, 120) == 0);
    CHECK(dev->rx_count == 0);
    make_magic(bcast, other);
    CHECK(wake_in(3, 200) == 0);
    /* The receive filter and the receiver count. */
    make_magic(other, dev->station_addr);
    CHECK(wake_in(3, 200) == 0);
    make_magic(dev->station_addr, dev->station_addr);
    CHECK(wake_in(3, 200) == 0x20);
    command(0x8004);
    CHECK(wake_in(3, 200) == 0);
    command(0x8007);
    command(0x1800); /* RxDisable */
    CHECK(wake_in(3, 200) == 0);
    command(0x2000);
    /* A full FIFO never holds the queue. */
    tc90x_rx_flush(dev);
    pme_w(0x02);
    cfg_w(0xe0, 0x03);
    for (int i = 0; i < 40; i++)
        CHECK(tc90x_rx(dev, frame, 256) == 1);
    CHECK((dev->rx_count > 1) && (dev->rx_count < 40));
    cfg_w(0xe0, 0x00);
    configure();
    CHECK(pme_r() == 0x22);
    tc90x_rx_flush(dev);

    /* Without pmeEn only the status; enabling it asserts PME#. */
    gpe_events = 0;
    cfg_w(0xe1, 0x80);
    cfg_w(0xe0, 0x03);
    CHECK(!wake_armed);
    tc90x_rx(dev, frame, 200);
    CHECK((cfg(0xe1) == 0x80) && !gpe_events);
    cfg_w(0xe1, 0x01);
    CHECK((cfg(0xe1) == 0x81) && (gpe_events == 1));
    /* A reset ends it all. */
    tc90x_reset(dev);
    CHECK(!wake_armed && !cfg(0xe0) && !cfg(0xe1) && !pme_r());
    configure();
    command(0x8007);
    command(0x2000);

    /* Patterns */
    make_arp();
    pme_w(0x01);
    CHECK(wake_in(3, 60) == 0); /* none downloaded */
    download(arp_pattern, sizeof(arp_pattern));
    CHECK(wake_in(3, 60) == 0x10);
    CHECK(wake_in(1, 42) == 0x10);
    frame[41] ^= 1;
    CHECK(wake_in(3, 60) == 0);
    frame[41] ^= 1;
    pme_w(0x02);
    CHECK(wake_in(3, 60) == 0); /* not enabled */
    /* Two patterns, the second with both values in bytes of their own: 20 bytes from 70 on. */
    pme_w(0x01);
    memcpy(two, arp_pattern, sizeof(arp_pattern));
    make_frame(dev->station_addr, 0x0800);
    crc      = tc90x_crc32(&frame[70], 20);
    two[9]   = 0xff;
    two[10]  = 70;
    two[11]  = 20;
    two[12]  = 0;
    for (int i = 0; i < 4; i++)
        two[13 + i] = crc >> (i * 8);
    download(two, 17);
    CHECK(wake_in(2, 128) == 0x10);
    CHECK(wake_in(2, 89) == 0); /* shorter than the pattern */
    frame[89] ^= 0x80;
    CHECK(wake_in(2, 128) == 0);
    make_arp();
    CHECK(wake_in(2, 60) == 0x10);
    command(0x5800); /* TxReset clears them */
    CHECK(wake_in(2, 60) == 0);

    /* A packet that came just before the sleep */
    tc90x_rx_flush(dev);
    make_magic(bcast, dev->station_addr);
    pme_w(0x02);
    tc90x_rx(dev, frame, 200);
    gpe_events = 0;
    cfg_w(0xe1, 0x01);
    cfg_w(0xe0, 0x03);
    CHECK((gpe_events == 1) && (cfg(0xe1) == 0x81));
    cfg_w(0xe1, 0x80);
    cfg_w(0xe0, 0x00);
    configure();
    tc90x_rx_flush(dev);

    /* Link changes, both ways, from the state when the enable was set */
    pme_w(0x04);
    CHECK(wake_in(3, 200) == 0);
    cfg_w(0xe1, 0x01);
    cfg_w(0xe0, 0x03);
    gpe_events = 0;
    tc90x_set_link_state(dev, NET_LINK_DOWN);
    CHECK((gpe_events == 1) && (cfg(0xe1) == 0x81));
    cfg_w(0xe1, 0x80);
    cfg_w(0xe0, 0x00);
    configure();
    CHECK(pme_r() == 0x44);
    pme_w(0x04);
    cfg_w(0xe1, 0x01);
    cfg_w(0xe0, 0x03);
    gpe_events = 0;
    tc90x_set_link_state(dev, 0);
    CHECK(gpe_events == 1);
    cfg_w(0xe0, 0x00);
    configure();
    pme_w(0x00);
    CHECK(pme_r() == 0x00); /* an event is masked by its enable */

    /* PowerMgmtCtrl's copy at 7Ch cannot clear pmeStatus. */
    CHECK(cfg(0xe1) & 0x80);
    tc90x_reg_write(dev, 0x7c, 0x8002, 2);
    CHECK((cfg(0xe0) == 0x02) && (cfg(0xe1) == 0x80));
    tc90x_close(dev);
}

/* The 3C900B has the power states and no wake-up; the 3C905 neither. */
static void
test_others(void)
{
    start(&threec900b_device);
    CHECK((cfg(0xdc) == 0x01) && (cfg(0xdf) == 0x76));
    make_magic(bcast, dev->station_addr);
    pme_w(0x07);
    CHECK(wake_in(3, 200) == 0);
    CHECK(dev->rx_count == 0);
    tc90x_close(dev);

    start(&threec905_device);
    CHECK(!(cfg(0x06) & 0x10) && !cfg(0x34) && !cfg(0xdc));
    make_magic(bcast, dev->station_addr);
    pme_w(0x07);
    cfg_w(0xe1, 0x01);
    cfg_w(0xe0, 0x03);
    CHECK(!cfg(0xe0) && !cfg(0xe1) && !wake_armed && io_mapped);
    tc90x_rx(dev, frame, 200);
    CHECK(!gpe_events && (dev->rx_count == 1)); /* received as ever */
    tc90x_close(dev);
}

static void
test_pause(const device_t *d, int has_it)
{
    start(d);
    make_pause(0x0123);
    pause_quanta = -1;
    tc90x_rx(dev, frame, 64);
    CHECK((pause_quanta == -1) && (dev->rx_count == 1)); /* off: an ordinary multicast */
    tc90x_rx_flush(dev);
    command(0x0803);
    tc90x_reg_write(dev, 0x06, 0x0120, 2);
    tc90x_rx(dev, frame, 64);
    CHECK(pause_quanta == (has_it ? 0x0123 : -1));
    CHECK(dev->rx_count == !has_it);
    tc90x_rx_flush(dev);
    make_pause(0);
    tc90x_rx(dev, frame, 64);
    CHECK(pause_quanta == (has_it ? 0 : -1));
    tc90x_close(dev);
}

/* A short packet still leaves with 60 bytes, zeros after its own. */
static void
test_padding(void)
{
    for (int queued = 0; queued < 2; queued++) {
        start(&threec905b_device);
        if (!queued)
            command(0x4800); /* TxEnable */
        memset(&mem[0x200], 0xaa, 64);
        put32(0x100, 0);
        put32(0x104, 0x10000000);
        put32(0x108, 0x200);
        put32(0x10c, 0x80000000 | 42);
        sent_len = 0;
        memset(sent, 0x55, sizeof(sent));
        tc90x_reg_write(dev, 0x24, 0x100, 4);
        tc90x_engine(dev);
        if (queued) {
            CHECK(sent_len == 0);
            command(0x4800);
        }
        CHECK((sent_len == 60) && (sent[41] == 0xaa) && (sent[42] == 0) && (sent[59] == 0));
        CHECK(dev->tx_fifo_used == 0);
        tc90x_close(dev);
    }
}

int
main(void)
{
    test_wake();
    test_others();
    test_pause(&threec905b_device, 1);
    test_pause(&threec900b_device, 1);
    test_pause(&threec905_device, 0);
    test_padding();
    printf("3C90x wake on LAN: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
