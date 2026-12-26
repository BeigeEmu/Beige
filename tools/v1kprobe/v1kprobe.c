/* SPDX-License-Identifier: GPL-2.0-or-later */
/* V1KPROBE: collects from a real Rendition Verite V1000 what no document says about it.
   Runs in plain MS-DOS, sets only modes that the card's own BIOS offers (800x600 at most),
   puts back every register it changes and writes V1KPROBE.TXT. It never touches the card's
   processor, clock chip, memory controller or flash ROM. Build: build.sh. */
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERSION "1.0"
#ifdef V2K /* V2KPROBE: the same program with the V2100's and V2200's own tests (v2k.h) */
#    define PROG "V2KPROBE"
#else
#    define PROG "V1KPROBE"
#endif
#define PIT_HZ  1193182.0

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned long  u32;

extern u32      ind(unsigned port);
extern void     outd(unsigned port, unsigned hi, unsigned lo);
extern void     insd(unsigned port, void *buf, unsigned n);
extern void     linrd(unsigned hi, unsigned lo, void *buf, unsigned n);
extern unsigned machine_sw(void);

/* Register offsets in the chip's I/O window (XFree86's commonregs.h). */
#define R_ENDIAN 0x43
#define R_INTR   0x44
#define R_INTREN 0x46
#define R_MODE   0x72
#define R_BANK   0x74
#define R_TEST   0x80
#define R_CTL    0x84
#define R_HORZ   0x88
#define R_VERT   0x8c
#define R_BASEA  0x94
#define R_OFFSET 0x98
#define R_STAT   0x9c
#define R_DAC    0xb0
#define R_PLL    0xc0

static unsigned io;       /* the chip's I/O base */
static u32      bar;      /* its memory */
static int      v1000;    /* else a V2x00 */
static u8       pbus, pdev;
static const char *out_name = PROG ".TXT";
#ifdef V2K
#    define NEEDS (300 * 1024UL) /* the text and three copies of the BIOS */
#else
#    define NEEDS (100 * 1024UL)
#endif
static u32      buf[512];
static u8       vbe[512];
static int      errors;
static int      reads;    /* /R: no register of the chip is written */

/* ---- output: the file is closed after every line's group, so a hang loses nothing ---- */
static FILE *f;
static void
open_out(void)
{
    if (!f)
        f = fopen(out_name, "a");
}
static void
flush_out(void)
{
    if (f)
        fclose(f);
    f = NULL;
}
static void
put(const char *fmt, ...)
{
    va_list ap;
    open_out();
    if (f) {
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
    }
}
static void
section(const char *s)
{
    put("\n[%s]\n", s);
    flush_out();
}

/* ---- registers ---- */
static u32
rd(u8 r)
{
    return ind(io + r);
}
static void
wr(u8 r, u32 v)
{
    outd(io + r, (unsigned) (v >> 16), (unsigned) v);
}
static u8
rb(u8 r)
{
    return (u8) inp(io + r);
}
static void
wb(u8 r, u8 v)
{
    outp(io + r, v);
}

/* ---- time: PIT channel 0, set to count down one by one ---- */
static u16 t_last;
static u32 t_acc;
static u16
pit(void)
{
    u16 v;
    _disable();
    outp(0x43, 0);
    v = (u16) inp(0x40);
    v |= (u16) inp(0x40) << 8;
    _enable();
    return v;
}
static void
pit_mode(int m)
{
    _disable();
    outp(0x43, 0x30 | (m << 1));
    outp(0x40, 0);
    outp(0x40, 0);
    _enable();
}
static void
t_start(void)
{
    t_acc  = 0;
    t_last = pit();
}
static u32
t_now(void)
{
    u16 n = pit();
    t_acc += (u16) (t_last - n);
    t_last = n;
    return t_acc;
}
#define MS(x) ((u32) (x) *1193UL)
static void
wait_ms(unsigned ms)
{
    u32 e = MS(ms);
    t_start();
    while (t_now() < e)
        ;
}

/* ---- BIOS ---- */
static int
vesa(unsigned ax, unsigned bx, unsigned cx, void *p)
{
    union REGS   r;
    struct SREGS s;
    segread(&s);
    s.es   = FP_SEG((void far *) p);
    r.w.ax = ax;
    r.w.bx = bx;
    r.w.cx = cx;
    r.w.di = FP_OFF((void far *) p);
    int86x(0x10, &r, &r, &s);
    return r.w.ax == 0x004f;
}
static void
bios_mode(u8 m)
{
    union REGS r;
    r.w.ax = m;
    int86(0x10, &r, &r);
}
static u8
bios_getmode(void)
{
    union REGS r;
    r.w.ax = 0x0f00;
    int86(0x10, &r, &r);
    return r.h.al & 0x7f;
}
static int
pci_find(unsigned dev)
{
    union REGS r;
    r.w.ax = 0xb102;
    r.w.cx = dev;
    r.w.dx = 0x1163;
    r.w.si = 0;
    int86(0x1a, &r, &r);
    if (r.w.cflag || r.h.ah)
        return 0;
    pbus = r.h.bh;
    pdev = r.h.bl;
    return 1;
}
static int
pci_bios(void)
{
    union REGS r;
    r.w.ax = 0xb101;
    int86(0x1a, &r, &r);
    return !r.w.cflag && !r.h.ah && (r.w.dx == 0x4350);
}
static u32
pci_rd(unsigned reg)
{
    union REGS r;
    u32        v;
    r.w.ax = 0xb109;
    r.h.bh = pbus;
    r.h.bl = pdev;
    r.w.di = reg;
    int86(0x1a, &r, &r);
    v      = r.w.cx;
    r.w.ax = 0xb109;
    r.h.bh = pbus;
    r.h.bl = pdev;
    r.w.di = reg + 2;
    int86(0x1a, &r, &r);
    return v | ((u32) r.w.cx << 16);
}

/* ---- questions ---- */
static int
ask(const char *q, const char *keys)
{
    int c;
    cprintf("%s ", q);
    while (kbhit())
        getch();
    for (;;) {
        c = getch();
        if (!c) {
            getch();
            continue;
        }
        if ((c >= 'a') && (c <= 'z'))
            c -= 32;
        if (strchr(keys, c)) {
            cprintf("%c\r\n", (c < 32) ? ' ' : c);
            return c;
        }
    }
}

/* ---- dumps ---- */
static void
dump_vga(void)
{
    unsigned crt;
    int      i;
    u8       misc = (u8) inp(0x3cc);
    crt           = (misc & 1) ? 0x3d4 : 0x3b4;
    put("MISC %02X\nSEQ ", misc);
    for (i = 0; i < 5; i++) {
        outp(0x3c4, i);
        put(" %02X", inp(0x3c5));
    }
    put("\nCRTC");
    for (i = 0; i < 0x19; i++) {
        outp(crt, i);
        put(" %02X", inp(crt + 1));
    }
    put("\nGDC ");
    for (i = 0; i < 9; i++) {
        outp(0x3ce, i);
        put(" %02X", inp(0x3cf));
    }
    put("\nATTR");
    for (i = 0; i < 0x15; i++) {
        inp(crt + 6);
        outp(0x3c0, i);
        put(" %02X", inp(0x3c1));
    }
    inp(crt + 6);
    outp(0x3c0, 0x20);
    put("\n");
}
static void
dump_dac(void)
{
    u8 cr0 = rb(R_DAC + 6);
    u8 st, cr3;
    st = rb(R_DAC + 10);
    put("DAC mask %02X cr0 %02X cr1 %02X cr2 %02X status %02X", rb(R_DAC + 2), cr0, rb(R_DAC + 8), rb(R_DAC + 9), st);
    if (v1000 && !reads) {
        /* The Bt485's CR3 is behind the status register: CR0 bit 7, then index 1. */
        wb(R_DAC + 6, cr0 | 0x80);
        wb(R_DAC, 1);
        cr3 = rb(R_DAC + 10);
        wb(R_DAC, 0);
        wb(R_DAC + 6, cr0);
        put(" cr3 %02X", cr3);
    }
    put("\n");
}
static void
dump_native(void)
{
    static const u8 dw[] = { 0x70, 0x74, R_TEST, R_CTL, R_HORZ, R_VERT, 0x90, R_BASEA, R_OFFSET, R_STAT, 0xa0 };
    int             i;
    put("REGS 40:%02X 41:%02X 42:%02X 43:%02X 44:%04X 46:%04X 48:%02X 4A:%02X\n", rb(0x40), rb(0x41), rb(0x42), rb(0x43),
        inpw(io + R_INTR), inpw(io + R_INTREN), rb(0x48), rb(0x4a));
    put("REGS");
    for (i = 0; i < sizeof(dw); i++)
        put(" %02X:%08lX", dw[i], rd(dw[i]));
    if (!v1000)
        put(" C0:%08lX", rd(R_PLL));
    put("\n");
    dump_dac();
}

/* ---- timing ---- */
static int
vs_vga(void)
{
    static unsigned p;
    p = (inp(0x3cc) & 1) ? 0x3da : 0x3ba;
    return inp(p) & 8;
}
static int
vs_native(void)
{
    return (rd(R_STAT) & 0xc00000UL) == 0xc00000UL;
}
/* Ticks for n frames, 0 if the bit never moves. */
static u32
frames(int (*vs)(void), int n)
{
    u32 s, lim = MS(1500);
    t_start();
#define WAIT_FOR(c)          \
    while (!(c))             \
        if (t_now() > lim)   \
            return 0;
    WAIT_FOR(!vs());
    WAIT_FOR(vs());
    s = t_now();
    while (n--) {
        WAIT_FOR(!vs());
        WAIT_FOR(vs());
    }
    return t_now() - s;
}
static double
show_rate(const char *name, int (*vs)(void))
{
    u32    t = frames(vs, 40);
    double hz;
    if (!t) {
        put("RATE %s: no vertical sync seen\n", name);
        return 0.0;
    }
    hz = 40.0 * PIT_HZ / t;
    put("RATE %s: %.3f Hz (40 frames, %lu ticks)\n", name, hz, t);
    return hz;
}
/* Display-enable pulses in one frame of Input Status 1: the lines shown. */
static void
show_lines(void)
{
    unsigned p = (inp(0x3cc) & 1) ? 0x3da : 0x3ba;
    unsigned n = 0;
    u32      k = 0;
    u8       s, o = 1;
    t_start();
    while (inp(p) & 8)
        if (t_now() > MS(100))
            return;
    while (!(inp(p) & 8))
        if (t_now() > MS(200))
            return;
    while (inp(p) & 8)
        ;
    _disable();
    for (;;) {
        s = (u8) inp(p);
        if (s & 8)
            break;
        if (!(s & 1) && (o & 1))
            n++;
        o = s;
        if (++k == 2000000UL)
            break;
    }
    _enable();
    put("LINES 3DAh: %u display pulses a frame (%lu samples)\n", n, k);
}
/* What CRTCStatus counts: the least and most of each count in each state. */
static const char *const st_name[4] = { "active", "front", "back", "sync" }; /* states 0, 1, 2, 3 */
static double
show_status(double hz)
{
    unsigned vlo[4], vhi[4], vn[4], hlo[4], hhi[4], hn[4];
    u8       vt[4][4], ht[4][4];
    unsigned i, j, v, h, ov = 9, oh = 9;
    double   px, ln;
    u32      s;
    static u8 once;
    for (i = 0; i < 4; i++) {
        vlo[i] = hlo[i] = 0xffff;
        vhi[i] = vn[i] = hhi[i] = hn[i] = 0;
    }
    memset(vt, 0, sizeof(vt));
    memset(ht, 0, sizeof(ht));
    t_start();
    while (t_now() < MS(300)) {
        insd(io + R_STAT, buf, 64);
        for (i = 0; i < 64; i++) {
            s = buf[i];
            v = (unsigned) (s >> 22) & 3;
            h = (unsigned) (s >> 9) & 3;
            j = (unsigned) (s >> 11) & 0x7ff;
            if (j < vlo[v]) vlo[v] = j;
            if (j > vhi[v]) vhi[v] = j;
            if (vn[v] != 0xffff) vn[v]++;
            j = (unsigned) s & 0xff;
            if (j < hlo[h]) hlo[h] = j;
            if (j > hhi[h]) hhi[h] = j;
            if (hn[h] != 0xffff) hn[h]++;
            if (i) {
                vt[ov][v] = 1;
                ht[oh][h] = 1;
            }
            ov = v;
            oh = h;
        }
    }
    for (i = 0; i < 4; i++)
        if (vn[i])
            put("STATUS vertical %u (%s): count %u..%u, %u samples\n", i, st_name[i], vlo[i], vhi[i], vn[i]);
    for (i = 0; i < 4; i++)
        if (hn[i])
            put("STATUS horizontal %u (%s): count %u..%u, %u samples\n", i, st_name[i], hlo[i], hhi[i], hn[i]);
    put("STATUS order vertical");
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            if (vt[i][j] && (i != j))
                put(" %u>%u", i, j);
    put(" horizontal");
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            if (ht[i][j] && (i != j))
                put(" %u>%u", i, j);
    put("\n");
    if (!once) { /* as fast as they come, the first time only */
        once = 1;
        insd(io + R_STAT, buf, 256);
        put("STATUS samples");
        for (i = 0; i < 256; i++)
            put("%s%06lX", (i & 7) ? " " : "\n ", buf[i] & 0xffffffUL);
        put("\n");
    }
    /* The clock that the registers and the measured rate give. */
    s  = rd(R_HORZ);
    px = 8.0 * (((s & 0xff) + 1) + (((s >> 9) & 63) + 1) + (((s >> 16) & 31) + 1) + (((s >> 21) & 7) + 1));
    s  = rd(R_VERT);
    ln = (double) (((s & 0x7ff) + 1) + (((s >> 11) & 63) + 1) + (((s >> 17) & 7) + 1) + (((s >> 20) & 63) + 1));
    put("CLOCK registers say %.0f x %.0f in all; at %.3f Hz the pixel clock is %.3f MHz\n", px, ln, hz, px * ln * hz / 1e6);
    return ln;
}

/* The chip's vertical interrupt flag; the interrupt itself stays off. */
static void
show_vintr(const char *when)
{
    u32 s = 0;
    int i;
    if (reads)
        return;
    if (inpw(io + R_INTREN) & 1) {
        put("VINTR %s: the interrupt is enabled, not tried\n", when);
        return;
    }
    for (i = 0; i < 3; i++) {
        outpw(io + R_INTR, 1);
        put("VINTR %s: after clearing %u;", when, inpw(io + R_INTR) & 1);
        t_start();
        while (!(inpw(io + R_INTR) & 1) && (t_now() < MS(60)))
            ;
        s = rd(R_STAT);
        if (inpw(io + R_INTR) & 1)
            put(" set after %.2f ms, CRTCStatus %08lX 3DAh %02X\n", t_acc * 1000.0 / PIT_HZ, s,
                inp((inp(0x3cc) & 1) ? 0x3da : 0x3ba));
        else
            put(" not set in 60 ms\n");
        wait_ms(3);
    }
}

/* ---- memory ---- */
static void
lin(u32 off, unsigned n)
{
    u32 a = bar + off;
    linrd((unsigned) (a >> 16), (unsigned) a, buf, n);
}
/* Where bytes written to a cleared VGA mode land in the linear memory. */
static void
show_linear(void)
{
    unsigned b, i, n = 0;
    put("LINEAR endian %02X, first words not 0 (offset:value):", rb(R_ENDIAN));
    for (b = 0; (b < 1024) && (n < 24); b++) {
        lin((u32) b << 10, 256);
        for (i = 0; (i < 256) && (n < 24); i++)
            if (buf[i]) {
                put("%s%05lX:%08lX", (n & 3) ? " " : "\n ", ((u32) b << 10) + i * 4, buf[i]);
                n++;
            }
    }
    put("%s\n", n ? "" : " none in 1 MB");
}

/* ---- one mode ---- */
static void
planes_mark(void)
{
    u8 far *v = MK_FP(0xa000, 0);
    int     p, o;
    for (p = 0; p < 4; p++) {
        outp(0x3c4, 2);
        outp(0x3c5, 1 << p);
        for (o = 0; o < 6; o++)
            v[o] = (u8) (((p + 1) << 4) | o);
        v[0x1000] = (u8) (((p + 1) << 4) | 0xe);
    }
    outp(0x3c4, 2);
    outp(0x3c5, 0x0f);
}
static void
vga_mode(u8 m)
{
    char    s[24];
    u8 far *v = MK_FP(0xa000, 0);
    int     i;
    sprintf(s, "BIOS mode %02Xh", m);
    section(s);
    bios_mode(m);
    wait_ms(700);
    dump_vga();
    dump_native();
    put("3DEh %02X 3DFh %02X (PCI has %02X and %02X)\n", inp(0x3de), inp(0x3df), (unsigned) (bar >> 24), io >> 8);
    show_rate("3DAh", vs_vga);
    show_rate("CRTCStatus", vs_native);
    show_lines();
    if (m == 3) {
        show_vintr("VGA mode");
    } else {
        if (m == 0x13) {
            for (i = 0; i < 12; i++)
                v[i] = (u8) (0x10 + i);
            v[0x4000] = 0xee;
        } else
            planes_mark();
        show_linear();
    }
    flush_out();
}

typedef struct {
    unsigned mode, attr, x, y, bpp, pitch, red_pos;
} mode_t_;
static mode_t_ modes[64];
static int     n_modes;
static u16     mode_nums[96];

static void
list_modes(void)
{
    u16 far *l;
    int      i, n = 0;
    section("VESA");
    memset(vbe, 0, sizeof(vbe));
    if (!vesa(0x4f00, 0, 0, vbe)) {
        put("no VESA BIOS\n");
        return;
    }
    {
        char far *o = *(char far **) (vbe + 6);
        put("version %02X.%02X, %u KB, OEM \"", vbe[5], vbe[4], *(u16 *) (vbe + 18) * 64);
        for (i = 0; (i < 70) && o[i]; i++)
            put("%c", (o[i] < 32) ? ' ' : o[i]);
        put("\"\n");
    }
    l = *(u16 far **) (vbe + 14);
    while ((n < 95) && (l[n] != 0xffff)) {
        mode_nums[n] = l[n];
        n++;
    }
    mode_nums[n] = 0xffff;
    for (i = 0; i < n; i++) {
        mode_t_ m;
        memset(vbe, 0, sizeof(vbe));
        if (!vesa(0x4f01, 0, mode_nums[i], vbe)) {
            put("%03X: no information\n", mode_nums[i]);
            continue;
        }
        m.mode    = mode_nums[i];
        m.attr    = *(u16 *) vbe;
        m.pitch   = *(u16 *) (vbe + 16);
        m.x       = *(u16 *) (vbe + 18);
        m.y       = *(u16 *) (vbe + 20);
        m.bpp     = vbe[25];
        m.red_pos = vbe[32] + vbe[31] - 1; /* red's top bit */
        put("%03X: %ux%ux%u attributes %04X pitch %u windows %02X %02X %04X %04X red %u:%u\n", m.mode, m.x, m.y, m.bpp, m.attr,
            m.pitch, vbe[2], vbe[3], *(u16 *) (vbe + 4), *(u16 *) (vbe + 6), vbe[32], vbe[31]);
        if ((m.attr & 0x11) == 0x11 && (m.bpp >= 8) && (n_modes < 64))
            modes[n_modes++] = m;
    }
    flush_out();
}

static mode_t_ *
find_mode(unsigned x, unsigned y, unsigned lo, unsigned hi)
{
    int i;
    for (i = 0; i < n_modes; i++)
        if ((modes[i].x == x) && (modes[i].y == y) && (modes[i].bpp >= lo) && (modes[i].bpp <= hi))
            return &modes[i];
    return NULL;
}
static int
set_vesa(mode_t_ *m)
{
    if (!m || !vesa(0x4f02, m->mode, 0, vbe))
        return 0;
    wait_ms(700);
    return 1;
}
static int
is_native(void)
{
    return !(rb(R_MODE) & 2) && (rd(R_CTL) & 0x1000);
}

static void
vesa_mode(mode_t_ *m)
{
    char   s[48];
    double hz;
    sprintf(s, "VESA mode %03Xh %ux%ux%u", m->mode, m->x, m->y, m->bpp);
    section(s);
    if (!set_vesa(m)) {
        put("refused\n");
        return;
    }
    dump_native();
    if (!is_native()) {
        put("not a native mode\n");
        dump_vga();
        show_rate("3DAh", vs_vga);
        flush_out();
        return;
    }
    put("MISC %02X\n", inp(0x3cc));
    hz = show_rate("CRTCStatus", vs_native);
    show_rate("3DAh", vs_vga);
    show_lines();
    show_status(hz);
    flush_out();
}

/* ---- experiments in a 640x480 native mode; each puts back what it changed ---- */
static void
check_back(const char *name, u8 r, u32 was, u32 mask)
{
    u32 now = rd(r);
    if ((now ^ was) & mask) {
        put("RESTORE %s: register %02Xh is %08lX, was %08lX\n", name, r, now, was);
        errors++;
    }
}

static void
exp_window(void)
{
    u8 far  *v = MK_FP(0xa000, 0);
    u8       keep[16], mode = rb(R_MODE), end = rb(R_ENDIAN), a, b;
    u32      bank = rd(R_BANK);
    unsigned i;

    section("The A0000h window (native mode)");
    /* 1. BankSelect bit 31: the BIOS ROM in the window? Reads only. */
    wr(R_BANK, 0);
    for (i = 0; i < 16; i++)
        keep[i] = v[i];
    wr(R_BANK, 0x80000000UL);
    put("BANK bit 31 set, reads back %08lX, window:", rd(R_BANK));
    for (i = 0; i < 16; i++)
        put(" %02X", v[i]);
    wr(R_BANK, 0);
    put("\nBANK bit 31 clear, window:");
    for (i = 0; i < 16; i++)
        put(" %02X", v[i]);
    put("\n");

    /* 2. Do the byte swaps apply to the window? 16 bytes of the picture, put back after. */
    for (a = 0; a < 4; a++) {
        wb(R_ENDIAN, (end & 0xfc) | a);
        for (i = 0; i < 8; i++)
            v[i] = (u8) (0x31 + i);
        for (b = 0; b < 4; b++) {
            wb(R_ENDIAN, (end & 0xfc) | b);
            put("ENDIAN written %u read %u: window", a, b);
            for (i = 0; i < 8; i++)
                put(" %02X", v[i]);
            lin(0, 2);
            put(" linear %08lX %08lX\n", buf[0], buf[1]);
        }
    }
    /* 3. The memory's size, by where the linear memory repeats. */
    wb(R_ENDIAN, end);
    for (i = 0; i < 4; i++)
        v[i] = (u8) (0xa5 - 0x11 * i);
    lin(0, 1);
    put("SIZE offset 0 %08lX", buf[0]);
    for (i = 1; i <= 8; i <<= 1) {
        lin((u32) i << 20, 1);
        put(", %u MB %08lX", i, buf[0]);
    }
    put("\n");
    wb(R_ENDIAN, end);
    for (i = 0; i < 16; i++)
        v[i] = keep[i];

    /* 4. Do the VGA ports answer in native mode with the window (Mode bit 0) shut? */
    put("PORTS Mode %02X: 3CCh %02X 3C4h %02X 3DAh %02X 3DEh %02X 3DFh %02X window %02X %02X\n", mode, inp(0x3cc), inp(0x3c4),
        inp(0x3da), inp(0x3de), inp(0x3df), v[0], v[1]);
    wb(R_MODE, mode & ~1);
    put("PORTS Mode %02X:", rb(R_MODE));
    put(" 3CCh %02X 3C4h %02X 3DAh %02X 3DEh %02X 3DFh %02X window %02X %02X\n", inp(0x3cc), inp(0x3c4), inp(0x3da), inp(0x3de),
        inp(0x3df), v[0], v[1]);
    wb(R_MODE, mode);
    wr(R_BANK, bank);
    if ((rb(R_MODE) != mode) || (rb(R_ENDIAN) != end)) {
        put("RESTORE Mode %02X (was %02X) endian %02X (was %02X)\n", rb(R_MODE), mode, rb(R_ENDIAN), end);
        errors++;
    }
    check_back("window", R_BANK, bank, 0xffffffffUL);
    flush_out();
}

/* The same frame base written again: when do CRTCCtl bits 14 and 18 follow? */
static void
flip_watch(const char *when)
{
    u32 base = rd(R_BASEA), c0, c, o, s;
    int n = 0;
    c0 = rd(R_CTL);
    wr(R_BASEA, base);
    o = rd(R_CTL);
    s = rd(R_STAT);
    put("FLIP written in %s: CRTCCtl %08lX before, %08lX after (CRTCStatus %08lX)", when, c0, o, s);
    t_start();
    while ((t_now() < MS(40)) && (n < 6)) {
        c = rd(R_CTL);
        if ((c ^ o) & 0x44000UL) {
            s = rd(R_STAT);
            put("; %.2f ms %08lX (%08lX)", t_acc * 1000.0 / PIT_HZ, c, s);
            o = c;
            n++;
        }
    }
    put("\n");
}

static void
exp_crtc(void)
{
    u32      ctl = rd(R_CTL), s;
    unsigned i, set = 0, blank = 0, n;
    double   hz;

    section("The native CRTC");
    show_vintr("native mode");

    for (i = 0; i < 2; i++) {
        while (rd(R_STAT) & 0xc00000UL)
            ;
        flip_watch("the picture");
    }
    for (i = 0; i < 2; i++) {
        while ((rd(R_STAT) & 0xc00000UL) != 0xc00000UL)
            ;
        flip_watch("vertical sync");
    }
    /* CRTCTest bits 16 (no display) and 18 (vertical blank) against CRTCStatus. */
    for (i = 0; i < 4; i++) {
        static const u32 want[4] = { 0, 0x400000UL, 0xc00000UL, 0x800000UL };
        static const char *const nm[4] = { "active", "front porch", "sync", "back porch" };
        t_start();
        while (((rd(R_STAT) & 0xc00000UL) != want[i]) && (t_now() < MS(60)))
            ;
        set = blank = 0;
        for (n = 0; n < 24; n++) {
            s = rd(R_TEST);
            set += (s & 0x10000UL) != 0;
            blank += (s & 0x40000UL) != 0;
        }
        put("CRTCTEST vertical %s: %08lX, of 24 reads bit 16 set in %u, bit 18 in %u\n", nm[i], s, set, blank);
    }
    flush_out();

    /* With both sync pulses off the monitor sees no signal, so nothing it could dislike is sent
       while the vertical timing may change. A quarter of a second each. */
    wr(R_CTL, ctl & ~0x400UL);
    show_vintr("vertical sync output off");
    wr(R_CTL, ctl & ~0xc00UL);
    hz = show_rate("syncs off", vs_native);
    wr(R_CTL, (ctl & ~0xc00UL) | 0x20000UL);
    hz = show_rate("syncs off, LineDouble on", vs_native);
    put("LineDouble on, CRTCCtl %08lX:\n", rd(R_CTL));
    show_status(hz);
    wr(R_CTL, ctl);
    check_back("CRTC", R_CTL, ctl, 0xaffffUL & ~0x14000UL);
    flush_out();
}

/* ---- what only a person can see ---- */
static void
fill(mode_t_ *m, u16 colour, int bars)
{
    u16 far *v    = MK_FP(0xa000, 0);
    u32      size = (u32) m->pitch * m->y, a = 0;
    unsigned i, x = 0;
    while (a < size) {
        wr(R_BANK, a & 0xffff0000UL);
        for (i = 0; i < 0x8000; i++)
            if (bars) { /* the 16 VGA colours, 32 pixels each */
                v[i] = (u16) (((x >> 5) & 15) * 0x101);
                x += 2;
                if (x >= m->pitch)
                    x = 0;
            } else
                v[i] = colour;
        a += 0x10000UL;
    }
}
static void
eyes(void)
{
    mode_t_ *m;
    int      c1 = 0, c2 = 0, c3 = 0, i, p;
    u32      ctl, base, bank;
    u8 far  *v = MK_FP(0xa000, 0);

    section("Seen by the person");
    bios_mode(3);
#ifdef V2K
    cprintf("Up to nine short looks at the screen. Each picture stays for 4 seconds.\r\n\r\n");
#else
    cprintf("Three short looks at the screen. Each picture stays for 4 seconds.\r\n\r\n");
#endif
    cprintf("Look 1: a blue screen with thin white lines at its LEFT and RIGHT edges.\r\n");
    ask("Watch both edges. Press the space bar.", " ");
    bios_mode(0x0d);
    for (p = 0; p < 200; p++) {
        outp(0x3c4, 2);
        outp(0x3c5, 1);
        for (i = 0; i < 40; i++)
            v[p * 40 + i] = 0xff;
        outp(0x3c5, 0x0e);
        v[p * 40]      = 0x80;
        v[p * 40 + 39] = 0x01;
    }
    outp(0x3c5, 0x0f);
    wait_ms(4000);
    bios_mode(3);
    c1 = ask("Which white lines? B = both, L = only left, R = only right, N = none:", "BLRN");
    put("LOOK 1, mode 0Dh edges: %c\n", c1);
    flush_out();

    m = find_mode(640, 480, 8, 8);
    if (m) {
        cprintf("\r\nLook 2: coloured stripes for 2 seconds, then something may change for 2 seconds.\r\n");
        ask("Watch what happens to the stripes. Press the space bar.", " ");
        if (set_vesa(m) && is_native()) {
            bank = rd(R_BANK);
            fill(m, 0, 1);
            wr(R_BANK, bank);
            wait_ms(2000);
            ctl = rd(R_CTL);
            wr(R_CTL, ctl & ~0x1000UL);
            put("LOOK 2: CRTCCtl %08lX with bit 12 cleared\n", rd(R_CTL));
            wait_ms(2000);
            wr(R_CTL, ctl);
            check_back("look 2", R_CTL, ctl, 0xaffffUL & ~0x14000UL);
            c2 = 1;
        }
        bios_mode(3);
        if (c2) {
            c2 = ask("The stripes... S = stayed, B = the screen went black, O = something else:", "SBO");
            put("LOOK 2, VideoEnable off in native mode: %c\n", c2);
        }
        flush_out();
    }

    m = find_mode(640, 480, 15, 16);
    if (!m)
        m = find_mode(640, 400, 15, 16);
    if (!m)
        m = find_mode(800, 600, 15, 16);
    if (m) {
        cprintf("\r\nLook 3: a red screen for 2 seconds, then its colour may change for 2 seconds.\r\n");
        ask("Watch the colour. Press the space bar.", " ");
        if (set_vesa(m) && is_native()) {
            bank = rd(R_BANK);
            fill(m, (m->red_pos == 15) ? 0xf800 : 0x7c00, 0);
            wr(R_BANK, bank);
            wait_ms(2000);
            base = rd(R_BASEA);
            wr(R_BASEA, base + 1);
            put("LOOK 3: mode %03X, FrameBaseA %08lX\n", m->mode, rd(R_BASEA));
            wait_ms(2000);
            wr(R_BASEA, base);
            check_back("look 3", R_BASEA, base, 0xffffffUL);
            c3 = 1;
        }
        bios_mode(3);
        if (c3) {
            c3 = ask("It became... R = stayed red, B = blue, G = green, S = striped, O = other:", "RBGSO");
            put("LOOK 3, frame base + 1 at 16 bits: %c\n", c3);
        }
    } else
        put("LOOK 3: no 16-bit mode\n");
    flush_out();
}

#ifdef V2K
#    include "v2k.h"
#endif

/* ---- the card ---- */
static u32 rom_sum;
static void
the_card(void)
{
    u8 far  *r = MK_FP(0xc000, 0);
    unsigned i, j, n, k;
    u32      crc = 0xffffffffUL, size;

    section("The card");
    put("PCI bus %u device %u\n", pbus, pdev >> 3);
    for (i = 0; i < 0x100; i += 4)
        put("%s%08lX", (i & 0x1f) ? " " : (i ? "\n " : " "), pci_rd(i));
    put("\nChip %s, I/O %04X, memory %08lX\n", v1000 ? "V1000" : "V2x00", io, bar);
    if ((r[0] == 0x55) && (r[1] == 0xaa)) {
        size = (u32) r[2] * 512;
        for (i = 0; i < (unsigned) (size > 0xfe00UL ? 0xfe00UL : size); i++) {
            crc ^= r[i];
            for (j = 0; j < 8; j++)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320UL : 0);
            rom_sum += r[i];
        }
        put("BIOS %lu bytes, CRC-32 %08lX, byte sum %02X\n", size, ~crc, (unsigned) rom_sum & 0xff);
        /* Its messages: the first ten runs of 12 readable characters or more. */
        for (i = 3, n = 0, k = 0; (i < 0x7f00) && (k < 10); i++) {
            if ((r[i] >= 32) && (r[i] < 127))
                n++;
            else {
                if (n >= 12) {
                    put("  \"");
                    for (j = i - (n > 76 ? 76 : n); j < i; j++)
                        put("%c", r[j]);
                    put("\"\n");
                    k++;
                }
                n = 0;
            }
        }
    }
    flush_out();
}

/* A write-protected disk gives our own message, not DOS's Abort, Retry, Fail. */
static int __far
disk_error(unsigned deverr, unsigned errcode, unsigned __far *devhdr)
{
    (void) deverr;
    (void) errcode;
    (void) devhdr;
    return _HARDERR_FAIL;
}

static void
usage(void)
{
#ifdef V2K
    printf("V2KPROBE %s - collects facts from a Rendition Verite V2100 or V2200 card.\n\n"
           "  V2KPROBE        everything (about 4 minutes, a few questions)\n",
           VERSION);
#else
    printf("V1KPROBE %s - collects facts from a Rendition Verite V1000 card.\n\n"
           "  V1KPROBE        everything (about 2 minutes, a few questions)\n",
           VERSION);
#endif
    printf("  " PROG " /R     only BIOS screen modes and reading, no chip register written\n"
           "  " PROG " /N     no questions\n\n"
           "The results go to " PROG ".TXT in the current directory.\n");
}

int
main(int argc, char **argv)
{
    int       i, quiet = 0, big;
    unsigned  old;
    static u8 first[0x19], again;
    u32       n0[4], n1[4];
    struct diskfree_t room;
    static const u8 nr[4] = { R_CTL, R_BANK, R_MODE - 2, 0x40 };
    static const u8 vm[]  = { 0x03, 0x0d, 0x12, 0x13 };

    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "/R") || !stricmp(argv[i], "-R"))
            reads = 1;
        else if (!stricmp(argv[i], "/N") || !stricmp(argv[i], "-N"))
            quiet = 1;
        else {
            usage();
            return 2;
        }
    }
#ifdef V2K
    printf("V2KPROBE %s - Rendition Verite V2100 and V2200 fact finder\n\n", VERSION);
#else
    printf("V1KPROBE %s - Rendition Verite V1000 fact finder\n\n", VERSION);
#endif
    if (machine_sw() & 1) {
        printf("This computer is running Windows, EMM386 or another memory manager, which\n"
               "hides the card. Nothing was changed. Please start plain MS-DOS: press F5\n"
               "when \"Starting MS-DOS\" appears, or boot from a DOS floppy, and run\n"
               PROG " again.\n");
        return 3;
    }
    if (!pci_bios()) {
        printf("This computer has no PCI bus, so it cannot hold a Verite card. Nothing was\n"
               "changed. Thank you for trying!\n");
        return 1;
    }
    if (pci_find(1))
        v1000 = 1;
    else if (!pci_find(0x2000)) {
        printf("Sorry, there is no Rendition Verite card in this computer, so there is nothing\n"
               "for this program to do. Nothing was changed. Thank you for trying!\n");
        return 1;
    }
#ifdef V2K
    if (v1000) {
        printf("This is a Verite V1000. This program is for the V2100 and V2200: please ask\n"
               "for V1KPROBE instead, a V1000 is wanted even more. Nothing was changed.\n");
        return 1;
    }
#endif
    bar = pci_rd(0x10) & 0xfffffff0UL;
    io  = (unsigned) pci_rd(0x14) & 0xfffc;
    if ((pci_rd(4) & 3) != 3 || !io || !bar || (rd(R_CTL) == 0xffffffffUL)) {
        printf("There is a Verite card here, but it is not the one in use (another display card\n"
               "may be). Connect the monitor to the Verite, make it the main card and try again.\n"
               "Nothing was changed.\n");
        return 1;
    }
#ifdef V2K
    printf("Found a Verite V2100 or V2200 card.\n\n");
#else
    printf("Found a Verite %s card.\n%s\n", v1000 ? "V1000" : "V2100 or V2200",
           v1000 ? "" : "(A V1000 is wanted most, but this one helps too.)\n");
#endif
    printf("The program will switch the screen through the card's own standard modes, up\n"
           "to 800x600, for about two minutes. The screen will flash and go black at\n"
           "times: that is normal. It writes nothing to the card's ROM and puts every\n"
           "setting back. At the end the results are in " PROG ".TXT.\n\n");
    if (!quiet && (ask("Press Enter to start, or Esc to leave.", "\r\033") == 27))
        return 0;
    big = quiet || (ask("Can this monitor show 800x600? (Y/N)", "YN") == 'Y');

    _harderr(disk_error);
    remove(out_name);
    if (!_dos_getdiskfree(0, &room) && ((u32) room.avail_clusters * room.sectors_per_cluster * room.bytes_per_sector < NEEDS)) {
        printf("\nThis disk is too full: " PROG " needs %lu KB free. Nothing was changed.\n", NEEDS / 1024);
        return 4;
    }
    put(PROG " %s%s%s\n", VERSION, reads ? " /R" : "", quiet ? " /N" : "");
    if (!f) {
        printf("\nCannot write " PROG ".TXT here. Run it from a disk that can be written to.\n");
        return 4;
    }
    signal(SIGINT, SIG_IGN);
    old = bios_getmode();
    pit_mode(2);

    the_card();
#ifdef V2K
    bios_shadow();
#endif
    bios_mode(3);
    for (i = 0; i < 0x19; i++) {
        outp(0x3d4, i);
        first[i] = (u8) inp(0x3d5);
    }
    for (i = 0; i < 4; i++)
        n0[i] = rd(nr[i]);

    list_modes();
    for (i = 0; i < sizeof(vm); i++)
        vga_mode(vm[i]);
    for (i = 0; i < n_modes; i++)
        /* Every size at 256 colours, 640x480 in the other depths as well. */
        if (((modes[i].x <= 640) && (modes[i].y <= 480) && ((modes[i].bpp == 8) || (modes[i].x == 640))) ||
            (big && (modes[i].x == 800) && (modes[i].y == 600) && (modes[i].bpp <= 16)))
            vesa_mode(&modes[i]);
    if (!reads) {
        if (set_vesa(find_mode(640, 480, 8, 8)) && is_native()) {
            exp_window();
            exp_crtc();
#ifdef V2K
            exp_v2k_crtc();
            bios_window();
#endif
        } else
            put("No native 640x480 mode of 256 colours: the register tests were not run.\n");
        if (!quiet) {
            eyes();
#ifdef V2K
            v2k_eyes();
#endif
        }
    }

    section("At the end");
    bios_mode(3);
    /* What the BIOS's own mode sets leave behind in the native registers. */
    if (!reads) {
        wr(R_BANK, n0[1]);
        wr(R_CTL, n0[0]);
        wb(R_ENDIAN, (u8) (n0[3] >> 24));
    }
    for (i = 0; i < 0x19; i++) {
        outp(0x3d4, i);
        again = (u8) inp(0x3d5);
        if ((again != first[i]) && (i != 0x0e) && (i != 0x0f)) {
            put("CRTC %02X is %02X, was %02X\n", i, again, first[i]);
            errors++;
        }
    }
    for (i = 0; i < 4; i++) {
        /* Status bits, FIFO levels and the interrupt flags move by themselves. */
        static const u32 mask[4] = { 0xfffaa000UL | 0x3f3fUL, 0xffffffffUL, 0x00ff0000UL, 0xff000000UL };
        n1[i] = rd(nr[i]);
        if ((n1[i] ^ n0[i]) & mask[i]) {
            put("Register %02Xh is %08lX, was %08lX\n", nr[i], n1[i], n0[i]);
            errors++;
        }
    }
    if (reads)
        put("(/R: what the BIOS's own modes leave behind was not put back.)\n");
    put(errors ? "%d settings differ from the start.\n" : "Every setting is as it was at the start.\n", errors);
    put("END\n");
    flush_out();
    pit_mode(3);
    if (old != 3)
        bios_mode((u8) old);
#ifdef V2K
    printf("Done. Please send V2KPROBE.TXT and the V2K*.BIN files, and the name printed on\n"
           "the card if you know it. Thank you!\n");
#else
    printf("Done. Please send the file V1KPROBE.TXT, and the name printed on the card if\n"
           "you know it. Thank you!\n");
#endif
    if (errors && !reads)
        printf("(%d settings read back differently: please restart the computer.)\n", errors);
    return 0;
}
