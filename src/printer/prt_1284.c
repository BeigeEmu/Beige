/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          IEEE 1284 negotiation and the Device ID in nibble mode, for the
 *          emulated printers (IEEE Std 1284-1994: negotiation events 0-6,
 *          nibble mode events 7-11, termination events 22-28; the Device
 *          ID is extensibility request 04h).
 *
 *          Control register as written: bit 0 nStrobe low, bit 1 nAutoFd
 *          low (HostBusy), bit 2 nInit high, bit 3 nSelectIn low. Status
 *          register: bit 7 Busy low, bit 6 nAck, bit 5 PError (AckDataReq),
 *          bit 4 Select (XFlag), bit 3 nFault (nDataAvail). A nibble goes
 *          out on nFault (bit 0), Select (1), PError (2) and Busy (3).
 */
#include <stdint.h>
#include <string.h>
#include <beige/prt_1284.h>

enum {
    PRT_1284_COMPAT = 0, /* compatibility mode: the printer's own status */
    PRT_1284_NEG,        /* event 2 shown, waiting for the strobe */
    PRT_1284_NEG_STROBE, /* event 3 seen, waiting for event 4 */
    PRT_1284_REV_IDLE,   /* reverse idle (event 6 / 11 done) */
    PRT_1284_REV_DATA,   /* a nibble on the lines, nAck low (event 9) */
    PRT_1284_TERM        /* event 24 shown, waiting for event 25 */
};

#define ST_NOT_BUSY 0x80
#define ST_NACK     0x40
#define ST_PERROR   0x20
#define ST_SELECT   0x10
#define ST_NFAULT   0x08

void
ieee1284_init(ieee1284_t *p, const char *devid)
{
    size_t n = strlen(devid);

    memset(p, 0, sizeof(ieee1284_t));
    if (n > (sizeof(p->id) - 2))
        n = sizeof(p->id) - 2;
    p->len   = (uint16_t) (n + 2);
    p->id[0] = p->len >> 8;
    p->id[1] = p->len & 0xff;
    memcpy(&p->id[2], devid, n);
    p->ctrl  = 0x04;
}

void
ieee1284_reset(ieee1284_t *p)
{
    p->phase = PRT_1284_COMPAT;
    p->pos   = 0;
    p->high  = 0;
}

void
ieee1284_write_data(ieee1284_t *p, uint8_t val)
{
    p->data = val;
}

/* Reverse idle: nAck high, AckDataReq low, XFlag, nDataAvail low while there
   is a byte left. */
static void
ieee1284_rev_idle(ieee1284_t *p)
{
    p->phase  = PRT_1284_REV_IDLE;
    p->status = ST_NOT_BUSY | ST_NACK | (p->xflag ? ST_SELECT : 0) |
                ((p->pos < p->len) ? 0 : ST_NFAULT);
}

int
ieee1284_write_ctrl(ieee1284_t *p, uint8_t val)
{
    const uint8_t old = p->ctrl;
    int           ret = 1;

    p->ctrl = val;

    /* nInit low resets the interface to compatibility mode. */
    if (!(val & 0x04)) {
        ieee1284_reset(p);
        return 0;
    }

    switch (p->phase) {
        case PRT_1284_COMPAT:
            /* Event 1: nSelectIn goes high with nAutoFd low (and nStrobe high);
               event 2: nAck low, PError, Select and nFault high. */
            if ((old & 0x08) && !(val & 0x08) && (val & 0x02) && !(val & 0x01)) {
                p->phase  = PRT_1284_NEG;
                p->status = ST_NOT_BUSY | ST_PERROR | ST_SELECT | ST_NFAULT;
            } else
                ret = 0;
            break;

        case PRT_1284_NEG:
            if (val & 0x08) {
                /* nSelectIn low again: the host gave up. */
                ieee1284_reset(p);
                ret = 0;
            } else if (val & 0x01)
                /* Event 3: the extensibility byte is strobed in. */
                p->phase = PRT_1284_NEG_STROBE;
            else if (!(val & 0x02)) {
                ieee1284_reset(p);
                ret = 0;
            }
            break;

        case PRT_1284_NEG_STROBE:
            if (val & 0x08) {
                ieee1284_reset(p);
                ret = 0;
            } else if (!(val & 0x01) && !(val & 0x02)) {
                /* Events 4-6: nibble mode (00h) is always there, XFlag low;
                   the Device ID in nibble mode (04h) with XFlag high; any
                   other mode is refused (XFlag low) and left to the host to
                   terminate. */
                p->pos  = 0;
                p->high = 0;
                if (p->data == 0x04)
                    p->xflag = 1;
                else {
                    p->xflag = 0;
                    p->pos   = p->len; /* nothing to send */
                }
                ieee1284_rev_idle(p);
            }
            break;

        case PRT_1284_REV_IDLE:
            if (val & 0x08) {
                /* Events 22-24: nAck low, nFault high, Busy high. */
                p->phase  = PRT_1284_TERM;
                p->status = ST_NFAULT | (p->xflag ? 0 : ST_SELECT);
            } else if ((val & 0x02) && !(old & 0x02) && (p->pos < p->len)) {
                /* Events 7-9: HostBusy low, the next nibble, nAck low. */
                uint8_t nib = p->high ? (p->id[p->pos] >> 4) : (p->id[p->pos] & 0x0f);

                p->phase  = PRT_1284_REV_DATA;
                p->status = ((nib & 0x01) ? ST_NFAULT : 0) | ((nib & 0x02) ? ST_SELECT : 0) |
                            ((nib & 0x04) ? ST_PERROR : 0) | ((nib & 0x08) ? 0 : ST_NOT_BUSY);
            }
            break;

        case PRT_1284_REV_DATA:
            if (!(val & 0x02)) {
                /* Events 10-11: HostBusy high, nAck high; the next byte after
                   the high nibble. */
                if (p->high) {
                    p->high = 0;
                    p->pos++;
                } else
                    p->high = 1;
                ieee1284_rev_idle(p);
            }
            break;

        case PRT_1284_TERM:
            if (val & 0x02) {
                /* Events 25-27: back to compatibility mode, nAck high. */
                ieee1284_reset(p);
                ret = 0;
            }
            break;

        default:
            ieee1284_reset(p);
            ret = 0;
            break;
    }

    return ret;
}

int
ieee1284_read_status(const ieee1284_t *p, uint8_t *status)
{
    if (p->phase == PRT_1284_COMPAT)
        return 0;

    *status = p->status;
    return 1;
}
