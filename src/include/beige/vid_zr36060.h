/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          Zoran ZR36060 integrated JPEG codec (data sheet 544-00019-0):
 *          the host interface, the 1 KB internal memory, baseline JPEG
 *          compression of video fields and decompression, both through
 *          the code FIFO in Code Slave mode.
 */
#ifndef VIDEO_ZR36060_H
#define VIDEO_ZR36060_H

typedef struct zr36060_t zr36060_t;

/* A line of the field at the video port: YUYV, 'width' pixels, or NULL. */
typedef const uint8_t *(*zr36060_line_t)(void *priv, int line);

extern zr36060_t *zr36060_init(void);
extern void       zr36060_close(zr36060_t *z);

/* The RESET# and SLEEP# pins (1 = high, inactive). */
extern void zr36060_set_pins(zr36060_t *z, int reset_n, int sleep_n);
/* The START pin, 1 = asserted: fields are processed while it is. */
extern void zr36060_set_start(zr36060_t *z, int on);

/* The host interface: ADDR[1:0] 0 the code FIFO, 1 the host address' two
   high bits, 2 its low byte, 3 the data at that address. */
extern uint8_t zr36060_read(zr36060_t *z, int a);
extern void    zr36060_write(zr36060_t *z, int a, uint8_t val);

/* A field has arrived at the video port (compression): compressed into the
   code FIFO when the chip is idle, loaded and in a compression mode.
   Returns 1 when it was. */
extern int zr36060_field_in(zr36060_t *z, zr36060_line_t line, void *priv, int width, int lines, int even);

/* Code bytes waiting in the FIFO (compression), and whether the byte last
   read was the field's last (EOI and its padding read out). */
extern int zr36060_code_avail(const zr36060_t *z);
extern int zr36060_compressing(const zr36060_t *z);

/* Decompression: 1 while the chip takes code bytes (written at address 0).
   zr36060_field_out() gives the field last decoded, as the video bus
   carries it (scaled up by the Scaling register): YUYV lines of *width
   pixels, *lines of them, valid until the next code byte goes in; NULL
   before the first. */
extern int            zr36060_decompressing(const zr36060_t *z);
extern const uint8_t *zr36060_field_out(zr36060_t *z, int *width, int *lines);

/* Counters for logs and tests. */
extern uint32_t zr36060_fields_done(const zr36060_t *z);

#endif /*VIDEO_ZR36060_H*/
