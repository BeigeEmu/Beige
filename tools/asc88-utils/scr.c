/* ASC-88 utilities: text screen. */
#include <dos.h>
#include <conio.h>
#include <bios.h>
#include <stdio.h>
#include <stdarg.h>
#include "scr.h"

int scr_mono = 0;
static unsigned short shadow[80 * 25]; /* what is on screen: CGA reads snow too */
static int cga = 0;   /* a real CGA: write in horizontal retrace (no snow) */
static unsigned short far *vram;
static unsigned char old_mode;

unsigned char
scr_attr(unsigned char a)
{
    if (!scr_mono)
        return a;
    if (a == A_FIELD || a == A_TITLE)
        return 0x70;
    if (a == A_DIM)
        return 0x07;
    if ((a & 0x0f) >= 0x09)
        return 0x0f;
    return 0x07;
}

void
scr_init(void)
{
    union REGS r;

    r.h.ah = 0x0f;
    int86(0x10, &r, &r);
    old_mode = r.h.al;
    scr_mono = (r.h.al == 7);
    if (!scr_mono && (r.h.al != 3) && (r.h.al != 2)) {
        r.x.ax = 0x0003;
        int86(0x10, &r, &r);
    }
    vram = (unsigned short far *) MK_FP(scr_mono ? 0xb000 : 0xb800, 0);
    /* No EGA/VGA BIOS data (40:87h) and a colour mode: a CGA. */
    {
        int i;

        for (i = 0; i < 80 * 25; i++)
            shadow[i] = 0xffff;
    }
    cga = !scr_mono && (*(unsigned char far *) MK_FP(0x40, 0x87) == 0);
    scr_cursor(-1, 0);
}

void
scr_done(void)
{
    scr_clear(A_NORM);
    scr_cursor(0, 0);
}

void
scr_putc(int x, int y, unsigned char attr, char c)
{
    if ((x < 0) || (x > 79) || (y < 0) || (y > 24))
        return;
    {
        unsigned short v = ((unsigned short) scr_attr(attr) << 8) | (unsigned char) c;
        unsigned short far *p = &vram[y * 80 + x];

        if (shadow[y * 80 + x] == v)
            return;
        shadow[y * 80 + x] = v;
        if (cga) {
            _disable();
            while (inp(0x3da) & 1)
                ;
            while (!(inp(0x3da) & 1))
                ;
            *p = v;
            _enable();
        } else
            *p = v;
    }
}

void
scr_put(int x, int y, unsigned char attr, const char *s)
{
    while (*s)
        scr_putc(x++, y, attr, *s++);
}

void
scr_printf(int x, int y, unsigned char attr, const char *fmt, ...)
{
    char    buf[160];
    va_list ap;

    va_start(ap, fmt);
    vsprintf(buf, fmt, ap);
    va_end(ap);
    scr_put(x, y, attr, buf);
}

void
scr_fill(int x, int y, int w, unsigned char attr, char c)
{
    while (w-- > 0)
        scr_putc(x++, y, attr, c);
}

void
scr_clear(unsigned char attr)
{
    int y;

    for (y = 0; y < 25; y++)
        scr_fill(0, y, 80, attr, ' ');
}

void
scr_box(int x, int y, int w, int h, unsigned char attr, const char *title)
{
    int i;

    scr_putc(x, y, attr, '\xda');
    scr_putc(x + w - 1, y, attr, '\xbf');
    scr_putc(x, y + h - 1, attr, '\xc0');
    scr_putc(x + w - 1, y + h - 1, attr, '\xd9');
    for (i = 1; i < w - 1; i++) {
        scr_putc(x + i, y, attr, '\xc4');
        scr_putc(x + i, y + h - 1, attr, '\xc4');
    }
    for (i = 1; i < h - 1; i++) {
        scr_putc(x, y + i, attr, '\xb3');
        scr_putc(x + w - 1, y + i, attr, '\xb3');
    }
    if (title && *title) {
        scr_putc(x + 2, y, attr, ' ');
        scr_put(x + 3, y, attr, title);
        i = 0;
        while (title[i])
            i++;
        scr_putc(x + 3 + i, y, attr, ' ');
    }
}

void
scr_cursor(int x, int y)
{
    union REGS r;

    if (x < 0) {
        r.h.ah = 0x01;
        r.x.cx = 0x2000;
        int86(0x10, &r, &r);
        return;
    }
    r.h.ah = 0x01;
    r.x.cx = scr_mono ? 0x0b0c : 0x0607;
    int86(0x10, &r, &r);
    r.h.ah = 0x02;
    r.h.bh = 0;
    r.h.dh = y;
    r.h.dl = x;
    int86(0x10, &r, &r);
}

int
scr_keyready(void)
{
    return _bios_keybrd(_KEYBRD_READY) != 0;
}

int
scr_key(void)
{
    unsigned k = _bios_keybrd(_KEYBRD_READ);

    if (((k & 0xff) == 0) || ((k & 0xff) == 0xe0))
        return 0x100 | (k >> 8);
    return k & 0xff;
}
