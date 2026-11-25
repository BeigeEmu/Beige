/* ASC_MODE - changes the ASC-88 host adapter's parameters (host ID, boot
   device, DMA channel, ...) held in its serial EEPROM. The BIOS reads them at
   power-up, so changes take effect at the next boot.
   A reconstruction (2026) of the utility of the same name shipped with the
   card; "Prepare disk" (the ASC parameter block in LBA 0, without which the
   BIOS leaves a disk alone) is an addition: the card's preparation tool is lost.
     ASC_MODE        interactive
     ASC_MODE /S     show the settings and exit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dos.h>
#include "asc.h"
#include "scr.h"

static u8  ee[32], orig[32];
static int dirty = 0;

#define NITEMS 11
static const char *items[NITEMS] = {
    "Host adapter SCSI ID",
    "Boot device SCSI ID",
    "Boot device LUN",
    "DMA channel",
    "Interrupt (driver mode, INT 40h 92h)",
    "Reset SCSI bus at power-up",
    "BIOS takes over INT 13h / INT 19h",
    "Allow targets to disconnect",
    "SCSI chip",
    "Edition text",
    "Serial number",
};

static void
load(void)
{
    int w;

    for (w = 0; w < 16; w++) {
        u16 v = asc_ee_read_word(w);

        ee[w * 2]     = v & 0xff;
        ee[w * 2 + 1] = v >> 8;
    }
    memcpy(orig, ee, sizeof(ee));
}

static int
save(void)
{
    int w, bad = 0;

    for (w = 0; w < 16; w++) {
        u16 v = ee[w * 2] | ((u16) ee[w * 2 + 1] << 8);

        if ((ee[w * 2] == orig[w * 2]) && (ee[w * 2 + 1] == orig[w * 2 + 1]))
            continue;
        if (!asc_ee_write_word(w, v))
            bad++;
    }
    load();
    dirty = 0;
    return !bad;
}

static int
dma_ch(void)
{
    switch (ee[1] >> 6) {
        case 1:  return 1;
        case 2:  return 3;
        default: return 0;
    }
}

static int
irq_no(void)
{
    if (ee[1] & 0x08)
        return 2;
    if (ee[1] & 0x10)
        return 3;
    if (ee[1] & 0x20)
        return 5;
    return 0;
}

static void
edition(char *out)
{
    static const u8 pos[6] = { 8, 3, 14, 2, 7, 13 };  /* the BIOS's order (1022h) */
    int i;

    for (i = 0; i < 6; i++)
        out[i] = ee[pos[i]] | 0x40;
    out[6] = 0;
    if (out[0] == '@')
        strcpy(out, "(none)");
}

static void
set_edition(const char *t)
{
    static const u8 pos[6] = { 8, 3, 14, 2, 7, 13 };  /* the BIOS's order (1022h) */
    int i, n = strlen(t);

    /* The BIOS shows each byte OR 40h: only 40h-7Fh can be stored, so
       short text is padded with '_'; none at all is a first byte of 0. */
    for (i = 0; i < 6; i++) {
        u8 c = (i < n) ? (u8) t[i] : '_';

        if (c < 0x40)
            c = '_';
        ee[pos[i]] = (n == 0) ? 0 : (c & 0x7f);
    }
    if (n && (ee[pos[0]] == 0x40))
        ee[pos[0]] = '_';
    dirty = 1;
}

static unsigned long
serial(void)
{
    unsigned long v = ((unsigned long) ee[0x16] << 16) | ((u16) ee[0x17] << 8) | ee[0x18];

    return v - 0x788;
}

static void
value(int i, char *out)
{
    switch (i) {
        case 0: sprintf(out, "%u", (ee[5] >> 4) & 7); break;
        case 1: sprintf(out, "%u", ee[5] & 7); break;
        case 2: sprintf(out, "%u", ee[6] & 7); break;
        case 3: sprintf(out, dma_ch() ? "%d" : "none", dma_ch()); break;
        case 4: sprintf(out, irq_no() ? "IRQ %d" : "none", irq_no()); break;
        case 5: strcpy(out, (ee[0x10] == 0x0f) ? "No" : "Yes"); break;
        case 6: strcpy(out, (ee[9] & 0x80) ? "No (pass-through)" : "Yes"); break;
        case 7: strcpy(out, ee[0x12] ? "Yes" : "No"); break;
        case 8: strcpy(out, (ee[0x1f] & 0x80) ? "NCR 53C80" : "NCR 5380"); break;
        case 9: edition(out); break;
        default: sprintf(out, "%06lX", serial()); break;
    }
}

static void
change(int i, int d)
{
    u8 v;

    switch (i) {
        case 0: v = (((ee[5] >> 4) & 7) + d) & 7; ee[5] = (ee[5] & 0x8f) | (v << 4); break;
        case 1: v = ((ee[5] & 7) + d) & 7; ee[5] = (ee[5] & 0xf8) | v; break;
        case 2: v = ((ee[6] & 7) + d) & 7; ee[6] = (ee[6] & 0xf8) | v; break;
        case 3: ee[1] = (ee[1] & 0x3f) | ((dma_ch() == 1) ? 0x80 : 0x40); break;
        case 4: {
            static const u8 seq[4] = { 0x00, 0x08, 0x10, 0x20 };
            int k;

            for (k = 0; k < 4; k++)
                if ((ee[1] & 0x38) == seq[k])
                    break;
            k = (k + ((d > 0) ? 1 : 3)) & 3;
            ee[1] = (ee[1] & 0xc7) | seq[k];
            break;
        }
        case 5: ee[0x10] = (ee[0x10] == 0x0f) ? 0x00 : 0x0f; break;
        case 6: ee[9] ^= 0x80; break;
        case 7: ee[0x12] = ee[0x12] ? 0 : 1; break;
        case 8: ee[0x1f] ^= 0x80; break;
        default: return;
    }
    ee[1] |= 0x01;
    dirty = 1;
}

static void
show_text(void)
{
    char v[40];
    int  i;

    printf("ASC_MODE  (c) Xeon3D 2026\nASC-88 host adapter at %04X:0000\n", asc_seg);
    if (ee[0] != 0x0f)
        printf("  The EEPROM is not set up (the BIOS reports \"ASC-88 NOT INSTALLED\").\n");
    for (i = 0; i < NITEMS; i++) {
        value(i, v);
        printf("  %-38s %s\n", items[i], v);
    }
}

/* ------------------------------------------------------------------ disk prep */

static scb_t s;
static u8    sec[512];

static u8
cmd(u8 id, u8 dir, u16 len, const u8 *cdb, int n)
{
    memset(&s, 0, sizeof(s));
    s.target  = id;
    s.dir     = dir;
    s.len     = len;
    s.buf_off = FP_OFF((u8 far *) sec);
    s.buf_seg = FP_SEG((u8 far *) sec);
    s.cdb_len = n;
    memcpy(s.cdb, cdb, n);
    if (asc_exec(&s))
        return 0xff;
    return s.scsi_status & 0x3e;
}

static void
prompt_line(int y, const char *t, u8 a)
{
    scr_fill(0, y, 80, A_NORM, ' ');
    scr_put(2, y, a, t);
}

static void
prepare_disk(void)
{
    static const u8 tur[6] = { 0x00 }, rcap[10] = { 0x25 };
    u8   wr[6] = { 0x0a, 0, 0, 0, 1, 0 };
    char line[80];
    int  id, k, i;
    u32  blocks, bsize, cyl;
    u8   heads = 16, spt = 63, err[256];

    scr_clear(A_NORM);
    scr_fill(0, 0, 80, A_TITLE, ' ');
    scr_put(1, 0, A_TITLE, "ASC_MODE  -  Prepare a SCSI disk for the ASC-88 BIOS  (c) Xeon3D 2026");
    scr_put(2, 2, A_NORM, "Writes the ASC-88 drive parameter block into block 0 of a disk. The BIOS");
    scr_put(2, 3, A_NORM, "boots and serves INT 13h only from a disk that has it; the DOS drive then");
    scr_put(2, 4, A_NORM, "starts at block 1 (run FDISK and FORMAT /S afterwards).");
    scr_put(2, 5, A_ERR, "Anything on the disk becomes unreachable.");
    prompt_line(7, "Target SCSI ID (0-7, Esc cancels): ", A_HI);
    k = scr_key();
    if (k < '0' || k > '7')
        return;
    id = k - '0';
    if (id == ((ee[5] >> 4) & 7)) {
        prompt_line(9, "That is the host adapter's own ID.  Any key.", A_ERR);
        scr_key();
        return;
    }
    cmd(id, DIR_IN, 0, tur, 6);
    if (cmd(id, DIR_IN, 8, rcap, 10) != 0) {
        sprintf(line, "ID %d: READ CAPACITY failed (%02X: %s).  Any key.", id, s.status,
                (s.status >= 0x40) ? asc_status_text(s.status) : scsi_status_text(s.status));
        prompt_line(9, line, A_ERR);
        scr_key();
        return;
    }
    blocks = (((u32) sec[0] << 24) | ((u32) sec[1] << 16) | ((u32) sec[2] << 8) | sec[3]) + 1;
    bsize  = ((u32) sec[4] << 24) | ((u32) sec[5] << 16) | ((u32) sec[6] << 8) | sec[7];
    if (bsize != 512) {
        sprintf(line, "ID %d has %lu-byte blocks; this tool handles 512 only.  Any key.", id, bsize);
        prompt_line(9, line, A_ERR);
        scr_key();
        return;
    }
    if (blocks < 4096)
        heads = 4, spt = 17;
    cyl = (blocks - 1) / ((u32) heads * spt);
    if (cyl > 1025)
        cyl = 1025;            /* INT 13h 08h reports cylinders - 2: 1023 at most */
    sprintf(line, "ID %d: %lu blocks (%lu MB) -> %lu cylinders, %u heads, %u sectors.", id, blocks,
            blocks / 2048, cyl - 2, heads, spt);
    prompt_line(9, line, A_OK);
    prompt_line(11, "Write the parameter block?  Type Y to go ahead: ", A_HI);
    if (toupper(scr_key()) != 'Y')
        return;

    memset(sec, 0, sizeof(sec));
    sec[0x00] = 0x12;
    sec[0x21] = 0x34;
    sec[0x22] = 0x56;
    sec[0x25] = cyl & 0xff;
    sec[0x26] = cyl >> 8;
    sec[0x27] = heads;
    sec[0x28] = spt;
    sec[0x29] = 9;
    sec[0x31] = 1;             /* the DOS drive starts at block 1 */
    sec[0x39] = 9;
    for (i = 0; i < 256; i++)
        err[i] = 0x20;         /* controller failure */
    err[0x04] = 0xaa;          /* not ready */
    err[0x11] = 0x10;          /* unrecovered read: bad ECC */
    err[0x14] = 0x04;          /* record not found */
    err[0x15] = 0x40;          /* seek error */
    err[0x16] = 0x02;          /* address mark */
    err[0x21] = 0x04;          /* LBA out of range */
    err[0x24] = 0x01;          /* invalid field */
    err[0x25] = 0x01;
    err[0x27] = 0x03;          /* write protected */
    for (i = 0; i < 256 && 0x40 + i < 512; i++)
        sec[0x40 + i] = err[i];
    if (cmd(id, DIR_OUT, 512, wr, 6) != 0)
        prompt_line(13, "Write failed.  Any key.", A_ERR);
    else
        prompt_line(13, "Done.  Restart the machine, then FDISK and FORMAT C: /S.  Any key.", A_OK);
    scr_key();
}

/* ------------------------------------------------------------------ UI */

static void
draw(int sel, const char *msg, u8 ma)
{
    char v[40];
    int  i;

    scr_fill(0, 0, 80, A_TITLE, ' ');
    scr_printf(1, 0, A_TITLE, "ASC_MODE  -  ASC-88 host adapter parameters  (c) Xeon3D 2026  (card at %04X)", asc_seg);
    scr_put(2, 2, A_NORM, "Settings are kept in the card's EEPROM and used from the next boot on.");
    if (ee[0] != 0x0f)
        scr_put(2, 3, A_ERR, "EEPROM not set up: F3 loads the factory settings.");
    else
        scr_fill(2, 3, 76, A_NORM, ' ');
    for (i = 0; i < NITEMS; i++) {
        u8 a = (i == sel) ? A_FIELD : A_NORM;

        value(i, v);
        scr_fill(4, 5 + i, 70, A_NORM, ' ');
        scr_put(6, 5 + i, (i >= 10) ? A_DIM : A_NORM, items[i]);
        scr_fill(46, 5 + i, 22, a, ' ');
        scr_put(47, 5 + i, a, v);
    }
    scr_fill(0, 18, 80, A_NORM, ' ');
    scr_put(2, 18, dirty ? A_HI : A_DIM, dirty ? "Changed, not saved yet." : "                       ");
    scr_fill(0, 20, 80, A_NORM, ' ');
    if (msg)
        scr_put(2, 20, ma, msg);
    scr_fill(0, 24, 80, A_TITLE, ' ');
    scr_put(1, 24, A_TITLE, "\x18\x19 select  \x1b\x1a/Space change  F2 Save  F3 Factory  F5 Prepare disk  Esc Quit");
}

static void
factory(void)
{
    memset(ee, 0, sizeof(ee));
    ee[0x00] = 0x0f;
    ee[0x01] = 0xa1;
    ee[0x05] = 0x70;
    ee[0x16] = orig[0x16];
    ee[0x17] = orig[0x17];
    ee[0x18] = orig[0x18];
    dirty = 1;
}

static void
edit_edition(void)
{
    char t[8] = "";
    int  n = 0, k;

    scr_fill(0, 20, 80, A_NORM, ' ');
    scr_put(2, 20, A_HI, "Edition (6 letters, Enter ends, empty = none; no digits or spaces): ");
    for (;;) {
        scr_fill(63, 20, 7, A_FIELD, ' ');
        scr_put(63, 20, A_FIELD, t);
        k = scr_key();
        if (k == K_ENTER)
            break;
        if (k == K_ESC)
            return;
        if (k == K_BS && n)
            t[--n] = 0;
        else if (k >= ' ' && k < 0x7f && n < 6)
            t[n++] = (char) k, t[n] = 0;
    }
    set_edition(t);
}

int
main(int argc, char **argv)
{
    int         sel = 0, k;
    const char *msg = NULL;
    u8          ma  = A_NORM;

    if (!asc_find()) {
        printf("ASC_MODE: no ASC-88 host adapter found (C000h-EC00h).\n");
        return 1;
    }
    load();
    if ((argc > 1) && ((argv[1][0] == '/') || (argv[1][0] == '-')) && (toupper(argv[1][1]) == 'S')) {
        show_text();
        return 0;
    }
    if ((argc > 1) && ((argv[1][0] == '/') || (argv[1][0] == '-')) && (argv[1][1] == '?')) {
        printf("ASC_MODE [/S]  -  change the ASC-88 host adapter's parameters.\n"
               "  /S  show the settings and exit\n");
        return 0;
    }

    scr_init();
    scr_clear(A_NORM);
    for (;;) {
        draw(sel, msg, ma);
        k = scr_key();
        msg = NULL;
        switch (k) {
            case K_UP:
                sel = (sel + NITEMS - 1) % NITEMS;
                break;
            case K_DOWN:
                sel = (sel + 1) % NITEMS;
                break;
            case K_LEFT:
                change(sel, -1);
                break;
            case K_RIGHT:
            case ' ':
            case K_ENTER:
                if (sel == 9)
                    edit_edition();
                else
                    change(sel, 1);
                break;
            case K_F2:
                if (save()) {
                    msg = "Saved.  The new settings apply from the next boot.";
                    ma  = A_OK;
                } else {
                    msg = "EEPROM write failed or did not verify!";
                    ma  = A_ERR;
                }
                break;
            case K_F3:
                factory();
                msg = "Factory settings loaded (not saved yet).";
                ma  = A_HI;
                break;
            case K_F5:
                if (!asc_bios_ok()) {
                    msg = "The card's BIOS is not active (INT 40h): cannot reach the disk.";
                    ma  = A_ERR;
                    break;
                }
                prepare_disk();
                scr_clear(A_NORM);
                break;
            case K_ESC:
            case K_F10:
                if (dirty) {
                    draw(sel, "Save the changes first?  Y saves, N discards, Esc stays.", A_HI);
                    k = toupper(scr_key());
                    if (k == 'Y') {
                        if (!save()) {
                            msg = "EEPROM write failed or did not verify!";
                            ma  = A_ERR;
                            break;
                        }
                    } else if (k != 'N')
                        break;
                }
                scr_done();
                return 0;
            default:
                if (k >= '0' && k <= '7' && sel <= 2) {
                    int cur = (sel == 0) ? ((ee[5] >> 4) & 7) : (sel == 1) ? (ee[5] & 7) : (ee[6] & 7);
                    change(sel, (k - '0') - cur);
                }
                break;
        }
    }
}
