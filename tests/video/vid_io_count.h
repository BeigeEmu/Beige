/* How many times each I/O port of one card is installed, and the check that a card's VGA ports stay right when they are
   mapped anew: a PCI Command write in a colour mode must not take the monochrome ports (3B0h-3BFh) away for good, nor
   install anything twice. Include it before the test's io_sethandler() and io_removehandler(), which call io_count(). */
#ifndef VID_IO_COUNT_H
#define VID_IO_COUNT_H

static void *io_count_card; /* the card whose ports are counted */
static int   io_counts[0x10000];

/* As in io.c: a removal takes one handler of each port. */
static void
io_count(uint16_t base, uint16_t size, const void *priv, int step)
{
    if (!priv || (priv != io_count_card))
        return;
    for (uint32_t i = base; i < (uint32_t) base + size; i++) {
        if ((step > 0) || io_counts[i & 0xffff])
            io_counts[i & 0xffff] += step;
    }
}

/* First port from `first` to `last` not installed `want` times, or -1. */
static int
io_count_not(int first, int last, int want)
{
    for (int i = first; i <= last; i++) {
        if (io_counts[i] != want)
            return i;
    }
    return -1;
}

/* CMD(v) writes the PCI Command register, or what else turns the card's I/O off (0) and on (3) and maps it anew;
   MISC(v) writes Misc Output. */
#define IO_COUNT_TEST(card, CMD, MISC, MISC_VAL, on_core, CHECK)                                                  \
    do {                                                                                                          \
        int bad_;                                                                                                 \
                                                                                                                  \
        io_count_card = NULL;                                                                                     \
        CMD(0);                                                                                                   \
        memset(io_counts, 0, sizeof(io_counts));                                                                  \
        io_count_card = (card);                                                                                   \
        MISC((MISC_VAL) | 1);                                                                                     \
        for (int n_ = 0; n_ < 3; n_++)                                                                            \
            CMD(3);                                                                                               \
        bad_ = io_count_not(0x3d4, 0x3d5, 1);                                                                     \
        CHECK(bad_ < 0, "colour: port %03x installed %d times", bad_, (bad_ < 0) ? 1 : io_counts[bad_]);          \
        bad_ = io_count_not(0x3b0, 0x3bf, (on_core) ? 1 : 0);                                                     \
        CHECK(bad_ < 0, "mapped in colour: port %03x installed %d times", bad_, (bad_ < 0) ? 1 : io_counts[bad_]); \
        MISC((MISC_VAL) & ~1);                                                                                    \
        bad_ = io_count_not(0x3b0, 0x3bf, 1);                                                                     \
        CHECK(bad_ < 0, "then monochrome: port %03x installed %d times", bad_, (bad_ < 0) ? 1 : io_counts[bad_]); \
        for (int n_ = 0; n_ < 3; n_++)                                                                            \
            CMD(3);                                                                                               \
        bad_ = io_count_not(0x3b0, 0x3bf, 1);                                                                     \
        CHECK(bad_ < 0, "mapped in monochrome: port %03x installed %d times", bad_, (bad_ < 0) ? 1 : io_counts[bad_]); \
        CMD(0);                                                                                                   \
        bad_ = io_count_not(0x3a0, 0x3bf, 0);                                                                     \
        CHECK(bad_ < 0, "I/O off: port %03x still installed %d times", bad_, (bad_ < 0) ? 1 : io_counts[bad_]);   \
        CMD(3);                                                                                                   \
        MISC((MISC_VAL) | 1);                                                                                     \
        io_count_card = NULL;                                                                                     \
    } while (0)

#endif /*VID_IO_COUNT_H*/
