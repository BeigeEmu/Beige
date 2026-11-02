/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          IEEE 1284 negotiation and the Device ID in nibble mode, for the
 *          emulated printers.
 */
#ifndef EMU_PRT_1284_H
#define EMU_PRT_1284_H

#include <stdint.h>

typedef struct ieee1284_t {
    uint8_t  phase;   /* PRT_1284_* */
    uint8_t  ctrl;    /* the control register as last written */
    uint8_t  data;    /* the data lines as last written */
    uint8_t  xflag;   /* Select during the reverse phases */
    uint8_t  status;  /* the status register while not in compatibility mode */
    uint8_t  high;    /* the next nibble is the high one */
    uint16_t len;     /* bytes of the Device ID to send (length bytes included) */
    uint16_t pos;
    uint8_t  id[512];
} ieee1284_t;

/* devid: the key/value string ("MFG:...;MDL:...;"), sent after its 16-bit
   big-endian length (which counts the two length bytes). */
extern void ieee1284_init(ieee1284_t *p, const char *devid);
extern void ieee1284_reset(ieee1284_t *p);
extern void ieee1284_write_data(ieee1284_t *p, uint8_t val);
/* Returns 1 when the write belongs to IEEE 1284 (negotiation, a reverse
   transfer or termination): the printer must not take a strobe from it. */
extern int ieee1284_write_ctrl(ieee1284_t *p, uint8_t val);
/* Returns 1 and the status register to show while IEEE 1284 owns the status
   lines, 0 in compatibility mode. */
extern int ieee1284_read_status(const ieee1284_t *p, uint8_t *status);

#endif /*EMU_PRT_1284_H*/
