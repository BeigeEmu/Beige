/* ASC-88 utilities: card access. */
#include <dos.h>
#include <string.h>
#include "asc.h"

u16 asc_seg = 0;

#define WIN(o) ((volatile u8 far *) MK_FP(asc_seg, (o)))
#define LATCH  0x3ff8
#define SHADOW 0x380a

int
asc_find(void)
{
    u16 seg;

    for (seg = 0xc000; seg < 0xf000; seg += 0x0400) {
        u8 far *p = (u8 far *) MK_FP(seg, 0);
        if ((p[0] == 0x55) && (p[1] == 0xaa) && !_fmemcmp(p + 0x0a, "ASC-88", 6)) {
            asc_seg = seg;
            return 1;
        }
    }
    return 0;
}

int
asc_bios_ok(void)
{
    u16 far *vec = (u16 far *) MK_FP(0, 0x40 * 4);

    return asc_seg && (vec[1] == asc_seg);
}

u8
asc_exec(scb_t far *s)
{
    union REGS   r;
    struct SREGS sr;

    /* 99h: the entry the BIOS's own INT 13h uses; it turns the buffer's
       segment:offset into the DMA address (80h expects it filled in). */
    segread(&sr);
    r.h.ah = 0x99;
    r.x.bx = FP_OFF(s);
    sr.es  = FP_SEG(s);
    int86x(0x40, &r, &r, &sr);
    /* A completed command leaves the SCSI status byte here (as at 27h);
       the adapter's own errors are 40h and up. */
    return (s->status >= 0x40) ? s->status : 0;
}

void
asc_bus_reset(void)
{
    union REGS r;

    r.h.ah = 0x83;
    int86(0x40, &r, &r);
}

u8
asc_reg(u8 reg)
{
    return WIN(0x3ff0 + (reg & 7))[0];
}

u8
asc_ee_read_byte(u8 a)
{
    union REGS r;

    r.h.ah = 0x87;
    r.x.bx = a;
    int86(0x40, &r, &r);
    return r.h.al;
}

/* 93C06 through the latch: bit 0 DI, bit 1 SK, bit 2 CS; DO in bit 0 of a read.
   The rest of the latch (IRQ/DMA routing) stays off meanwhile, as in the BIOS. */
static void
ee_delay(void)
{
    volatile int i;

    for (i = 0; i < 4; i++)
        ;
}

static void
ee_out(u8 v)
{
    WIN(LATCH)[0] = v;
    ee_delay();
}

static void
ee_bit(int b)
{
    u8 v = 0x04 | (b ? 1 : 0);

    ee_out(v);
    ee_out(v | 0x02);
    ee_out(v);
}

static void
ee_cmd(u16 bits, int n)
{
    ee_out(0x00);
    ee_out(0x04);
    while (n--)
        ee_bit((bits >> n) & 1);
}

static void
ee_end(void)
{
    ee_out(0x00);
    WIN(LATCH)[0] = WIN(SHADOW)[0] & 0x3f;
}

u16
asc_ee_read_word(u8 w)
{
    u16 v = 0;
    int i;

    _disable();
    ee_cmd(0x180 | (w & 0x3f), 9); /* 1 10 aaaaaa */
    for (i = 0; i < 16; i++) {
        ee_out(0x06);
        ee_out(0x04);
        v = (v << 1) | (WIN(LATCH)[0] & 1);
    }
    ee_end();
    _enable();
    return v;
}

int
asc_ee_write_word(u8 w, u16 v)
{
    long t;
    int  i;
    int  ok = 0;

    _disable();
    ee_cmd(0x130, 9);              /* EWEN: 1 00 11xxxx */
    ee_out(0x00);
    ee_cmd(0x140 | (w & 0x3f), 9); /* WRITE: 1 01 aaaaaa */
    for (i = 15; i >= 0; i--)
        ee_bit((v >> i) & 1);
    ee_out(0x00);                  /* CS low starts the cycle */
    ee_out(0x04);                  /* CS high: DO shows ready */
    for (t = 0; t < 200000L; t++) {
        if (WIN(LATCH)[0] & 1) {
            ok = 1;
            break;
        }
    }
    ee_out(0x00);
    ee_cmd(0x100, 9);              /* EWDS: 1 00 00xxxx */
    ee_end();
    _enable();
    return ok && (asc_ee_read_word(w) == v);
}

const char *
asc_status_text(u8 st)
{
    switch (st) {
        case 0x00: return "complete";
        case 0x40: return "REQ timeout";
        case 0x41: return "phase error (41)";
        case 0x44: return "aborted (44)";
        case 0x4a: return "phase error (4A)";
        case 0x4b: return "phase error (4B)";
        case 0x60: return "disconnected";
        case 0x85: return "SCSI bus busy";
        case 0x86: return "selection timeout";
        case 0x87: return "target is the host";
        case 0x88: return "no status (88)";
        default:   return "adapter error";
    }
}

const char *
scsi_status_text(u8 st)
{
    switch (st & 0x3e) {
        case 0x00: return "GOOD";
        case 0x02: return "CHECK CONDITION";
        case 0x04: return "CONDITION MET";
        case 0x08: return "BUSY";
        case 0x10: return "INTERMEDIATE";
        case 0x18: return "RESERVATION CONFLICT";
        default:   return "?";
    }
}

const char *
asc_type_name(u8 t)
{
    static const char *n[] = { "Disk", "Tape", "Printer", "Processor", "WORM", "CD-ROM",
                               "Scanner", "Optical", "Changer", "Comms" };

    t &= 0x1f;
    return (t < 10) ? n[t] : "Other";
}
