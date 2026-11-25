/* SCSITEST - single screen utility for issuing single SCSI commands through an
   ASC-88 and viewing the data, with a pseudo logic analyser showing the
   current condition of the SCSI bus signals (the 5380's status registers).
   Help: SCSI.HLP beside the program.
   A reconstruction (2026) of the utility of the same name shipped with the card. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dos.h>
#include <conio.h>
#include "asc.h"
#include "scr.h"

#define BUFSZ   4096
#define DUMP_Y  10
#define DUMP_N  4          /* lines of 16 bytes */
#define LA_Y    15
#define LA_W    64
#define LA_X    14

static scb_t s;
static u8    buf[BUFSZ];
static u8    sense[32];
static char  helppath[80];

/* command fields */
static u8  f_id = 0, f_lun = 0, f_dir = 0;   /* dir 0 in, 1 out, 2 none */
static u16 f_len = 36;
static u8  f_cdb[12] = { 0x12, 0, 0, 0, 36, 0 };

/* last result */
static int have_result = 0;
static u8  r_status, r_scsi, r_sense_valid;
static int r_moved;

/* focus: 0 id, 1 lun, 2 dir, 3 len, 4..15 cdb; 16 buffer */
static int focus = 4, digit = 0;
static int bufpos = 0, buftop = 0;

/* logic analyser */
static u8  la_cscr[LA_W], la_bsr[LA_W], la_data[LA_W];
static int la_run = 1, la_frozen = 0;
static const char *la_name[9] = { "RST", "BSY", "SEL", "REQ", "ACK", "ATN", "MSG", "C/D", "I/O" };

static const char *msg = "";
static char cap_msg[100];
static u8 msg_attr = A_NORM;

static int
cdb_len(u8 op)
{
    switch (op >> 5) {
        case 0:  return 6;
        case 1:
        case 2:  return 10;
        case 5:  return 12;
        default: return 6;
    }
}

static const char *
op_name(u8 op)
{
    switch (op) {
        case 0x00: return "TEST UNIT READY";
        case 0x01: return "REZERO UNIT";
        case 0x03: return "REQUEST SENSE";
        case 0x04: return "FORMAT UNIT";
        case 0x07: return "REASSIGN BLOCKS";
        case 0x08: return "READ(6)";
        case 0x0a: return "WRITE(6)";
        case 0x0b: return "SEEK(6)";
        case 0x12: return "INQUIRY";
        case 0x15: return "MODE SELECT(6)";
        case 0x16: return "RESERVE";
        case 0x17: return "RELEASE";
        case 0x1a: return "MODE SENSE(6)";
        case 0x1b: return "START/STOP UNIT";
        case 0x1c: return "RECEIVE DIAGNOSTIC";
        case 0x1d: return "SEND DIAGNOSTIC";
        case 0x1e: return "PREVENT/ALLOW REMOVAL";
        case 0x25: return "READ CAPACITY";
        case 0x28: return "READ(10)";
        case 0x2a: return "WRITE(10)";
        case 0x2b: return "SEEK(10)";
        case 0x2f: return "VERIFY(10)";
        case 0x35: return "SYNCHRONIZE CACHE";
        case 0x3b: return "WRITE BUFFER";
        case 0x3c: return "READ BUFFER";
        case 0x43: return "READ TOC";
        case 0x5a: return "MODE SENSE(10)";
        case 0xa8: return "READ(12)";
        default:   return "(vendor / other)";
    }
}

typedef struct {
    const char *name;
    u8          dir;
    u16         len;
    u8          cdb[10];
} preset_t;

static const preset_t presets[] = {
    { "TEST UNIT READY",     2, 0,   { 0x00 } },
    { "REQUEST SENSE",       0, 18,  { 0x03, 0, 0, 0, 18 } },
    { "INQUIRY",             0, 36,  { 0x12, 0, 0, 0, 36 } },
    { "READ CAPACITY",       0, 8,   { 0x25 } },
    { "MODE SENSE(6) all",   0, 252, { 0x1a, 0, 0x3f, 0, 252 } },
    { "READ(6) block 0",     0, 512, { 0x08, 0, 0, 0, 1 } },
    { "READ(10) block 0",    0, 512, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 } },
    { "WRITE(6) block 0",    1, 512, { 0x0a, 0, 0, 0, 1 } },
    { "VERIFY(10) block 0",  2, 0,   { 0x2f, 0, 0, 0, 0, 0, 0, 0, 1 } },
    { "SEEK(6) block 0",     2, 0,   { 0x0b } },
    { "REZERO UNIT",         2, 0,   { 0x01 } },
    { "START UNIT",          2, 0,   { 0x1b, 0, 0, 0, 1 } },
    { "STOP UNIT",           2, 0,   { 0x1b, 0, 0, 0, 0 } },
    { "SEND DIAGNOSTIC",     2, 0,   { 0x1d, 0x04 } },
    { "READ BUFFER",         0, 256, { 0x3c, 0x02, 0, 0, 0, 0, 0, 1, 0 } },
};
#define NPRESETS (sizeof(presets) / sizeof(presets[0]))

static const char *sense_keys[16] = {
    "NO SENSE", "RECOVERED ERROR", "NOT READY", "MEDIUM ERROR", "HARDWARE ERROR",
    "ILLEGAL REQUEST", "UNIT ATTENTION", "DATA PROTECT", "BLANK CHECK", "VENDOR",
    "COPY ABORTED", "ABORTED COMMAND", "EQUAL", "VOLUME OVERFLOW", "MISCOMPARE", "RESERVED"
};

/* ------------------------------------------------------------------ drawing */

static void
draw_fields(void)
{
    int  i, n = cdb_len(f_cdb[0]);
    u8   a;
    static const char *dirs[3] = { "IN  ", "OUT ", "NONE" };

    scr_put(2, 2, A_HI, "Target ID");
    scr_printf(12, 2, (focus == 0) ? A_FIELD : A_BRIGHT, "%u", f_id);
    scr_put(16, 2, A_HI, "LUN");
    scr_printf(20, 2, (focus == 1) ? A_FIELD : A_BRIGHT, "%u", f_lun);
    scr_put(24, 2, A_HI, "Data");
    scr_put(29, 2, (focus == 2) ? A_FIELD : A_BRIGHT, dirs[f_dir]);
    scr_put(36, 2, A_HI, "Length");
    scr_printf(43, 2, (focus == 3) ? A_FIELD : A_BRIGHT, "%04X", f_len);
    scr_printf(48, 2, A_DIM, "(%5u bytes, max %u)", f_len, BUFSZ);

    scr_put(2, 4, A_HI, "CDB");
    for (i = 0; i < 12; i++) {
        a = (focus == 4 + i) ? A_FIELD : ((i < n) ? A_BRIGHT : A_DIM);
        scr_printf(8 + i * 3, 4, a, "%02X", f_cdb[i]);
    }
    scr_fill(46, 4, 34, A_NORM, ' ');
    scr_printf(46, 4, A_OK, "%s", op_name(f_cdb[0]));
    scr_printf(2, 5, A_DIM, "%2d-byte command (group %u)", n, f_cdb[0] >> 5);
}

static void
draw_result(void)
{
    scr_fill(0, 7, 80, A_NORM, ' ');
    scr_fill(0, 8, 80, A_NORM, ' ');
    if (!have_result) {
        scr_put(2, 7, A_DIM, "No command issued yet.  F5 or Enter executes.");
        return;
    }
    scr_printf(2, 7, (r_status == 0) ? A_OK : A_ERR, "Adapter %02X %s", r_status,
               asc_status_text(r_status));
    if (r_status == 0)
        scr_printf(32, 7, (r_scsi & 0x3e) ? A_ERR : A_OK, "SCSI status %02X %s", r_scsi,
                   scsi_status_text(r_scsi));
    if (r_sense_valid) {
        u8 key = sense[2] & 0x0f;

        if ((sense[0] & 0x70) == 0x70)
            scr_printf(2, 8, A_HI, "Sense: key %X %s, ASC %02X, ASCQ %02X%s", key, sense_keys[key],
                       sense[12], sense[13], (sense[0] & 0x80) ? "" : "");
        else
            scr_printf(2, 8, A_HI, "Sense: code %02X (non-extended)", sense[0]);
    } else if (r_status == 0)
        scr_printf(2, 8, A_DIM, "Data transferred: %d bytes", r_moved);
}

static void
draw_dump(void)
{
    int line, i;

    scr_printf(2, DUMP_Y - 1, A_HI, "Data buffer%s", (focus == 16) ? "  (editing: hex digits, arrows, Tab leaves)" :
                                                        "                                            ");
    for (line = 0; line < DUMP_N; line++) {
        int off = buftop + line * 16;

        scr_fill(0, DUMP_Y + line, 80, A_NORM, ' ');
        scr_printf(2, DUMP_Y + line, A_DIM, "%04X", off);
        for (i = 0; i < 16; i++) {
            u8 c = buf[off + i];
            u8 a = ((off + i) < f_len) ? A_BRIGHT : A_DIM;

            if ((focus == 16) && (off + i == bufpos))
                a = A_FIELD;
            scr_printf(8 + i * 3 + (i >= 8), DUMP_Y + line, a, "%02X", c);
            scr_putc(59 + i, DUMP_Y + line, ((off + i) < f_len) ? A_NORM : A_DIM,
                     (c >= 0x20 && c < 0x7f) ? c : '.');
        }
    }
}

static int
la_bit(int sig, int k)
{
    u8 c = la_cscr[k], b = la_bsr[k];

    switch (sig) {
        case 0: return c & 0x80;
        case 1: return c & 0x40;
        case 2: return c & 0x02;
        case 3: return c & 0x20;
        case 4: return b & 0x01;
        case 5: return b & 0x02;
        case 6: return c & 0x10;
        case 7: return c & 0x08;
        default: return c & 0x04;
    }
}

static const char *
phase_name(u8 c)
{
    static const char *n[8] = { "DATA OUT", "DATA IN", "COMMAND", "STATUS", "(6)", "(7)", "MESSAGE OUT", "MESSAGE IN" };

    if (!(c & 0x40))
        return (c & 0x02) ? "SELECTION" : "BUS FREE";
    return n[(c >> 2) & 7];
}

static void
draw_la(void)
{
    int sig, k;
    u8  c = la_cscr[LA_W - 1];

    scr_fill(0, LA_Y - 1, 80, A_NORM, ' ');
    scr_printf(2, LA_Y - 1, A_HI, "Bus monitor %s", la_frozen ? "[CAPTURE]" : (la_run ? "[RUN]    " : "[STOP]   "));
    scr_printf(26, LA_Y - 1, A_NORM, "Phase %-11s  Data %02X  BSR %02X  CSCR %02X", phase_name(c),
               la_data[LA_W - 1], la_bsr[LA_W - 1], c);
    for (sig = 0; sig < 9; sig++) {
        int y = LA_Y + sig;

        scr_printf(2, y, A_HI, "%-4s", la_name[sig]);
        scr_put(7, y, la_bit(sig, LA_W - 1) ? A_OK : A_DIM, la_bit(sig, LA_W - 1) ? "1" : "0");
        for (k = 0; k < LA_W; k++)
            scr_putc(LA_X + k, y, la_bit(sig, k) ? A_OK : A_DIM, la_bit(sig, k) ? '\xdf' : '_');
    }
}

static void
draw_msg(void)
{
    scr_fill(0, 24, 80, A_TITLE, ' ');
    if (*msg)
        scr_put(1, 24, (msg_attr == A_ERR) ? 0x4f : A_TITLE, msg);
    else
        scr_put(1, 24, A_TITLE, "F1 Help F3 Preset F4 Buffer F5 Run F6 Reset F7 Monitor F8 Capture F9 Clear Esc");
}

static void
draw_all(void)
{
    scr_fill(0, 0, 80, A_TITLE, ' ');
    scr_printf(1, 0, A_TITLE, "SCSITEST  -  ASC-88 at %04X  -  single SCSI command tester  (c) Xeon3D 2026", asc_seg);
    draw_fields();
    draw_result();
    draw_dump();
    draw_la();
    draw_msg();
}

/* ------------------------------------------------------------------ analyser */

static int la_changed = LA_W;   /* samples since the bus last changed */

static void
la_sample(void)
{
    u8 c = asc_reg(4), b = asc_reg(5), d = asc_reg(0);

    if ((c != la_cscr[LA_W - 1]) || (b != la_bsr[LA_W - 1]) || (d != la_data[LA_W - 1]))
        la_changed = 0;
    else if (la_changed < LA_W)
        la_changed++;
    memmove(la_cscr, la_cscr + 1, LA_W - 1);
    memmove(la_bsr, la_bsr + 1, LA_W - 1);
    memmove(la_data, la_data + 1, LA_W - 1);
    la_cscr[LA_W - 1] = c;
    la_bsr[LA_W - 1]  = b;
    la_data[LA_W - 1] = d;
}

/* Capture: the next command (F5) runs with IRQ 0 sped up to about 10 kHz and
   a handler that samples the bus; the old handler still gets its 18.2 Hz
   (the BIOS's timeouts and the clock run from it). The picture starts just
   before SEL or BSY first rose. */
#define CAP_N   600
#define CAP_DIV 119         /* 1193182 / 119 = 10 kHz */

static u8                    cap_c[CAP_N], cap_b[CAP_N], cap_d[CAP_N];
static volatile int          cap_n;
static volatile u16          cap_acc;
static volatile u8 far      *cap_win;
static int                   cap_armed = 0;
static void (__interrupt __far *old08)(void);

/* In assembly: a .COM has no segment fixups, so DS comes from CS (tiny model). */
static void __declspec(naked) __far
cap_isr(void)
{
    _asm {
        push ax
        push bx
        push si
        push ds
        push es
        mov  ax, cs
        mov  ds, ax
        mov  bx, word ptr cap_n
        cmp  bx, CAP_N
        jae  done
        les  si, dword ptr cap_win
        mov  al, es:[si+4]
        mov  byte ptr cap_c[bx], al
        mov  al, es:[si+5]
        mov  byte ptr cap_b[bx], al
        mov  al, es:[si]
        mov  byte ptr cap_d[bx], al
        inc  word ptr cap_n
    done:
        add  word ptr cap_acc, CAP_DIV
        jc   chain
        mov  al, 20h
        out  20h, al
        pop  es
        pop  ds
        pop  si
        pop  bx
        pop  ax
        iret
    chain:
        pop  es
        pop  ds
        pop  si
        pop  bx
        pop  ax
        jmp  dword ptr cs:old08
    }
}

static void
cap_start(void)
{
    cap_win = (volatile u8 far *) MK_FP(asc_seg, 0x3ff0);
    cap_n   = 0;
    cap_acc = 0;
    _disable();
    old08 = _dos_getvect(8);
    {
        struct SREGS sr;

        segread(&sr);
        _dos_setvect(8, (void (__interrupt __far *)()) MK_FP(sr.cs, FP_OFF(cap_isr)));
    }
    outp(0x43, 0x36);
    outp(0x40, CAP_DIV & 0xff);
    outp(0x40, CAP_DIV >> 8);
    _enable();
}

static void
cap_stop(void)
{
    int i, start = 0, n;

    _disable();
    outp(0x43, 0x36);
    outp(0x40, 0);
    outp(0x40, 0);
    _dos_setvect(8, old08);
    _enable();

    n = cap_n;
    for (i = 0; i < n; i++)
        if (cap_c[i] & 0x42) {
            start = (i > 4) ? i - 4 : 0;
            break;
        }
    for (i = 0; i < LA_W; i++) {
        int k = start + i;

        if (k >= n)
            k = n ? n - 1 : 0;
        la_cscr[i] = cap_c[k];
        la_bsr[i]  = cap_b[k];
        la_data[i] = cap_d[k];
    }
    la_frozen = 1;
    la_run    = 0;
    cap_armed = 0;
    sprintf(cap_msg, "Captured %d samples at 10 kHz (shown from sample %d).  F7: live monitor.", n, start);
    msg      = cap_msg;
    msg_attr = A_OK;
}

static void
la_capture(void)
{
    cap_armed = !cap_armed;
    msg       = cap_armed ? "Capture armed: the next command (F5) is recorded.  F8 again disarms."
                          : "Capture disarmed.";
    msg_attr  = A_HI;
}

/* ------------------------------------------------------------------ command */

static void
run_command(void)
{
    int n = cdb_len(f_cdb[0]);

    if (f_len > BUFSZ) {
        msg = "Length is larger than the buffer.";
        msg_attr = A_ERR;
        return;
    }
    memset(&s, 0, sizeof(s));
    s.target  = f_id;
    s.lun     = f_lun;
    s.dir     = (f_dir == 1) ? DIR_OUT : DIR_IN;
    s.len     = (f_dir == 2) ? 0 : f_len;
    s.buf_off = FP_OFF((u8 far *) buf);
    s.buf_seg = FP_SEG((u8 far *) buf);
    s.cdb_len = n;
    memcpy(s.cdb, f_cdb, n);
    if (f_dir == 0)
        memset(buf, 0, f_len);

    if (cap_armed)
        cap_start();
    r_status      = asc_exec(&s);  /* 0: completed */
    if (cap_armed)
        cap_stop();
    r_scsi        = s.scsi_status;
    r_moved       = (f_dir == 2) ? 0 : (int) (s.len - *(u16 *) &s.work[0]);
    if (r_moved < 0 || r_moved > (int) s.len)
        r_moved = s.len;
    r_sense_valid = 0;
    have_result   = 1;

    if ((r_status == 0) && ((r_scsi & 0x3e) == 0x02)) {
        memset(&s, 0, sizeof(s));
        memset(sense, 0, sizeof(sense));
        s.target  = f_id;
        s.lun     = f_lun;
        s.dir     = DIR_IN;
        s.len     = 18;
        s.buf_off = FP_OFF((u8 far *) sense);
        s.buf_seg = FP_SEG((u8 far *) sense);
        s.cdb_len = 6;
        s.cdb[0]  = 0x03;
        s.cdb[4]  = 18;
        if (asc_exec(&s) == 0)
            r_sense_valid = 1;
    }
}

static void
preset_menu(void)
{
    int sel = 0, i, k;

    for (;;) {
        scr_box(20, 3, 40, NPRESETS + 2, A_TITLE, "Preset commands");
        for (i = 0; i < (int) NPRESETS; i++) {
            scr_fill(21, 4 + i, 38, (i == sel) ? A_FIELD : A_TITLE, ' ');
            scr_put(22, 4 + i, (i == sel) ? A_FIELD : A_TITLE, presets[i].name);
        }
        k = scr_key();
        if (k == K_UP && sel > 0)
            sel--;
        else if (k == K_DOWN && sel < (int) NPRESETS - 1)
            sel++;
        else if (k == K_ESC)
            break;
        else if (k == K_ENTER) {
            memset(f_cdb, 0, sizeof(f_cdb));
            memcpy(f_cdb, presets[sel].cdb, 10);
            f_dir = presets[sel].dir;
            f_len = presets[sel].len;
            if (f_cdb[0] < 0x20 && f_cdb[0] != 0x03 && f_cdb[0] != 0x12)
                f_cdb[1] = (f_cdb[1] & 0x1f) | (f_lun << 5);
            break;
        }
    }
    scr_clear(A_NORM);
}

/* ------------------------------------------------------------------ help */

static void
help(void)
{
    FILE *f = fopen(helppath, "r");
    static char lines[200][80];
    int  n = 0, top = 0, k, i;

    if (!f) {
        msg = "SCSI.HLP not found beside SCSITEST.COM.";
        msg_attr = A_ERR;
        return;
    }
    while (n < 200 && fgets(lines[n], 80, f)) {
        char *p = strchr(lines[n], '\n');
        if (p)
            *p = 0;
        n++;
    }
    fclose(f);
    for (;;) {
        scr_clear(A_NORM);
        scr_fill(0, 0, 80, A_TITLE, ' ');
        scr_put(1, 0, A_TITLE, "SCSITEST help (SCSI.HLP)  (c) Xeon3D 2026");
        for (i = 0; i < 23 && top + i < n; i++)
            scr_put(0, 1 + i, (lines[top + i][0] == '@') ? A_HI : A_NORM,
                    (lines[top + i][0] == '@') ? lines[top + i] + 1 : lines[top + i]);
        scr_fill(0, 24, 80, A_TITLE, ' ');
        scr_printf(1, 24, A_TITLE, "Lines %d-%d of %d   Up/Down PgUp/PgDn Home End   Esc returns", top + 1,
                   (top + 23 < n) ? top + 23 : n, n);
        k = scr_key();
        if (k == K_ESC || k == K_F1)
            break;
        if (k == K_DOWN && top + 23 < n)
            top++;
        if (k == K_UP && top > 0)
            top--;
        if (k == K_PGDN)
            top = (top + 23 < n - 23) ? top + 23 : ((n > 23) ? n - 23 : 0);
        if (k == K_PGUP)
            top = (top > 23) ? top - 23 : 0;
        if (k == K_HOME)
            top = 0;
        if (k == K_END)
            top = (n > 23) ? n - 23 : 0;
    }
    scr_clear(A_NORM);
}

/* ------------------------------------------------------------------ editing */

static int
hexval(int k)
{
    if (k >= '0' && k <= '9')
        return k - '0';
    k = toupper(k);
    if (k >= 'A' && k <= 'F')
        return k - 'A' + 10;
    return -1;
}

static void
edit_key(int k)
{
    int v = hexval(k);

    if (focus == 16) {
        if (v >= 0) {
            buf[bufpos] = digit ? ((buf[bufpos] & 0xf0) | v) : ((v << 4) | (buf[bufpos] & 0x0f));
            if (digit && bufpos < BUFSZ - 1)
                bufpos++;
            digit ^= 1;
        }
        return;
    }
    if (focus == 2) {
        if (k == ' ')
            f_dir = (f_dir + 1) % 3;
        return;
    }
    if (v < 0)
        return;
    if (focus == 0 && v < 8)
        f_id = v;
    else if (focus == 1 && v < 8) {
        f_lun = v;
        if (f_cdb[0] < 0x20 || (f_cdb[0] >> 5) == 1 || (f_cdb[0] >> 5) == 2)
            f_cdb[1] = (f_cdb[1] & 0x1f) | (f_lun << 5);
    } else if (focus == 3) {
        f_len = (f_len << 4) | v;
        if (f_len > 0x7fff)
            f_len &= 0x0fff;
    } else if (focus >= 4) {
        u8 *p = &f_cdb[focus - 4];

        *p = digit ? ((*p & 0xf0) | v) : ((v << 4) | (*p & 0x0f));
        if (digit && focus < 15)
            focus++;
        digit ^= 1;
        return;
    }
    digit = 0;
}

static void
move_focus(int d)
{
    int n = cdb_len(f_cdb[0]);

    digit = 0;
    focus += d;
    if (focus > 3 + n)
        focus = 0;
    if (focus < 0)
        focus = 3 + n;
}

static void
buf_move(int d)
{
    bufpos += d;
    if (bufpos < 0)
        bufpos = 0;
    if (bufpos >= BUFSZ)
        bufpos = BUFSZ - 1;
    digit = 0;
    if (bufpos < buftop)
        buftop = bufpos & ~15;
    if (bufpos >= buftop + DUMP_N * 16)
        buftop = (bufpos & ~15) - (DUMP_N - 1) * 16;
}

int
main(int argc, char **argv)
{
    int   k;
    char *p;

    (void) argc;
    if (!asc_find()) {
        printf("SCSITEST: no ASC-88 host adapter found (C000h-EC00h).\n");
        return 1;
    }
    if (!asc_bios_ok()) {
        printf("SCSITEST: the ASC-88 BIOS at %04X is not installed (INT 40h).\n", asc_seg);
        return 1;
    }
    strncpy(helppath, argv[0], sizeof(helppath) - 12);
    p = strrchr(helppath, '\\');
    strcpy(p ? p + 1 : helppath, "SCSI.HLP");

    for (k = 0; k < LA_W; k++)
        la_sample();
    scr_init();
    scr_clear(A_NORM);

    for (;;) {
        draw_all();
        while (!scr_keyready()) {
            if (la_run) {
                la_sample();
                if (la_changed < LA_W)
                    draw_la();  /* a flat trace shifted is the same picture */
            }
        }
        k = scr_key();
        if (!cap_armed)
            msg = "";
        msg_attr = A_NORM;
        switch (k) {
            case K_ESC:
            case K_F10:
                scr_done();
                return 0;
            case K_F1:
                help();
                break;
            case K_F3:
                preset_menu();
                break;
            case K_F4:
                focus = (focus == 16) ? 4 : 16;
                digit = 0;
                break;
            case K_F5:
            case K_ENTER:
                if (focus == 16 && k == K_ENTER)
                    break;
                run_command();
                break;
            case K_F6:
                asc_bus_reset();
                msg = "SCSI bus reset.";
                break;
            case K_F7:
                la_run    = !la_run;
                la_frozen = 0;
                break;
            case K_F8:
                la_capture();
                break;
            case K_F9:
                memset(buf, 0, sizeof(buf));
                msg = "Buffer cleared.";
                break;
            case K_TAB:
            case K_RIGHT:
                if (focus == 16)
                    buf_move(k == K_TAB ? 0 : 1), focus = (k == K_TAB) ? 4 : 16;
                else
                    move_focus(1);
                break;
            case K_LEFT:
                if (focus == 16)
                    buf_move(-1);
                else
                    move_focus(-1);
                break;
            case K_UP:
                if (focus == 16)
                    buf_move(-16);
                break;
            case K_DOWN:
                if (focus == 16)
                    buf_move(16);
                break;
            case K_PGUP:
                if (focus == 16)
                    buf_move(-DUMP_N * 16);
                else if (buftop >= DUMP_N * 16)
                    buftop -= DUMP_N * 16;
                break;
            case K_PGDN:
                if (focus == 16)
                    buf_move(DUMP_N * 16);
                else if (buftop + DUMP_N * 16 < BUFSZ)
                    buftop += DUMP_N * 16;
                break;
            default:
                edit_key(k);
                break;
        }
    }
}
