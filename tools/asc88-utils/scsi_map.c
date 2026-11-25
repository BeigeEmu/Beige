/* SCSI_MAP - monitors and displays the whole SCSI address matrix (IDs x LUNs)
   on an ASC-88, showing the devices present on the bus.
   A reconstruction (2026) of the utility of the same name shipped with the card. */
#include <stdio.h>
#include <string.h>
#include <dos.h>
#include "asc.h"
#include "scr.h"

static scb_t s;
static u8    buf[64];
static u8    present[8][8];   /* 0 none, 1 device, 2 LUN unsupported, 3 host, 4 error */
static u8    ptype[8][8];
static char  ident[8][40];

static u8
inquiry(u8 id, u8 lun)
{
    memset(&s, 0, sizeof(s));
    memset(buf, 0, sizeof(buf));
    s.target  = id;
    s.lun     = lun;
    s.dir     = DIR_IN;
    s.len     = 36;
    s.buf_off = FP_OFF((u8 far *) buf);
    s.buf_seg = FP_SEG((u8 far *) buf);
    s.cdb_len = 6;
    s.cdb[0]  = 0x12;
    s.cdb[4]  = 36;
    return asc_exec(&s);
}

static void
clear_sense(u8 id, u8 lun)
{
    memset(&s, 0, sizeof(s));
    s.target  = id;
    s.lun     = lun;
    s.dir     = DIR_IN;
    s.len     = 18;
    s.buf_off = FP_OFF((u8 far *) buf);
    s.buf_seg = FP_SEG((u8 far *) buf);
    s.cdb_len = 6;
    s.cdb[0]  = 0x03;
    s.cdb[4]  = 18;
    asc_exec(&s);
}

static char
type_char(u8 t)
{
    static const char c[] = "DTPRWCSOMX";

    t &= 0x1f;
    return (t < 10) ? c[t] : '?';
}

static void
scan(u8 host)
{
    u8 id, lun, st;
    int i;

    for (id = 0; id < 8; id++) {
        ident[id][0] = 0;
        for (lun = 0; lun < 8; lun++) {
            if (scr_keyready())
                return;
            if (id == host) {
                present[id][lun] = 3;
                continue;
            }
            st = inquiry(id, lun);
            if (st == 0x86) {           /* nobody answers this ID */
                for (; lun < 8; lun++)
                    present[id][lun] = 0;
                break;
            }
            if ((st != 0) || (s.scsi_status & 0x3e)) {
                /* CHECK CONDITION on INQUIRY: a LUN the target lacks */
                if ((s.scsi_status & 0x3e) == 0x02)
                    clear_sense(id, lun);
                present[id][lun] = (st == 0) ? 2 : 4;
                continue;
            }
            if (((buf[0] & 0xe0) == 0x60) || (buf[0] == 0x7f))
                present[id][lun] = 2;
            else {
                present[id][lun] = 1;
                ptype[id][lun]   = buf[0] & 0x1f;
                if (!ident[id][0]) {
                    for (i = 0; i < 8; i++)
                        ident[id][i] = (buf[8 + i] >= ' ') ? buf[8 + i] : ' ';
                    ident[id][8] = ' ';
                    for (i = 0; i < 16; i++)
                        ident[id][9 + i] = (buf[16 + i] >= ' ') ? buf[16 + i] : ' ';
                    ident[id][25] = ' ';
                    for (i = 0; i < 4; i++)
                        ident[id][26 + i] = (buf[32 + i] >= ' ') ? buf[32 + i] : ' ';
                    sprintf(ident[id] + 30, "  %s", asc_type_name(buf[0]));
                }
            }
        }
    }
}

static void
draw(u8 host, unsigned long pass)
{
    int id, lun;

    scr_printf(2, 3, A_NORM, "Host adapter at %04X:0000, host ID %u.   Pass %lu", asc_seg, host, pass);
    scr_put(6, 5, A_HI, "LUN  0   1   2   3   4   5   6   7");
    for (id = 0; id < 8; id++) {
        scr_printf(2, 7 + id, A_HI, "ID %d", id);
        for (lun = 0; lun < 8; lun++) {
            int  x = 10 + lun * 4;
            char c;
            u8   a;

            switch (present[id][lun]) {
                case 1:  c = type_char(ptype[id][lun]); a = A_OK; break;
                case 2:  c = '-'; a = A_DIM; break;
                case 3:  c = 'H'; a = A_HI; break;
                case 4:  c = '!'; a = A_ERR; break;
                default: c = '\xfa'; a = A_DIM; break;
            }
            scr_putc(x, 7 + id, a, c);
        }
        scr_fill(44, 7 + id, 36, A_NORM, ' ');
        if (id == host)
            scr_put(44, 7 + id, A_HI, "ASC-88 host adapter");
        else if (ident[id][0])
            scr_put(44, 7 + id, A_NORM, ident[id]);
    }
}

int
main(void)
{
    u8            host;
    unsigned long pass = 0;

    if (!asc_find()) {
        printf("SCSI_MAP: no ASC-88 host adapter found (C000h-EC00h).\n");
        return 1;
    }
    if (!asc_bios_ok()) {
        printf("SCSI_MAP: the ASC-88 BIOS at %04X is not installed (INT 40h).\n", asc_seg);
        return 1;
    }
    host = (asc_ee_read_byte(5) >> 4) & 7;

    scr_init();
    scr_clear(A_NORM);
    scr_fill(0, 0, 80, A_TITLE, ' ');
    scr_put(2, 0, A_TITLE, "SCSI_MAP  -  ASC-88 SCSI address matrix  (c) Xeon3D 2026");
    scr_put(2, 16, A_DIM, "D disk  T tape  P printer  R processor  W WORM  C CD-ROM  S scanner");
    scr_put(2, 17, A_DIM, "O optical  M changer  X comms  ? other  - no LUN  ! error  H host  \xfa none");
    scr_fill(0, 24, 80, A_TITLE, ' ');
    scr_put(2, 24, A_TITLE, "Scanning continuously.  Any key ends.");
    memset(present, 0, sizeof(present));

    while (!scr_keyready()) {
        draw(host, pass);
        scan(host);
        pass++;
    }
    scr_key();
    scr_done();
    return 0;
}
