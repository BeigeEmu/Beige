/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The GPIO I2C host's SDA line as a master sees it: reading an
 *          EEPROM while checking every bit it sends (Intel's i810 video
 *          BIOS), and looking for the ACK before the 9th clock.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/device/i2c.c"
#include "../../src/device/i2c_gpio.c"

void pclog_ex(const char *fmt, va_list ap) { (void) fmt; (void) ap; }
void pclog(const char *fmt, ...) { (void) fmt; }

static int checks, failed;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            failed++;                                                    \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                \
    } while (0)

static uint8_t mem[256], ptr, first;

static uint8_t ee_start(void *b, uint8_t a, uint8_t rd, void *p) { (void) b; (void) a; (void) p; first = !rd; return 1; }
static uint8_t ee_read(void *b, uint8_t a, void *p) { (void) b; (void) a; (void) p; return mem[ptr++]; }
static uint8_t ee_write(void *b, uint8_t a, uint8_t d, void *p) { (void) b; (void) a; (void) p; if (first) ptr = d; first = 0; return 1; }

static void *bus;
static int   lost; /* 1 bits that the master sent and found low */
static int   early; /* the ACK as seen after the 8th falling edge */

static void set(int c, int d) { i2c_gpio_set(bus, c, d); }

static void
start(void)
{
    set(0, 1);
    set(1, 1);
    set(1, 0);
    set(0, 0);
}

static void
stop(void)
{
    set(0, 0);
    set(1, 0);
    set(1, 1);
}

/* 1 if the slave ACKs */
static int
send(uint8_t v)
{
    int ack;

    for (int i = 7; i >= 0; i--) {
        int d = (v >> i) & 1;
        set(0, d);
        set(1, d);
        if (d && !i2c_gpio_get_sda(bus))
            lost++;
        set(0, d);
    }
    set(0, 1);
    early = !i2c_gpio_get_sda(bus);
    set(1, 1);
    ack = !i2c_gpio_get_sda(bus);
    set(0, 1);
    return ack;
}

static uint8_t
receive(int ack)
{
    uint8_t v = 0;

    for (int i = 0; i < 8; i++) {
        set(0, 1);
        set(1, 1);
        v = (v << 1) | i2c_gpio_get_sda(bus);
    }
    set(0, !ack);
    set(1, !ack);
    CHECK(i2c_gpio_get_sda(bus) == !ack);
    set(0, !ack);
    set(0, 1);
    return v;
}

int
main(void)
{
    bus = i2c_gpio_init("test");
    i2c_sethandler(i2c_gpio_get_bus(bus), 0x50, 1, ee_start, ee_read, ee_write, NULL, NULL);
    for (int i = 0; i < 256; i++)
        mem[i] = (uint8_t) (i * 0x35 + 0x81);

    for (int pass = 0; pass < 2; pass++) {
        start();
        CHECK(send(0xa0) && early);
        CHECK(send(0x0f) && early); /* a written byte that ends in a 1 */
        start();
        CHECK(send(0xa1) && early);
        CHECK(lost == 0);
        for (int i = 0; i < 16; i++)
            CHECK(receive(i < 15) == mem[0x0f + i]);
        stop();
        CHECK(i2c_gpio_get_sda(bus) && i2c_gpio_get_scl(bus));
    }

    /* nobody at that address */
    start();
    CHECK(!send(0x43) && !early);
    CHECK(lost == 0);
    stop();
    CHECK(i2c_gpio_get_sda(bus));

    i2c_gpio_close(bus);
    printf("i2c_gpio: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
