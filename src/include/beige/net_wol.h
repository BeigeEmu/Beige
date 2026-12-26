/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige: what the network cards' wake-on-LAN and flow control
 *          have in common: the Magic Packet and the PAUSE frame.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_NET_WOL_H
#define EMU_NET_WOL_H

#include <stdint.h>
#include <string.h>

/* A Magic Packet: six FFh, then the station's address sixteen times without a
   break, anywhere after the addresses. */
static inline int
net_is_magic_packet(const uint8_t *buf, int size, const uint8_t *mac)
{
    for (int i = 12; (i + 102) <= size; i++) {
        int ok = 1;

        for (int j = 0; ok && (j < 6); j++)
            ok = (buf[i + j] == 0xff);
        for (int k = 0; ok && (k < 16); k++)
            ok = !memcmp(&buf[i + 6 + (k * 6)], mac, 6);
        if (ok)
            return 1;
    }
    return 0;
}

#define NET_MAGIC_PACKET   1
#define NET_MAGIC_PASSWORD 2

/* SecureOn: the station's password follows the sixteen addresses. 0: no Magic
   Packet at all, or one of the above: one with another password, or the right one. */
static inline int
net_magic_packet_password(const uint8_t *buf, int size, const uint8_t *mac, const uint8_t *password)
{
    int ret = 0;

    for (int i = 0; (i + 114) <= size; i++) {
        if (!net_is_magic_packet(&buf[i], 114, mac))
            continue;
        if (((i + 120) <= size) && !memcmp(&buf[i + 114], password, 6))
            return NET_MAGIC_PASSWORD;
        ret = NET_MAGIC_PACKET;
    }
    return ret;
}

#define NET_NOT_MAC_CONTROL    (-1)
#define NET_MAC_CONTROL_OPCODE (-2)

/* IEEE 802.3x: the pause time in quanta of 512 bit times if this is a PAUSE
   frame (to 01-80-C2-00-00-01 or to the station itself), or one of the above:
   not a MAC control frame at all, or one with another opcode. */
static inline int
net_pause_time(const uint8_t *buf, int size, const uint8_t *mac)
{
    static const uint8_t pause_addr[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };

    if ((size < 18) || (buf[12] != 0x88) || (buf[13] != 0x08) ||
        (memcmp(buf, pause_addr, 6) && memcmp(buf, mac, 6)))
        return NET_NOT_MAC_CONTROL;
    if ((buf[14] != 0x00) || (buf[15] != 0x01))
        return NET_MAC_CONTROL_OPCODE;
    return (buf[16] << 8) | buf[17];
}

#endif /*EMU_NET_WOL_H*/
