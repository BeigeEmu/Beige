/* Beige: ac97_codec_getslots() (richardg867's EMU10K1 work): which AC-Link slots
   feed each DAC pair -- AC'97 2.3 DSA, the STAC9708/9721 multi-channel register
   and the STAC9758's DAC slot mapping -- on the production codec table, with no
   machine around it. */
#include "../../src/sound/snd_ac97_codec.c"

static unsigned checks, failures;

#define CHECK(expr)                                                \
    do {                                                           \
        checks++;                                                  \
        if (!(expr)) {                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); \
            failures++;                                            \
        }                                                          \
    } while (0)

static uint16_t     pages[16 * 2];
static ac97_codec_t dev;

static void
codec(const device_t *d)
{
    memset(&dev, 0, sizeof(dev));
    memset(pages, 0, sizeof(pages));
    for (int i = 0; i < (int) (sizeof(ac97_codecs) / sizeof(ac97_codecs[0])); i++)
        if (ac97_codecs[i].device == d)
            dev.model = i;
    dev.vendor_reg_pages    = pages;
    dev.vendor_reg_page_max = 1;
}

static int
slots(uint8_t reg, int l, int r)
{
    int gl;
    int gr;

    ac97_codec_getslots(&dev, reg, &gl, &gr);
    if ((gl != l) || (gr != r))
        fprintf(stderr, "  reg %02X: %d %d, expected %d %d\n", reg, gl, gr, l, r);
    return (gl == l) && (gr == r);
}

#define PAGE1(reg) pages[(1 << 3) | (((reg) & 0x0e) >> 1)]

int
main(void)
{
    /* STAC9708: MC[1:0] in 74h; front and surround, no center/LFE. */
    codec(&stac9708_device);
    CHECK(slots(0x18, 3, 4));
    CHECK(slots(0x38, 7, 8));
    CHECK(slots(0x36, 0, 0));
    dev.regs[0x74 >> 1] = 0x0002; /* front on 6/9, surround on 7/8 */
    CHECK(slots(0x18, 6, 9));
    CHECK(slots(0x38, 7, 8));
    dev.regs[0x74 >> 1] = 0x0003;
    CHECK(slots(0x18, 6, 9));
    CHECK(slots(0x38, 10, 11));

    /* STAC9721: one pair, the same register. */
    codec(&stac9721_device);
    dev.regs[0x74 >> 1] = 0x0001;
    CHECK(slots(0x18, 7, 8));
    CHECK(slots(0x38, 0, 0));

    /* STAC9758: AC'97 2.3 DSA until the slot mapping is marked valid... */
    codec(&stac9758_device);
    CHECK(slots(0x18, 3, 4));
    CHECK(slots(0x38, 7, 8));
    CHECK(slots(0x36, 9, 6)); /* LFE left, center right */
    dev.regs[0x28 >> 1] = 0x0010; /* DSA 01 */
    CHECK(slots(0x18, 7, 8));
    CHECK(slots(0x38, 6, 9));
    CHECK(slots(0x36, 11, 10));

    /* ...then page 01h 6Ch: first slot of each pair, front in 15:12. */
    PAGE1(0x6c) = 0x7360;
    PAGE1(0x6e) = 0x3001; /* MV */
    CHECK(slots(0x18, 7, 8));
    CHECK(slots(0x38, 3, 4));
    CHECK(slots(0x36, 9, 6));
    PAGE1(0x6c) = 0x3000; /* surround and center/LFE on no pair */
    CHECK(slots(0x18, 3, 4));
    CHECK(slots(0x38, 0, 0));
    CHECK(slots(0x36, 0, 0));

    printf("ac97_slots: %u checks, %u failed\n", checks, failures);
    return failures ? 1 : 0;
}
