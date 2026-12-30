/*
 * The SAA7110A video decoder (vid_tv_i2c.c) and the snow of an empty TV channel: the inputs S3's TV tuner board (S3 Live)
 * selects, what comes out with and without a lock, and the output line's width and picture controls.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/vid_vinput.h>
#include "../../src/video/vid_tv_i2c.c"

struct vinput_t {
    int pal, signal, snow;
};

int            vinput_has_signal(const vinput_t *vin) { return vin->signal; }
int            vinput_is_snow(const vinput_t *vin) { return vin->snow; }
int            vinput_is_pal(const vinput_t *vin) { return vin->pal; }
int            vinput_field_lines(const vinput_t *vin) { return vin->pal ? 288 : 240; }
int            vinput_field(const vinput_t *vin) { (void) vin; return 0; }
int            vinput_width(const vinput_t *vin) { (void) vin; return 720; }
const uint8_t *vinput_line(const vinput_t *vin, int line) { (void) vin; (void) line; return NULL; }
int            device_get_config_int(const char *name) { (void) name; return 0; }
void           pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }

/* The VPX 322x are not used here. */
vpx3225_t *vpx32xx_init(void *i2c, uint8_t addr, vinput_t *src, int chip) { (void) i2c; (void) addr; (void) src; (void) chip; return NULL; }
void       vpx3225_close(vpx3225_t *dev) { (void) dev; }
void       vpx3225_set_source(vpx3225_t *dev, vinput_t *src) { (void) dev; (void) src; }
int        vpx3225_has_signal(const vpx3225_t *dev) { (void) dev; return 0; }
int        vpx3225_port_active(const vpx3225_t *dev) { (void) dev; return 0; }
int        vpx3220_window(const vpx3225_t *dev, vpx_window_t *w) { (void) dev; (void) w; return 0; }

static uint8_t bus_addr;

void
i2c_sethandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
               uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
               void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
    bus_addr = base;
}

void
i2c_removehandler(void *bus, uint8_t base, int size, uint8_t (*start)(void *bus, uint8_t addr, uint8_t read, void *priv),
                  uint8_t (*read)(void *bus, uint8_t addr, void *priv), uint8_t (*write)(void *bus, uint8_t addr, uint8_t data, void *priv),
                  void (*stop)(void *bus, uint8_t addr, void *priv), void *priv)
{
    (void) bus; (void) base; (void) size; (void) start; (void) read; (void) write; (void) stop; (void) priv;
}

static int failures;

#define CHECK(cond, what)                  \
    do {                                   \
        if (!(cond)) {                     \
            printf("FAIL: %s\n", what);    \
            failures++;                    \
        }                                  \
    } while (0)

static void
wr(void *dev, uint8_t reg, uint8_t val)
{
    saa711x_start(NULL, bus_addr, 0, dev);
    saa711x_write(NULL, bus_addr, reg, dev);
    saa711x_write(NULL, bus_addr, val, dev);
    saa711x_stop(NULL, bus_addr, dev);
}

static uint8_t
status(void *dev)
{
    wr(dev, 0x0d, 0x02); /* SSTB: the status byte */
    saa711x_start(NULL, bus_addr, 1, dev);
    return saa711x_read(NULL, bus_addr, dev);
}

int
main(void)
{
    vinput_t vin = { 0, 1, 0 };
    void    *dev = saa711x_init(NULL, SAA711X_7110A_9E);
    uint8_t  src[720 * 2];
    uint8_t  dst[SAA7110_MAX_WIDTH * 2];

    CHECK(bus_addr == 0x4f, "the board's decoder answers at 9Eh");
    saa711x_set_source(dev, &vin);

    /* S3 Live's RFMK2V.DLL: composite, tuner, S-Video */
    wr(dev, 0x06, 0x00);
    wr(dev, 0x0e, 0x19);
    CHECK(saa711x_gpsw(dev) && !saa711x_input_svideo(dev), "composite");
    wr(dev, 0x0e, 0x18);
    CHECK(!saa711x_gpsw(dev) && !saa711x_input_svideo(dev), "the tuner");
    wr(dev, 0x06, 0x80);
    CHECK(saa711x_input_svideo(dev), "S-Video");
    wr(dev, 0x06, 0x00);

    CHECK(saa711x_output_ready(dev) && !(status(dev) & 0x40), "locked to a signal");

    /* An empty channel: unlocked, and its snow comes out while the outputs are on, at the field rate that is set. */
    vin.signal = 0;
    CHECK(!saa711x_output_ready(dev), "nothing without a signal");
    vin.snow = 1;
    wr(dev, 0x0f, 0x80);
    CHECK(saa711x_output_ready(dev), "snow comes out");
    CHECK(status(dev) & 0x40, "snow does not lock");
    wr(dev, 0x0f, 0x40);
    CHECK(saa711x_output_ready(dev), "snow at a forced 60 Hz");
    wr(dev, 0x0f, 0x00);
    CHECK(!saa711x_output_ready(dev), "no 60 Hz snow at a forced 50 Hz");
    wr(dev, 0x0f, 0x80);
    wr(dev, 0x0e, 0x10);
    CHECK(!saa711x_output_ready(dev), "no snow with the outputs off");
    wr(dev, 0x0e, 0x18);
    vin.snow   = 0;
    vin.signal = 1;

    /* The line: 640 square pixels at 60 Hz, 768 at 50 Hz, unchanged levels with the start-up table's settings. */
    for (int x = 0; x < 720; x++) {
        src[x * 2]     = (uint8_t) (16 + (x * 200) / 720);
        src[x * 2 + 1] = (x & 1) ? 90 : 160;
    }
    wr(dev, 0x0d, 0x00);
    wr(dev, 0x13, 0x46);
    wr(dev, 0x19, 0x8b);
    wr(dev, 0x12, 0x40);
    wr(dev, 0x07, 0x00);
    for (vin.pal = 0; vin.pal < 2; vin.pal++) {
        const int w = saa7110_width(dev);
        int       bad = 0;

        CHECK(w == (vin.pal ? 768 : 640), "the line's width");
        saa7110_line(dev, src, dst);
        for (int x = 0; x < w; x++) {
            if ((dst[x * 2] != src[((x * 720) / w) * 2]) || (dst[x * 2 + 1] != ((x & 1) ? 90 : 160)))
                bad++;
        }
        CHECK(!bad, "the line's pixels");
    }
    vin.pal = 0;
    wr(dev, 0x19, 0x8b + 10);
    wr(dev, 0x12, 0x00);
    saa7110_line(dev, src, dst);
    CHECK((dst[0] == src[0] + 10) && (dst[1] == 128) && (dst[3] == 128), "brightness and saturation");
    wr(dev, 0x12, 0x40);
    wr(dev, 0x0d, 0x01);
    saa7110_line(dev, src, dst);
    CHECK((dst[1] == 128) && (dst[3] == 128), "no colour when it decodes SECAM");
    wr(dev, 0x0d, 0x00);
    wr(dev, 0x07, 0x40); /* 90 degrees: U' = -V, V' = U */
    saa7110_line(dev, src, dst);
    CHECK((dst[1] == 128 + 38) && (dst[3] == 128 + 32), "hue");

    saa711x_close(dev);
    printf("saa7110: %d failed\n", failures);
    return failures ? 1 : 0;
}
