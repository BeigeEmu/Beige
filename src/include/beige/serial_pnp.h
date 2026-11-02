/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Plug and Play External COM Device ID string (Microsoft and
 *          Hayes, Plug and Play External COM Device Specification 1.00,
 *          section 3), shared by the modems and the serial mice.
 */
#ifndef EMU_SERIAL_PNP_H
#define EMU_SERIAL_PNP_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Builds Begin PnP, PnP Rev 1.00 (01h 24h), the 7-character EISA + product
   ID, an empty serial number, the class name, the compatible IDs, the user
   name, the checksum and End PnP into buf, after other_id (the "Other ID"
   a mouse sends first, other_len bytes, or none); returns the length, or 0
   when it does not fit. The checksum is the 8-bit sum of every character
   from '(' to ')' but itself, as two hex digits.

   With six_bit (a mouse-compatible pointing device, 3.1) every character
   from Begin to End is sent offset by -20h, the rev as 01h 24h. Readers
   differ on whether the checksum is over the characters as sent or as
   ASCII, so the name is padded with spaces until the characters it covers
   are a multiple of 8: the sums agree either way. */
static inline int
serial_pnp_string(char *buf, size_t size, const char *other_id, size_t other_len,
                  const char *id, const char *class_name, const char *compat,
                  const char *name, int six_bit)
{
    char     tmp[256];
    unsigned sum = 0;
    int      n;
    int      len;

    if (six_bit)
        /* The rev in its ASCII form (+20h): sent as 01h 24h. */
        n = snprintf(tmp, sizeof(tmp), "(%c%c%s\\\\%s\\%s\\%s", 0x21, 0x44, id,
                     class_name ? class_name : "", compat ? compat : "", name ? name : "");
    else
        n = snprintf(tmp, sizeof(tmp), "(%c%c%s\\\\%s\\%s\\%s", 0x01, 0x24, id,
                     class_name ? class_name : "", compat ? compat : "", name ? name : "");
    if ((n < 0) || ((size_t) (n + 8 + 3) > sizeof(tmp)))
        return 0;

    if (six_bit) {
        /* Upper case only: 6-bit characters are 20h-5Fh. */
        for (int i = 3; i < n; i++)
            if ((tmp[i] >= 'a') && (tmp[i] <= 'z'))
                tmp[i] -= 0x20;
        /* n characters plus ')' covered by the checksum. */
        while (((n + 1) & 7) != 0)
            tmp[n++] = ' ';
        tmp[n] = '\0';
    }

    for (int i = 0; i < n; i++)
        sum += (uint8_t) tmp[i];
    sum += ')';
    n += snprintf(tmp + n, sizeof(tmp) - n, "%02X)", sum & 0xff);

    len = (int) other_len + n;
    if ((size_t) len >= size)
        return 0;

    if (other_len)
        memcpy(buf, other_id, other_len);
    for (int i = 0; i < n; i++)
        buf[other_len + i] = six_bit ? (char) (tmp[i] - 0x20) : tmp[i];
    buf[len] = '\0';

    return len;
}

#endif /*EMU_SERIAL_PNP_H*/
