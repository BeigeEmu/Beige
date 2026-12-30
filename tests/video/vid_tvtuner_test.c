/*
 * The TV tuner module (vid_tvtuner.c): the frequency its divider gives, at the module's picture IF and at the
 * 40.125 MHz 3dfx's Voodoo3 3500 TV driver uses for PAL D/K (dividers from upstream 86Box, commit d7412896f4).
 */
#include <stdarg.h>
#include <stdio.h>
#include "../../src/video/vid_tvtuner.c"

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

static int failures;

static void
tune(tvtuner_t *t, int divider, int control, int ports, int want, const char *what)
{
    tvtuner_start(NULL, 0x60, 0, t);
    tvtuner_write(NULL, 0x60, divider >> 8, t);
    tvtuner_write(NULL, 0x60, divider & 0xff, t);
    tvtuner_write(NULL, 0x60, control, t);
    tvtuner_write(NULL, 0x60, ports, t);
    tvtuner_stop(NULL, 0x60, t);
    if (abs(tvtuner_freq(t) - want) > 62) {
        printf("FAIL %s: divider %04X is %d kHz, want %d\n", what, divider, tvtuner_freq(t), want);
        failures++;
    }
}

int
main(void)
{
    tvtuner_t *t = tvtuner_init(NULL, 0x60, TUNER_PHILIPS_FI1216MK2);

    tune(t, (55250 + 38900) * 16 / 1000, 0x8e, 0xa0, 55250, "PAL B, E3");
    tvtuner_set_if(t, 40125);
    tune(t, 0x059a, 0x8e, 0xa0, 49500, "PAL D/K, DS-1");
    tune(t, 0x1ff6, 0x8e, 0x30, 471250, "PAL D/K, DS-13");
    tvtuner_reset(t);
    tune(t, 0x059a, 0x8e, 0xa0, 49500, "PAL D/K after a reset");
    tvtuner_close(t);

    /* The Alps TSBH1, as S3 Live's RFMTUNER.INI programs it: its band ports are P3-P0, and in the wrong band, or with a
       Philips band byte, it receives nothing. */
    t = tvtuner_init(NULL, 0x61, TUNER_ALPS_TSBH1);
    tune(t, 1616, 0xce, 0x01, 55250, "TSBH1, channel 2");
    tune(t, 1616, 0xce, 0x02, 0, "TSBH1, channel 2 in the middle band");
    tune(t, 3536, 0xce, 0x02, 175250, "TSBH1, channel 7");
    tune(t, 8272, 0xce, 0x08, 471250, "TSBH1, channel 14");
    tune(t, 8272, 0xce, 0x30, 0, "TSBH1, a Philips band byte");
    if (tvtuner_has_fm(TUNER_ALPS_TSBH1) || (tvtuner_band(t) != TV_BAND_TV)) {
        printf("FAIL TSBH1: it has no radio\n");
        failures++;
    }
    tvtuner_close(t);
    printf("tvtuner: %d failed\n", failures);
    return failures ? 1 : 0;
}
