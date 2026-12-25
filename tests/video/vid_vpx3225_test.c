/*
 * The VPX 3225D (vid_vpx3225.c): the lines its port carries, with 3dfx's VfW capture driver's windows (PAL, lines
 * 7-22 of VBI and 288 of picture) and with the data sheet's default VBI window (NTSC).
 */
#include <stdarg.h>
#include <stdio.h>
#include "../../src/video/vid_vpx3225.c"

struct vinput_t {
    int pal, field;
};

static uint8_t picture[2048];

int            vinput_has_signal(const vinput_t *vin) { (void) vin; return 1; }
int            vinput_is_pal(const vinput_t *vin) { return vin->pal; }
int            vinput_field_lines(const vinput_t *vin) { return vin->pal ? 288 : 240; }
int            vinput_width(const vinput_t *vin) { (void) vin; return 720; }
int            vinput_field(const vinput_t *vin) { return vin->field; }
void           vinput_next_field(vinput_t *vin) { vin->field ^= 1; }
const uint8_t *vinput_line(const vinput_t *vin, int line) { (void) vin; memset(picture, line & 0xff, sizeof(picture)); return picture; }

void
pclog(const char *fmt, ...)
{
    (void) fmt;
}

void
pclog_ex(const char *fmt, va_list ap)
{
    (void) fmt; (void) ap;
}

void
i2c_sethandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
               uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
               void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
}

void
i2c_removehandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                  uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                  void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
}

static int checks, failures;

static void
check(const char *what, int got, int want)
{
    checks++;
    if (got != want) {
        printf("FAIL %s: %d, want %d\n", what, got, want);
        failures++;
    }
}

static void
fp(vpx3225_t *dev, int addr, int value)
{
    vpx3225_fp_write(dev, (uint16_t) addr, (uint16_t) value);
}

/* Both fields: the lines sent, and where the picture's first one is. */
static void
fields(vpx3225_t *dev, const char *what, int lines, int vbi, int vbi_bytes, int vbi_row)
{
    static uint8_t buf[4096];
    char           name[96];

    for (int i = 0; i < 2; i++) {
        vpx3225_next_field(dev);
        snprintf(name, sizeof(name), "%s, field %d: lines", what, vpx3225_field(dev));
        check(name, vpx3225_field_lines(dev), lines);
        if (vbi) {
            snprintf(name, sizeof(name), "%s, field %d: VBI line's bytes", what, vpx3225_field(dev));
            check(name, vpx3225_line(dev, 0, buf), vbi_bytes);
            snprintf(name, sizeof(name), "%s, field %d: VBI line's row", what, vpx3225_field(dev));
            check(name, vpx3225_line_row(dev, 0), vbi_row);
        }
        snprintf(name, sizeof(name), "%s, field %d: picture's first line", what, vpx3225_field(dev));
        check(name, dev->line[vbi].src - vpx3225_first_active(dev), 0);
        check(name, vpx3225_line(dev, vbi, buf), 768 * 2);
    }
}

int
main(void)
{
    vinput_t   pal = { 1, 0 }, ntsc = { 0, 0 };
    vpx3225_t *dev = vpx3225_init(NULL, 0x43, &pal);

    fp(dev, 0x120, 23);
    fp(dev, 0x121, 288);
    fp(dev, 0x122, 288);
    fp(dev, 0x123, 0);
    fp(dev, 0x124, 768);
    fp(dev, 0x125, 768);
    fp(dev, 0x12b, 0xc00);
    fp(dev, 0x140, 0x060);
    fields(dev, "no VBI window", 288, 0, 0, 0);

    /* as 3dfx's driver writes them */
    fp(dev, 0x134, 0x140);
    fp(dev, 0x135, 0x14f);
    fp(dev, 0x136, 0x007);
    fp(dev, 0x137, 0x016);
    fp(dev, 0x138, 0x003);
    fields(dev, "VBI window not latched", 288, 0, 0, 0);
    fp(dev, 0x138, 0x803);
    fields(dev, "sliced", 304, 16, 128, 0);
    fp(dev, 0x138, 0x801);
    fields(dev, "raw", 304, 16, 1140, 0);
    fp(dev, 0x138, 0x807);
    fields(dev, "VACT suppressed", 288, 0, 0, 0);
    vpx3225_close(dev);

    dev = vpx3225_init(NULL, 0x43, &ntsc);
    fp(dev, 0x120, 22);
    fp(dev, 0x121, 240);
    fp(dev, 0x122, 240);
    fp(dev, 0x123, 0);
    fp(dev, 0x124, 768);
    fp(dev, 0x125, 768);
    fp(dev, 0x12b, 0xc00);
    fp(dev, 0x140, 0x060);
    fp(dev, 0x138, 0x803);
    fields(dev, "NTSC, the default window", 252, 12, 128, 0);
    vpx3225_close(dev);

    printf("vpx3225: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
