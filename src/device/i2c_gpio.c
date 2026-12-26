/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of a GPIO-based I2C host controller.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <wchar.h>
#include <beige/beige.h>
#include <beige/i2c.h>

typedef struct i2c_gpio_t {
    char   *bus_name;
    void   *i2c;
    uint8_t prev_scl;
    uint8_t prev_sda;
    uint8_t slave_sda;
    uint8_t started;
    uint8_t slave_addr_received;
    uint8_t slave_addr;
    uint8_t slave_read;
    uint8_t pos;
    uint8_t byte;
    uint8_t mbyte; /* Beige: what the master drove during a read byte */
    uint8_t rev;   /* Beige: the slave took that byte and ACKed it */
    uint8_t ack;   /* Beige: SDA as the slave will drive it for the 9th clock (0 = ACK) */
} i2c_gpio_t;

/* Beige: BEIGE_I2C_GPIO_LOG=<level> at run time (2 starts, stops, bytes and
   (N)ACKs; 3 every pin write and read; 4 every bit) */
static int i2c_gpio_do_log = -1;

static void
i2c_gpio_log(int level, const char *fmt, ...)
{
    va_list ap;

    if (i2c_gpio_do_log < 0) {
        const char *e = getenv("BEIGE_I2C_GPIO_LOG");
#ifdef ENABLE_I2C_GPIO_LOG
        i2c_gpio_do_log = e ? atoi(e) : ENABLE_I2C_GPIO_LOG;
#else
        i2c_gpio_do_log = e ? atoi(e) : 0;
#endif
    }
    if (i2c_gpio_do_log >= level) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

void *
i2c_gpio_init(char *bus_name)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) calloc(1, sizeof(i2c_gpio_t));

    i2c_gpio_log(1, "I2C GPIO %s: init()\n", bus_name);

    dev->bus_name = bus_name;
    dev->i2c      = i2c_addbus(dev->bus_name);
    dev->prev_scl = dev->prev_sda = dev->slave_sda = dev->ack = 1;
    dev->slave_addr                                = 0xff;

    return dev;
}

void
i2c_gpio_close(void *dev_handle)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(1, "I2C GPIO %s: close()\n", dev->bus_name);

    i2c_removebus(dev->i2c);

    free(dev);
}

void
i2c_gpio_set(void *dev_handle, uint8_t scl, uint8_t sda)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(3, "I2C GPIO %s: write scl=%d->%d sda=%d->%d read=%d\n", dev->bus_name, dev->prev_scl, scl, dev->prev_sda, sda, dev->slave_read);

    if (dev->prev_scl && scl) {
        if (dev->prev_sda && !sda) {
            i2c_gpio_log(2, "I2C GPIO %s: Start condition\n", dev->bus_name);
            dev->started    = 1;
            dev->pos        = 0;
            dev->slave_addr = 0xff;
            dev->slave_read = 2; /* start with address transfer */
            dev->slave_sda  = 1;
            dev->mbyte      = 0xff;
            dev->rev        = 0;
            dev->ack        = 1;
        } else if (!dev->prev_sda && sda) {
            i2c_gpio_log(2, "I2C GPIO %s: Stop condition\n", dev->bus_name);
            dev->started = 0;
            if (dev->slave_addr != 0xff)
                i2c_stop(dev->i2c, dev->slave_addr);
            dev->slave_addr = 0xff;
            dev->slave_sda  = 1;
            dev->slave_read = 3; /* Beige: nobody drives SDA until the next start: clocks
                                    after a stop (Matrox's RRIOMOD.VXD gives the KS0127
                                    one) must not make a slave transmitter send again */
            dev->rev        = 0;
            dev->ack        = 1;
        }
    } else if (!dev->prev_scl && scl && dev->started) {
        if (dev->pos++ < 8) {
            if (dev->slave_read == 1) {
                /* Beige: the bit went out at the falling edge before (below);
                   it stays on SDA while SCL is high */
                dev->slave_sda = !!(dev->byte & (0x80 >> (dev->pos - 1)));
                dev->mbyte     = (dev->mbyte << 1) | sda;
            } else {
                dev->byte <<= 1;
                dev->byte |= sda;
            }

            i2c_gpio_log(4, "I2C GPIO %s: Bit %d = %d\n", dev->bus_name, 8 - dev->pos, (dev->slave_read == 1) ? dev->slave_sda : sda);
        }

        if (dev->pos == 8) {
            i2c_gpio_log(2, "I2C GPIO %s: Byte = %02X\n", dev->bus_name, dev->byte);

            /* Beige: the slave's (N)ACK is known here, but it changes SDA only when SCL falls (below), so a master that
               reads back the last bit it sends doesn't find it pulled low (Intel's i810 video BIOS does that and
               takes an ACK under a 1 for another master), and one that looks for the ACK before it raises SCL for the
               9th clock still finds it. */
            dev->ack = 1;
            switch (dev->slave_read) {
                case 2: /* address transfer */
                    dev->slave_addr = dev->byte >> 1;
                    dev->slave_read = dev->byte & 1;

                    /* slave ACKs? */
                    dev->ack = !i2c_start(dev->i2c, dev->slave_addr, dev->slave_read);
                    i2c_gpio_log(2, "I2C GPIO %s: Slave %02X %s %sACK\n", dev->bus_name, dev->slave_addr, dev->slave_read ? "read" : "write", dev->ack ? "N" : "");

                    if (!dev->ack && dev->slave_read) /* read first byte on an ACKed read transfer */
                        dev->byte = i2c_read(dev->i2c, dev->slave_addr);

                    dev->slave_read |= 0x80; /* slave_read was overwritten; stop the master ACK read logic from running at the 9th bit if we're reading */
                    if (dev->ack)
                        dev->slave_read |= 0x40; /* Beige: nobody answered: nothing drives SDA until the next start or stop */
                    break;

                case 0: /* write transfer */
                    dev->ack = !i2c_write(dev->i2c, dev->slave_addr, dev->byte);
                    i2c_gpio_log(2, "I2C GPIO %s: Write %02X %sACK\n", dev->bus_name, dev->byte, dev->ack ? "N" : "");
                    break;

                case 1: /* read transfer */
                    /* Beige: a master that drives SDA low during a read byte is
                       sending the slave a byte the other way, as Matrox drivers
                       do with the MGA-TVO (Maven): its address with the read bit,
                       a register index, then the data read back. The slave ACKs
                       it if it takes it; the next byte is then a read. */
                    dev->rev = 0;
                    if ((dev->byte == 0xff) && (dev->mbyte != 0xff)) { /* only while the slave left SDA alone */
                        dev->rev = i2c_write(dev->i2c, dev->slave_addr, dev->mbyte);
                        i2c_gpio_log(2, "I2C GPIO %s: Master byte %02X in a read %sACK\n", dev->bus_name, dev->mbyte, dev->rev ? "" : "N");
                    }
                    break;

                default:
                    break;
            }
        } else if (dev->pos == 9) {
            switch (dev->slave_read) {
                case 1:       /* read transfer (unless we're in an address transfer) */
                    if (dev->rev) { /* Beige: the slave ACKed a master byte: on with the read */
                        dev->rev  = 0;
                        dev->byte = i2c_read(dev->i2c, dev->slave_addr);
                        i2c_gpio_log(2, "I2C GPIO %s: Read %02X next\n", dev->bus_name, dev->byte);
                    } else if (!sda) /* master ACKs? */
                        dev->byte = i2c_read(dev->i2c, dev->slave_addr);
                    else
                        dev->slave_read = 3; /* Beige: NACKed: the slave lets go of SDA until the next start or stop */
                    i2c_gpio_log(2, "I2C GPIO %s: Read %02X %sACK\n", dev->bus_name, dev->byte, sda ? "N" : "");
                    break;

                case 3: /* released after a NACK */
                    break;

                default:
                    if (dev->slave_read & 0x40)
                        dev->slave_read = 3;
                    else
                        dev->slave_read &= 1; /* if we're in an address transfer, clear it */
            }
            dev->pos   = 0; /* start over */
            dev->mbyte = 0xff;
        }
    } else if (dev->prev_scl && !scl && (dev->slave_read == 1) && (dev->pos < 8)) {
        /* Beige: a slave transmitter changes SDA while SCL is low: the next data
           bit goes out at the falling edge, so a master that samples SDA before
           raising SCL (Cirrus's PXI2C.DLL on the 5446's SR08 pins) reads it too */
        dev->slave_sda = !!(dev->byte & (0x80 >> dev->pos));
    } else if (dev->prev_scl && !scl && (dev->pos == 8) && (dev->slave_read == 1) && dev->rev) {
        dev->slave_sda = 0; /* Beige: the slave ACKs the master's byte */
    } else if (dev->prev_scl && !scl && ((dev->pos != 8) || (dev->slave_read == 1))) {
        /* after a data byte it sent, the slave lets go of SDA for the master's (N)ACK */
        dev->slave_sda = 1;
    } else if (dev->prev_scl && !scl) {
        dev->slave_sda = dev->ack; /* Beige: the 9th clock's (N)ACK, worked out at the 8th */
    }

    dev->prev_scl = scl;
    dev->prev_sda = sda;
}

uint8_t
i2c_gpio_get_scl(void *dev_handle)
{
    const i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    return dev->prev_scl;
}

uint8_t
i2c_gpio_get_sda(void *dev_handle)
{
    const i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;

    i2c_gpio_log(3, "I2C GPIO %s: read myscl=%d mysda=%d slavesda=%d\n", dev->bus_name, dev->prev_scl, dev->prev_sda, dev->slave_sda);
    return dev->prev_sda && dev->slave_sda;
}

void *
i2c_gpio_get_bus(void *dev_handle)
{
    i2c_gpio_t *dev = (i2c_gpio_t *) dev_handle;
    return dev->i2c;
}
