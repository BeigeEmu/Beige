/*
 * Beige  The Intel 82092AA PC Card controller (src/pcmcia/pcic_i82092aa.c
 *             on the socket core of pcic_pd6722.c) against a fake card, fake
 *             PCI configuration access, I/O space, memory map and PIC: its
 *             configuration space, the index/data ports where its base address
 *             puts them, its two or four sockets and its own register
 *             differences from the CL-PD6722 (82092AA data sheet, 3.1-3.2).
 *
 *             No test framework; returns non-zero on failure.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pic.h>
#include <beige/timer.h>
#include <beige/pci.h>
#include <beige/pcmcia.h>
#include <beige/plat_unused.h>

static int checks, failures;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
        }                                                 \
    } while (0)

/* ---- the platform ---------------------------------------------------- */

void pclog_ex(UNUSED(const char *f), UNUSED(va_list a)) { }
void pclog(UNUSED(const char *f), ...) { }

/* Card cycle timing: the 82092AA charges none. */
double cpuclock = 100000000.0;
double isa_timing = 12.0;
void   sub_cycles(UNUSED(int c)) { }

static int inits;
void *
device_add(const device_t *d)
{
    inits++;
    return d->init(d);
}

/* I/O space: one handler set per port. */
static struct {
    uint8_t (*inb)(uint16_t, void *);
    uint16_t (*inw)(uint16_t, void *);
    void (*outb)(uint16_t, uint8_t, void *);
    void (*outw)(uint16_t, uint16_t, void *);
    void *priv;
} port[0x10000];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
              UNUSED(uint32_t (*inl)(uint16_t, void *)), void (*outb)(uint16_t, uint8_t, void *),
              void (*outw)(uint16_t, uint16_t, void *), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), void *priv)
{
    for (int i = 0; i < size; i++) {
        port[base + i].inb  = inb;
        port[base + i].inw  = inw;
        port[base + i].outb = outb;
        port[base + i].outw = outw;
        port[base + i].priv = priv;
    }
}

void
io_removehandler(uint16_t base, uint16_t size, UNUSED(uint8_t (*inb)(uint16_t, void *)), UNUSED(uint16_t (*inw)(uint16_t, void *)),
                 UNUSED(uint32_t (*inl)(uint16_t, void *)), UNUSED(void (*outb)(uint16_t, uint8_t, void *)),
                 UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), UNUSED(void *priv))
{
    for (int i = 0; i < size; i++)
        memset(&port[base + i], 0, sizeof(port[0]));
}

uint8_t
inb(uint16_t p)
{
    return port[p].inb ? port[p].inb(p, port[p].priv) : 0xff;
}

void
outb(uint16_t p, uint8_t v)
{
    if (port[p].outb)
        port[p].outb(p, v, port[p].priv);
}

uint16_t
inw(uint16_t p)
{
    return port[p].inw ? port[p].inw(p, port[p].priv) : 0xffff;
}

void
outw(uint16_t p, uint16_t v)
{
    if (port[p].outw)
        port[p].outw(p, v, port[p].priv);
}

/* The memory map: the mappings the controller made. */
static mem_mapping_t *maps[64];
static int            n_maps;

void
mem_mapping_add(mem_mapping_t *m, uint32_t base, uint32_t size, uint8_t (*rb)(uint32_t, void *), uint16_t (*rw)(uint32_t, void *),
                uint32_t (*rl)(uint32_t, void *), void (*wb)(uint32_t, uint8_t, void *), void (*ww)(uint32_t, uint16_t, void *),
                void (*wl)(uint32_t, uint32_t, void *), uint8_t *exec, uint32_t flags, void *priv)
{
    memset(m, 0, sizeof(*m));
    m->base    = base;
    m->size    = size;
    m->read_b  = rb;
    m->read_w  = rw;
    m->read_l  = rl;
    m->write_b = wb;
    m->write_w = ww;
    m->write_l = wl;
    m->exec    = exec;
    m->flags   = flags;
    m->priv    = priv;
    m->enable  = size > 0;
    maps[n_maps++] = m;
}

void
mem_mapping_set_addr(mem_mapping_t *m, uint32_t base, uint32_t size)
{
    m->base   = base;
    m->size   = size;
    m->enable = 1;
}

void mem_mapping_disable(mem_mapping_t *m) { m->enable = 0; }

static mem_mapping_t *
map_at(uint32_t a)
{
    for (int i = 0; i < n_maps; i++)
        if (maps[i]->enable && (a >= maps[i]->base) && (a - maps[i]->base < maps[i]->size))
            return maps[i];
    return NULL;
}

static uint8_t
memrb(uint32_t a)
{
    mem_mapping_t *m = map_at(a);
    return m ? m->read_b(a, m->priv) : 0xff;
}

static void
memwb(uint32_t a, uint8_t v)
{
    mem_mapping_t *m = map_at(a);
    if (m)
        m->write_b(a, v, m->priv);
}

/* The PIC: which IRQs are raised. */
static int irq_up[16];

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *st))
{
    for (int i = 0; i < 16; i++)
        if (num & (1 << i))
            irq_up[i] = set;
}

/* The controller's poll timer: run by hand. */
static void (*poll_cb)(void *);
static void *poll_priv;

void
timer_add(pc_timer_t *t, void (*cb)(void *), void *priv, UNUSED(int start))
{
    (void) t;
    poll_cb   = cb;
    poll_priv = priv;
}
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) { }
void timer_stop(UNUSED(pc_timer_t *t)) { }

void pcmcia_slots_poll(void) { }   /* pcmcia.c's hot-plug requests: none here */

static void
poll(void)
{
    poll_cb(poll_priv);
}

/* ---- PCI: one card, its configuration space reached directly -------- */

static uint8_t (*cfg_read)(int func, int addr, int len, void *priv);
static void (*cfg_write)(int func, int addr, int len, uint8_t val, void *priv);
static void   *cfg_priv;
static int     inta;

void
pci_add_card(UNUSED(uint8_t add_type), uint8_t (*read)(int func, int addr, int len, void *priv),
             void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{
    cfg_read  = read;
    cfg_write = write;
    cfg_priv  = priv;
    *slot     = 5;
}

void
pci_irq(UNUSED(uint8_t slot), UNUSED(uint8_t pci_int), UNUSED(int level), int set, UNUSED(uint8_t *irq_state))
{
    inta = set;
}

static uint8_t cfg(int func, int a) { return cfg_read(func, a, 1, cfg_priv); }
static void    setcfg(int a, uint8_t v) { cfg_write(0, a, 1, v, cfg_priv); }

static uint32_t
cfgl(int a)
{
    return cfg(0, a) | (cfg(0, a + 1) << 8) | (cfg(0, a + 2) << 16) | ((uint32_t) cfg(0, a + 3) << 24);
}

static void
setcfgl(int a, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        setcfg(a + i, v >> (i << 3));
}

/* ---- the card -------------------------------------------------------- */

static int     card_resets;
static uint8_t card_attr[0x1000];
static int     card_io_port;
static uint8_t card_attr_read(uint32_t a, UNUSED(void *p)) { return (a < sizeof(card_attr)) ? card_attr[a] : 0xff; }
static void    card_attr_write(uint32_t a, uint8_t v, UNUSED(void *p)) { if (a < sizeof(card_attr)) card_attr[a] = v; }
static uint8_t card_io_read(uint16_t p, UNUSED(void *x)) { card_io_port = p; return 0x5a; }
static void    card_io_write(uint16_t p, UNUSED(uint8_t v), UNUSED(void *x)) { card_io_port = p; }
static void    card_reset(UNUSED(void *p)) { card_resets++; }

static const pccard_t card = {
    .name       = "test card",
    .attr_read  = card_attr_read,
    .attr_write = card_attr_write,
    .io_read    = card_io_read,
    .io_write   = card_io_write,
    .reset      = card_reset,
};

/* ---- the controller, as a driver sees it ------------------------------ */

#define BASE 0xfce0   /* where a PCI BIOS might put it */

static uint8_t
reg(int s, int r)
{
    outb(BASE, (s << 6) | r);
    return inb(BASE + 1);
}

static void
setreg(int s, int r, uint8_t v)
{
    outb(BASE, (s << 6) | r);
    outb(BASE + 1, v);
}

extern const device_t i82092aa_device;
extern const device_t i82092aa_4_device;

static void
test_config_space(int sockets)
{
    CHECK(cfgl(0x00) == 0x12218086, "8086:1221 (%08X)", cfgl(0x00));
    CHECK((cfg(0, 0x09) == 0x00) && (cfg(0, 0x0a) == 0x05) && (cfg(0, 0x0b) == 0x06), "class 0605h, a PCMCIA bridge");
    CHECK(cfg(0, 0x08) == 0x01, "revision 01h");
    CHECK(cfg(0, 0x0e) == 0x80, "multi-function header");
    CHECK((cfg(0, 0x06) == 0x80) && (cfg(0, 0x07) == 0x04), "status 0480h");
    CHECK(cfg(0, 0x3d) == 0x01, "INTA#");
    CHECK((cfg(1, 0x00) == 0xff) && (cfg(1, 0x01) == 0xff), "function 1 (IDE) does not answer");
    CHECK((cfg(0, 0x40) & 0x06) == ((sockets > 2) ? 0x04 : 0x00), "PCICON socket configuration (%02X)", cfg(0, 0x40));
    setcfg(0x40, 0xff);
    CHECK(cfg(0, 0x40) == (0x39 | ((sockets > 2) ? 0x04 : 0x00)), "PCICON: the socket configuration is read only (%02X)", cfg(0, 0x40));
    setcfg(0x40, 0x00);

    /* The base address: four bytes of I/O. */
    setcfgl(0x10, 0xffffffff);
    CHECK(cfgl(0x10) == 0xfffffffd, "PBBA sizes as 4 bytes of I/O (%08X)", cfgl(0x10));
    setcfgl(0x10, BASE | 3);
    CHECK(cfgl(0x10) == (BASE | 1), "PBBA holds the base (%08X)", cfgl(0x10));
    CHECK(inb(BASE + 1) == 0xff, "no ports before I/O space is enabled");
    setcfg(0x04, 0x03);
    CHECK(cfg(0, 0x04) == 0x03, "I/O and memory space enabled");
}

static void
test_identify(int sockets)
{
    CHECK(reg(0, 0x00) == 0x84, "identification 84h (%02X)", reg(0, 0x00));
    setreg(0, 0x00, 0x03);
    CHECK(reg(0, 0x00) == 0x83, "its revision bits are writable, the type is not (%02X)", reg(0, 0x00));
    setreg(0, 0x00, 0x84);
    CHECK(reg(1, 0x00) == 0x84, "socket B");
    if (sockets > 2) {
        CHECK((reg(2, 0x00) == 0x84) && (reg(3, 0x00) == 0x84), "sockets C and D");
    } else
        CHECK((reg(2, 0x00) == 0xff) && (reg(3, 0x00) == 0xff), "no socket C or D in two-socket mode");
    setreg(0, 0x1f, 0x00);
    const uint8_t a = reg(0, 0x1f), b = reg(0, 0x1f);
    CHECK((a == 0x00) && (b == 0x00), "no Cirrus signature at 1Fh (%02X %02X)", a, b);
    CHECK(reg(0, 0x13) == 0xa0, "memory window stop high: timing 101 (%02X)", reg(0, 0x13));
    setreg(0, 0x13, 0x05);
    CHECK(reg(0, 0x13) == 0xa5, "the timing bits stay until enhanced timing (%02X)", reg(0, 0x13));
    setcfg(0x40, 0x20);
    setreg(0, 0x13, 0x05);
    CHECK(reg(0, 0x13) == 0x05, "and then are written (%02X)", reg(0, 0x13));
    setcfg(0x40, 0x00);
    setreg(0, 0x1e, 0x04);
    CHECK(reg(1, 0x1e) == 0x04, "one global control for every socket");
    setreg(0, 0x1e, 0x00);
}

static void
test_socket(int s)
{
    const uint16_t off   = (0x4000000 - 0xd0000) >> 12;
    const uint32_t paged = 0xe0000000;

    CHECK((reg(s, 0x01) & 0x0c) == 0x0c, "socket %c: card detected (%02X)", 'A' + s, reg(s, 0x01));
    setreg(s, 0x02, 0x90);              /* VCC 5 V, outputs enabled */
    setreg(s, 0x03, 0x40 | 0x20 | 5);   /* out of RESET, I/O card, IRQ 5 */
    CHECK((reg(s, 0x01) & 0x60) == 0x60, "socket %c: powered and ready", 'A' + s);

    /* Attribute memory at D0000 in page 0, then in page E0h. */
    card_attr[0] = 0x01;
    setreg(s, 0x10, 0xd0);
    setreg(s, 0x11, 0x00);
    setreg(s, 0x12, 0xd0);
    setreg(s, 0x13, 0x00);
    setreg(s, 0x14, off & 0xff);
    setreg(s, 0x15, ((off >> 8) & 0x3f) | 0x40);
    setreg(s, 0x06, 0x01);
    CHECK(memrb(0xd0000) == 0x01, "socket %c: the CIS at D0000", 'A' + s);
    setcfg(0x04, 0x01);
    CHECK(memrb(0xd0000) == 0xff, "socket %c: no window without memory space", 'A' + s);
    setcfg(0x04, 0x03);
    setreg(s, 0x26, 0xe0);
    CHECK((memrb(0xd0000) == 0xff) && (memrb(paged | 0xd0000) == 0x01), "socket %c: the window in page E0h", 'A' + s);
    memwb(paged | 0xd03c0, 0x41);
    CHECK(card_attr[0x3c0] == 0x41, "socket %c: a write reaches the card's COR", 'A' + s);
    setreg(s, 0x26, 0x00);

    /* An I/O window; no offset registers on this chip. */
    setreg(s, 0x08, 0x00);
    setreg(s, 0x09, 0x03);
    setreg(s, 0x0a, 0x1f);
    setreg(s, 0x0b, 0x03);
    setreg(s, 0x36, 0x00);
    setreg(s, 0x37, 0xfd);
    setreg(s, 0x06, 0x41);
    CHECK((inb(0x310) == 0x5a) && (card_io_port == 0x310), "socket %c: the card's ports, no offset (%04X)", 'A' + s, card_io_port);

    /* The card's IREQ on IRQ 5, then on INTA#. */
    pcmcia_card_irq(s, 1);
    CHECK(irq_up[5] && !inta, "socket %c: the card's IREQ on IRQ 5", 'A' + s);
    setcfg(0x50, 2 << (s << 1));
    CHECK(!irq_up[5] && inta, "socket %c: on INTA# when PPIRR says so", 'A' + s);
    pcmcia_card_irq(s, 0);
    CHECK(!inta, "socket %c: and released", 'A' + s);
    setcfg(0x50, 0);

    setreg(s, 0x06, 0x00);
    setreg(s, 0x02, 0x00);
}

static void
test_status_changes(int s)
{
    poll();   /* running: changes are reported */

    /* Status changes read 0 while not enabled; a read clears them. */
    pcmcia_insert(s, NULL);
    setreg(s, 0x05, 0x30);
    CHECK(!irq_up[3], "socket %c: a change not enabled raises nothing", 'A' + s);
    CHECK(reg(s, 0x04) == 0x00, "socket %c: and reads 0", 'A' + s);
    setreg(s, 0x05, 0x38);
    pcmcia_insert(s, &card);
    CHECK(irq_up[3], "socket %c: card detect change on IRQ 3", 'A' + s);
    CHECK(reg(s, 0x04) == 0x08, "socket %c: card detect changed", 'A' + s);
    CHECK(!irq_up[3] && (reg(s, 0x04) == 0x00), "socket %c: cleared by the read", 'A' + s);

    /* Explicit write-back acknowledge. */
    setreg(0, 0x1e, 0x04);
    setreg(s, 0x16, 0x20);   /* software card detect interrupt */
    CHECK(irq_up[3], "socket %c: the software interrupt", 'A' + s);
    CHECK((reg(s, 0x04) == 0x08) && irq_up[3], "socket %c: a read leaves it", 'A' + s);
    CHECK((reg(s, 0x16) & 0x20) == 0, "socket %c: the software interrupt bit reads 0", 'A' + s);
    setreg(s, 0x04, 0x08);
    CHECK(!irq_up[3] && (reg(s, 0x04) == 0x00), "socket %c: writing 1 acknowledges it", 'A' + s);
    setreg(0, 0x1e, 0x00);

    /* The software interrupt only while card detect changes are enabled. */
    setreg(s, 0x05, 0x30);
    setreg(s, 0x16, 0x20);
    CHECK(!irq_up[3], "socket %c: no software interrupt while not enabled", 'A' + s);

    /* On INTA#. */
    setreg(s, 0x05, 0x38);
    setcfg(0x50, 1 << (s << 1));
    setreg(s, 0x16, 0x20);
    CHECK(inta && !irq_up[3], "socket %c: the status change on INTA#", 'A' + s);
    reg(s, 0x04);
    CHECK(!inta, "socket %c: and released", 'A' + s);
    setcfg(0x50, 0);
    setreg(s, 0x05, 0x00);
}

static void
run(const device_t *d, int sockets)
{
    void *priv;

    memset(irq_up, 0, sizeof(irq_up));
    for (int s = 0; s < PCMCIA_SOCKETS; s++)
        pcmcia_insert(s, (s == sockets - 1) ? &card : NULL);
    priv = d->init(d);
    CHECK(priv != NULL, "%d sockets: the controller", sockets);
    CHECK(pcmcia_controller_present() && (pcmcia_controller_socket_count() == sockets), "%d sockets", sockets);
    CHECK(d->init(d) == NULL, "only one controller");

    test_config_space(sockets);
    test_identify(sockets);
    test_socket(sockets - 1);
    test_status_changes(sockets - 1);

    d->reset(priv);
    CHECK(inb(BASE + 1) == 0xff, "PCIRST#: the ports are gone");
    d->close(priv);
    n_maps = 0;   /* the closed one's mappings were freed with it */
    CHECK(!pcmcia_controller_present(), "closed");
}

int
main(void)
{
    run(&i82092aa_device, 2);
    run(&i82092aa_4_device, 4);

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
