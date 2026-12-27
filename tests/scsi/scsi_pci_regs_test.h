/* Two PCI SCSI cards of one kind: what the BIOS writes to one card's PCI
   registers must not show in the other's, and each card must turn its own
   ports on. A test for each card includes its source, then this, and defines
   CARD_READ, CARD_WRITE and CARD_NEW. */
#undef NDEBUG
#include <assert.h>

static int       failures;
static uint16_t  ports[8]; /* where a decoder is, by who asked for it */
static void     *owners[8];

static void
decoder_add(uint16_t base, void *priv)
{
    for (int i = 0; i < 8; i++) {
        if (owners[i] == NULL) {
            owners[i] = priv;
            ports[i]  = base;
            return;
        }
    }
    abort();
}

static void
decoder_remove(uint16_t base, void *priv)
{
    for (int i = 0; i < 8; i++) {
        if ((owners[i] == priv) && (ports[i] == base))
            owners[i] = NULL;
    }
}

static int
decoder_at(uint16_t base, const void *priv)
{
    for (int i = 0; i < 8; i++) {
        if ((owners[i] == priv) && (ports[i] == base))
            return 1;
    }
    return 0;
}

void
io_sethandler(uint16_t base, UNUSED(uint16_t size),
              UNUSED(uint8_t (*inb)(uint16_t addr, void *priv)),
              UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)),
              UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
              UNUSED(void (*outb)(uint16_t addr, uint8_t val, void *priv)),
              UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)),
              UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
              void *priv)
{
    decoder_add(base, priv);
}

void
io_removehandler(uint16_t base, UNUSED(uint16_t size),
                 UNUSED(uint8_t (*inb)(uint16_t addr, void *priv)),
                 UNUSED(uint16_t (*inw)(uint16_t addr, void *priv)),
                 UNUSED(uint32_t (*inl)(uint16_t addr, void *priv)),
                 UNUSED(void (*outb)(uint16_t addr, uint8_t val, void *priv)),
                 UNUSED(void (*outw)(uint16_t addr, uint16_t val, void *priv)),
                 UNUSED(void (*outl)(uint16_t addr, uint32_t val, void *priv)),
                 void *priv)
{
    decoder_remove(base, priv);
}

void
mem_mapping_set_addr(UNUSED(mem_mapping_t *map), UNUSED(uint32_t base), UNUSED(uint32_t size))
{
}

void
mem_mapping_enable(UNUSED(mem_mapping_t *map))
{
}

void
mem_mapping_disable(UNUSED(mem_mapping_t *map))
{
}

static void
write_bar(int bar, uint32_t val, void *card)
{
    for (int i = 0; i < 4; i++)
        CARD_WRITE(0, bar + i, 1, (val >> (i * 8)) & 0xff, card);
}

static uint32_t
read_bar(int bar, void *card)
{
    uint32_t ret = 0;

    for (int i = 0; i < 4; i++)
        ret |= (uint32_t) CARD_READ(0, bar + i, 1, card) << (i * 8);
    return ret;
}

#define EXPECT(what, cond)                 \
    do {                                   \
        if (!(cond)) {                     \
            printf("FAIL %s\n", what);     \
            failures++;                    \
        }                                  \
    } while (0)

int
main(void)
{
    void *a = CARD_NEW();
    void *b = CARD_NEW();

    /* As a BIOS does it: sizes and places both first, then turns both on. */
    write_bar(0x10, 0xffffffff, a);
    write_bar(0x10, 0x0000e001, a);
    write_bar(0x10, 0xffffffff, b);
    write_bar(0x10, 0x0000e401, b);
    EXPECT("card 1 keeps its I/O base", (read_bar(0x10, a) & 0xfffe) == 0xe000);
    EXPECT("card 2 keeps its I/O base", (read_bar(0x10, b) & 0xfffe) == 0xe400);

    CARD_WRITE(0, 0x04, 1, 0x05, a);
    EXPECT("card 1 answers at its ports", decoder_at(0xe000, a));
    EXPECT("card 2 is still off", !(CARD_READ(0, 0x04, 1, b) & 1) && !decoder_at(0xe400, b));
    CARD_WRITE(0, 0x04, 1, 0x05, b);
    EXPECT("card 2 answers at its ports", decoder_at(0xe400, b));

    CARD_WRITE(0, 0x04, 1, 0x00, a);
    EXPECT("card 1 is off again", !decoder_at(0xe000, a));
    EXPECT("card 2 stays on", (CARD_READ(0, 0x04, 1, b) & 1) && decoder_at(0xe400, b));

    /* The ROM's place. */
    write_bar(0x30, 0x000d0001, a);
    write_bar(0x30, 0x000e0000, b);
    EXPECT("card 1 keeps its ROM base", read_bar(0x30, a) == 0x000d0001);
    EXPECT("card 2 keeps its ROM base", read_bar(0x30, b) == 0x000e0000);

    printf("%i failures\n", failures);
    return !!failures;
}
