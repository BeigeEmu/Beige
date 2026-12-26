/*
 * T9400: reads how a real Trident TGUI9400CXi behaves, for the points its data book leaves open.
 *
 * A DOS program for somebody who has the card (see README.TXT). It writes T9400.TXT.
 *
 *  - On any other card it stops before it touches a register: the video BIOS must name Trident.
 *    Then the chip version (SR0B) must be 93h.
 *  - It sets only BIOS modes of at most 640x480, and measures each one before it draws.
 *  - Every register it changes is read first and put back.
 *  - It never writes the clock, wait state, memory type or linear address registers.
 *
 * Built with Open Watcom, 16 bit, small model: build.sh.
 */
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned long  u32;

#define VERSION "1.0"
#define VRAM    ((u8 __far *) MK_FP(0xa000, 0))
/* Offsets in a bank, below 8000h: Open Watcom takes a larger constant index as negative. */
#define MARK    0x4000
#define TEST    0x5000

static FILE *out;
static u8    info[256];
static u8    row[5120];
static u16   banks; /* 64 KB banks of video memory */
static int   crtc = 0x3d4;

/* A line for the report only. */
static void
rep(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);
}

static u8
rd(int port, int idx)
{
    outp(port, idx);
    return (u8) inp(port + 1);
}

static void
wr(int port, int idx, int val)
{
    outp(port, idx);
    outp(port + 1, val);
}

static int
key(void)
{
    int c;

    while (kbhit())
        getch();
    c = getch();
    if (!c)
        c = 0x100 + getch();
    return c;
}

/* A disk error (write protected, no disk) fails the call instead of DOS's "Abort, Retry, Fail?". */
static int __far
disk_error(unsigned deverr, unsigned errcode, unsigned __far *devhdr)
{
    (void) deverr;
    (void) errcode;
    (void) devhdr;
    return _HARDERR_FAIL;
}

/* ---- modes ---------------------------------------------------------------- */

static u16
set_mode(u16 mode)
{
    union REGS r;

    if (mode < 0x100)
        r.x.ax = mode;
    else {
        r.x.ax = 0x4f02;
        r.x.bx = mode;
    }
    int86(0x10, &r, &r);
    crtc = (inp(0x3cc) & 1) ? 0x3d4 : 0x3b4;
    return r.x.ax;
}

/* What the card's own BIOS says about a VESA mode, without setting it. */
static int
mode_info(u16 mode, u8 *buf)
{
    union REGS    r;
    struct SREGS  s;

    memset(buf, 0, 256);
    segread(&s);
    r.x.ax = 0x4f01;
    r.x.cx = mode;
    r.x.di = (u16) buf;
    s.es   = s.ds;
    int86x(0x10, &r, &r, &s);
    return r.x.ax == 0x004f;
}

/* ---- the card ------------------------------------------------------------- */

static int
find_text(u16 seg, const char *text)
{
    const u8 __far *p = (const u8 __far *) MK_FP(seg, 0);
    const u16       n = (u16) strlen(text);
    u16             i;
    u16             j;

    for (i = 0; i < 0x7fff - 64; i++) {
        for (j = 0; j < n; j++) {
            u8 c = p[i + j];

            if ((c >= 'a') && (c <= 'z'))
                c -= 32;
            if (c != (u8) text[j])
                break;
        }
        if (j == n)
            return 1;
    }
    return 0;
}

/* Reading the chip version selects the "new" registers, writing it the "old" ones. */
static u8
new_regs(void)
{
    return rd(0x3c4, 0x0b);
}

static void
old_regs(void)
{
    wr(0x3c4, 0x0b, 0);
}

static u8
dac_command(void)
{
    u8  v;
    int i;

    inp(0x3c8);
    for (i = 0; i < 4; i++)
        inp(0x3c6);
    v = (u8) inp(0x3c6);
    inp(0x3c8);
    return v;
}

static void
dump_regs(void)
{
    int i;
    u8  id = new_regs();

    rep("  misc=%02X id=%02X\n  CR", inp(0x3cc), id);
    for (i = 0; i < 0x40; i++)
        rep("%s%02X", (i & 7) ? "" : " ", rd(crtc, i));
    rep("\n  SR new");
    for (i = 0; i < 0x10; i++)
        rep(" %02X", rd(0x3c4, i));
    new_regs();
    old_regs();
    rep("\n  SR old 0D=%02X", rd(0x3c4, 0x0d));
    rep(" 0E=%02X", rd(0x3c4, 0x0e));
    new_regs();
    rep("\n  GR");
    for (i = 0; i < 0x20; i++)
        rep("%s%02X", (i & 7) ? "" : " ", rd(0x3ce, i));
    rep("\n  DAC command=%02X", dac_command());
    rep(" 3D8=%02X", inp(crtc + 4));
    rep(" 3D9=%02X", inp(crtc + 5));
    rep(" 3DB=%02X\n", inp(crtc + 7));
}

/* ---- timing: the PIT's channel 2, with the speaker off -------------------- */

static u8 port61;

static void
pit_start(void)
{
    port61 = (u8) inp(0x61);
    outp(0x61, (port61 & ~2) | 1);
    outp(0x43, 0xb4); /* channel 2, both bytes, rate generator */
    outp(0x42, 0);
    outp(0x42, 0);
}

static u16
pit_read(void)
{
    u16 v;

    outp(0x43, 0x80);
    v = (u16) inp(0x42);
    v |= (u16) inp(0x42) << 8;
    return v;
}

static void
pit_stop(void)
{
    outp(0x61, port61);
}

/* Waits until the bits of the status port are (or are not) set; 0 after about a tenth of a second. */
static int
wait_status(int mask, int set)
{
    const int port = crtc + 6;
    u16       n;
    u16       start = pit_read();
    u16       turns = 0;
    u16       last  = start;

    for (;;) {
        for (n = 0; n < 64; n++)
            if (!(inp(port) & mask) == !set)
                return 1;
        start = pit_read();
        if (start > last)
            turns++; /* 55 ms each */
        last = start;
        if (turns > 3)
            return 0;
    }
}

/* One frame and 180 lines, in PIT ticks of 838 ns; interrupts are off for about 60 ms at a time. */
static int
measure(u16 *frame, u16 *lines180, u16 *active)
{
    u16 a;
    u16 b;
    u16 n;
    u16 i;
    int ok;

    *frame = *lines180 = *active = 0;
    pit_start();
    _disable();
    ok = wait_status(8, 0) && wait_status(8, 1);
    a  = pit_read();
    ok = ok && wait_status(8, 0) && wait_status(8, 1);
    b  = pit_read();
    _enable();
    *frame = a - b;
    if (ok) {
        _disable();
        ok = wait_status(8, 0) && wait_status(8, 1) && wait_status(1, 0) && wait_status(1, 1);
        a  = pit_read();
        for (i = 0; ok && (i < 180); i++)
            ok = wait_status(1, 0) && wait_status(1, 1);
        b = pit_read();
        _enable();
        *lines180 = a - b;
    }
    if (ok) {
        /* The lines that show something: the display enable's edges in one frame. */
        const int port = crtc + 6;
        u8        s;
        u8        old = 1;

        u32       polls = 0;

        n = 0;
        _disable();
        ok = wait_status(8, 0) && wait_status(8, 1) && wait_status(8, 0);
        while (ok && (polls++ < 200000UL)) {
            s = (u8) inp(port);
            if (s & 8)
                break;
            if ((s & 1) && !(old & 1))
                n++;
            old = s;
        }
        _enable();
        *active = n;
    }
    pit_stop();
    return ok;
}

static void
timing(void)
{
    u16 frame;
    u16 lines;
    u16 active;
    int ok = measure(&frame, &lines, &active);

    rep("  timing%s: frame=%u ticks, 180 lines=%u ticks, lines shown=%u (1 tick = 0.8381 us)\n", ok ? "" : " (NOT STEADY)", frame, lines, active);
    if (frame && lines)
        rep("  = %lu.%lu Hz, %lu.%02lu kHz\n", 11931820UL / frame / 10, 11931820UL / frame % 10, (1193182UL * 18 / lines) / 100, (1193182UL * 18 / lines) % 100);
}

/* ---- the report file ------------------------------------------------------ */

/* Closed and opened again after every step, so that a hang still leaves the results so far. */
static void
save(void)
{
    fclose(out);
    out = fopen("T9400.TXT", "a");
    if (!out) {
        set_mode(3);
        puts("The results file can't be written. Is the disk full?");
        exit(1);
    }
}

static void
text_mode(void)
{
    set_mode(3);
}

/* Puts a bank register back. The papers say bit 1 is turned round between writing and reading;
   whether this chip does so is seen from the result. */
static void
put_back(int port, int idx, u8 val)
{
    wr(port, idx, val ^ 2);
    if (rd(port, idx) != val)
        wr(port, idx, val);
}

/* ---- memory banks (640x480 in 256 colours) -------------------------------- */

static void
bios_bank(u16 bank)
{
    union REGS r;

    r.x.ax = 0x4f05;
    r.x.bx = 0; /* window A */
    r.x.dx = bank;
    int86(0x10, &r, &r);
    r.x.ax = 0x4f05;
    r.x.bx = 1; /* window B, where there is one */
    r.x.dx = bank;
    int86(0x10, &r, &r);
}

static void
mark(const char *what)
{
    rep("  %-46s reads %02X\n", what, VRAM[MARK]);
}

static void
bank_tests(void)
{
    char  line[64];
    u16   i;
    u8    gr0f;
    u8    gr0e;
    u8    gr06;
    u8    sr0e;
    u8    old0e;
    u8    d8;
    u8    d9;

    for (i = 0; i < banks; i++) {
        bios_bank(i);
        VRAM[MARK] = 0x80 + i; /* the mark: 80h + bank */
        VRAM[TEST] = 0;
    }
    rep("  marks written through the BIOS, read back:");
    for (i = 0; i < banks; i++) {
        bios_bank(i);
        rep(" %02X", VRAM[MARK]);
    }
    rep("\n");
    bios_bank(0);

    new_regs();
    gr0f = rd(0x3ce, 0x0f);
    gr0e = rd(0x3ce, 0x0e);
    gr06 = rd(0x3ce, 0x06);
    sr0e = rd(0x3c4, 0x0e);
    d8   = (u8) inp(crtc + 4);
    d9   = (u8) inp(crtc + 5);
    old_regs();
    old0e = rd(0x3c4, 0x0e);
    new_regs();

    wr(0x3ce, 0x0f, (gr0f & ~5) | 4);
    for (i = 0; i < 4; i++) {
        outp(crtc + 4, i);
        sprintf(line, "GR0F=4, 3D8=%u", i);
        mark(line);
    }
    wr(0x3ce, 0x0f, gr0f | 5);
    outp(crtc + 4, 1);
    outp(crtc + 5, 2);
    mark("GR0F=5, 3D8=1, 3D9=2");
    VRAM[TEST] = 0x55;

    wr(0x3ce, 0x0f, gr0f & ~5);
    for (i = 0; i < 16; i++) {
        wr(0x3c4, 0x0e, 0x80 | i);
        sprintf(line, "GR0F=0, SR0E=%02X (register reads %02X)", 0x80 | i, rd(0x3c4, 0x0e));
        mark(line);
    }
    wr(0x3ce, 0x0f, (gr0f & ~5) | 1);
    wr(0x3c4, 0x0e, 0x80 | 0); /* bank 2 with the bit that is turned round */
    wr(0x3ce, 0x0e, 3);        /* bank 1 */
    mark("GR0F=1, SR0E=80, GR0E=03");
    VRAM[TEST] = 0x66;

    /* Which bank counts when the two sets of registers disagree. */
    wr(0x3ce, 0x0f, gr0f & ~5);
    outp(crtc + 4, 1);
    wr(0x3c4, 0x0e, 0x81);
    mark("GR0F=0, 3D8=1, then SR0E=81");
    outp(crtc + 4, 1);
    mark("  then 3D8=1 again");
    wr(0x3ce, 0x0f, (gr0f & ~5) | 4);
    mark("  then GR0F=4");
    wr(0x3c4, 0x0e, 0x81);
    mark("  then SR0E=81");
    outp(crtc + 4, 1);
    mark("  then 3D8=1");
    wr(0x3ce, 0x0f, gr0f & ~5);
    mark("  then GR0F=0");

    /* The old registers: 128 KB at A0000h. Interrupts off, the screen's memory map changes. */
    for (i = 0; i < 4; i++) {
        u8 a;
        u8 b;

        _disable();
        wr(0x3ce, 0x06, gr06 & ~0x0c);
        old_regs();
        wr(0x3c4, 0x0e, (old0e & ~6) | (i << 1));
        a = VRAM[MARK];
        b = *(u8 __far *) MK_FP(0xb000, MARK);
        new_regs();
        wr(0x3ce, 0x06, gr06);
        _enable();
        rep("  old SR0E bank %u, 128 KB window                 reads %02X %02X\n", i, a, b);
    }
    old_regs();
    wr(0x3c4, 0x0e, old0e);
    new_regs();
    put_back(0x3c4, 0x0e, sr0e);
    put_back(0x3ce, 0x0e, gr0e);
    wr(0x3ce, 0x0f, gr0f);
    outp(crtc + 5, d9);
    outp(crtc + 4, d8);

    rep("  where the two test writes went:");
    for (i = 0; i < banks; i++) {
        bios_bank(i);
        if (VRAM[TEST])
            rep(" %02X in bank %u", VRAM[TEST], i);
    }
    rep("\n");
    bios_bank(0);
}

/* ---- pictures ------------------------------------------------------------- */

/* Fills the memory with a picture of 'pitch' bytes a line: eight upright bars across the first 640
   pixels, and one white line in every 96. */
static void
fill_bars(u16 pitch)
{
    static const u8 colour[8] = { 1, 2, 3, 4, 5, 6, 8, 10 };
    u32             addr = 0;
    const u32       end  = (u32) banks << 16;
    u16             line = 0;
    u16             bank = 0xffff;
    u16             i;

    for (i = 0; i < pitch; i++)
        row[i] = (i < 640) ? colour[i / 80] : 0;
    while (addr < end) {
        u16 left = pitch;
        u16 from = 0;
        int white = ((line % 96) >= 40) && ((line % 96) < 44);

        while (left && (addr < end)) {
            const u16 off = (u16) addr;
            u16       n   = left;

            if ((u16) (addr >> 16) != bank) {
                bank = (u16) (addr >> 16);
                bios_bank(bank);
            }
            if (off && (n > (u16) (0 - off)))
                n = (u16) (0 - off);
            if (white)
                _fmemset(VRAM + off, 15, n);
            else
                _fmemcpy(VRAM + off, row + from, n);
            addr += n;
            from += n;
            left -= n;
        }
        line++;
    }
    bios_bank(0);
}

typedef struct {
    const char *name;
    u16         pitch;
    u8          offset;
    u8          hi;    /* CR29 bit 4 */
    u8          ilace; /* CR1E bit 2 */
} picture_t;

static int
answer(const char *keys)
{
    for (;;) {
        const int c = key();

        if (c == 27)
            return '-';
        if ((c < 0x100) && strchr(keys, c))
            return c;
    }
}

static int
picture(int n, int total, const picture_t *p)
{
    u8  cr13;
    u8  cr1e;
    u8  cr29;
    u8  sr0e;
    int c;
    int lines = 0;
    int digits = 0;

    text_mode();
    printf("PICTURE %d of %d\n\n"
           "You will see coloured bars and some white lines across them.\n"
           "Look at the BARS and press one key while you see the picture:\n\n"
           "   1   the bars are upright and clean (white lines or not)\n"
           "   2   the bars lean, or are broken into pieces\n"
           "   3   two pictures seem to lie on top of each other, or it flickers badly\n"
           "   Esc there is no picture\n\n"
           "Please also COUNT the white lines that go across the picture.\n\n"
           "Press Enter to see it. It takes some seconds to draw.\n", n, total);
    while ((c = key()) != 13)
        if (c == 27)
            return 0;
    set_mode(0x101);
    fill_bars(p->pitch);
    new_regs();
    cr13 = rd(crtc, 0x13);
    cr1e = rd(crtc, 0x1e);
    cr29 = rd(crtc, 0x29);
    sr0e = rd(0x3c4, 0x0e);
    wr(0x3c4, 0x0e, (sr0e ^ 2) | 0x80); /* CR29 can be written only with bit 7 set */
    wr(crtc, 0x13, p->offset);
    wr(crtc, 0x29, (cr29 & ~0x10) | (p->hi ? 0x10 : 0));
    wr(crtc, 0x1e, (cr1e & ~0x04) | (p->ilace ? 0x04 : 0));
    rep("  %s: CR13=%02X CR29=%02X CR1E=%02X, drawn with %u bytes a line\n", p->name, rd(crtc, 0x13), rd(crtc, 0x29), rd(crtc, 0x1e), p->pitch);
    timing();
    c = answer("123");
    wr(crtc, 0x1e, cr1e);
    wr(crtc, 0x29, cr29);
    wr(crtc, 0x13, cr13);
    put_back(0x3c4, 0x0e, sr0e);
    text_mode();
    rep("    seen: %c", c);
    if ((c == '1') || (c == '2')) {
        int k;

        printf("How many white lines went across the picture? Type the number, then Enter\n"
               "(just Enter if you did not count them): ");
        fflush(stdout);
        while ((k = key()) != 13)
            if ((k >= '0') && (k <= '9') && (digits < 3)) {
                lines = lines * 10 + k - '0';
                digits++;
                putch(k);
            }
        if (digits)
            rep(", white lines: %d", lines);
    }
    rep("\n");
    save();
    return 1;
}

/* ---- the DAC's formats (640x480, 16 bits a pixel) ------------------------- */

static void
dac_write(u8 v)
{
    int i;

    inp(0x3c8);
    for (i = 0; i < 4; i++)
        inp(0x3c6);
    outp(0x3c6, v);
    inp(0x3c8);
}

static int
colour(int n, int total, u8 cmd)
{
    u8  old;
    int c;
    u16 i;
    u16 b;

    text_mode();
    printf("PICTURE %d of %d\n\n"
           "The whole screen will have ONE colour. Press one key while you see it:\n\n"
           "   1   red\n"
           "   2   olive (a dark, dirty yellow)\n"
           "   3   cyan (a light blue-green)\n"
           "   4   light blue or violet\n"
           "   5   black\n"
           "   6   anything else, or stripes\n"
           "   Esc there is no picture\n\n"
           "Press Enter to see it.\n", n, total);
    while ((c = key()) != 13)
        if (c == 27)
            return 0;
    if (set_mode(0x111) != 0x004f) {
        text_mode();
        rep("  DAC command %02X: the BIOS has no mode 111h\n", cmd);
        return 1;
    }
    for (b = 0; b < banks; b++) {
        u16 __far *p = (u16 __far *) VRAM;

        bios_bank(b);
        for (i = 0; i < 0x8000; i++)
            p[i] = 0x7c00;
    }
    bios_bank(0);
    /* The palette upside down: it shows whether the pixels go through it. */
    outp(0x3c8, 0);
    for (i = 0; i < 256; i++) {
        outp(0x3c9, 63 - (i >> 2));
        outp(0x3c9, 63 - (i >> 2));
        outp(0x3c9, 63 - (i >> 2));
    }
    old = dac_command();
    dac_write(cmd);
    rep("  DAC command %02X (the BIOS set %02X, it reads back %02X):", cmd, old, dac_command());
    c = answer("123456");
    dac_write(old);
    text_mode();
    rep(" seen: %c\n", c);
    save();
    return 1;
}

/* ---- main ----------------------------------------------------------------- */

static int
refuse(const char *why)
{
    printf("%s\n\nNothing was changed. This program is only for graphics cards with the\n"
           "Trident TGUI9400CXi chip. Thank you for trying it.\n", why);
    return 1;
}

int
main(void)
{
    /* BIOS modes of at most 640x480: every VGA monitor can show them. */
    static const u16 modes[] = { 0x03, 0x13, 0x100, 0x101, 0x10d, 0x10e, 0x10f, 0x110, 0x111, 0x112 };
    /* Modes that are only asked about, never set. */
    static const u16 asked[] = { 0x100, 0x101, 0x102, 0x103, 0x104, 0x105, 0x106, 0x107, 0x10d, 0x10e, 0x10f,
                                 0x110, 0x111, 0x112, 0x113, 0x114, 0x115, 0x116, 0x117 };
    static const picture_t pics[] = {
        { "normal picture",                       640,  0x28, 0, 0 },
        { "offset 0",                             4096, 0x00, 0, 0 },
        { "offset 28h + CR29 bit 4",              4736, 0x28, 1, 0 },
        { "interlaced, offset 28h",               640,  0x28, 0, 1 },
        { "interlaced, offset 50h",               640,  0x50, 0, 1 },
    };
    static const u8 cmds[] = { 0x20, 0x60, 0x80, 0xa0, 0xe0 };
    const int       npics  = sizeof(pics) / sizeof(pics[0]);
    const int       total  = npics + sizeof(cmds);
    const u8 __far *rom    = (const u8 __far *) MK_FP(0xc000, 0);
    union REGS      r;
    u16             i;
    u16             sum = 0;
    u32             len;
    u8              id;
    int             c;

    printf("T9400 version " VERSION ": a test for the Trident TGUI9400CXi\n\n");

    r.x.ax = 0x1600;
    int86(0x2f, &r, &r);
    if ((r.h.al != 0x00) && (r.h.al != 0x80))
        return refuse("Windows is running. Please start the computer in plain DOS and try again.");
    r.x.ax = 0x1a00;
    int86(0x10, &r, &r);
    if ((r.h.al != 0x1a) || (r.h.bl != 0x08))
        return refuse("The active screen is not a colour VGA screen.");
    if ((rom[0] != 0x55) || (rom[1] != 0xaa) || !find_text(0xc000, "TRIDENT"))
        return refuse("This is not a Trident card.");
    id = new_regs();
    if (id != 0x93) {
        printf("(The card says it is a Trident chip number %02Xh, not 93h.)\n", id);
        return refuse("This Trident card has a different chip.");
    }

    printf("Your card is the right one.\n\n"
           "The test takes about five minutes. The screen will change and go black for a\n"
           "moment many times; that is normal. Nothing is written to the card for good:\n"
           "switching the computer off and on puts everything back.\n\n"
           "First it measures by itself. Then it shows ten pictures and asks you what you\n"
           "see. The results go into the file T9400.TXT, next to this program.\n\n"
           "Press Enter to start, or Esc to stop here.\n");
    while ((c = key()) != 13)
        if (c == 27)
            return 0;

    _harderr(disk_error);
    out = fopen("T9400.TXT", "w");
    if (!out) {
        puts("\nThe file T9400.TXT can't be written here. Please copy the program to a disk\n"
             "that is not write-protected and has some free space, and start it from there.");
        return 1;
    }
    rep("T9400 " VERSION ", chip %02X\n", id);
    len = (u32) rom[2] * 512;
    for (i = 0; i < (u16) len; i++)
        sum += rom[i];
    rep("BIOS: %lu bytes, sum of its bytes %04X, text: ", len, sum);
    for (i = 0; i < 0x200; i++)
        rep("%c", ((rom[i] >= 32) && (rom[i] < 127)) ? rom[i] : '.');
    rep("\n");
    new_regs();
    c = rd(crtc, 0x1f) & 7;
    banks = (c == 7) ? 32 : (u16) (((c & 3) + 1) * 4);
    rep("CR1F=%02X: %u banks of 64 KB\n\nWhat the BIOS says (mode: attributes, bytes a line, size, bits, memory model)\n", rd(crtc, 0x1f), banks);
    for (i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
        if (mode_info(asked[i], info))
            rep("  %03Xh: %04X %5u %ux%u %u %u\n", asked[i], *(u16 *) info, *(u16 *) (info + 16), *(u16 *) (info + 18), *(u16 *) (info + 20), info[25], info[27]);
        else
            rep("  %03Xh: not there\n", asked[i]);
    }
    save();

    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        u16 ret;

        if (modes[i] >= 0x100) {
            mode_info(modes[i], info);
            /* Only what is really 640x480 or less, whatever the number says. */
            if (!(info[0] & 1) || (*(u16 *) (info + 18) > 640) || (*(u16 *) (info + 20) > 480)) {
                rep("\nMode %03Xh: skipped\n", modes[i]);
                continue;
            }
        }
        ret = set_mode(modes[i]);
        rep("\nMode %03Xh (answer %04X)\n", modes[i], ret);
        timing();
        dump_regs();
        if (modes[i] == 0x101) {
            rep("  Banks\n");
            bank_tests();
            rep("  Afterwards (the same as above, or something was not put back)\n");
            dump_regs();
        }
        text_mode();
        save();
    }

    rep("\nPictures, 1 upright, 2 leaning or broken, 3 double, - none\n");
    for (c = 0; c < npics; c++)
        if (!picture(c + 1, total, &pics[c]))
            break;
    if (c == npics) {
        rep("\nColours of 7C00h, 1 red, 2 olive, 3 cyan, 4 light blue, 5 black, 6 other, - none\n");
        for (i = 0; i < sizeof(cmds); i++)
            if (!colour(npics + i + 1, total, cmds[i]))
                break;
    }
    if ((c < npics) || (i < sizeof(cmds)))
        rep("\nStopped by the user\n");
    else
        rep("\nEnd\n");
    fclose(out);
    text_mode();
    puts("Finished. Thank you!\n\nPlease send back the file T9400.TXT. It holds only what the graphics card\n"
         "answered and the keys you pressed.");
    return 0;
}
