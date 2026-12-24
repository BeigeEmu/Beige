/*
 * Beige       The Vadem VG-469 ISA PC Card controller (src/pcmcia/
 *             pcic_vg469.c on pcic_pd6722.c) against a fake card, I/O space,
 *             memory map and PIC: its index port after a reset, revision,
 *             locked registers, voltage select, status changes and windows.
 *
 *             No test framework; returns non-zero on failure.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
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
#include <beige/pcmcia.h>
#include <beige/plat_unused.h>

extern const device_t pcic_vg469_device;
extern const device_t pcic_vg469_onboard_device;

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

/* Card cycle timing: the VG-469 charges none. */
double cpuclock = 100000000.0;
double isa_timing = 12.0;
void   sub_cycles(UNUSED(int c)) { }

static int cfg_base = 0x3e0;
int        device_get_config_hex16(UNUSED(const char *name)) { return cfg_base; }

void *
device_add(const device_t *d)
{
    return d->init(d);
}

/* I/O space: one handler set per port. */
static struct {
    uint8_t (*inb)(uint16_t, void *);
    void (*outb)(uint16_t, uint8_t, void *);
    void *priv;
} port[0x10000];

void
io_sethandler(uint16_t base, uint16_t size, uint8_t (*inb)(uint16_t, void *), UNUSED(uint16_t (*inw)(uint16_t, void *)),
              UNUSED(uint32_t (*inl)(uint16_t, void *)), void (*outb)(uint16_t, uint8_t, void *),
              UNUSED(void (*outw)(uint16_t, uint16_t, void *)), UNUSED(void (*outl)(uint16_t, uint32_t, void *)), void *priv)
{
    for (int i = 0; i < size; i++) {
        port[base + i].inb  = inb;
        port[base + i].outb = outb;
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

/* The PIC. */
static int irq_up[16];

void
picint_common(uint16_t num, UNUSED(int level), int set, UNUSED(uint8_t *st))
{
    for (int i = 0; i < 16; i++)
        if (num & (1 << i))
            irq_up[i] = set;
}

/* The poll timer: run by hand. */
static void (*poll_cb)(void *);
static void *poll_priv;

void
timer_add(UNUSED(pc_timer_t *t), void (*cb)(void *), void *priv, UNUSED(int start))
{
    poll_cb   = cb;
    poll_priv = priv;
}
void timer_on_auto(UNUSED(pc_timer_t *t), UNUSED(double period)) { }
void timer_stop(UNUSED(pc_timer_t *t)) { }

void pcmcia_slots_poll(void) { }

/* ---- the card -------------------------------------------------------- */

static uint8_t card_attr[0x1000];
static int     card_io_port;

static uint8_t card_attr_read(uint32_t a, UNUSED(void *p)) { return (a < sizeof(card_attr)) ? card_attr[a] : 0xff; }
static uint8_t card_io_read(uint16_t p, UNUSED(void *x)) { card_io_port = p; return 0x5a; }
static void    card_io_write(uint16_t p, UNUSED(uint8_t v), UNUSED(void *x)) { card_io_port = p; }

static const pccard_t card = {
    .name      = "test card",
    .attr_read = card_attr_read,
    .io_read   = card_io_read,
    .io_write  = card_io_write,
};

/* ---- the controller, as a driver sees it ------------------------------ */

static uint16_t base = 0x3e0;

static uint8_t
reg(int s, int r)
{
    outb(base, (s << 6) | r);
    return inb(base + 1);
}

static void
setreg(int s, int r, uint8_t v)
{
    outb(base, (s << 6) | r);
    outb(base + 1, v);
}

static void
unlock(void)
{
    outb(base, 0x0e);
    outb(base, 0x37);
}

static void
test_index(void)
{
    CHECK(inb(base) == 0xff && inb(base + 1) == 0xff, "nothing answers before the first index write");
    outb(base + 1, 0x90);
    outb(base, 0x02);
    CHECK(inb(base) == 0x02 && inb(base + 1) == 0x00, "a data write before it is lost");
    CHECK(reg(2, 0x00) == 0xff && reg(3, 0x00) == 0xff, "no sockets C and D");
}

static void
test_unlock(void)
{
    CHECK(reg(0, 0x00) == 0x83 && reg(1, 0x00) == 0x83, "revision 83h, B step (%02X)", reg(0, 0x00));
    CHECK(reg(0, 0x3a) == 0xff && reg(1, 0x38) == 0xff, "38h-3Fh locked");
    setreg(0, 0x38, 0x12);
    outb(base, 0x0e);
    inb(base);
    outb(base, 0x37);
    CHECK(reg(0, 0x3a) == 0xff, "a read between 0Eh and 37h: still locked");
    outb(base, 0x0e);
    outb(base, 0x00);
    outb(base, 0x37);
    CHECK(reg(0, 0x3a) == 0xff, "another index between: still locked");
    unlock();
    CHECK(reg(0, 0x3a) == 0x80, "unlocked (%02X)", reg(0, 0x3a));
    CHECK(reg(0, 0x38) == 0x00, "the write while locked was lost");
    setreg(1, 0x38, 0x55);
    CHECK(reg(1, 0x38) == 0x55 && reg(0, 0x38) == 0x00, "78h is socket B's");
    setreg(0, 0x3b, 0xff);
    CHECK(reg(0, 0x3b) == 0xfe, "no Plug and Play");
    setreg(0, 0x00, 0xff);
    CHECK(reg(0, 0x00) == 0x8b, "revision bit 3 written (%02X)", reg(0, 0x00));
    setreg(0, 0x00, 0x00);
    setreg(0, 0x3c, 0x14);
    CHECK(reg(0, 0x00) == 0x84, "C step (%02X)", reg(0, 0x00));
    CHECK(reg(0, 0x1f) == 0x0f, "voltage sense shown");
    setreg(0, 0x3c, 0x00);
    CHECK(reg(0, 0x1f) == 0x00, "voltage sense hidden");
    setreg(0, 0x3a, 0xc0);
    CHECK(reg(0, 0x00) == 0x8d && reg(1, 0x00) == 0x8d, "Vadem's revision (%02X)", reg(0, 0x00));
    setreg(0, 0x3a, 0x40);
    CHECK(reg(0, 0x3a) == 0xff && reg(0, 0x00) == 0x83, "UNLOCK cleared: locked, 83h again");
}

static void
test_power(void)
{
    CHECK(reg(1, 0x01) == 0x80, "an empty socket: only bit 7 (%02X)", reg(1, 0x01));
    setreg(0, 0x02, 0x90);
    setreg(0, 0x03, 0x40 | 0x20);
    CHECK((reg(0, 0x01) & 0xec) == 0xec, "powered, ready (%02X)", reg(0, 0x01));
    setreg(0, 0x2f, 0x02);
    CHECK(!(reg(0, 0x01) & 0x60), "the reserved voltage: no VCC (%02X)", reg(0, 0x01));
    setreg(0, 0x2f, 0xff);
    CHECK(reg(0, 0x2f) == 0xaf, "bits 6 and 4 not there (%02X)", reg(0, 0x2f));
    setreg(0, 0x2f, 0x00);
    CHECK(reg(0, 0x2f) == 0x0c && (reg(0, 0x01) & 0x40), "bits 3:2 stay, VCC back (%02X)", reg(0, 0x2f));
    CHECK(reg(1, 0x2f) == 0x00, "each socket has its own");
}

static void
test_windows(void)
{
    const uint16_t off = (0x4000000 - 0xd0000) >> 12;

    card_attr[0] = 0x01;
    setreg(0, 0x10, 0xd0);
    setreg(0, 0x12, 0xd0);
    setreg(0, 0x14, off & 0xff);
    setreg(0, 0x15, ((off >> 8) & 0x3f) | 0x40);
    setreg(0, 0x08, 0x00);
    setreg(0, 0x09, 0x03);
    setreg(0, 0x0a, 0x1f);
    setreg(0, 0x0b, 0x03);
    setreg(0, 0x36, 0x00);
    setreg(0, 0x37, 0x01);
    setreg(0, 0x06, 0x41);
    CHECK(memrb(0xd0000) == 0x01, "attribute memory at D0000h (%02X)", memrb(0xd0000));
    CHECK(inb(0x310) == 0x5a && card_io_port == 0x310, "36h-37h offset nothing (%04X)", card_io_port);
    setreg(0, 0x1e, 0x04);
    CHECK(inb(0x310) == 0x5a, "1Eh bit 2 is no suspend");
    setreg(0, 0x1e, 0x00);
}

static void
test_status_changes(void)
{
    poll_cb(poll_priv);
    reg(0, 0x04);
    setreg(0, 0x05, 0x30);
    setreg(0, 0x16, 0x20);
    CHECK(!irq_up[3] && reg(0, 0x04) == 0x00, "software interrupt: not without 05h bit 3");
    setreg(0, 0x05, 0x38);
    setreg(0, 0x16, 0x20);
    CHECK(irq_up[3], "software interrupt on IRQ 3");
    CHECK(reg(0, 0x04) == 0x08 && !irq_up[3], "read: down");

    pcmcia_insert(0, NULL);
    CHECK(irq_up[3], "card removed: IRQ 3");
    CHECK(reg(0, 0x2f) == 0x00, "and the voltage limits cleared (%02X)", reg(0, 0x2f));
    CHECK(reg(0, 0x02) & 0x10, "the VCC bit is the software's");
    setreg(0, 0x1e, 0xf4);
    CHECK(reg(1, 0x1e) == 0x04, "global control: 4 bits, shared (%02X)", reg(1, 0x1e));
    CHECK(reg(0, 0x04) == 0x08 && irq_up[3], "explicit write back: a read clears nothing");
    setreg(0, 0x04, 0x04);
    CHECK(irq_up[3], "nor does writing another bit");
    setreg(0, 0x04, 0x08);
    CHECK(!irq_up[3] && reg(0, 0x04) == 0x00, "writing 1 does");
    setreg(0, 0x16, 0x20);
    CHECK(irq_up[3], "software interrupt, write back");
    setreg(0, 0x04, 0x08);
    CHECK(!irq_up[3], "and gone");
    setreg(0, 0x1e, 0x00);

    pcmcia_insert(0, &card);
    reg(0, 0x04);
    setreg(0, 0x03, 0x40 | 0x20 | 5);
    pcmcia_card_irq(0, 1);
    CHECK(irq_up[5], "card IREQ on IRQ 5");
    pcmcia_card_irq(0, 0);
    CHECK(!irq_up[5], "released");
}

int
main(void)
{
    void *dev;

    pcmcia_insert(0, &card);
    dev = device_add(&pcic_vg469_device);
    test_index();
    test_unlock();
    test_power();
    test_windows();
    test_status_changes();
    unlock();
    pcic_vg469_device.reset(dev);
    CHECK(inb(base) == 0xff, "a reset: no index again");
    CHECK(reg(0, 0x3a) == 0xff, "and locked");
    pcic_vg469_device.close(dev);
    CHECK(!pcmcia_controller_present() && inb(base) == 0xff, "closed");

    /* The other address; the on-board one is always at 3E0h. */
    cfg_base = base = 0x3e2;
    n_maps          = 0;
    dev             = device_add(&pcic_vg469_device);
    CHECK(reg(0, 0x00) == 0x83 && inb(0x3e0) == 0xff, "at 3E2h");
    pcic_vg469_device.close(dev);
    base   = 0x3e0;
    n_maps = 0;
    dev    = device_add(&pcic_vg469_onboard_device);
    CHECK(reg(0, 0x00) == 0x83 && inb(0x3e2) == 0xff, "on the board: 3E0h");
    pcic_vg469_onboard_device.close(dev);

    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
