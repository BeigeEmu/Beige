/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Implementation of a port 80h POST diagnostic card.
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2020 RichardG.
 */
#ifndef POSTCARD_H
#define POSTCARD_H

#ifdef __cplusplus
extern "C" {
#endif

/* Global variables. */
extern const device_t postcard_device;

/* Functions. */
extern void postcard_pc98_diag_write(uint8_t value);
/* Beige: codes recorded since sequence 'since' (at most max, the newest), *seq the next sequence. */
extern int  postcard_trail_get(uint32_t since, uint8_t *out, int max, uint32_t *seq);

#ifdef __cplusplus
}
#endif

#endif /*POSTCARD_H*/
