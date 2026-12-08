/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          This implements just enough of the Professional Graphics
 *          Controller to act as a basis for the Vermont Microsystems
 *          IM-1024.
 *
 *          PGC features implemented include:
 *          > The CGA-compatible display modes
 *          > Switching to and from native mode
 *          > Communicating with the host PC
 *
 *          Numerous features are implemented partially or not at all,
 *          such as:
 *          > 2D drawing
 *          > 3D drawing
 *          > Command lists
 *          Some of these are marked TODO.
 *
 *          The PGC has two display modes: CGA (in which it appears in
 *          the normal CGA memory and I/O ranges) and native (in which
 *          all functions are accessed through reads and writes to 1K
 *          of memory at 0xC6000).
 *
 *          The PGC's 8088 processor monitors this buffer and executes
 *          instructions left there for it. We simulate this behavior
 *          with a separate thread.
 *
 * **NOTE** This driver is not finished yet:
 *
 *          - cursor will blink at very high speed if used on a machine
 *            with clock greater than 4.77MHz. We should  "scale down"
 *            this speed, to become relative to a 4.77MHz-based system.
 *
 *          - pgc_plot() should be overloaded by clones if they support
 *            modes other than WRITE and INVERT, like the IM-1024.
 *
 *          - test it with the Windows 1.x driver?
 *
 *            This is expected to be done shortly.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *          John Elliott, <jce@seasip.info>
 *
 *          Copyright 2019 Fred N. van Kempen.
 *          Copyright 2019 John Elliott.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free  Software  Foundation; either  version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is  distributed in the hope that it will be useful, but
 * WITHOUT   ANY  WARRANTY;  without  even   the  implied  warranty  of
 * MERCHANTABILITY  or FITNESS  FOR A PARTICULAR  PURPOSE. See  the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the:
 *
 *   Free Software Foundation, Inc.
 *   59 Temple Place - Suite 330
 *   Boston, MA 02111-1307
 *   USA.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <ctype.h>
#include <math.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/pit.h>
#include <beige/plat.h>
#include <beige/thread.h>
#include <beige/video.h>
#include <beige/vid_cga.h>
#include <beige/vid_pgc.h>

#define PGC_CGA_WIDTH  640
#define PGC_CGA_HEIGHT 400

#define HWORD(u)       ((u) >> 16)
#define LWORD(u)       ((u) &0xffff)

#define WAKE_DELAY     (TIMER_USEC * 500)

static const char *pgc_err_msgs[] = {
    "Range   \r",
    "Integer \r",
    "Memory  \r",
    "Overflow\r",
    "Digit   \r",
    "Opcode  \r",
    "Running \r",
    "Stack   \r",
    "Too long\r",
    "Area    \r",
    "Missing \r",
    "Unknown \r"
};

/* Initial palettes */
static const uint32_t init_palette[6][256] = {
#include <beige/vid_pgc_palette.h>
};

/* The program ROM pair; the hardware text font lives inside it. */
#define PGC_ROM_LOW  "roms/video/pgc/59x7355.bin"
#define PGC_ROM_HIGH "roms/video/pgc/59x7354.bin"

/*
 * The card's hardware text font, one row per scanline, one nibble per
 * cell naming the shape the card inks there, leftmost cell on top.
 * The cell is 8 by 12 with the figure 7 wide, the eighth column being the
 * gap between letters; rows 0 to 8 are the cap band and 9 to 11 the
 * descenders, so the baseline is row 8. Built from the ROM at init.
 */
#define PGC_CELL_W   8
#define PGC_CELL_H   12
#define PGC_GLYPH_W  7
#define PGC_ASCENT   9

static uint32_t pgc_font[256][PGC_CELL_H];

static video_timings_t timing_pgc = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

#ifdef ENABLE_PGC_LOG
int pgc_do_log = ENABLE_PGC_LOG;

static void
pgc_log(const char *fmt, ...)
{
    va_list ap;

    if (pgc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pgc_log(fmt, ...)
#endif

static inline int
is_whitespace(char ch)
{
    return (ch != 0 && strchr(" \r\n\t,;()+-", ch) != NULL);
}

/*
 * Write a byte to the output buffer.
 *
 * If buffer is full will sleep until it is not. Returns 0 if
 * a PGC reset has been triggered by a write to 0xC63FF.
 */
static int
output_byte(pgc_t *dev, uint8_t val)
{
    /* If output buffer full, wait for it to empty. */
    while (!dev->stopped && !dev->mapram[0x3ff] && !dev->mapram[0x306] && !dev->mapram[0x307] && dev->mapram[0x302] == (uint8_t) (dev->mapram[0x303] - 1)) {
        pgc_log("PGC: output buffer state: %02x %02x  Sleeping\n",
                dev->mapram[0x302], dev->mapram[0x303]);
        pgc_sleep(dev);
    }

    if (dev->mapram[0x3ff] || dev->mapram[0x306]) {
        /* Reboot or cold restart. */
        pgc_reset(dev);
        return 0;
    }

    if (dev->mapram[0x307]) {
        /* Warm restart requested. */
        pgc_warm_reset(dev);
        return 0;
    }

    dev->mapram[0x100 + dev->mapram[0x302]] = val;
    dev->mapram[0x302]++;

    pgc_log("PGC: output %02x: new state: %02x %02x\n", val,
            dev->mapram[0x302], dev->mapram[0x303]);

    return 1;
}

/* Helper to write an entire string to the output buffer. */
static int
output_string(pgc_t *dev, const char *s)
{
    while (*s) {
        if (!output_byte(dev, *s))
            return 0;
        s++;
    }

    return 1;
}

/* As output_byte, for the error buffer. */
static int
error_byte(pgc_t *dev, uint8_t val)
{
    /* If error buffer full, wait for it to empty. */
    while (!dev->stopped && !dev->mapram[0x3ff] && !dev->mapram[0x306] && !dev->mapram[0x307] && dev->mapram[0x304] == (uint8_t) (dev->mapram[0x305] - 1)) {
        pgc_sleep(dev);
    }

    if (dev->mapram[0x3ff] || dev->mapram[0x306]) {
        /* Reboot or cold restart. */
        pgc_reset(dev);
        return 0;
    }

    if (dev->mapram[0x307]) {
        /* Warm restart requested. */
        pgc_warm_reset(dev);
        return 0;
    }

    dev->mapram[0x200 + dev->mapram[0x304]] = val;
    dev->mapram[0x304]++;

    return 1;
}

/* As output_string, for the error buffer. */
static int
error_string(pgc_t *dev, const char *s)
{
    while (*s) {
        if (!error_byte(dev, *s))
            return 0;
        s++;
    }

    return 1;
}

/*
 * Read next byte from the input buffer.
 *
 * If no byte available will sleep until one is. Returns 0 if
 * a PGC reset has been triggered by a write to 0xC63FF.
 */
static int
input_byte(pgc_t *dev, uint8_t *result)
{
    /* If input buffer empty, wait for it to fill. */
    while (!dev->stopped && !dev->mapram[0x3ff] && !dev->mapram[0x306] && !dev->mapram[0x307] && (dev->mapram[0x300] == dev->mapram[0x301])) {
        pgc_sleep(dev);
    }

    if (dev->stopped)
        return 0;

    if (dev->mapram[0x3ff] || dev->mapram[0x306]) {
        /* Reboot or cold restart. */
        pgc_reset(dev);
        return 0;
    }

    if (dev->mapram[0x307]) {
        /* Warm restart requested. */
        pgc_warm_reset(dev);
        return 0;
    }

    *result = dev->mapram[dev->mapram[0x301]];
    dev->mapram[0x301]++;

    return 1;
}

/*
 * Read a byte and interpret as ASCII.
 *
 * Ignore control characters other than CR, LF or tab.
 */
static int
input_char(pgc_t *dev, char *result)
{
    uint8_t ch;

    while (1) {
        if (!dev->inputbyte(dev, &ch))
            return 0;

        ch &= 0x7f;
        if (ch == '\r' || ch == '\n' || ch == '\t' || ch >= ' ') {
            *result = toupper(ch);
            return 1;
        }
    }
}

/*
 * Read in the next command.
 *
 * This can be either as hex (1 byte) or ASCII (up to 6 characters).
 */
static int
read_command(pgc_t *dev)
{
    if (dev->stopped)
        return 0;

    if (dev->clcur)
        return pgc_clist_byte(dev, &dev->hex_command);

    if (dev->ascii_mode) {
        char ch;
        int  count = 0;

        while (count < 7) {
            if (dev->stopped)
                return 0;

            if (!input_char(dev, &ch))
                return 0;

            /* Beige: separators before a command are skipped (a quoted
               TEXT string leaves its line end, CR LF leaves the LF). */
            if (!count && is_whitespace(ch))
                continue;

            if (is_whitespace(ch)) {
                /* Pad to 6 characters */
                while (count < 6)
                    dev->asc_command[count++] = ' ';
                dev->asc_command[6] = 0;

                return 1;
            }
            dev->asc_command[count++] = toupper(ch);
        }

        return 1;
    }

    return dev->inputbyte(dev, &dev->hex_command);
}

/* Read in the next command and parse it. */
static int
parse_command(pgc_t *dev, const pgc_cmd_t **pcmd)
{
    char             match[7];

    *pcmd            = NULL;
    dev->hex_command = 0;
    memset(dev->asc_command, ' ', 6);
    dev->asc_command[6] = 0;

    if (!read_command(dev)) {
        /* PGC has been reset. */
        return 0;
    }

    /*
     * Scan the list of valid commands.
     *
     * dev->commands may be a subclass list (terminated with '*')
     * or the core list (terminated with '@')
     */
    for (const pgc_cmd_t *cmd = dev->commands; cmd->ascii[0] != '@'; cmd++) {
        /* End of subclass command list, chain to core. */
        if (cmd->ascii[0] == '*')
            cmd = dev->master;

        /* If in ASCII mode match on the ASCII command. */
        if (dev->ascii_mode && !dev->clcur) {
            sprintf(match, "%-6.6s", cmd->ascii);
            if (!strncmp(match, dev->asc_command, 6)) {
                *pcmd            = cmd;
                dev->hex_command = cmd->hex;
                break;
            }
        } else {
            /* Otherwise match on the hex command. */
            if (cmd->hex == dev->hex_command) {
                sprintf(dev->asc_command, "%-6.6s", cmd->ascii);
                *pcmd = cmd;
                break;
            }
        }
    }

    return 1;
}

/*
 * Beginning of a command list.
 *
 * Parse commands up to the next CLEND, storing
 * them (in hex form) in the named command list.
 */
static void
hndl_clbeg(pgc_t *dev)
{
    const pgc_cmd_t *cmd;
    uint8_t          param = 0;
    pgc_cl_t         cl;

    if (!pgc_param_byte(dev, &param))
        return;
    pgc_log("PGC: CLBEG(%i)\n", param);

    memset(&cl, 0x00, sizeof(pgc_cl_t));

    while (1) {
        if (!parse_command(dev, &cmd)) {
            /* PGC has been reset. */
            return;
        }
        if (!cmd) {
            pgc_error(dev, PGC_ERROR_OPCODE);
            return;
        } else if (dev->hex_command == 0x71) {
            /* CLEND */
            dev->clist[param] = cl;
            return;
        } else {
            if (!pgc_cl_append(&cl, dev->hex_command)) {
                pgc_error(dev, PGC_ERROR_OVERFLOW);
                return;
            }

            if (cmd->parser) {
                if (!(*cmd->parser)(dev, &cl, cmd->p))
                    return;
            }
        }
    }
}

static void
hndl_clend(UNUSED(pgc_t *dev))
{
    /* Should not happen outside a CLBEG. */
}

/*
 * Execute a command list.
 *
 * If one was already executing, remember
 * it so we can return to it afterwards.
 */
static void
hndl_clrun(pgc_t *dev)
{
    pgc_cl_t *clprev = dev->clcur;
    uint8_t   param  = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    dev->clcur         = &dev->clist[param];
    dev->clcur->rdptr  = 0;
    dev->clcur->repeat = 1;
    dev->clcur->chain  = clprev;
}

/* Execute a command list multiple times. */
static void
hndl_cloop(pgc_t *dev)
{
    pgc_cl_t *clprev = dev->clcur;
    uint8_t   param  = 0;
    int16_t   repeat = 0;

    if (!pgc_param_byte(dev, &param))
        return;
    if (!pgc_param_word(dev, &repeat))
        return;

    dev->clcur         = &dev->clist[param];
    dev->clcur->rdptr  = 0;
    dev->clcur->repeat = repeat;
    dev->clcur->chain  = clprev;
}

/* Read back a command list. */
static void
hndl_clread(pgc_t *dev)
{
    uint8_t  param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    for (uint32_t n = 0; n < dev->clist[param].wrptr; n++) {
        if (!pgc_result_byte(dev, dev->clist[param].list[n]))
            return;
    }
}

/* Delete a command list. */
static void
hndl_cldel(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    memset(&dev->clist[param], 0, sizeof(pgc_cl_t));
}

/*
 * Clear the image to a color. Both firmwares work in card coordinates and
 * ignore the viewport and the display mode: the IM-1024 fills the IMGSIZ
 * image (handler and FLOOD share a body), the PGC its fixed 480 rows. The
 * framebuffer can be taller than the image, so a raster-row loop would
 * clear rows the screen does not show.
 */
static void
hndl_clears(pgc_t *dev)
{
    uint8_t  param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    for (uint32_t y = 0; y < (uint32_t) dev->img_h; y++)
        memset(dev->vram + (dev->maxh - 1 - y) * dev->maxw, param, (size_t) dev->img_w);
}

/*
 * Fill the current viewport with a color, in replace mode, leaving the
 * current color alone (IBM PGC Technical Reference, "Flood"; the
 * IM-1024 firmware does the same). Unlike CLEARS it stops at the
 * viewport, so AutoCAD's driver uses it to scroll its command area.
 */
static void
hndl_flood(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    for (uint16_t y = dev->vp_y1; y <= dev->vp_y2; y++)
        for (uint16_t x = dev->vp_x1; x <= dev->vp_x2; x++)
            pgc_write_pixel(dev, x, y, param);
}

/*
 * CIRCLE draws a circle of the given radius around the current point,
 * filled when PRMFIL is set. The PGC draws nothing for a radius outside
 * -8191 to 8191 and reports it.
 */
static void
hndl_circle(pgc_t *dev)
{
    int32_t radius = 0;

    if (!pgc_param_coord(dev, &radius))
        return;

    pgc_log("PGC: CIRCLE %i\n", radius >> 16);

    if (radius > (8191 << 16) || radius < -(8191 << 16)) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    if (radius < 0)
        radius = -radius;

    pgc_draw_ellipse(dev, radius, radius);
}

/* Both corners are inclusive; filled under PRMFIL, outlined otherwise. */
static void
rect_draw(pgc_t *dev, int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    int16_t p;
    int16_t q;

    pgc_sto_raster(dev, &x0, &y0);
    pgc_sto_raster(dev, &x1, &y1);

    if (x0 > x1) {
        p  = x0;
        x0 = x1;
        x1 = p;
    }
    if (y0 > y1) {
        q  = y0;
        y0 = y1;
        y1 = q;
    }

    pgc_log("PGC: RECT (%i,%i) -> (%i,%i)\n", x0, y0, x1, y1);

    if (dev->fill_mode) {
        for (p = y0; p <= y1; p++)
            pgc_fill_line_r(dev, x0, x1, p);
    } else {
        p = dev->line_pattern;
        p = pgc_draw_line_r(dev, x0, y0, x1, y0, p);
        p = pgc_draw_line_r(dev, x1, y0, x1, y1, p);
        p = pgc_draw_line_r(dev, x1, y1, x0, y1, p);
        p = pgc_draw_line_r(dev, x0, y1, x0, y0, p);
    }
}

/* RECT takes the corner opposite the current point. */
static void
hndl_rect(pgc_t *dev)
{
    int32_t x1 = 0;
    int32_t y1 = 0;

    if (!pgc_param_coord(dev, &x1))
        return;
    if (!pgc_param_coord(dev, &y1))
        return;

    rect_draw(dev, dev->x >> 16, dev->y >> 16, x1 >> 16, y1 >> 16);
}

/*
 * RECTR takes that corner as an offset from the current point, which
 * does not move. AutoCAD's driver highlights a screen menu item and
 * erases a character cell with it.
 */
static void
hndl_rectr(pgc_t *dev)
{
    int16_t x0 = dev->x >> 16;
    int16_t y0 = dev->y >> 16;
    int32_t dx = 0;
    int32_t dy = 0;

    if (!pgc_param_coord(dev, &dx))
        return;
    if (!pgc_param_coord(dev, &dy))
        return;

    rect_draw(dev, x0, y0, x0 + (dx >> 16), y0 + (dy >> 16));
}

/*
 * The firmware's 16.16 divide. It shifts the divisor up to 16 significant
 * bits and divides by those alone, so the low bits of the quotient are not
 * an exact division. Overflow gives the firmware's 0x7fff.ffff.
 */
static uint32_t
pgc_fw_div(uint32_t num, uint32_t den)
{
    uint16_t hi    = num >> 16;
    uint16_t lo    = num & 0xffff;
    uint16_t dhi   = den >> 16;
    uint16_t dlo   = den & 0xffff;
    uint16_t sign  = dhi;
    uint16_t top;
    uint32_t n;
    uint32_t q;
    int      shift = 0;

    if (dhi & 0x8000) {
        dhi = -(dhi + (dlo != 0));
        dlo = -dlo;
    }
    if (hi & 0x8000) {
        sign ^= hi;
        hi = -(hi + (lo != 0));
        lo = -lo;
    }
    n = ((uint32_t) hi << 16) | lo;

    if (dhi) {
        do {
            shift++;
            top = dhi >> 15;
            dhi = (dhi << 1) | (dlo >> 15);
            dlo <<= 1;
        } while (((dhi >> 15) ^ top) == 0);

        if (!dhi || (n / dhi) > 0xffff)
            return 0x7fffffff;
        q = n / dhi;
        n = ((q << 16) | (((n % dhi) << 16) / dhi)) >> (16 - shift);
    } else {
        if (dlo <= hi)
            return 0x7fffffff;
        while (!(dlo & 0x8000)) {
            shift++;
            dlo <<= 1;
        }
        q = n / dlo;
        n = ((q << 16) | (((n % dlo) << 16) / dlo)) << shift;
    }

    return (sign & 0x8000) ? -n : n;
}

static void
text_span(pgc_t *dev, int x, int w, int y)
{
    for (int i = 0; i < w; i++)
        pgc_plot(dev, x + i, y);
}

/*
 * One inked cell of a glyph, drawn downward from the pen at the cell's top
 * left: pen_h rows, each a full pen_w span or spans of the width table's
 * entry against the left and/or right edge of the cell. 1 to 4 are wedges,
 * 5 and 6 chevrons, 14 and 15 notches; the other codes draw nothing. Every
 * draw mode, clipped or not, draws these same spans.
 */
static void
text_ink(pgc_t *dev, int prim, int x, int y, int pen_w, int pen_h, const uint8_t *wtab)
{
    int half = pen_h >> 1;
    int rest = (pen_h + 1) >> 1;

    for (int k = 0; k < pen_h; k++) {
        int idx   = 0;
        int left  = 1;
        int right = 0;

        switch (prim) {
            case 1:
                idx = k + 1;
                break;
            case 2:
                idx = pen_h - k;
                break;
            case 3:
                idx   = k + 1;
                left  = 0;
                right = 1;
                break;
            case 4:
                idx   = pen_h - k;
                left  = 0;
                right = 1;
                break;
            case 5:
            case 6:
                if (k < half)
                    idx = pen_h - k;
                else
                    idx = pen_h - half + !(pen_h & 1) + (k - half);
                left  = (prim == 6);
                right = (prim == 5);
                break;
            case 9:
                break;
            case 14:
                if (k < half) {
                    idx   = k + 1;
                    right = 1;
                }
                break;
            case 15:
                if (k >= rest) {
                    idx   = half - (k - rest);
                    right = 1;
                }
                break;
            default:
                return;
        }

        if (idx == 0) {
            text_span(dev, x, pen_w, y - k);
            continue;
        }
        if (left)
            text_span(dev, x, wtab[idx], y - k);
        if (right)
            text_span(dev, x + pen_w - wtab[idx], wtab[idx], y - k);
    }
}

/* Beige: one byte as it comes, from the running command list or the ring. */
static int
pgc_raw_byte(pgc_t *dev, uint8_t *val)
{
    if (dev->clcur)
        return pgc_clist_byte(dev, val);

    return dev->inputbyte(dev, val);
}

/*
 * Beige: the string of TEXT and TEXTP, read byte by byte whatever the mode
 * (both firmware handlers, F025:B485 and F025:C3A0): separators before it
 * are skipped, then a " or ' opens a string that runs to the same quote;
 * any other character starts one that runs to the next separator. Past
 * PGC_TEXT_MAX characters TEXT stops with "Too long" (the rest is read as
 * commands), TEXTP raises it once and reads on to the end of the string.
 * With cl, the bytes are only kept in the command list being built.
 */
#define PGC_TEXT_MAX 640

static int
pgc_text_keep(pgc_t *dev, uint8_t *buf, unsigned *count, uint8_t ch, int stop_long, int *toolong)
{
    if (*count < PGC_TEXT_MAX) {
        buf[(*count)++] = ch;
        return 1;
    }
    if (!*toolong) {
        pgc_error(dev, PGC_ERROR_TOOLONG);
        *toolong = 1;
        if (stop_long)
            return 0;
    }
    return 1;
}

static int
pgc_text_string(pgc_t *dev, uint8_t *buf, unsigned *count, int stop_long, pgc_cl_t *cl)
{
    uint8_t ch;
    uint8_t delim;
    int     toolong = 0;

    *count = 0;
    do {
        if (!pgc_raw_byte(dev, &ch))
            return 0;
        if (cl && !pgc_cl_append(cl, ch))
            goto overflow;
    } while (is_whitespace(ch));

    delim = ((ch == '"') || (ch == '\'')) ? ch : 0;
    if (!delim && !cl && !pgc_text_keep(dev, buf, count, ch, stop_long, &toolong))
        return 0;

    for (;;) {
        if (!pgc_raw_byte(dev, &ch))
            return 0;
        if (cl && !pgc_cl_append(cl, ch))
            goto overflow;
        if (delim ? (ch == delim) : is_whitespace(ch))
            return 1;
        if (!cl && !pgc_text_keep(dev, buf, count, ch, stop_long, &toolong))
            return 0;
    }

overflow:
    pgc_error(dev, PGC_ERROR_OVERFLOW);
    return 0;
}

/* Beige: TEXT and TEXTP keep their string in a command list as it came. */
static int
parse_text_string(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    unsigned count;

    return pgc_text_string(dev, NULL, &count, 0, cl);
}

/*
 * Beige: TANGLE steps from one character to the next (F025:B1D6, run again
 * by TSIZE and WINDOW). The step is not a rotation of the advance: up to
 * 56 degrees from the X axis the X step stays the advance and the Y step is
 * 1.5 advances (the cell's 12 by 8) times tan/1.5, from a byte table; past
 * that the Y step stays 1.5 advances and X is its share, 1.5 advances over
 * the tangent. So the cells always just touch along the axis nearer the
 * angle. The tables are the ROM's (F025:B050 and F025:B089).
 */
static const uint8_t pgc_tan_lo[57] = {
    0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33, 36, 39, 43, 46, 49, 52, 55, 59,
    62, 66, 69, 72, 76, 80, 83, 87, 91, 95, 99, 103, 107, 111, 115, 120, 124, 129, 133, 138,
    143, 148, 154, 159, 165, 171, 177, 183, 190, 196, 203, 211, 218, 226, 235, 244, 254
};
static const uint8_t pgc_tan_hi[35] = {
    0, 7, 13, 20, 27, 34, 40, 47, 54, 61, 68, 75, 82, 89, 96, 103, 110, 117, 125, 132,
    140, 147, 155, 163, 171, 179, 187, 196, 204, 213, 222, 231, 240, 249, 255
};

static int
text_scale(int v, uint8_t t)
{
    return (int) (((uint32_t) (uint16_t) v * ((uint32_t) t << 8) + 0x8000) >> 16);
}

static void
text_step(int angle, int adv, int up, int *sx, int *sy)
{
    int x = adv;
    int y = up;
    int a = angle;

    if (a <= 90) {
        if (a <= 56)
            y = text_scale(y, pgc_tan_lo[a]);
        else
            x = text_scale(x, pgc_tan_hi[90 - a]);
    } else if (a <= 180) {
        a -= 90;
        if (a <= 34)
            x = -text_scale(x, pgc_tan_hi[a]);
        else {
            y = text_scale(y, pgc_tan_lo[90 - a]);
            x = -x;
        }
    } else if (a <= 270) {
        a -= 180;
        if (a <= 56) {
            y = -text_scale(y, pgc_tan_lo[a]);
            x = -x;
        } else {
            x = -text_scale(x, pgc_tan_hi[90 - a]);
            y = -y;
        }
    } else {
        a -= 270;
        if (a <= 34) {
            x = text_scale(x, pgc_tan_hi[a]);
            y = -y;
        } else
            y = -text_scale(y, pgc_tan_lo[90 - a]);
    }

    *sx = x;
    *sy = y;
}

/*
 * TEXT draws a string in the card's own font, justified about the current
 * point by TJUST and sized by TSIZE. The card holds the face as stroke
 * programs whose pen steps across the 8 by 12 cell by the size, inking
 * one shape per cell; the size is the distance from one character to the
 * next, and the justification box is that distance for all but the last
 * character plus the 7-wide figure.
 *
 * TSIZE is in window coordinates, so every PEL size here is its product
 * with the window scale: the firmware works them out in the TSIZE handler
 * and the WINDOW handler re-runs that block when the mapping moves.
 *
 * Beige: each character is placed one TANGLE step on from the last, the
 * figure itself upright, and TJUST places the box the steps span (F025:B485).
 */
static void
hndl_text(pgc_t *dev)
{
    uint8_t  buf[PGC_TEXT_MAX];
    uint8_t  wtab[49];
    unsigned count = 0;
    int16_t  x0;
    int16_t  y0;
    double   size;
    int      adv;
    int      up;
    int      sx;
    int      sy;
    int      span;
    int      pen_x;
    int      pen_y;
    int      fig_w;
    int      fig_h;
    int      width;

    if (!pgc_text_string(dev, buf, &count, 1, NULL))
        return;

    pgc_log("PGC: TEXT (%i chars)\n", count);

    if (count == 0)
        return;

    /* The character advance and figure, in raster PELs. */
    size  = dev->tsize / 65536.0;
    adv   = (int) floor(size * dev->win_sc_x + 0.5);
    fig_w = (int) floor(size * PGC_GLYPH_W / PGC_CELL_W * dev->win_sc_x + 0.5);
    fig_h = (int) floor(size * PGC_ASCENT / PGC_CELL_W * dev->win_sc_y + 0.5);
    if (adv < 1)
        return;

    /* The pen steps whole PELs, and stops at 255 across and 48 down. */
    pen_x = adv / PGC_CELL_W;
    if (pen_x > 255)
        pen_x = 255;
    pen_y = (int) floor(pen_x * (dev->win_sc_y / dev->win_sc_x) + 0.5);
    if (pen_y > 48)
        pen_y = 48;

    /* Below one whole PEL per step there is no room for the face, and
       the card draws each character as its filled figure instead. */
    if (pen_x >= 1 && pen_y >= 1) {
        fig_w = pen_x * PGC_GLYPH_W;
        fig_h = pen_y * PGC_ASCENT;
    }

    /* Beige: the step to the next character, by TANGLE; Y is 1.5 advances
       in Y PELs, rounded once (F025:B433). */
    up = (int) floor(size * 1.5 * dev->win_sc_y + 0.5);
    text_step(dev->tangle, adv, up, &sx, &sy);

    x0 = dev->x >> 16;
    y0 = dev->y >> 16;

    pgc_sto_raster(dev, &x0, &y0);

    /* x0 is the first character's left edge: the others are to its right
       when the step goes right, to its left when it goes left. */
    span  = (int) (count - 1) * abs(sx);
    width = span + fig_w;
    if (sx >= 0) {
        if (dev->tjust_h == 2)
            x0 -= width / 2;
        else if (dev->tjust_h == 3)
            x0 -= width - 1;
    } else {
        if (dev->tjust_h == 1)
            x0 += span;
        else if (dev->tjust_h == 2)
            x0 += (width + 1) / 2 - fig_w;
        else
            x0 -= fig_w - 1;
    }

    /* y0 is the first character's top row, the others above or below. */
    span = (int) (count - 1) * abs(sy);
    if (sy >= 0) {
        if (dev->tjust_v == 1)
            y0 += fig_h - 1;
        else if (dev->tjust_v == 2)
            y0 += fig_h - (span + fig_h) / 2;
        else
            y0 -= span;
    } else {
        if (dev->tjust_v == 1)
            y0 += span + fig_h - 1;
        else if (dev->tjust_v == 2)
            y0 += span + fig_h - (span + fig_h) / 2;
    }

    /* One width per pen row, stepping by x scale / y scale from half a
       step past 1; the card keeps the low byte, and an entry of 0 draws
       nothing here where the card's loops would wrap. */
    if (pen_x >= 1 && pen_y >= 1) {
        uint32_t r   = pgc_fw_div(dev->win_fx_x, dev->win_fx_y);
        uint32_t acc = (r >> 1) + 0x10000;

        for (int i = 1; i <= pen_y; i++) {
            wtab[i] = (acc >> 16) & 0xff;
            acc += r;
        }
    }

    for (unsigned n = 0; n < count; n++) {
        if (pen_x < 1 || pen_y < 1) {
            for (int y = 0; y < fig_h; y++)
                for (int x = 0; x < fig_w; x++)
                    pgc_plot(dev, x0 + x, y0 - y);

            x0 += sx;
            y0 += sy;
            continue;
        }

        for (int y = 0; y < PGC_CELL_H; y++) {
            uint32_t row = pgc_font[buf[n]][y];

            for (int x = 0; x < PGC_CELL_W; x++) {
                int prim = (row >> ((PGC_CELL_W - 1 - x) * 4)) & 0x0f;

                if (prim)
                    text_ink(dev, prim, x0 + x * pen_x, y0 - y * pen_y, pen_x, pen_y, wtab);
            }
        }

        x0 += sx;
        y0 += sy;
    }
}

/* Beige: the shared memory TDEFIN characters and command lists come from. */
static int
pgc_tdef_bytes(const pgc_t *dev, int n)
{
    if (!dev->tdef[n])
        return 0;

    return ((dev->tdef_w[n] * dev->tdef_h[n] + 7) >> 3) + 2;
}

static int32_t
pgc_free_mem(const pgc_t *dev)
{
    int32_t free_mem = 0x6400;

    for (int i = 0; i < 256; i++)
        free_mem -= dev->clist[i].wrptr + pgc_tdef_bytes(dev, i);

    return free_mem;
}

/*
 * Beige: TDEFIN stores a character for TEXTP (F025:C690). Its rows come top
 * row first, each PEL a bit from the left, most significant bit first; in hex
 * each row starts a new byte, in ASCII every PEL is a 0 or a 1. The
 * Technical Reference has the bottom row first and its hex example ('b', 5
 * wide) right-aligned in each byte; the firmware stores the rows in the
 * order they come and TEXTP draws the first one on top, from bit 7.
 * A size of 0 deletes the character. The card keeps it packed, two bytes
 * of size ahead, in the 6400h bytes it shares with the command lists:
 * without room (counting what the old shape frees) it raises "Memory",
 * reads the shape and keeps the old one. A PEL other than 0 or 1 deletes
 * the character and raises a range error.
 */
static int
tdefin_row_bits(pgc_t *dev, int w, uint8_t *row, int hex)
{
    uint8_t v = 0;

    for (int i = 0; i < w; i++) {
        if (hex) {
            if (!(i & 7) && !pgc_param_byte(dev, &v))
                return 0;
            row[i] = (v >> (7 - (i & 7))) & 1;
        } else {
            if (!pgc_param_byte(dev, &v))
                return 0;
            if (v > 1)
                return -1;
            row[i] = v;
        }
    }

    return 1;
}

static void
hndl_tdefin(pgc_t *dev)
{
    uint8_t  n;
    uint8_t  w;
    uint8_t  h;
    uint8_t *shape;
    int      keep;
    int      hex = !dev->ascii_mode || (dev->clcur != NULL);

    if (!pgc_param_byte(dev, &n) || !pgc_param_byte(dev, &w) || !pgc_param_byte(dev, &h))
        return;

    if (!w || !h) {
        free(dev->tdef[n]);
        dev->tdef[n] = NULL;
        return;
    }

    keep = (pgc_free_mem(dev) + pgc_tdef_bytes(dev, n)) > (((w * h + 7) >> 3) + 2);
    if (!keep)
        pgc_error(dev, PGC_ERROR_MEMORY);

    shape = (uint8_t *) malloc(w * h);
    if (!shape)
        return;

    for (int y = 0; y < h; y++) {
        int ret = tdefin_row_bits(dev, w, &shape[y * w], hex);

        if (ret == 0) {
            free(shape);
            return;
        }
        if (ret < 0) {
            free(shape);
            free(dev->tdef[n]);
            dev->tdef[n] = NULL;
            pgc_error(dev, PGC_ERROR_RANGE);
            return;
        }
    }

    if (!keep) {
        free(shape);
        return;
    }

    free(dev->tdef[n]);
    dev->tdef[n]   = shape;
    dev->tdef_w[n] = w;
    dev->tdef_h[n] = h;
}

/* A command list keeps the shape in the hex form, as the firmware does. */
static int
parse_tdefin(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    uint8_t p[3];
    uint8_t row[256];

    for (int i = 0; i < 3; i++) {
        if (!pgc_param_byte(dev, &p[i]))
            return 0;
        if (!pgc_cl_append(cl, p[i]))
            goto overflow;
    }

    if (!p[1] || !p[2])
        return 1;

    for (int y = 0; y < p[2]; y++) {
        int ret = tdefin_row_bits(dev, p[1], row, !dev->ascii_mode);

        if (ret == 0)
            return 0;
        if (ret < 0) {
            pgc_error(dev, PGC_ERROR_RANGE);
            return 0;
        }
        for (int x = 0; x < p[1]; x += 8) {
            uint8_t v = 0;

            for (int b = 0; (b < 8) && ((x + b) < p[1]); b++)
                v |= row[x + b] << (7 - b);
            if (!pgc_cl_append(cl, v))
                goto overflow;
        }
    }

    return 1;

overflow:
    pgc_error(dev, PGC_ERROR_OVERFLOW);
    return 0;
}

/*
 * Beige: TEXTP draws a string in the TDEFIN characters (F025:C3A0). The
 * Technical Reference has it sized by TSIZE and turned by TANGLE; the
 * firmware does neither: each character is drawn PEL for PEL, the next one
 * starting where it ends, along X. Characters with no shape are left out.
 * TJUST moves the string left by half or all of its width, and puts each
 * character's top row its height (bottom), half of it (centre) or nothing
 * (top) above the current point.
 */
static void
hndl_textp(pgc_t *dev)
{
    uint8_t  buf[PGC_TEXT_MAX];
    unsigned count = 0;
    int16_t  x0;
    int16_t  y0;
    int      total = 0;

    if (!pgc_text_string(dev, buf, &count, 0, NULL))
        return;

    pgc_log("PGC: TEXTP (%i chars)\n", count);

    for (unsigned i = 0; i < count; i++)
        if (dev->tdef[buf[i]])
            total += dev->tdef_w[buf[i]];
    if (!total)
        return;

    x0 = dev->x >> 16;
    y0 = dev->y >> 16;
    pgc_sto_raster(dev, &x0, &y0);

    if (dev->tjust_h == 2)
        x0 -= total / 2;
    else if (dev->tjust_h == 3)
        x0 -= total;

    for (unsigned i = 0; i < count; i++) {
        const uint8_t *shape = dev->tdef[buf[i]];
        int            w     = dev->tdef_w[buf[i]];
        int            h     = dev->tdef_h[buf[i]];
        int            top   = y0;

        if (!shape)
            continue;

        if (dev->tjust_v == 1)
            top += h;
        else if (dev->tjust_v == 2)
            top += h / 2;

        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (shape[y * w + x])
                    pgc_plot(dev, x0 + x, top - y);

        x0 += w;
    }
}

/* Beige: TANGLE takes any angle and keeps it as 0 to 360 (F025:AFDA). */
static void
hndl_tangle(pgc_t *dev)
{
    int16_t a;

    if (!pgc_param_word(dev, &a))
        return;

    if (a > 0)
        dev->tangle = ((a - 1) % 360) + 1;
    else
        dev->tangle = ((a % 360) + 360) % 360;
}

/*
 * AREABC fills outward from the current point in the current color
 * until it reaches pixels of the boundary color or the edge of the
 * viewport. The seen map keeps the fill finite in the drawing modes
 * where a written pixel does not come back as the fill color.
 */
static void
pgc_area_fill(pgc_t *dev, int16_t x0, int16_t y0, int to_boundary, uint8_t ref)
{
    static const int nx[4] = { 1, -1, 0, 0 };
    static const int ny[4] = { 0, 0, 1, -1 };
    uint8_t         *seen;
    uint32_t        *stack;
    uint32_t         sp  = 0;
    uint32_t         cap = 4096;
    uint32_t         cells;

    cells = (uint32_t) dev->maxw * dev->maxh;
    seen  = (uint8_t *) calloc(cells, 1);
    stack = (uint32_t *) malloc(cap * sizeof(uint32_t));
    if (!seen || !stack) {
        free(seen);
        free(stack);
        pgc_error(dev, PGC_ERROR_MEMORY);
        return;
    }

    seen[(uint32_t) y0 * dev->maxw + x0] = 1;
    stack[sp++]                          = ((uint32_t) y0 << 16) | (uint16_t) x0;

    while (sp) {
        uint32_t cell = stack[--sp];
        uint16_t x    = cell & 0xffff;
        uint16_t y    = cell >> 16;

        pgc_plot(dev, x, y);

        for (uint8_t n = 0; n < 4; n++) {
            int      px = x + nx[n];
            int      py = y + ny[n];
            uint32_t idx;

            if (px < dev->vp_x1 || px > dev->vp_x2 || py < dev->vp_y1 || py > dev->vp_y2)
                continue;

            /* Beige: PELs are read under FILMSK and MASK; AREABC stops at the boundary color,
               AREA at any color but the one it started on. */
            idx = (uint32_t) py * dev->maxw + px;
            if (seen[idx] || (((pgc_read_pixel(dev, px, py) & dev->fill_mask) == ref) == !!to_boundary))
                continue;

            if (sp == cap) {
                uint32_t *grown = (uint32_t *) realloc(stack, cap * 2 * sizeof(uint32_t));

                if (!grown) {
                    pgc_error(dev, PGC_ERROR_MEMORY);
                    free(stack);
                    free(seen);
                    return;
                }

                stack = grown;
                cap *= 2;
            }

            seen[idx]   = 1;
            stack[sp++] = ((uint32_t) py << 16) | (uint16_t) px;
        }
    }

    free(stack);
    free(seen);
}

static void
hndl_areabc(pgc_t *dev)
{
    uint8_t bcolor = 0;
    int16_t x0     = dev->x >> 16;
    int16_t y0     = dev->y >> 16;

    if (!pgc_param_byte(dev, &bcolor))
        return;

    pgc_log("PGC: AREABC(%i)\n", bcolor);

    if (bcolor == dev->color) {
        pgc_error(dev, PGC_ERROR_AREA);
        return;
    }

    pgc_sto_raster(dev, &x0, &y0);
    if (x0 < dev->vp_x1 || x0 > dev->vp_x2 || y0 < dev->vp_y1 || y0 > dev->vp_y2)
        return;

    pgc_area_fill(dev, x0, y0, 1, bcolor & dev->fill_mask & dev->plane_mask);
}

/* Select drawing color. */
static void
hndl_color(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: COLOR(%i)\n", param);
    dev->color = param;
}

/*
 * Set drawing mode.
 *
 * 0 => Draw
 * 1 => Invert
 */
static void
hndl_linfun(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: LINFUN(%i)\n", param);
    if (param < 2)
        dev->draw_mode = param;
    else
        pgc_error(dev, PGC_ERROR_RANGE);
}

/* Set the line drawing pattern. */
static void
hndl_linpat(pgc_t *dev)
{
    uint16_t param = 0;

    if (!pgc_param_word(dev, (int16_t *) &param))
        return;

    pgc_log("PGC: LINPAT(0x%04x)\n", param);
    dev->line_pattern = param;
}

/* Set the polygon fill mode (0=hollow, 1=filled, 2=fast fill). */
static void
hndl_prmfil(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: PRMFIL(%i)\n", param);
    if (param < 3)
        dev->fill_mode = param;
    else
        pgc_error(dev, PGC_ERROR_RANGE);
}

/* Set the 2D drawing position. */
static void
hndl_move(pgc_t *dev)
{
    int32_t x = 0;
    int32_t y = 0;

    if (!pgc_param_coord(dev, &x))
        return;
    if (!pgc_param_coord(dev, &y))
        return;

    pgc_log("PCG: MOVE %x.%04x,%x.%04x\n",
            HWORD(x), LWORD(x), HWORD(y), LWORD(y));
    dev->x = x;
    dev->y = y;
}

/*
 * DRAW draws a line from the current point to the point given and leaves
 * the current point there. IBM Tech Ref p.108 gives the opcode as 28; the
 * worked example on that page prints 20, but the shipping PGC drivers send
 * 28 and the example's own parameter bytes are correct, so the example's
 * opcode byte is a misprint.
 */
static void
hndl_draw(pgc_t *dev)
{
    int32_t x = 0;
    int32_t y = 0;

    if (!pgc_param_coord(dev, &x))
        return;
    if (!pgc_param_coord(dev, &y))
        return;

    pgc_log("PGC: DRAW %x.%04x,%x.%04x\n",
            HWORD(x), LWORD(x), HWORD(y), LWORD(y));

    pgc_draw_line(dev, dev->x, dev->y, x, y, dev->line_pattern);

    dev->x = x;
    dev->y = y;
}

/* Relative move (2D). */
static void
hndl_mover(pgc_t *dev)
{
    int32_t x = 0;
    int32_t y = 0;

    if (!pgc_param_coord(dev, &x))
        return;
    if (!pgc_param_coord(dev, &y))
        return;

    dev->x += x;
    dev->y += y;
}

/* Given raster coordinates, find the matching address in PGC video RAM. */
uint8_t *
pgc_vram_addr(pgc_t *dev, int16_t x, int16_t y)
{
    int offset;

    /* We work from the bottom left-hand corner. */
    if (y < 0 || (uint32_t) y >= dev->maxh || x < 0 || (uint32_t) x >= dev->maxw)
        return NULL;

    offset = (dev->maxh - 1 - y) * (dev->maxw) + x;
    pgc_log("PGC: vram_addr(x=%i,y=%i) = %i\n", x, y, offset);

    if (offset < 0 || (uint32_t) offset >= (dev->maxw * dev->maxh))
        return NULL;

    return &dev->vram[offset];
}

/*
 * Write a screen pixel.
 * X and Y are raster coordinates, ink is the value to write.
 */
void
pgc_write_pixel(pgc_t *dev, uint16_t x, uint16_t y, uint8_t ink)
{
    uint8_t *vram;

    /* Suppress out-of-range writes; clip to viewport. */
    if (x < dev->vp_x1 || x > dev->vp_x2 || x >= dev->maxw || y < dev->vp_y1 || y > dev->vp_y2 || y >= dev->maxh) {
        pgc_log("PGC: write_pixel clipped: (%i,%i) "
                "vp_x1=%i vp_y1=%i vp_x2=%i vp_y2=%i "
                "ink=0x%02x\n",
                x, y, dev->vp_x1, dev->vp_y1, dev->vp_x2, dev->vp_y2, ink);
        return;
    }

    vram = pgc_vram_addr(dev, x, y);
    if (vram)
        *vram = (*vram & ~dev->plane_mask) | (ink & dev->plane_mask); /* Beige: MASK */
}

/* Read a screen pixel (x and y are raster coordinates). */
uint8_t
pgc_read_pixel(pgc_t *dev, uint16_t x, uint16_t y)
{
    const uint8_t *vram;

    /* Suppress out-of-range reads. */
    if (x >= dev->maxw || y >= dev->maxh)
        return 0;

    vram = pgc_vram_addr(dev, x, y);
    if (vram)
        return *vram & dev->plane_mask; /* Beige: masked planes read 0 */

    return 0;
}

/*
 * Plot a point in the current color and draw mode. Raster coordinates.
 *
 * FIXME: this should be overloaded by clones if they support
 *        modes other than WRITE and INVERT, like the IM-1024.
 */
void
pgc_plot(pgc_t *dev, uint16_t x, uint16_t y)
{
    uint8_t *vram;
    uint8_t  ink;

    /* Only allow plotting within the current viewport. */
    if (x < dev->vp_x1 || x > dev->vp_x2 || x >= dev->maxw || y < dev->vp_y1 || y > dev->vp_y2 || y >= dev->maxh) {
        pgc_log("PGC: plot clipped: (%i,%i) %i <= x <= %i; %i <= y <= %i; "
                "mode=%i ink=0x%02x\n",
                x, y,
                dev->vp_x1, dev->vp_x2, dev->vp_y1, dev->vp_y2,
                dev->draw_mode, dev->color);
        return;
    }

    vram = pgc_vram_addr(dev, x, y);
    if (!vram)
        return;

    /* Beige: only the planes MASK enables are written. */
    switch (dev->draw_mode) {
        default:
        case 0: /* WRITE */
            ink = dev->color;
            break;

        case 1: /* INVERT */
            ink = *vram ^ 0xff;
            break;

        case 2: /* XOR color */
            // FIXME: see notes
            ink = *vram ^ dev->color;
            break;

        case 3: /* AND color */
            // FIXME: see notes
            ink = *vram & dev->color;
            break;
    }
    *vram = (*vram & ~dev->plane_mask) | (ink & dev->plane_mask);
}

/*
 * Draw a line (using raster coordinates).
 *
 * Bresenham's Algorithm from:
 *  <https://rosettacode.org/wiki/Bitmap/Bresenham%27s_line_algorithm#C>
 *
 * The line pattern mask to use is passed in. Return value is the
 * line pattern mask, rotated by the number of points drawn.
 */
uint16_t
pgc_draw_line_r(pgc_t *dev, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t linemask)
{
    int32_t dx;
    int32_t dy;
    int32_t sx;
    int32_t sy;
    int32_t err;
    int32_t e2;

    dx  = abs(x1 - x0);
    dy  = abs(y1 - y0);
    sx  = (x0 < x1) ? 1 : -1;
    sy  = (y0 < y1) ? 1 : -1;
    err = (dx > dy ? dx : -dy) / 2;

    for (;;) {
        if (linemask & 0x8000) {
            pgc_plot(dev, x0, y0);
            linemask = (linemask << 1) | 1;
        } else
            linemask = (linemask << 1);

        if (x0 == x1 && y0 == y1)
            break;

        e2 = err;
        if (e2 > -dx) {
            err -= dy;
            x0 += sx;
        }
        if (e2 < dy) {
            err += dx;
            y0 += sy;
        }
    }

    return linemask;
}

/* Draw a line (using PGC fixed-point coordinates). */
uint16_t
pgc_draw_line(pgc_t *dev, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t linemask)
{
    pgc_log("pgc_draw_line: (%i,%i) to (%i,%i)\n",
            x0 >> 16, y0 >> 16, x1 >> 16, y1 >> 16);

    /* Convert from PGC fixed-point to device coordinates */
    x0 >>= 16;
    y0 >>= 16;
    pgc_ito_raster(dev, &x0, &y0);

    x1 >>= 16;
    y1 >>= 16;
    pgc_ito_raster(dev, &x1, &y1);

    return pgc_draw_line_r(dev, x0, y0, x1, y1, linemask);
}

/*
 * Draw a horizontal line in the current fill pattern
 * (using raster coordinates).
 */
void
pgc_fill_line_r(pgc_t *dev, int32_t x0, int32_t x1, int32_t y0)
{
    int32_t mask = 0x8000 >> (x0 & 0x0f);
    int32_t x;

    if (x0 > x1) {
        x  = x1;
        x1 = x0;
        x0 = x;
    }

    for (x = x0; x <= x1; x++) {
        if (dev->fill_pattern[y0 & 0x0F] & mask)
            pgc_plot(dev, x, y0);
        mask = mask >> 1;
        if (mask == 0)
            mask = 0x8000;
    }
}

/* For sorting polygon nodes. */
static int
compare_double(const void *a, const void *b)
{
    const double *da = (const double *) a;
    const double *db = (const double *) b;

    if (*da < *db)
        return 1;
    if (*da > *db)
        return -1;

    return 0;
}

/* Draw a filled polygon (using PGC fixed-point coordinates). */
void
pgc_fill_polygon(pgc_t *dev, unsigned corners, int32_t *x, int32_t *y)
{
    double  *nodex;
    double  *dx;
    double  *dy;
    unsigned nodes;
    unsigned i;
    unsigned j;
    double   ymin;
    double   ymax;

    pgc_log("PGC: fill_polygon(%i corners)\n", corners);

    if (!x || !y || (corners < 2))
        return; /* Degenerate polygon */

    nodex = (double *) calloc(corners, sizeof(double));
    dx    = (double *) calloc(corners, sizeof(double));
    dy    = (double *) calloc(corners, sizeof(double));
    if (!nodex || !dx || !dy) {
        if (nodex) {
            free(nodex);
            nodex = NULL;
        }
        if (dx) {
            free(dx);
            dx = NULL;
        }
        if (dy) {
            free(dy);
            dy = NULL;
        }
        return;
    }

    ymin = ymax = y[0] / 65536.0;
    for (unsigned int n = 0; n < corners; n++) {
        /* Convert from PGC fixed-point to native floating-point. */
        dx[n] = x[n] / 65536.0;
        dy[n] = y[n] / 65536.0;

        if (dy[n] < ymin)
            ymin = dy[n];
        if (dy[n] > ymax)
            ymax = dy[n];
    }

    /* Polygon fill. Based on <http://alienryderflex.com/polygon_fill/> */
    /* For each row, work out where the polygon lines intersect with
     * that row. */
    for (double ypos = ymin; ypos <= ymax; ypos++) {
        nodes = 0;
        j     = corners - 1;
        for (i = 0; i < corners; i++) {
            if ((dy[i] < ypos && dy[j] >= ypos) || (dy[j] < ypos && dy[i] >= ypos)) /* Line crosses */ {
                nodex[nodes++] = dx[i] + (ypos - dy[i]) / (dy[j] - dy[i]) * (dx[j] - dx[i]);
            }
            j = i;
        }

        /* Sort the intersections. */
        if (nodes)
            qsort(nodex, nodes, sizeof(double), compare_double);

        /* And fill between them. */
        for (i = 0; i < nodes; i += 2) {
            int16_t x1 = (int16_t) nodex[i];
            int16_t x2 = (int16_t) nodex[i + 1];
            int16_t y1 = (int16_t) ypos;
            int16_t y2 = (int16_t) ypos;
            pgc_sto_raster(dev, &x1, &y1);
            pgc_sto_raster(dev, &x2, &y2);
            pgc_fill_line_r(dev, x1, x2, y1);
        }
    }

    free(nodex);
    free(dx);
    free(dy);
}

/* Draw a filled ellipse (using PGC fixed-point coordinates). */
void
pgc_draw_ellipse(pgc_t *dev, int32_t x, int32_t y)
{
    /* Convert from PGC fixed-point to native floating-point. */
    double  h  = y / 65536.0;
    double  w  = x / 65536.0;
    double  y0 = dev->y / 65536.0;
    double  x0 = dev->x / 65536.0;
    double  x1;
    double  xlast    = 0.0;
    int16_t linemask = dev->line_pattern;

    pgc_log("PGC: ellipse(color=%i drawmode=%i fill=%i)\n",
            dev->color, dev->draw_mode, dev->fill_mode);

    pgc_dto_raster(dev, &x0, &y0);

    for (double ypos = 0; ypos <= h; ypos++) {
        if (ypos == 0) {
            if (dev->fill_mode)
                pgc_fill_line_r(dev, (uint16_t) (x0 - w),
                                (uint16_t) (x0 + w), (uint16_t) y0);
            if (linemask & 0x8000) {
                pgc_plot(dev, (uint16_t) (x0 + w), (uint16_t) y0);
                pgc_plot(dev, (uint16_t) (x0 - w), (uint16_t) y0);
                linemask = (linemask << 1) | 1;
            } else
                linemask = linemask << 1;

            xlast = w;
        } else {
            x1 = sqrt((h * h) - (ypos * ypos)) * w / h;

            if (dev->fill_mode) {
                pgc_fill_line_r(dev, (uint16_t) (x0 - x1),
                                (uint16_t) (x0 + x1),
                                (uint16_t) (y0 + ypos));
                pgc_fill_line_r(dev, (uint16_t) (x0 - x1),
                                (uint16_t) (x0 + x1),
                                (uint16_t) (y0 - ypos));
            }

            /* Draw border. */
            for (double xpos = xlast; xpos >= x1; xpos--) {
                if (linemask & 0x8000) {
                    pgc_plot(dev, (uint16_t) (x0 + xpos),
                             (uint16_t) (y0 + ypos));
                    pgc_plot(dev, (uint16_t) (x0 - xpos),
                             (uint16_t) (y0 + ypos));
                    pgc_plot(dev, (uint16_t) (x0 + xpos),
                             (uint16_t) (y0 - ypos));
                    pgc_plot(dev, (uint16_t) (x0 - xpos),
                             (uint16_t) (y0 - ypos));
                    linemask = (linemask << 1) | 1;
                } else
                    linemask = linemask << 1;
            }

            xlast = x1;
        }
    }
}

/* Handle the ELIPSE (sic) command. */
static void
hndl_ellipse(pgc_t *dev)
{
    int32_t x = 0;
    int32_t y = 0;

    if (!pgc_param_coord(dev, &x))
        return;
    if (!pgc_param_coord(dev, &y))
        return;

    pgc_draw_ellipse(dev, x, y);
}

/* Beige: MASK sets the bit-plane mask: planes with a 0 are neither written nor read (they read 0). */
static void
hndl_mask(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: MASK(0x%02x)\n", param);
    dev->plane_mask = param;
}

/* Beige: FILMSK sets the mask the area fills AND the PELs they read with (as well as MASK). */
static void
hndl_filmsk(pgc_t *dev)
{
    uint8_t param = 0;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: FILMSK(0x%02x)\n", param);
    dev->fill_mask = param;
}

/* Beige: POINT writes the current color at the 2D current point. */
static void
hndl_point(pgc_t *dev)
{
    int32_t x = dev->x >> 16;
    int32_t y = dev->y >> 16;

    pgc_ito_raster(dev, &x, &y);
    if ((x >= 0) && (y >= 0))
        pgc_plot(dev, x, y);
}

/* Beige: DRAWR draws to the point dx,dy from the current point and moves there. */
static void
hndl_drawr(pgc_t *dev)
{
    int32_t x = 0;
    int32_t y = 0;

    if (!pgc_param_coord(dev, &x))
        return;
    if (!pgc_param_coord(dev, &y))
        return;

    pgc_draw_line(dev, dev->x, dev->y, dev->x + x, dev->y + y, dev->line_pattern);

    dev->x += x;
    dev->y += y;
}

/*
 * Beige: a polygon of count points (PGC fixed point), filled under PRMFIL,
 * outlined in the line pattern; the current point is not changed.
 */
static void
pgc_draw_polygon(pgc_t *dev, unsigned count, int32_t *x, int32_t *y)
{
    uint16_t linemask = dev->line_pattern;

    if (!count)
        return;

    if (dev->fill_mode && (count > 2))
        pgc_fill_polygon(dev, count, x, y);

    for (unsigned n = 0; n < count; n++) {
        unsigned m = (n + 1) % count;

        linemask = pgc_draw_line(dev, x[n], y[n], x[m], y[m], linemask);
    }
}

/* Beige: POLYR - POLY with each point an offset from the current point. */
static void
hndl_polyr(pgc_t *dev)
{
    uint8_t count;
    int32_t x[256];
    int32_t y[256];

    if (!pgc_param_byte(dev, &count))
        return;

    for (uint8_t n = 0; n < count; n++) {
        if (!pgc_param_coord(dev, &x[n]))
            return;
        if (!pgc_param_coord(dev, &y[n]))
            return;
        x[n] += dev->x;
        y[n] += dev->y;
    }

    pgc_draw_polygon(dev, count, x, y);
}

/* Beige: is the angle (degrees, 0 to 360) on the arc from a0 counterclockwise to a1? */
static int
pgc_angle_on_arc(double a, double a0, double a1)
{
    double span = fmod(a1 - a0 + 360.0, 360.0);

    if (span == 0.0)
        return 1; /* a full circle */
    return fmod(a - a0 + 360.0, 360.0) <= span;
}

/*
 * Beige: ARC and SECTOR (IBM PGC Technical Reference). The center is the 2D
 * current point; the radius is taken in PELs as CIRCLE takes it; the angles
 * are degrees counterclockwise from +X, modulo 360, 180 added to both for a
 * negative radius. SECTOR adds the two radii and is filled under PRMFIL.
 */
static void
pgc_draw_arc(pgc_t *dev, int sector)
{
    int32_t  radius = 0;
    int16_t  deg0   = 0;
    int16_t  deg1   = 0;
    double   cx     = dev->x / 65536.0;
    double   cy     = dev->y / 65536.0;
    double   r;
    double   a0;
    double   a1;
    double   span;
    int      steps;
    int32_t  px;
    int32_t  py;
    int32_t  qx;
    int32_t  qy;
    uint16_t linemask = dev->line_pattern;

    if (!pgc_param_coord(dev, &radius))
        return;
    if (!pgc_param_word(dev, &deg0))
        return;
    if (!pgc_param_word(dev, &deg1))
        return;

    pgc_log("PGC: %s %i %i %i\n", sector ? "SECTOR" : "ARC", radius >> 16, deg0, deg1);

    if (radius > (8191 << 16) || radius < -(8191 << 16)) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    a0 = deg0 % 360;
    a1 = deg1 % 360;
    if (radius < 0) {
        radius = -radius;
        a0 += 180.0;
        a1 += 180.0;
    }
    a0   = fmod(a0 + 360.0, 360.0);
    a1   = fmod(a1 + 360.0, 360.0);
    span = fmod(a1 - a0 + 360.0, 360.0);
    if (span == 0.0)
        span = 360.0;
    r = radius / 65536.0;

    pgc_dto_raster(dev, &cx, &cy);

    if (sector && dev->fill_mode) {
        for (int y = (int) (cy - r); y <= (int) (cy + r); y++) {
            double dy = y - cy;

            if (y < 0)
                continue;
            for (int x = (int) (cx - r); x <= (int) (cx + r); x++) {
                double dx = x - cx;
                double a;

                if ((x < 0) || ((dx * dx) + (dy * dy) > (r * r)))
                    continue;
                a = ((dx == 0.0) && (dy == 0.0)) ? a0 : fmod(atan2(dy, dx) * 180.0 / M_PI + 360.0, 360.0);
                if (pgc_angle_on_arc(a, a0, a1) && (dev->fill_pattern[y & 0x0f] & (0x8000 >> (x & 0x0f))))
                    pgc_plot(dev, x, y);
            }
        }
    }

    /* The arc as short chords, a step about a PEL long. */
    steps = (int) ((span * M_PI / 180.0) * r) + 1;
    if (steps < 4)
        steps = 4;
    px = (int32_t) floor(cx + r * cos(a0 * M_PI / 180.0) + 0.5);
    py = (int32_t) floor(cy + r * sin(a0 * M_PI / 180.0) + 0.5);
    if (sector)
        linemask = pgc_draw_line_r(dev, (int32_t) cx, (int32_t) cy, px, py, linemask);
    for (int n = 1; n <= steps; n++) {
        double a = (a0 + (span * n) / steps) * M_PI / 180.0;

        qx       = (int32_t) floor(cx + r * cos(a) + 0.5);
        qy       = (int32_t) floor(cy + r * sin(a) + 0.5);
        linemask = pgc_draw_line_r(dev, px, py, qx, qy, linemask);
        px       = qx;
        py       = qy;
    }
    if (sector)
        pgc_draw_line_r(dev, px, py, (int32_t) cx, (int32_t) cy, linemask);
}

static void
hndl_arc(pgc_t *dev)
{
    pgc_draw_arc(dev, 0);
}

static void
hndl_sector(pgc_t *dev)
{
    pgc_draw_arc(dev, 1);
}

/* Beige: ARC and SECTOR take a radius and two angles. */
static int
parse_arc(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    return pgc_parse_coords(dev, cl, 1) && pgc_parse_words(dev, cl, 2);
}

/* Beige: AREA fills the region of the current point's color around it (read under FILMSK and MASK). */
static void
hndl_area(pgc_t *dev)
{
    int16_t x0 = dev->x >> 16;
    int16_t y0 = dev->y >> 16;

    pgc_log("PGC: AREA\n");

    pgc_sto_raster(dev, &x0, &y0);
    if (x0 < dev->vp_x1 || x0 > dev->vp_x2 || y0 < dev->vp_y1 || y0 > dev->vp_y2)
        return;

    pgc_area_fill(dev, x0, y0, 0, pgc_read_pixel(dev, x0, y0) & dev->fill_mask);
}

/* Handle the POLY command. */
static void
hndl_poly(pgc_t *dev)
{
    uint8_t count;
    int32_t x[256];
    int32_t y[256];

    if (!pgc_param_byte(dev, &count))
        return;

    pgc_log("PGC: POLY (%i)\n", count);
    for (uint8_t n = 0; n < count; n++) {
        if (!pgc_param_coord(dev, &x[n]))
            return;
        if (!pgc_param_coord(dev, &y[n]))
            return;
    }

    pgc_draw_polygon(dev, count, x, y); /* Beige: it read the points and drew nothing */
}

/* Parse but don't execute a POLY command (for adding to a command list) */
static int
parse_poly(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    uint8_t count;

#ifdef ENABLE_PGC_LOG
    pgc_log("PCG: parse_poly\n");
#endif
    if (!pgc_param_byte(dev, &count))
        return 0;
    pgc_log("PCG: parse_poly: count=%02x\n", count);

    if (!pgc_cl_append(cl, count)) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return 0;
    }
    pgc_log("PCG: parse_poly: parse %i coords\n", 2 * count);

    return pgc_parse_coords(dev, cl, 2 * count);
}

/*
 * Beige: the 3D pipeline (IBM PGC Technical Reference, "Three-Dimensional
 * Transformation" and the 3D command pages). Points are row vectors:
 * [x y z 1] x [M] x [VRP] x [V]. [M] and [V] are identity at power-on and
 * change only through their own commands, each new matrix multiplied on the
 * right of the old one; MDROTx and MDSCAL work about the MDORG origin. [VRP]
 * takes the viewing reference point to the origin, and the projection puts
 * that at the centre of the window. The eye is DISTAN out along +Z: PROJCT 0
 * projects in parallel, any other angle in perspective,
 *   X2dvir = DISTAN / (DISTAN - Z) x Xview x diag / (2 x DISTAN x tan(PROJCT / 2))
 * with diag the window's diagonal. DISTH and DISTY are measured from the
 * reference point away from the eye; CLIPH drops what is nearer than DISTH,
 * CLIPY what is farther than DISTY. Nothing at or behind the eye is drawn in
 * perspective.
 */
#define PGC_3D_EYE_GAP (1.0 / 256.0)

static void
pgc_mat_identity(double m[4][4])
{
    memset(m, 0, 16 * sizeof(double));
    for (int i = 0; i < 4; i++)
        m[i][i] = 1.0;
}

/* m = m x t */
static void
pgc_mat_mul(double m[4][4], const double t[4][4])
{
    double r[4][4];

    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[i][j] = (m[i][0] * t[0][j]) + (m[i][1] * t[1][j]) + (m[i][2] * t[2][j]) + (m[i][3] * t[3][j]);
    memcpy(m, r, sizeof(r));
}

/* A matrix entry must fit the 16.16 form MATXRD gives it back in. */
static int
pgc_mat_fits(const double m[4][4])
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            if ((m[i][j] >= 32768.0) || (m[i][j] < -32768.0) || isnan(m[i][j]))
                return 0;
    return 1;
}

/*
 * Multiply a modeling (mat == md_mat) or viewing step onto its matrix; a
 * modeling rotation or scale runs about MDORG. Arithmetic overflow leaves
 * the matrix as it was.
 */
static void
pgc_mat_apply(pgc_t *dev, double mat[4][4], const double t[4][4], int about_org)
{
    double r[4][4];
    double c[4][4];

    pgc_mat_identity(c);
    if (about_org) {
        double back[4][4];

        pgc_mat_identity(back);
        for (int i = 0; i < 3; i++) {
            c[3][i]    = -dev->md_org[i] / 65536.0;
            back[3][i] = dev->md_org[i] / 65536.0;
        }
        pgc_mat_mul(c, t);
        pgc_mat_mul(c, back);
    } else
        memcpy(c, t, sizeof(c));

    memcpy(r, mat, sizeof(r));
    pgc_mat_mul(r, c);
    if (!pgc_mat_fits(r)) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return;
    }
    memcpy(mat, r, sizeof(r));
}

/* The rotation matrices of the Technical Reference (right-hand rule). */
static void
pgc_mat_rotate(double t[4][4], int axis, int16_t deg)
{
    double a = (deg % 360) * M_PI / 180.0;
    double c = cos(a);
    double s = sin(a);

    pgc_mat_identity(t);
    switch (axis) {
        case 0:
            t[1][1] = c;
            t[1][2] = s;
            t[2][1] = -s;
            t[2][2] = c;
            break;
        case 1:
            t[0][0] = c;
            t[0][2] = -s;
            t[2][0] = s;
            t[2][2] = c;
            break;
        default:
            t[0][0] = c;
            t[0][1] = s;
            t[1][0] = -s;
            t[1][1] = c;
            break;
    }
}

/* A world point (16.16) to viewing coordinates. */
static void
pgc_xform3(pgc_t *dev, const int32_t p[3], double v[3])
{
    double w[4] = { p[0] / 65536.0, p[1] / 65536.0, p[2] / 65536.0, 1.0 };
    double m[4];
    double r[4];

    for (int j = 0; j < 4; j++)
        m[j] = (w[0] * dev->md_mat[0][j]) + (w[1] * dev->md_mat[1][j]) + (w[2] * dev->md_mat[2][j]) + (w[3] * dev->md_mat[3][j]);
    for (int j = 0; j < 3; j++)
        m[j] -= m[3] * (dev->vw_rpt[j] / 65536.0);
    for (int j = 0; j < 4; j++)
        r[j] = (m[0] * dev->vw_mat[0][j]) + (m[1] * dev->vw_mat[1][j]) + (m[2] * dev->vw_mat[2][j]) + (m[3] * dev->vw_mat[3][j]);

    /* [Xview, Yview, Zview, Q]: divided down by Q unless it is 1 (or 0). */
    if ((r[3] != 0.0) && (r[3] != 1.0)) {
        r[0] /= r[3];
        r[1] /= r[3];
        r[2] /= r[3];
    }
    v[0] = r[0];
    v[1] = r[1];
    v[2] = r[2];
}

/* The Z range left by the clip planes and the eye. */
static void
pgc_clip_range(pgc_t *dev, double *zmin, double *zmax)
{
    *zmin = -HUGE_VAL;
    *zmax = HUGE_VAL;
    if (dev->clip_h)
        *zmax = -dev->dist_h / 65536.0;
    if (dev->clip_y)
        *zmin = -dev->dist_y / 65536.0;
    if (dev->projct && (*zmax > (dev->distan / 65536.0) - PGC_3D_EYE_GAP))
        *zmax = (dev->distan / 65536.0) - PGC_3D_EYE_GAP;
}

/* Cut a viewing-space segment to the Z range; 0 if nothing is left. */
static int
pgc_clip3(pgc_t *dev, double a[3], double b[3])
{
    double zmin;
    double zmax;
    double t0 = 0.0;
    double t1 = 1.0;
    double dz = b[2] - a[2];
    double na[3];

    pgc_clip_range(dev, &zmin, &zmax);
    if (dz == 0.0) {
        if ((a[2] < zmin) || (a[2] > zmax))
            return 0;
    } else {
        double tl = (zmin - a[2]) / dz;
        double th = (zmax - a[2]) / dz;

        if (tl > th) {
            double t = tl;
            tl       = th;
            th       = t;
        }
        if (tl > t0)
            t0 = tl;
        if (th < t1)
            t1 = th;
        if (t0 > t1)
            return 0;
    }

    for (int i = 0; i < 3; i++) {
        na[i] = a[i] + ((b[i] - a[i]) * t0);
        b[i]  = a[i] + ((b[i] - a[i]) * t1);
    }
    memcpy(a, na, sizeof(na));
    return 1;
}

/* Viewing coordinates to 2D virtual coordinates. */
static void
pgc_project3(pgc_t *dev, const double v[3], double *x, double *y)
{
    double k = 1.0;

    if (dev->projct) {
        double diag = hypot((double) dev->win_x2 - dev->win_x1, (double) dev->win_y2 - dev->win_y1);

        k = diag / (2.0 * ((dev->distan / 65536.0) - v[2]) * tan(dev->projct * M_PI / 360.0));
    }
    *x = (v[0] * k) + ((dev->win_x1 + dev->win_x2) / 2.0);
    *y = (v[1] * k) + ((dev->win_y1 + dev->win_y2) / 2.0);
}

/*
 * A line in 2D virtual coordinates (doubles), cut to the viewport in raster
 * space first: a projection near the eye can give coordinates far off the
 * screen, which the PEL loop would otherwise walk.
 */
static uint16_t
pgc_draw_line_d(pgc_t *dev, double x0, double y0, double x1, double y1, uint16_t linemask)
{
    double t0 = 0.0;
    double t1 = 1.0;
    double dx;
    double dy;
    double p[4];
    double q[4];

    pgc_dto_raster(dev, &x0, &y0);
    pgc_dto_raster(dev, &x1, &y1);

    dx   = x1 - x0;
    dy   = y1 - y0;
    p[0] = -dx;
    q[0] = x0 - dev->vp_x1;
    p[1] = dx;
    q[1] = dev->vp_x2 - x0;
    p[2] = -dy;
    q[2] = y0 - dev->vp_y1;
    p[3] = dy;
    q[3] = dev->vp_y2 - y0;
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0.0) {
            if (q[i] < 0.0)
                return linemask;
        } else {
            double t = q[i] / p[i];

            if (p[i] < 0.0) {
                if (t > t0)
                    t0 = t;
            } else if (t < t1)
                t1 = t;
        }
    }
    if (t0 > t1)
        return linemask;

    return pgc_draw_line_r(dev,
                           (int32_t) floor(x0 + (dx * t0) + 0.5), (int32_t) floor(y0 + (dy * t0) + 0.5),
                           (int32_t) floor(x0 + (dx * t1) + 0.5), (int32_t) floor(y0 + (dy * t1) + 0.5),
                           linemask);
}

/* A 3D vector between two world points (16.16). */
static uint16_t
pgc_draw_line3(pgc_t *dev, const int32_t p0[3], const int32_t p1[3], uint16_t linemask)
{
    double a[3];
    double b[3];
    double x0;
    double y0;
    double x1;
    double y1;

    pgc_xform3(dev, p0, a);
    pgc_xform3(dev, p1, b);
    if (!pgc_clip3(dev, a, b))
        return linemask;

    pgc_project3(dev, a, &x0, &y0);
    pgc_project3(dev, b, &x1, &y1);

    return pgc_draw_line_d(dev, x0, y0, x1, y1, linemask);
}

/* A virtual coordinate as 16.16, clamped to the coordinate space. */
static int32_t
pgc_fixed(double v)
{
    if (v >= 32767.99998)
        return 0x7fffffff;
    if (v <= -32768.0)
        return (int32_t) 0x80000000;
    return (int32_t) floor(v * 65536.0 + 0.5);
}

/* Move the 3D current point; FLAGRD 24 reads it back transformed. */
static void
pgc_set_point3(pgc_t *dev, int32_t x, int32_t y, int32_t z)
{
    int32_t p[3] = { x, y, z };

    dev->x3 = x;
    dev->y3 = y;
    dev->z3 = z;
    pgc_xform3(dev, p, dev->xf3);
}

/* Read a 3D point (three coordinates); 0 if the PGC was reset meanwhile. */
static int
pgc_param_point3(pgc_t *dev, int32_t p[3])
{
    for (int i = 0; i < 3; i++)
        if (!pgc_param_coord(dev, &p[i]))
            return 0;
    return 1;
}

static void
hndl_move3(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        pgc_set_point3(dev, p[0], p[1], p[2]);
}

static void
hndl_mover3(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        pgc_set_point3(dev, dev->x3 + p[0], dev->y3 + p[1], dev->z3 + p[2]);
}

static void
pgc_draw3_to(pgc_t *dev, int32_t x, int32_t y, int32_t z)
{
    int32_t p0[3] = { dev->x3, dev->y3, dev->z3 };
    int32_t p1[3] = { x, y, z };

    pgc_draw_line3(dev, p0, p1, dev->line_pattern);
    pgc_set_point3(dev, x, y, z);
}

static void
hndl_draw3(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        pgc_draw3_to(dev, p[0], p[1], p[2]);
}

static void
hndl_drawr3(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        pgc_draw3_to(dev, dev->x3 + p[0], dev->y3 + p[1], dev->z3 + p[2]);
}

/* POINT3: the current color at the 3D current point, if it is not clipped. */
static void
hndl_point3(pgc_t *dev)
{
    double  zmin;
    double  zmax;
    double  x;
    double  y;
    int32_t px;
    int32_t py;

    pgc_clip_range(dev, &zmin, &zmax);
    if ((dev->xf3[2] < zmin) || (dev->xf3[2] > zmax))
        return;

    pgc_project3(dev, dev->xf3, &x, &y);
    pgc_dto_raster(dev, &x, &y);
    if ((x < dev->vp_x1) || (x > dev->vp_x2) || (y < dev->vp_y1) || (y > dev->vp_y2))
        return;
    px = (int32_t) x;
    py = (int32_t) y;
    pgc_plot(dev, px, py);
}

/*
 * CONVRT: the 3D current point projected becomes the 2D current point. A
 * point outside the 16.16 space, or clipped away by the eye, is an
 * arithmetic overflow.
 */
static void
hndl_convrt(pgc_t *dev)
{
    double x;
    double y;

    if (dev->projct && (dev->xf3[2] > (dev->distan / 65536.0) - PGC_3D_EYE_GAP)) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return;
    }

    pgc_project3(dev, dev->xf3, &x, &y);
    if ((x >= 32768.0) || (x < -32768.0) || (y >= 32768.0) || (y < -32768.0)) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return;
    }
    dev->x = pgc_fixed(x);
    dev->y = pgc_fixed(y);
}

/*
 * POLY3 and POLYR3: filled under PRMFIL (the polygon cut to the Z range,
 * then projected), outlined edge by edge; the current point stays.
 */
static void
pgc_draw_poly3(pgc_t *dev, unsigned count, int32_t (*pt)[3])
{
    uint16_t linemask = dev->line_pattern;

    if (!count)
        return;

    if (dev->fill_mode && (count > 2)) {
        double  (*in)[3]  = calloc(count, sizeof(*in));
        double  (*out)[3] = calloc(2 * count + 2, sizeof(*out));
        double  (*tmp)[3] = calloc(2 * count + 2, sizeof(*tmp));
        int32_t *fx       = calloc(2 * count + 2, sizeof(int32_t));
        int32_t *fy       = calloc(2 * count + 2, sizeof(int32_t));

        if (in && out && tmp && fx && fy) {
            double   zmin;
            double   zmax;
            unsigned n = count;

            for (unsigned i = 0; i < count; i++)
                pgc_xform3(dev, pt[i], in[i]);
            memcpy(tmp, in, count * sizeof(*in));

            /* Sutherland-Hodgman against the two Z planes. */
            pgc_clip_range(dev, &zmin, &zmax);
            for (int plane = 0; plane < 2; plane++) {
                double   lim = plane ? zmax : zmin;
                unsigned m   = 0;

                for (unsigned i = 0; i < n; i++) {
                    const double *a   = tmp[i];
                    const double *b   = tmp[(i + 1) % n];
                    int           ain = plane ? (a[2] <= lim) : (a[2] >= lim);
                    int           bin = plane ? (b[2] <= lim) : (b[2] >= lim);

                    if (ain)
                        memcpy(out[m++], a, sizeof(out[0]));
                    if (ain != bin) {
                        double t = (lim - a[2]) / (b[2] - a[2]);

                        for (int k = 0; k < 3; k++)
                            out[m][k] = a[k] + ((b[k] - a[k]) * t);
                        m++;
                    }
                }
                n = m;
                memcpy(tmp, out, n * sizeof(*out));
            }

            for (unsigned i = 0; i < n; i++) {
                double x;
                double y;

                pgc_project3(dev, tmp[i], &x, &y);
                fx[i] = pgc_fixed(x);
                fy[i] = pgc_fixed(y);
            }
            if (n > 2)
                pgc_fill_polygon(dev, n, fx, fy);
        }
        free(in);
        free(out);
        free(tmp);
        free(fx);
        free(fy);
    }

    for (unsigned n = 0; n < count; n++)
        linemask = pgc_draw_line3(dev, pt[n], pt[(n + 1) % count], linemask);
}

static void
pgc_poly3(pgc_t *dev, int relative)
{
    uint8_t count;
    int32_t pt[256][3];

    if (!pgc_param_byte(dev, &count))
        return;

    for (unsigned n = 0; n < count; n++) {
        if (!pgc_param_point3(dev, pt[n]))
            return;
        if (relative) {
            pt[n][0] += dev->x3;
            pt[n][1] += dev->y3;
            pt[n][2] += dev->z3;
        }
    }

    pgc_draw_poly3(dev, count, pt);
}

static void
hndl_poly3(pgc_t *dev)
{
    pgc_poly3(dev, 0);
}

static void
hndl_polyr3(pgc_t *dev)
{
    pgc_poly3(dev, 1);
}

/* Parse but don't execute a POLY3/POLYR3 (a count, then three coordinates a point). */
static int
parse_poly3(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    uint8_t count;

    if (!pgc_param_byte(dev, &count))
        return 0;
    if (!pgc_cl_append(cl, count)) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return 0;
    }

    return pgc_parse_coords(dev, cl, 3 * count);
}

/* The transformation commands. */
static void
hndl_mdiden(pgc_t *dev)
{
    pgc_mat_identity(dev->md_mat);
}

static void
hndl_vwiden(pgc_t *dev)
{
    pgc_mat_identity(dev->vw_mat);
}

/* MDMATX and VWMATX load a whole matrix, row by row. */
static void
pgc_load_matrix(pgc_t *dev, double mat[4][4])
{
    int32_t v[16];

    for (int i = 0; i < 16; i++)
        if (!pgc_param_coord(dev, &v[i]))
            return;
    for (int i = 0; i < 16; i++)
        mat[i >> 2][i & 3] = v[i] / 65536.0;
}

static void
hndl_mdmatx(pgc_t *dev)
{
    pgc_load_matrix(dev, dev->md_mat);
}

static void
hndl_vwmatx(pgc_t *dev)
{
    pgc_load_matrix(dev, dev->vw_mat);
}

static void
hndl_mdorg(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        memcpy(dev->md_org, p, sizeof(p));
}

static void
hndl_vwrpt(pgc_t *dev)
{
    int32_t p[3];

    if (pgc_param_point3(dev, p))
        memcpy(dev->vw_rpt, p, sizeof(p));
}

static void
pgc_rotate(pgc_t *dev, int model, int axis)
{
    int16_t deg;
    double  t[4][4];

    if (!pgc_param_word(dev, &deg))
        return;

    pgc_mat_rotate(t, axis, deg);
    pgc_mat_apply(dev, model ? dev->md_mat : dev->vw_mat, t, model);
}

static void
hndl_mdrotx(pgc_t *dev)
{
    pgc_rotate(dev, 1, 0);
}

static void
hndl_mdroty(pgc_t *dev)
{
    pgc_rotate(dev, 1, 1);
}

static void
hndl_mdrotz(pgc_t *dev)
{
    pgc_rotate(dev, 1, 2);
}

static void
hndl_vwrotx(pgc_t *dev)
{
    pgc_rotate(dev, 0, 0);
}

static void
hndl_vwroty(pgc_t *dev)
{
    pgc_rotate(dev, 0, 1);
}

static void
hndl_vwrotz(pgc_t *dev)
{
    pgc_rotate(dev, 0, 2);
}

static void
hndl_mdscal(pgc_t *dev)
{
    int32_t p[3];
    double  t[4][4];

    if (!pgc_param_point3(dev, p))
        return;

    pgc_mat_identity(t);
    for (int i = 0; i < 3; i++)
        t[i][i] = p[i] / 65536.0;
    pgc_mat_apply(dev, dev->md_mat, t, 1);
}

static void
hndl_mdtran(pgc_t *dev)
{
    int32_t p[3];
    double  t[4][4];

    if (!pgc_param_point3(dev, p))
        return;

    pgc_mat_identity(t);
    for (int i = 0; i < 3; i++)
        t[3][i] = p[i] / 65536.0;
    pgc_mat_apply(dev, dev->md_mat, t, 0);
}

/* CLIPH and CLIPY: odd turns the clipping on. */
static void
hndl_cliph(pgc_t *dev)
{
    uint8_t flag;

    if (pgc_param_byte(dev, &flag))
        dev->clip_h = flag & 1;
}

static void
hndl_clipy(pgc_t *dev)
{
    uint8_t flag;

    if (pgc_param_byte(dev, &flag))
        dev->clip_y = flag & 1;
}

static void
hndl_distan(pgc_t *dev)
{
    int32_t d;

    if (pgc_param_coord(dev, &d))
        dev->distan = d;
}

static void
hndl_disth(pgc_t *dev)
{
    int32_t d;

    if (pgc_param_coord(dev, &d))
        dev->dist_h = d;
}

static void
hndl_disty(pgc_t *dev)
{
    int32_t d;

    if (pgc_param_coord(dev, &d))
        dev->dist_y = d;
}

/* PROJCT: 0 parallel, 1-179 the perspective view angle. */
static void
hndl_projct(pgc_t *dev)
{
    uint8_t angle;

    if (!pgc_param_byte(dev, &angle))
        return;
    if (angle > 179)
        pgc_error(dev, PGC_ERROR_RANGE);
    else
        dev->projct = angle;
}

/*
 * Beige: read-back values end with a carriage return in ASCII mode
 * (Technical Reference, "Read-Back Commands"); reals are 16.16, four bytes
 * in hex mode as the commands take them.
 */
static int
pgc_result_eol(pgc_t *dev)
{
    if (!dev->ascii_mode)
        return 1;
    dev->result_count = 0;
    return output_byte(dev, '\r');
}

int
pgc_result_coord(pgc_t *dev, int32_t val)
{
    char buf[32];
    int  len;

    if (!dev->ascii_mode) {
        return output_byte(dev, (val >> 16) & 0xff) && output_byte(dev, (val >> 24) & 0xff) &&
               output_byte(dev, val & 0xff) && output_byte(dev, (val >> 8) & 0xff);
    }

    if (dev->result_count) {
        if (!output_byte(dev, ','))
            return 0;
    }
    len = sprintf(buf, "%.5f", val / 65536.0);
    while ((len > 0) && (buf[len - 1] == '0'))
        buf[--len] = 0;
    if ((len > 0) && (buf[len - 1] == '.'))
        buf[--len] = 0;
    dev->result_count++;

    return output_string(dev, buf);
}

static int
pgc_result_real(pgc_t *dev, double v)
{
    return pgc_result_coord(dev, pgc_fixed(v));
}

/* MATXRD: 1 the modeling matrix, 2 the viewing matrix, a row a line. */
static void
hndl_matxrd(pgc_t *dev)
{
    uint8_t which;
    double (*mat)[4];

    if (!pgc_param_byte(dev, &which))
        return;
    if ((which != 1) && (which != 2)) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    mat = (which == 1) ? dev->md_mat : dev->vw_mat;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++)
            if (!pgc_result_real(dev, mat[i][j]))
                return;
        if (!pgc_result_eol(dev))
            return;
    }
}

/*
 * FLAGRD: one flag, its values in the order its command takes them. The
 * free memory (25) is what the firmware counts down from 6400h, less what
 * the command lists hold.
 */
static void
hndl_flagrd(pgc_t *dev)
{
    uint8_t flag;
    int     ok = 1;

    if (!pgc_param_byte(dev, &flag))
        return;

    switch (flag) {
        case 1: /* AREAPT */
            for (int i = 0; ok && (i < 16); i++)
                ok = pgc_result_word(dev, dev->fill_pattern[i]);
            break;
        case 2: /* CLIPH */
            ok = pgc_result_byte(dev, dev->clip_h);
            break;
        case 3: /* CLIPY */
            ok = pgc_result_byte(dev, dev->clip_y);
            break;
        case 4: /* COLOR */
            ok = pgc_result_byte(dev, dev->color);
            break;
        case 5: /* DISPLA */
            ok = pgc_result_byte(dev, dev->cga_selected ? 1 : 0);
            break;
        case 6: /* DISTAN */
            ok = pgc_result_coord(dev, dev->distan);
            break;
        case 7: /* DISTH */
            ok = pgc_result_coord(dev, dev->dist_h);
            break;
        case 8: /* DISTY */
            ok = pgc_result_coord(dev, dev->dist_y);
            break;
        case 9: /* FILMSK */
            ok = pgc_result_byte(dev, dev->fill_mask);
            break;
        case 10: /* LINFUN */
            ok = pgc_result_byte(dev, dev->draw_mode);
            break;
        case 11: /* LINPAT */
            ok = pgc_result_word(dev, dev->line_pattern);
            break;
        case 12: /* MASK */
            ok = pgc_result_byte(dev, dev->plane_mask);
            break;
        case 13: /* MDORG */
            for (int i = 0; ok && (i < 3); i++)
                ok = pgc_result_coord(dev, dev->md_org[i]);
            break;
        case 14: /* 2D current point */
            ok = pgc_result_coord(dev, dev->x) && pgc_result_coord(dev, dev->y);
            break;
        case 15: /* 3D current point */
            ok = pgc_result_coord(dev, dev->x3) && pgc_result_coord(dev, dev->y3) && pgc_result_coord(dev, dev->z3);
            break;
        case 16: /* PRMFIL */
            ok = pgc_result_byte(dev, dev->fill_mode);
            break;
        case 17: /* PROJCT */
            ok = pgc_result_byte(dev, dev->projct);
            break;
        case 18: /* TANGLE */
            ok = pgc_result_word(dev, dev->tangle);
            break;
        case 19: /* TJUST */
            ok = pgc_result_byte(dev, dev->tjust_h) && pgc_result_byte(dev, dev->tjust_v);
            break;
        case 20: /* TSIZE */
            ok = pgc_result_coord(dev, dev->tsize);
            break;
        case 21: /* VWPORT */
            ok = pgc_result_word(dev, dev->vp_x1) && pgc_result_word(dev, dev->vp_x2) &&
                 pgc_result_word(dev, dev->vp_y1) && pgc_result_word(dev, dev->vp_y2);
            break;
        case 22: /* VWRPT */
            for (int i = 0; ok && (i < 3); i++)
                ok = pgc_result_coord(dev, dev->vw_rpt[i]);
            break;
        case 23: /* WINDOW */
            ok = pgc_result_coord(dev, dev->win_x1 * 65536) && pgc_result_coord(dev, dev->win_x2 * 65536) &&
                 pgc_result_coord(dev, dev->win_y1 * 65536) && pgc_result_coord(dev, dev->win_y2 * 65536);
            break;
        case 24: /* the 3D current point in viewing coordinates */
            for (int i = 0; ok && (i < 3); i++)
                ok = pgc_result_real(dev, dev->xf3[i]);
            break;
        case 25: { /* free memory */
            int32_t free_mem = pgc_free_mem(dev);

            ok = pgc_result_word(dev, (free_mem < 0) ? 0 : free_mem);
            break;
        }
        default:
            pgc_error(dev, PGC_ERROR_RANGE);
            return;
    }

    if (ok)
        pgc_result_eol(dev);
}

/*
 * BUFFER (4Fh) is in the firmware's command table but not in the Technical
 * Reference. Its handler (F025:4CB2; the command table is at F025:0000) takes two
 * bytes and puts their low two bits in bits 4-5 and 6-7 of its control latch
 * at A001h, keeping bits 0-3; no other routine sets those bits and the
 * Technical Reference does not describe the latch, so the value is only kept.
 */
static void
hndl_buffer(pgc_t *dev)
{
    uint8_t a;
    uint8_t b;

    if (!pgc_param_byte(dev, &a))
        return;
    if (!pgc_param_byte(dev, &b))
        return;

    dev->buffer_ctl = ((a & 3) << 4) | ((b & 3) << 6);
}

/* Handle the DISPLAY command. */
static void
hndl_display(pgc_t *dev)
{
    uint8_t param;

    if (!pgc_param_byte(dev, &param))
        return;

    pgc_log("PGC: DISPLAY(%i)\n", param);

    if (param > 1)
        pgc_error(dev, PGC_ERROR_RANGE);
    else
        pgc_setdisplay(dev, param);
}

/*
 * WAIT frames: one 16-bit word whatever IPREC says (IBM CS:af8b, IM-1024
 * image 0x8242 read two bytes). Both firmwares park the command loop
 * until the frame interrupt has counted the word down to zero, so WAIT 1
 * ends at the next vertical retrace. A restart flag ends it early, as in
 * the other waits.
 */
static void
hndl_wait(pgc_t *dev)
{
    int16_t  frames;
    uint32_t target;

    if (!pgc_param_word(dev, &frames))
        return;

    pgc_log("PGC: WAIT %i\n", frames);
    target = dev->vsyncs + (uint16_t) frames;

    while (!dev->stopped && !dev->mapram[0x3ff] && !dev->mapram[0x306] && !dev->mapram[0x307] && (int32_t) (dev->vsyncs - target) < 0)
        pgc_sleep(dev);
}

/* Handle the IMAGEW command (memory to screen blit). */
static void
hndl_imagew(pgc_t *dev)
{
    int16_t row;
    int16_t col1;
    int16_t col2;
    uint8_t v1;
    uint8_t v2;
    int     rle = !dev->ascii_mode || (dev->clcur != NULL); /* Beige: a command list holds it run-length encoded */

    if (!pgc_param_word(dev, &row))
        return;
    if (!pgc_param_word(dev, &col1))
        return;
    if (!pgc_param_word(dev, &col2))
        return;

    if ((uint32_t) row >= dev->screenh || (uint32_t) col1 >= dev->maxw || (uint32_t) col2 >= dev->maxw) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    /* In ASCII mode, what is written is a stream of bytes. */
    if (!rle) {
        while (col1 <= col2) {
            if (!pgc_param_byte(dev, &v1))
                return;
            pgc_write_pixel(dev, col1, row, v1);
            col1++;
        }

        return;
    }

    /* In hex mode, it's RLE compressed. */
    while (col1 <= col2) {
        if (!pgc_param_byte(dev, &v1))
            return;

        if (v1 & 0x80) {
            /* Literal run. */
            v1 -= 0x7f;
            while (col1 <= col2 && v1 != 0) {
                if (!pgc_param_byte(dev, &v2))
                    return;
                pgc_write_pixel(dev, col1, row, v2);
                col1++;
                v1--;
            }
        } else {
            /* Repeated run. */
            if (!pgc_param_byte(dev, &v2))
                return;

            v1++;
            while (col1 <= col2 && v1 != 0) {
                pgc_write_pixel(dev, col1, row, v2);
                col1++;
                v1--;
            }
        }
    }
}

/*
 * Beige: parse but don't execute an IMAGEW. The list keeps the line in the
 * hex form (run-length encoded, Technical Reference "Run-Length Encoding"),
 * so ASCII PELs become literal packets; a line out of range keeps only its
 * three words, and raises its range error when the list runs.
 */
static int
parse_imagew(pgc_t *dev, pgc_cl_t *cl, UNUSED(int c))
{
    int16_t  w[3];
    int32_t  left;
    uint8_t  v;
    uint8_t  run[128];
    unsigned n;

    for (int i = 0; i < 3; i++) {
        if (!pgc_param_word(dev, &w[i]))
            return 0;
        if (!pgc_cl_append(cl, w[i] & 0xff) || !pgc_cl_append(cl, (w[i] >> 8) & 0xff)) {
            pgc_error(dev, PGC_ERROR_OVERFLOW);
            return 0;
        }
    }

    if ((uint32_t) w[0] >= dev->screenh || (uint32_t) w[1] >= dev->maxw || (uint32_t) w[2] >= dev->maxw)
        return 1;

    left = w[2] - w[1] + 1;
    while (left > 0) {
        if (dev->ascii_mode) {
            for (n = 0; (n < 128) && (left > 0); n++, left--)
                if (!pgc_param_byte(dev, &run[n]))
                    return 0;
            if (!pgc_cl_append(cl, 0x7f + n))
                goto overflow;
            for (unsigned i = 0; i < n; i++)
                if (!pgc_cl_append(cl, run[i]))
                    goto overflow;
            continue;
        }

        if (!pgc_param_byte(dev, &v))
            return 0;
        if (!pgc_cl_append(cl, v))
            goto overflow;
        if (v & 0x80) {
            /* Literal run: only the PELs the line still takes are read. */
            for (n = v - 0x7f; (n > 0) && (left > 0); n--, left--) {
                if (!pgc_param_byte(dev, &v))
                    return 0;
                if (!pgc_cl_append(cl, v))
                    goto overflow;
            }
        } else {
            left -= v + 1;
            if (!pgc_param_byte(dev, &v))
                return 0;
            if (!pgc_cl_append(cl, v))
                goto overflow;
        }
    }

    return 1;

overflow:
    pgc_error(dev, PGC_ERROR_OVERFLOW);
    return 0;
}

/*
 * Beige: the run-length packets of IMAGER, as the firmware cuts them
 * (F025:82DE): two equal PELs open a run at the start of the line or right
 * after a run, three anywhere else; runs and literal blocks stop at 128
 * PELs (a literal one closing the line at 127, its last two PELs added).
 */
static int
imager_packet(pgc_t *dev, int literal, const uint8_t *buf, int cnt)
{
    if (!cnt)
        return 1;
    if (!literal)
        return output_byte(dev, cnt - 1) && output_byte(dev, buf[0]);
    if (!output_byte(dev, cnt - 1 + 0x80))
        return 0;
    for (int i = 0; i < cnt; i++)
        if (!output_byte(dev, buf[i]))
            return 0;

    return 1;
}

static int
imager_rle(pgc_t *dev, const uint8_t *pel, int n)
{
    uint8_t buf[129];
    uint8_t a   = 0; /* the newest PEL */
    uint8_t b   = 0; /* the one before */
    uint8_t c   = 0; /* and the one before that */
    int     i   = 0;
    int     cnt = 0;

#define IMAGER_GET() ((i < n) ? (c = b, b = a, a = pel[i++], 1) : 0)
    if (!IMAGER_GET())
        return 1;

start:
    if (!IMAGER_GET()) {
        buf[0] = a;
        return imager_packet(dev, 0, buf, 1);
    }
    cnt = 0;
    if (a == b)
        goto run;

    for (;;) {
        if (!IMAGER_GET()) {
            if (cnt > 0x7d) {
                if (!imager_packet(dev, 1, buf, cnt))
                    return 0;
                cnt = 0;
            }
            buf[cnt++] = b;
            buf[cnt++] = a;
            return imager_packet(dev, 1, buf, cnt);
        }
        if ((a == b) && (b == c)) {
            if (!imager_packet(dev, 1, buf, cnt))
                return 0;
            cnt = 1;
            goto run;
        }
        if (cnt == 128) {
            if (!imager_packet(dev, 1, buf, cnt))
                return 0;
            cnt = 0;
        }
        buf[cnt++] = c;
    }

run:
    cnt += 2;
    buf[0] = a;
    for (;;) {
        if (!IMAGER_GET())
            return imager_packet(dev, 0, buf, cnt);
        if (a != b)
            break;
        if (++cnt > 128) {
            if (!imager_packet(dev, 0, buf, 128))
                return 0;
            cnt = 1;
        }
    }
    if (!imager_packet(dev, 0, buf, cnt))
        return 0;
    goto start;
#undef IMAGER_GET
}

/*
 * Beige: IMAGER reads a line of PELs back (F025:8100), formatted as the
 * IMAGEW that would write it: in hex the D9h opcode, the three words and
 * the run-length packets, PELs read through MASK; in ASCII "IW", the words
 * and one number for each PEL, comma-separated, and one carriage return at
 * the end (the Technical Reference has a return after each PEL; the
 * firmware writes commas, as for every other read-back, and does not mask).
 */
static void
hndl_imager(pgc_t *dev)
{
    int16_t  row;
    int16_t  col1;
    int16_t  col2;
    uint8_t *pel;
    int      n;

    if (!pgc_param_word(dev, &row))
        return;
    if (!pgc_param_word(dev, &col1))
        return;
    if (!pgc_param_word(dev, &col2))
        return;

    if ((uint32_t) row >= dev->screenh || (uint32_t) col1 >= dev->maxw || (uint32_t) col2 >= dev->maxw || col2 < col1) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    n   = col2 - col1 + 1;
    pel = (uint8_t *) malloc(n);
    if (!pel)
        return;
    for (int i = 0; i < n; i++) {
        const uint8_t *vram = pgc_vram_addr(dev, col1 + i, row);

        pel[i] = vram ? *vram : 0;
        if (!dev->ascii_mode)
            pel[i] &= dev->plane_mask;
    }

    if (!dev->ascii_mode) {
        if (output_byte(dev, 0xd9) && pgc_result_word(dev, row) && pgc_result_word(dev, col1) && pgc_result_word(dev, col2))
            imager_rle(dev, pel, n);
    } else if (output_string(dev, "IW")) {
        int ok;

        dev->result_count = 1;
        ok = pgc_result_word(dev, row) && pgc_result_word(dev, col1) && pgc_result_word(dev, col2);
        for (int i = 0; ok && (i < n); i++)
            ok = pgc_result_byte(dev, pel[i]);
        if (ok)
            pgc_result_eol(dev);
    }

    free(pel);
}

/* Select one of the built-in palettes. */
static void
init_lut(pgc_t *dev, int param)
{
    if (param >= 0 && param < 6)
        memcpy(dev->palette, init_palette[param], sizeof(dev->palette));
    else if (param == 0xff)
        memcpy(dev->palette, dev->userpal, sizeof(dev->palette));
    else
        pgc_error(dev, PGC_ERROR_RANGE);
}

/* Save the current palette. */
static void
hndl_lutsav(pgc_t *dev)
{
    memcpy(dev->userpal, dev->palette, sizeof(dev->palette));
}

/* Handle LUTINT (select palette). */
static void
hndl_lutint(pgc_t *dev)
{
    uint8_t param;

    if (!pgc_param_byte(dev, &param))
        return;

    init_lut(dev, param);
}

/* Handle LUTRD (read palette register). */
static void
hndl_lutrd(pgc_t *dev)
{
    uint8_t  param;
    uint32_t col;

    if (!pgc_param_byte(dev, &param))
        return;

    col = dev->palette[param];

    pgc_result_byte(dev, (col >> 20) & 0x0f);
    pgc_result_byte(dev, (col >> 12) & 0x0f);
    pgc_result_byte(dev, (col >> 4) & 0x0f);
}

/* Handle LUT (write palette register). */
static void
hndl_lut(pgc_t *dev)
{
    uint8_t param[4];

    for (uint8_t n = 0; n < 4; n++) {
        if (!pgc_param_byte(dev, &param[n]))
            return;
        if (n > 0 && param[n] > 15) {
            pgc_error(dev, PGC_ERROR_RANGE);
            param[n] &= 0x0f;
        }
    }

    dev->palette[param[0]] = makecol((param[1] * 0x11),
                                     (param[2] * 0x11),
                                     (param[3] * 0x11));
}

/*
 * LUT8RD and LUT8 are extensions implemented by several PGC clones,
 * so here are functions that implement them even though they aren't
 * used by the PGC.
 */
void
pgc_hndl_lut8rd(pgc_t *dev)
{
    uint8_t  param;
    uint32_t col;

    if (!pgc_param_byte(dev, &param))
        return;

    col = dev->palette[param];

    pgc_result_byte(dev, (col >> 16) & 0xff);
    pgc_result_byte(dev, (col >> 8) & 0xff);
    pgc_result_byte(dev, col & 0xff);
}

void
pgc_hndl_lut8(pgc_t *dev)
{
    uint8_t param[4];

    for (uint8_t n = 0; n < 4; n++)
        if (!pgc_param_byte(dev, &param[n]))
            return;

    dev->palette[param[0]] = makecol((param[1]), (param[2]), (param[3]));
}

/* Handle AREAPT (set 16x16 fill pattern). */
static void
hndl_areapt(pgc_t *dev)
{
    int16_t pat[16];

    for (uint8_t n = 0; n < 16; n++)
        if (!pgc_param_word(dev, &pat[n]))
            return;

    pgc_log("PGC: AREAPT(%04x %04x %04x %04x...)\n",
            pat[0] & 0xffff, pat[1] & 0xffff, pat[2] & 0xffff, pat[3] & 0xffff);

    memcpy(dev->fill_pattern, pat, sizeof(dev->fill_pattern));
}

/* Handle CA (select ASCII mode). */
static void
hndl_ca(pgc_t *dev)
{
    dev->ascii_mode = 1;
}

/* Handle CX (select hex mode). */
static void
hndl_cx(pgc_t *dev)
{
    dev->ascii_mode = 0;
}

/*
 * CA and CX remain valid in hex mode; they are handled
 * as command 0x43 ('C') with a one-byte parameter.
 */
static void
hndl_c(pgc_t *dev)
{
    uint8_t param;

    if (!dev->inputbyte(dev, &param))
        return;

    if (param == 'A')
        dev->ascii_mode = 1;

    if (param == 'X')
        dev->ascii_mode = 0;
}

/*
 * Drawing flags at their power-on defaults. This is all RESETF does:
 * the communication area, the command mode, the display selection,
 * the palette and the command lists survive it (IBM PGC Technical
 * Reference, "Reset Flags"; the IM-1024 firmware behaves the same).
 */
void
pgc_reset_flags(pgc_t *dev)
{
    dev->line_pattern = 0xffff;
    memset(dev->fill_pattern, 0xff, sizeof(dev->fill_pattern));
    dev->color     = 0xff;
    dev->draw_mode = 0;
    dev->fill_mode = 0;
    dev->plane_mask = 0xff; /* Beige: all planes enabled (RESETF table) */
    dev->fill_mask  = 0xff;
    dev->tjust_h   = 1;
    dev->tjust_v   = 1;
    dev->tsize     = 8 << 16;
    dev->tangle    = 0; /* Beige */

    /* Current point. */
    dev->x = 0;
    dev->y = 0;

    /* Beige: the 3D flags (RESETF table); the matrices are left alone. */
    dev->x3 = dev->y3 = dev->z3 = 0;
    dev->xf3[0] = dev->xf3[1] = dev->xf3[2] = 0.0;
    memset(dev->md_org, 0, sizeof(dev->md_org));
    memset(dev->vw_rpt, 0, sizeof(dev->vw_rpt));
    dev->clip_h = 0;
    dev->clip_y = 0;
    dev->distan = 500 << 16;
    dev->dist_h = -30000 * 65536;
    dev->dist_y = 30000 << 16;
    dev->projct = 60;

    /* Viewport = the whole native screen. */
    dev->vp_x1 = 0;
    dev->vp_y1 = 0;
    dev->vp_x2 = dev->visw - 1;
    dev->vp_y2 = dev->vish - 1;

    /* Window centred on virtual 0,0, mapped onto the viewport. */
    dev->win_x1 = -320;
    dev->win_x2 = 319;
    dev->win_y1 = -240;
    dev->win_y2 = 239;
    pgc_window_scale(dev);
}

/* RESETF resets the drawing flags, nothing else. */
static void
hndl_resetf(pgc_t *dev)
{
    pgc_reset_flags(dev);
}

/* TJUST sets text justify settings. */
static void
hndl_tjust(pgc_t *dev)
{
    uint8_t param[2];

    /* Beige: parameters as any other byte (ASCII numbers, command lists) */
    if (!pgc_param_byte(dev, &param[0]))
        return;
    if (!pgc_param_byte(dev, &param[1]))
        return;

    if (param[0] >= 1 && param[0] <= 3 && param[1] >= 1 && param[1] <= 3) {
        dev->tjust_h = param[0];
        dev->tjust_v = param[1];
    } else
        pgc_error(dev, PGC_ERROR_RANGE);
}

/* TSIZE controls text horizontal spacing. */
static void
hndl_tsize(pgc_t *pgc)
{
    int32_t param = 0;

    if (!pgc_param_coord(pgc, &param))
        return;

    pgc_log("PGC: TSIZE %i\n", param);
    pgc->tsize = param;
}

/*
 * Both WINDOW and VWPORT end by recomputing the window-to-viewport scale,
 * one factor per axis, from the two extents. An extent of zero or less
 * leaves the previous factor in place.
 */
void
pgc_window_scale(pgc_t *dev)
{
    int32_t win_w = (int32_t) dev->win_x2 - (int32_t) dev->win_x1;
    int32_t win_h = (int32_t) dev->win_y2 - (int32_t) dev->win_y1;
    int32_t vp_w  = (int32_t) dev->vp_x2 - (int32_t) dev->vp_x1;
    int32_t vp_h  = (int32_t) dev->vp_y2 - (int32_t) dev->vp_y1;

    if (win_w > 0 && vp_w > 0) {
        dev->win_sc_x = (double) vp_w / (double) win_w;
        dev->win_fx_x = pgc_fw_div((uint32_t) vp_w << 16, (uint32_t) win_w << 16);
    }

    if (win_h > 0 && vp_h > 0) {
        dev->win_sc_y = (double) vp_h / (double) win_h;
        dev->win_fx_y = pgc_fw_div((uint32_t) vp_h << 16, (uint32_t) win_h << 16);
    }

    pgc_log("PGC: window scale %f, %f\n", dev->win_sc_x, dev->win_sc_y);
}

/*
 * VWPORT sets up the viewport (roughly, the clip rectangle) in
 * raster coordinates, measured from the bottom left of the screen.
 * Both firmwares check the whole rectangle against the image with
 * unsigned compares before storing any of it; a rejected one raises a
 * range error and leaves the old viewport and scale in place.
 */
static void
hndl_vwport(pgc_t *dev)
{
    int16_t x1;
    int16_t x2;
    int16_t y1;
    int16_t y2;

    if (!pgc_param_word(dev, &x1))
        return;
    if (!pgc_param_word(dev, &x2))
        return;
    if (!pgc_param_word(dev, &y1))
        return;
    if (!pgc_param_word(dev, &y2))
        return;

    pgc_log("PGC: VWPORT %i,%i,%i,%i\n", x1, x2, y1, y2);

    if ((uint16_t) x2 <= (uint16_t) x1 || (uint16_t) x2 > dev->img_w - 1 ||
        (uint16_t) y2 <= (uint16_t) y1 || (uint16_t) y2 > dev->img_h - 1) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    dev->vp_x1 = x1;
    dev->vp_x2 = x2;
    dev->vp_y1 = y1;
    dev->vp_y2 = y2;

    pgc_window_scale(dev);
}

/*
 * WINDOW defines the coordinate system in use. Its corners are
 * coordinates, unlike VWPORT, whose corners are PEL counts. A window
 * with an extent of zero or less is rejected whole, as VWPORT is.
 */
static void
hndl_window(pgc_t *dev)
{
    int32_t x1;
    int32_t x2;
    int32_t y1;
    int32_t y2;

    if (!pgc_param_coord(dev, &x1))
        return;
    if (!pgc_param_coord(dev, &x2))
        return;
    if (!pgc_param_coord(dev, &y1))
        return;
    if (!pgc_param_coord(dev, &y2))
        return;

    pgc_log("PGC: WINDOW %i,%i,%i,%i\n", x1 >> 16, x2 >> 16, y1 >> 16, y2 >> 16);

    if (x2 <= x1 || y2 <= y1) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return;
    }

    dev->win_x1 = x1 >> 16;
    dev->win_x2 = x2 >> 16;
    dev->win_y1 = y1 >> 16;
    dev->win_y2 = y2 >> 16;

    pgc_window_scale(dev);
}

/*
 * The list of commands implemented by this mini-PGC.
 *
 * In order to support the original PGC and clones, we support two lists;
 * core commands (listed below) and subclass commands (listed in the clone).
 *
 * Each row has five parameters:
 *  ASCII-mode command
 *  Hex-mode command
 *  Function that executes this command
 *  Function that parses this command when building a command list
 *  Parameter for the parse function
 *
 * TODO: This list omits the PGC's undocumented SCAN (5Fh; F025:0200 in the
 *       firmware's table, not in the Technical Reference).
 *
 * The following ASCII entries have special meaning:
 * ~~~~~~  command is valid only in hex mode
 * ******  end of subclass command list, now process core command list
 * @@@@@@  end of core command list
 *
 */
static const pgc_cmd_t pgc_commands[] = {
    { "ARC",    0x3c, hndl_arc,     parse_arc,        0 }, /* Beige */
    { "AR",     0x3c, hndl_arc,     parse_arc,        0 },
    { "AREA",   0xc0, hndl_area,    NULL,             0 },
    { "A",      0xc0, hndl_area,    NULL,             0 },
    {"AREABC",  0xc1, hndl_areabc,  pgc_parse_bytes,  1 },
    { "AB",     0xc1, hndl_areabc,  pgc_parse_bytes,  1 },
    { "AREAPT", 0xe7, hndl_areapt,  pgc_parse_words,  16},
    { "AP",     0xe7, hndl_areapt,  pgc_parse_words,  16},
    { "~~~~~~", 0x43, hndl_c,       NULL,             0 },
    { "CA",     0xd2, hndl_ca,      NULL,             0 },
    { "CIRCLE", 0x38, hndl_circle,  pgc_parse_coords, 1 },
    { "CI",     0x38, hndl_circle,  pgc_parse_coords, 1 },
    { "CLBEG",  0x70, hndl_clbeg,   NULL,             0 },
    { "CB",     0x70, hndl_clbeg,   NULL,             0 },
    { "CLDEL",  0x74, hndl_cldel,   pgc_parse_bytes,  1 },
    { "CD",     0x74, hndl_cldel,   pgc_parse_bytes,  1 },
    { "CLEND",  0x71, hndl_clend,   NULL,             0 },
    { "CE",     0x71, hndl_clend,   NULL,             0 }, /* Beige: CLEND's short form was missing */
    { "CLRUN",  0x72, hndl_clrun,   pgc_parse_bytes,  1 },
    { "CR",     0x72, hndl_clrun,   pgc_parse_bytes,  1 },
    { "CLRD",   0x75, hndl_clread,  pgc_parse_bytes,  1 },
    { "CRD",    0x75, hndl_clread,  pgc_parse_bytes,  1 },
    { "CLOOP",  0x73, hndl_cloop,   NULL,             0 },
    { "CL",     0x73, hndl_cloop,   NULL,             0 },
    { "CLEARS", 0x0f, hndl_clears,  pgc_parse_bytes,  1 },
    { "CLS",    0x0f, hndl_clears,  pgc_parse_bytes,  1 },
    { "COLOR",  0x06, hndl_color,   pgc_parse_bytes,  1 },
    { "C",      0x06, hndl_color,   pgc_parse_bytes,  1 },
    { "CX",     0xd1, hndl_cx,      NULL,             0 },
    { "DISPLA", 0xd0, hndl_display, pgc_parse_bytes,  1 },
    { "DI",     0xd0, hndl_display, pgc_parse_bytes,  1 },
    { "DRAW",   0x28, hndl_draw,    pgc_parse_coords, 2 },
    { "D",      0x28, hndl_draw,    pgc_parse_coords, 2 },
    { "DRAWR",  0x29, hndl_drawr,   pgc_parse_coords, 2 }, /* Beige */
    { "DR",     0x29, hndl_drawr,   pgc_parse_coords, 2 },
    { "FILMSK", 0xef, hndl_filmsk,  pgc_parse_bytes,  1 },
    { "FM",     0xef, hndl_filmsk,  pgc_parse_bytes,  1 },
    { "ELIPSE", 0x39, hndl_ellipse, pgc_parse_coords, 2 },
    { "EL",     0x39, hndl_ellipse, pgc_parse_coords, 2 },
    { "FLOOD",  0x07, hndl_flood,   pgc_parse_bytes,  1 },
    { "F",      0x07, hndl_flood,   pgc_parse_bytes,  1 },
    { "IMAGEW", 0xd9, hndl_imagew,  parse_imagew,     0 },
    { "IW",     0xd9, hndl_imagew,  parse_imagew,     0 },
    { "LINFUN", 0xeb, hndl_linfun,  pgc_parse_bytes,  1 },
    { "LF",     0xeb, hndl_linfun,  pgc_parse_bytes,  1 },
    { "LINPAT", 0xea, hndl_linpat,  pgc_parse_words,  1 },
    { "LP",     0xea, hndl_linpat,  pgc_parse_words,  1 },
    { "LUTINT", 0xec, hndl_lutint,  pgc_parse_bytes,  1 },
    { "LI",     0xec, hndl_lutint,  pgc_parse_bytes,  1 },
    { "LUTRD",  0x50, hndl_lutrd,   pgc_parse_bytes,  1 },
    { "LUTSAV", 0xed, hndl_lutsav,  NULL,             0 },
    { "LUT",    0xee, hndl_lut,     pgc_parse_bytes,  4 },
    { "MASK",   0xe8, hndl_mask,    pgc_parse_bytes,  1 }, /* Beige */
    { "MK",     0xe8, hndl_mask,    pgc_parse_bytes,  1 },
    { "MOVE",   0x10, hndl_move,    pgc_parse_coords, 2 },
    { "M",      0x10, hndl_move,    pgc_parse_coords, 2 },
    { "MOVE3",  0x12, hndl_move3,   pgc_parse_coords, 3 },
    { "M3",     0x12, hndl_move3,   pgc_parse_coords, 3 },
    { "MOVER",  0x11, hndl_mover,   pgc_parse_coords, 2 },
    { "MR",     0x11, hndl_mover,   pgc_parse_coords, 2 },
    { "MOVER3", 0x13, hndl_mover3,  pgc_parse_coords, 3 },
    { "MR3",    0x13, hndl_mover3,  pgc_parse_coords, 3 },
    { "PRMFIL", 0xe9, hndl_prmfil,  pgc_parse_bytes,  1 },
    { "PF",     0xe9, hndl_prmfil,  pgc_parse_bytes,  1 },
    { "POINT",  0x08, hndl_point,   NULL,             0 }, /* Beige */
    { "PT",     0x08, hndl_point,   NULL,             0 },
    { "POLY",   0x30, hndl_poly,    parse_poly,       0 },
    { "P",      0x30, hndl_poly,    parse_poly,       0 },
    { "POLYR",  0x31, hndl_polyr,   parse_poly,       0 }, /* Beige */
    { "PR",     0x31, hndl_polyr,   parse_poly,       0 },
    { "RECT",   0x34, hndl_rect,    pgc_parse_coords, 2 },
    { "R",      0x34, hndl_rect,    pgc_parse_coords, 2 },
    { "RECTR",  0x35, hndl_rectr,   pgc_parse_coords, 2 },
    { "RR",     0x35, hndl_rectr,   pgc_parse_coords, 2 },
    { "RESETF", 0x04, hndl_resetf,  NULL,             0 },
    { "SECTOR", 0x3d, hndl_sector,  parse_arc,        0 }, /* Beige */
    { "S",      0x3d, hndl_sector,  parse_arc,        0 },
    { "RF",     0x04, hndl_resetf,  NULL,             0 },
    { "TEXT",   0x80, hndl_text,    parse_text_string, 0 },
    { "T",      0x80, hndl_text,    parse_text_string, 0 },
    { "TJUST",  0x85, hndl_tjust,   pgc_parse_bytes,  2 },
    { "TJ",     0x85, hndl_tjust,   pgc_parse_bytes,  2 },
    { "TSIZE",  0x81, hndl_tsize,   pgc_parse_coords, 1 },
    { "TS",     0x81, hndl_tsize,   pgc_parse_coords, 1 },
    { "VWPORT", 0xb2, hndl_vwport,  pgc_parse_words,  4 },
    { "VWP",    0xb2, hndl_vwport,  pgc_parse_words,  4 },
    { "WAIT",   0x05, hndl_wait,    pgc_parse_words,  1 },
    { "W",      0x05, hndl_wait,    pgc_parse_words,  1 },
    { "WINDOW", 0xb3, hndl_window,  pgc_parse_coords, 4 },
    { "WI",     0xb3, hndl_window,  pgc_parse_coords, 4 },

    /* Beige: the 3D, transformation and read-back commands, and BUFFER */
    { "BUFFER", 0x4f, hndl_buffer,  pgc_parse_bytes,  2 },
    { "BU",     0x4f, hndl_buffer,  pgc_parse_bytes,  2 },
    { "CLIPH",  0xaa, hndl_cliph,   pgc_parse_bytes,  1 },
    { "CH",     0xaa, hndl_cliph,   pgc_parse_bytes,  1 },
    { "CLIPY",  0xab, hndl_clipy,   pgc_parse_bytes,  1 },
    { "CY",     0xab, hndl_clipy,   pgc_parse_bytes,  1 },
    { "CONVRT", 0xaf, hndl_convrt,  NULL,             0 },
    { "CV",     0xaf, hndl_convrt,  NULL,             0 },
    { "DISTAN", 0xb1, hndl_distan,  pgc_parse_coords, 1 },
    { "DS",     0xb1, hndl_distan,  pgc_parse_coords, 1 },
    { "DISTH",  0xa8, hndl_disth,   pgc_parse_coords, 1 },
    { "DH",     0xa8, hndl_disth,   pgc_parse_coords, 1 },
    { "DISTY",  0xa9, hndl_disty,   pgc_parse_coords, 1 },
    { "DY",     0xa9, hndl_disty,   pgc_parse_coords, 1 },
    { "DRAW3",  0x2a, hndl_draw3,   pgc_parse_coords, 3 },
    { "D3",     0x2a, hndl_draw3,   pgc_parse_coords, 3 },
    { "DRAWR3", 0x2b, hndl_drawr3,  pgc_parse_coords, 3 },
    { "DR3",    0x2b, hndl_drawr3,  pgc_parse_coords, 3 },
    { "FLAGRD", 0x51, hndl_flagrd,  pgc_parse_bytes,  1 },
    { "FRD",    0x51, hndl_flagrd,  pgc_parse_bytes,  1 },
    { "MATXRD", 0x52, hndl_matxrd,  pgc_parse_bytes,  1 },
    { "MRD",    0x52, hndl_matxrd,  pgc_parse_bytes,  1 },
    { "MDIDEN", 0x90, hndl_mdiden,  NULL,             0 },
    { "MDI",    0x90, hndl_mdiden,  NULL,             0 },
    { "MDMATX", 0x97, hndl_mdmatx,  pgc_parse_coords, 16 },
    { "MDM",    0x97, hndl_mdmatx,  pgc_parse_coords, 16 },
    { "MDORG",  0x91, hndl_mdorg,   pgc_parse_coords, 3 },
    { "MDO",    0x91, hndl_mdorg,   pgc_parse_coords, 3 },
    { "MDROTX", 0x93, hndl_mdrotx,  pgc_parse_words,  1 },
    { "MDX",    0x93, hndl_mdrotx,  pgc_parse_words,  1 },
    { "MDROTY", 0x94, hndl_mdroty,  pgc_parse_words,  1 },
    { "MDY",    0x94, hndl_mdroty,  pgc_parse_words,  1 },
    { "MDROTZ", 0x95, hndl_mdrotz,  pgc_parse_words,  1 },
    { "MDZ",    0x95, hndl_mdrotz,  pgc_parse_words,  1 },
    { "MDSCAL", 0x92, hndl_mdscal,  pgc_parse_coords, 3 },
    { "MDS",    0x92, hndl_mdscal,  pgc_parse_coords, 3 },
    { "MDTRAN", 0x96, hndl_mdtran,  pgc_parse_coords, 3 },
    { "MDT",    0x96, hndl_mdtran,  pgc_parse_coords, 3 },
    { "POINT3", 0x09, hndl_point3,  NULL,             0 },
    { "PT3",    0x09, hndl_point3,  NULL,             0 },
    { "POLY3",  0x32, hndl_poly3,   parse_poly3,      0 },
    { "P3",     0x32, hndl_poly3,   parse_poly3,      0 },
    { "POLYR3", 0x33, hndl_polyr3,  parse_poly3,      0 },
    { "PR3",    0x33, hndl_polyr3,  parse_poly3,      0 },
    { "PROJCT", 0xb0, hndl_projct,  pgc_parse_bytes,  1 },
    { "PRO",    0xb0, hndl_projct,  pgc_parse_bytes,  1 },
    { "VWIDEN", 0xa0, hndl_vwiden,  NULL,             0 },
    { "VWI",    0xa0, hndl_vwiden,  NULL,             0 },
    { "VWMATX", 0xa7, hndl_vwmatx,  pgc_parse_coords, 16 },
    { "VWM",    0xa7, hndl_vwmatx,  pgc_parse_coords, 16 },
    { "VWROTX", 0xa3, hndl_vwrotx,  pgc_parse_words,  1 },
    { "VWX",    0xa3, hndl_vwrotx,  pgc_parse_words,  1 },
    { "VWROTY", 0xa4, hndl_vwroty,  pgc_parse_words,  1 },
    { "VWY",    0xa4, hndl_vwroty,  pgc_parse_words,  1 },
    { "VWROTZ", 0xa5, hndl_vwrotz,  pgc_parse_words,  1 },
    { "VWZ",    0xa5, hndl_vwrotz,  pgc_parse_words,  1 },
    { "VWRPT",  0xa1, hndl_vwrpt,   pgc_parse_coords, 3 },
    { "VWR",    0xa1, hndl_vwrpt,   pgc_parse_coords, 3 },

    /* Beige: text angle, user-defined characters, image read-back */
    { "IMAGER", 0xd8, hndl_imager,  pgc_parse_words,  3 },
    { "IR",     0xd8, hndl_imager,  pgc_parse_words,  3 },
    { "TANGLE", 0x82, hndl_tangle,  pgc_parse_words,  1 },
    { "TA",     0x82, hndl_tangle,  pgc_parse_words,  1 },
    { "TDEFIN", 0x84, hndl_tdefin,  parse_tdefin,     0 },
    { "TD",     0x84, hndl_tdefin,  parse_tdefin,     0 },
    { "TEXTP",  0x83, hndl_textp,   parse_text_string, 0 },
    { "TP",     0x83, hndl_textp,   parse_text_string, 0 },

    { "@@@@@@", 0x00, NULL,         NULL,             0 }
};

/* When the wake timer expires, that's when the drawing thread is actually
 * woken */
static void
wake_timer(void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: woke up\n");
#endif

    thread_set_event(dev->pgc_wake_thread);
}

/*
 * The PGC drawing thread main loop.
 *
 * Read in commands and execute them ad infinitum.
 */
static void
pgc_thread(void *priv)
{
    pgc_t           *dev = (pgc_t *) priv;
    const pgc_cmd_t *cmd;

#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: thread begins\n");
#endif

    for (;;) {
        if (!parse_command(dev, &cmd)) {
            /* Are we shutting down? */
            if (dev->stopped) {
#ifdef ENABLE_PGC_LOG
                pgc_log("PGC: Thread stopping...\n");
#endif
                dev->stopped = 0;
                break;
            }

            /* Nope, just a reset. */
            continue;
        }

        pgc_log("PGC: Command: [%02x] '%s' found = %i\n",
                dev->hex_command, dev->asc_command, (cmd != NULL));

        if (cmd) {
            dev->result_count = 0;
            (*cmd->handler)(dev);
        } else
            pgc_error(dev, PGC_ERROR_OPCODE);
    }

#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: thread stopped\n");
#endif
}

/* Parameter passed is not a number: abort. */
static int
err_digit(pgc_t *dev)
{
    uint8_t asc;

    do {
        /* Swallow everything until the next separator */
        if (!dev->inputbyte(dev, &asc))
            return 0;
    } while (!is_whitespace(asc));

    pgc_error(dev, PGC_ERROR_DIGIT);

    return 0;
}

/* Output a byte, either as hex or ASCII depending on the mode. */
int
pgc_result_byte(pgc_t *dev, uint8_t val)
{
    char buf[20];

    if (!dev->ascii_mode)
        return output_byte(dev, val);

    if (dev->result_count) {
        if (!output_byte(dev, ','))
            return 0;
    }
    sprintf(buf, "%i", val);
    dev->result_count++;

    return output_string(dev, buf);
}

/* Output a word, either as hex or ASCII depending on the mode. */
int
pgc_result_word(pgc_t *dev, int16_t val)
{
    char buf[20];

    if (!dev->ascii_mode) {
        if (!output_byte(dev, val & 0xFF))
            return 0;
        return output_byte(dev, val >> 8);
    }

    if (dev->result_count) {
        if (!output_byte(dev, ','))
            return 0;
    }
    sprintf(buf, "%i", val);
    dev->result_count++;

    return output_string(dev, buf);
}

/* Report an error, either in ASCII or in hex. */
int
pgc_error(pgc_t *dev, int err)
{
    if (dev->mapram[0x308]) {
        /* Errors enabled? */
        if (dev->ascii_mode) {
            /* Codes are 1-based; the ROM table starts at RANGE. */
            if (err >= PGC_ERROR_RANGE && err <= PGC_ERROR_MISSING)
                return error_string(dev, pgc_err_msgs[err - 1]);
            return error_string(dev, "Unknown error\r");
        } else {
            return error_byte(dev, err);
        }
    }

    return 1;
}

/* Initialize RAM and registers to default values. */
void
pgc_reset(pgc_t *dev)
{
    memset(dev->mapram, 0x00, sizeof(dev->mapram));

    /* The 'CGA disable' jumper is not currently implemented. */
    dev->mapram[0x30b] = dev->cga_enabled = 1;
    dev->mapram[0x30c]                    = dev->cga_enabled;
    dev->mapram[0x30d]                    = dev->cga_enabled;

    if (dev->cga_enabled)
        mem_mapping_enable(&dev->cga_mapping);
    else
        mem_mapping_disable(&dev->cga_mapping);

    dev->mapram[0x3f8] = 0x03; /* minor version */
    dev->mapram[0x3f9] = 0x01; /* minor version */
    dev->mapram[0x3fb] = 0xa5; /* } */
    dev->mapram[0x3fc] = 0x5a; /* PGC self-test passed */
    dev->mapram[0x3fd] = 0x55; /* } */
    dev->mapram[0x3fe] = 0x5a; /* } */

    dev->ascii_mode = 1; /* start off in ASCII mode */
    pgc_mat_identity(dev->md_mat); /* Beige: RESETF leaves the matrices alone */
    pgc_mat_identity(dev->vw_mat);
    dev->buffer_ctl = 0;
    pgc_reset_flags(dev);

    /* Reset panning: the screen shows the framebuffer from its top left. */
    dev->pan_x     = 0;
    dev->pan_y     = 0;
    dev->scan_left = 0;
    dev->scan_top  = 0;

    /* Empty command lists. */
    for (uint16_t n = 0; n < 256; n++) {
        dev->clist[n].wrptr  = 0;
        dev->clist[n].rdptr  = 0;
        dev->clist[n].repeat = 0;
        dev->clist[n].chain  = 0;
    }
    dev->clcur = NULL;

    /* Beige: and no TDEFIN characters. */
    for (int i = 0; i < 256; i++) {
        free(dev->tdef[i]);
        dev->tdef[i] = NULL;
    }

    /* Select CGA display. */
    dev->cga_selected = -1;
    pgc_setdisplay(dev, dev->cga_enabled);

    /* Default palette is 0. */
    init_lut(dev, 0);
    hndl_lutsav(dev);

    if (dev->on_reset)
        dev->on_reset(dev);
}

/*
 * Warm restart, requested by the host writing nonzero to C6307. The
 * firmware abandons the command in progress, zeroes the six FIFO
 * pointers and clears the flag; drawing state, command mode and the
 * rest of the communication area are left alone.
 */
void
pgc_warm_reset(pgc_t *dev)
{
    memset(&dev->mapram[0x300], 0x00, 6);
    dev->mapram[0x307] = 0;
    dev->clcur         = NULL;
}

/*
 * Switch between CGA mode (DISPLAY 1) and native mode (DISPLAY 0).
 * Only the displayed screen changes: the emulator RAM is card hardware
 * the host reaches through the bus interface whichever screen is shown,
 * so the B8000 window stays mapped.
 */
void
pgc_setdisplay(pgc_t *dev, int cga)
{
    pgc_log("PGC: setdisplay(%i): cga_selected=%i cga_enabled=%i\n",
            cga, dev->cga_selected, dev->cga_enabled);

    if (dev->cga_selected != (dev->cga_enabled && cga)) {
        dev->cga_selected = (dev->cga_enabled && cga);
        dev->displine     = 0;

        if (dev->cga_selected) {
            dev->screenw = PGC_CGA_WIDTH;
            dev->screenh = PGC_CGA_HEIGHT;
        } else {
            dev->screenw = dev->visw;
            dev->screenh = dev->vish;
        }

        pgc_recalctimings(dev);
    }
}

/*
 * When idle, the PGC drawing thread sleeps. pgc_wake() awakens it - but
 * not immediately. Like the Voodoo, it has a short delay so that writes
 * can be batched.
 */
void
pgc_wake(pgc_t *dev)
{
    if (!timer_is_enabled(&dev->wake_timer))
        timer_set_delay_u64(&dev->wake_timer, WAKE_DELAY);
}

/*
 * Wait for the host to change something: a FIFO pointer, the fast FIFO
 * or a restart flag. Every such change arms the wake timer whether or
 * not this thread is asleep, and the event it sets is sticky, so a
 * change that lands between the caller's test and this wait is not
 * lost. The caller re-tests its whole condition after every wake.
 */
void
pgc_sleep(pgc_t *dev)
{
    pgc_log("PGC: sleeping on %i 0x%02x 0x%02x\n", dev->stopped,
            dev->mapram[0x300], dev->mapram[0x301]);

    if (dev->stopped)
        return;

    thread_wait_event(dev->pgc_wake_thread, -1);
    thread_reset_event(dev->pgc_wake_thread);
}

/* Pull the next byte from the current command list. */
int
pgc_clist_byte(pgc_t *dev, uint8_t *val)
{
    if (dev->clcur == NULL)
        return 0;

    if (dev->clcur->rdptr < dev->clcur->wrptr)
        *val = dev->clcur->list[dev->clcur->rdptr++];
    else
        *val = 0;

    /* If we've reached the end, reset to the beginning and
     * (if repeating) run the repeat */
    if (dev->clcur->rdptr >= dev->clcur->wrptr) {
        dev->clcur->rdptr = 0;
        dev->clcur->repeat--;
        if (dev->clcur->repeat == 0)
            dev->clcur = dev->clcur->chain;
    }

    return 1;
}

/*
 * Read in a byte, either as hex (1 byte) or ASCII (decimal).
 * Returns 0 if PGC reset detected while the value is being read.
 */
int
pgc_param_byte(pgc_t *dev, uint8_t *val)
{
    int32_t c;

    if (dev->clcur)
        return pgc_clist_byte(dev, val);

    if (!dev->ascii_mode)
        return dev->inputbyte(dev, val);

    if (!pgc_param_coord(dev, &c))
        return 0;

    c = (c >> 16); /* drop fractional part */
    if (c > 255) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return 0;
    }
    *val = (uint8_t) c;

    return 1;
}

/*
 * Read in a word, either as hex (2 bytes) or ASCII (decimal).
 * Returns 0 if PGC reset detected while the value is being read.
 */
int
pgc_param_word(pgc_t *dev, int16_t *val)
{
    uint8_t lo;
    uint8_t hi;
    int32_t c;

    if (dev->clcur) {
        if (!pgc_clist_byte(dev, &lo))
            return 0;
        if (!pgc_clist_byte(dev, &hi))
            return 0;
        *val = (((int16_t) hi) << 8) | lo;

        return 1;
    }

    if (!dev->ascii_mode) {
        if (!dev->inputbyte(dev, &lo))
            return 0;
        if (!dev->inputbyte(dev, &hi))
            return 0;
        *val = (((int16_t) hi) << 8) | lo;

        return 1;
    }

    if (!pgc_param_coord(dev, &c))
        return 0;

    c = (c >> 16);
    if (c > 0x7fff || c < -0x7fff) {
        pgc_error(dev, PGC_ERROR_RANGE);
        return 0;
    }
    *val = (int16_t) c;

    return 1;
}

typedef enum {
    PS_MAIN,
    PS_FRACTION,
    PS_EXPONENT
} parse_state_t;

/*
 * Read in a PGC coordinate.
 *
 * Either as hex (4 bytes) or ASCII (xxxx.yyyyEeee)
 *
 * Returns 0 if PGC reset detected while the value is being read.
 */
int
pgc_param_coord(pgc_t *dev, int32_t *value)
{
    uint8_t       asc;
    int           sign  = 1;
    int           esign = 1;
    int           n;
    uint16_t      dp       = 1;
    uint16_t      integer  = 0;
    uint16_t      frac     = 0;
    uint16_t      exponent = 0;
    uint32_t      res;
    parse_state_t state = PS_MAIN;
    uint8_t       encoded[4];

    /* If there is a command list running, pull the bytes out of that
     * command list */
    if (dev->clcur) {
        for (n = 0; n < 4; n++)
            if (!pgc_clist_byte(dev, &encoded[n]))
                return 0;
        integer = (((int16_t) encoded[1]) << 8) | encoded[0];
        frac    = (((int16_t) encoded[3]) << 8) | encoded[2];

        *value = (((int32_t) integer) << 16) | frac;
        return 1;
    }

    /*
     * In hex mode a coordinate is an integer word and a fraction word,
     * unless a subclass (the IM-1024, through IPREC) has narrowed it to
     * the integer alone.
     */
    if (!dev->ascii_mode && dev->coord_words) {
        for (n = 0; n < 2; n++)
            if (!dev->inputbyte(dev, &encoded[n]))
                return 0;
        integer = (((int16_t) encoded[1]) << 8) | encoded[0];

        *value = ((int32_t) integer) << 16;
        return 1;
    }

    if (!dev->ascii_mode) {
        for (n = 0; n < 4; n++)
            if (!dev->inputbyte(dev, &encoded[n]))
                return 0;
        integer = (((int16_t) encoded[1]) << 8) | encoded[0];
        frac    = (((int16_t) encoded[3]) << 8) | encoded[2];

        *value = (((int32_t) integer) << 16) | frac;
        return 1;
    }

    /* Parsing an ASCII value; skip separators. */
    do {
        if (!dev->inputbyte(dev, &asc))
            return 0;
        if (asc == '-')
            sign = -1;
    } while (is_whitespace(asc));

    /* There had better be a digit next. */
    if (!isdigit(asc)) {
        pgc_error(dev, PGC_ERROR_MISSING);
        return 0;
    }

    do {
        switch (asc) {
            /* Decimal point is acceptable in 'main' state
             * (start of fraction) not otherwise */
            case '.':
                if (state == PS_MAIN) {
                    if (!dev->inputbyte(dev, &asc))
                        return 0;
                    state = PS_FRACTION;
                    continue;
                } else {
                    pgc_error(dev, PGC_ERROR_MISSING);
                    return err_digit(dev);
                }

            /* Scientific notation. */
            case 'd':
            case 'D':
            case 'e':
            case 'E':
                esign = 1;
                if (!dev->inputbyte(dev, &asc))
                    return 0;
                if (asc == '-') {
                    sign = -1;
                    if (!dev->inputbyte(dev, &asc))
                        return 0;
                }
                state = PS_EXPONENT;
                continue;

            /* Should be a number or a separator. */
            default:
                if (is_whitespace(asc))
                    break;
                if (!isdigit(asc)) {
                    pgc_error(dev, PGC_ERROR_MISSING);
                    return err_digit(dev);
                }
                asc -= '0'; /* asc is digit */

                switch (state) {
                    case PS_MAIN:
                        integer = (integer * 10) + asc;
                        if (integer & 0x8000) {
                            /* Overflow */
                            pgc_error(dev, PGC_ERROR_RANGE);
                            integer = 0x7fff;
                        }
                        break;

                    case PS_FRACTION:
                        frac = (frac * 10) + asc;
                        dp *= 10;
                        break;

                    case PS_EXPONENT:
                        exponent = (exponent * 10) + asc;
                        break;
                }
        }

        if (!dev->inputbyte(dev, &asc))
            return 0;
    } while (!is_whitespace(asc));

    res = (frac << 16) / dp;
    pgc_log("PGC: integer=%u frac=%u exponent=%u dp=%i res=0x%08lx\n",
            integer, frac, exponent, dp, res);

    res = (res & 0xffff) | (integer << 16);
    if (exponent) {
        for (n = 0; n < exponent; n++) {
            if (esign > 0)
                res *= 10;
            else
                res /= 10;
        }
    }
    *value = sign * res;

    return 1;
}

/*
 * Add a byte to a command list.
 *
 * We allow command lists to be arbitrarily large.
 */
int
pgc_cl_append(pgc_cl_t *list, uint8_t v)
{
    uint8_t *buf;

    if (list->listmax == 0 || list->list == NULL) {
        list->list = (uint8_t *) calloc(1, 4096);
        if (!list->list) {
#ifdef ENABLE_PGC_LOG
            pgc_log("PGC: out of memory initializing command list\n");
#endif
            return 0;
        }
        list->listmax = 4096;
    }

    while (list->wrptr >= list->listmax) {
        buf = (uint8_t *) realloc(list->list, 2 * list->listmax);
        if (!buf) {
#ifdef ENABLE_PGC_LOG
            pgc_log("PGC: out of memory growing command list\n");
#endif
            return 0;
        }
        list->list = buf;
        list->listmax *= 2;
    }

    list->list[list->wrptr++] = v;

    return 1;
}

/* Parse but don't execute a command with a fixed number of byte parameters. */
int
pgc_parse_bytes(pgc_t *dev, pgc_cl_t *cl, int count)
{
    uint8_t *param = (uint8_t *) calloc(1, count);

    if (!param) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return 0;
    }

    for (int n = 0; n < count; n++) {
        if (!pgc_param_byte(dev, &param[n])) {
            free(param);
            return 0;
        }

        if (!pgc_cl_append(cl, param[n])) {
            pgc_error(dev, PGC_ERROR_OVERFLOW);
            free(param);
            return 0;
        }
    }

    free(param);

    return 1;
}

/* Parse but don't execute a command with a fixed number of word parameters. */
int
pgc_parse_words(pgc_t *dev, pgc_cl_t *cl, int count)
{
    int16_t *param = (int16_t *) calloc(count, sizeof(int16_t));

    if (!param) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return 0;
    }

    for (int n = 0; n < count; n++) {
        if (!pgc_param_word(dev, &param[n])) {
            free(param);
            return 0;
        }

        if (!pgc_cl_append(cl, param[n] & 0xff) || !pgc_cl_append(cl, param[n] >> 8)) {
            pgc_error(dev, PGC_ERROR_OVERFLOW);
            free(param);
            return 0;
        }
    }

    free(param);

    return 1;
}

/* Parse but don't execute a command with a fixed number of coord parameters */
int
pgc_parse_coords(pgc_t *dev, pgc_cl_t *cl, int count)
{
    int32_t *param = (int32_t *) calloc(count, sizeof(int32_t));
    int      n;

    if (!param) {
        pgc_error(dev, PGC_ERROR_OVERFLOW);
        return 0;
    }

    for (n = 0; n < count; n++) {
        if (!pgc_param_coord(dev, &param[n])) {
            free(param);
            return 0;
        }
    }

    /* Here is how the real PGC serializes coords:
     *
     * 100.5 -> 64 00 00 80  ie 0064.8000
     * 100.3 -> 64 00 CD 4C  ie 0064.4CCD
     */
    for (n = 0; n < count; n++) {
        /* Serialize integer part. */
        if (!pgc_cl_append(cl, (param[n] >> 16) & 0xff) || !pgc_cl_append(cl, (param[n] >> 24) & 0xff) ||

            /* Serialize fraction part. */
            !pgc_cl_append(cl, (param[n]) & 0xff) || !pgc_cl_append(cl, (param[n] >> 8) & 0xff)) {
            pgc_error(dev, PGC_ERROR_OVERFLOW);
            free(param);
            return 0;
        }
    }

    free(param);

    return 1;
}

/*
 * Convert coordinates based on the current window / viewport to raster
 * coordinates. The window maps onto the viewport, so the distance from the
 * window origin is scaled before the viewport origin is added, and the
 * result is rounded to the nearest PEL (IBM PGC Technical Reference,
 * "Two-Dimensional Transformation").
 */
void
pgc_dto_raster(pgc_t *dev, double *x, double *y)
{
#ifdef ENABLE_PGC_LOG
    double x0 = *x, y0 = *y;
#endif

    *x = floor((*x - dev->win_x1) * dev->win_sc_x + 0.5) + dev->vp_x1;
    *y = floor((*y - dev->win_y1) * dev->win_sc_y + 0.5) + dev->vp_y1;

    pgc_log("PGC: coords to raster: (%f, %f) -> (%f, %f)\n", x0, y0, *x, *y);
}

/* Overloads that take ints. */
void
pgc_sto_raster(pgc_t *dev, int16_t *x, int16_t *y)
{
    double xd = *x;
    double yd = *y;

    pgc_dto_raster(dev, &xd, &yd);
    *x = (int16_t) xd;
    *y = (int16_t) yd;
}

void
pgc_ito_raster(pgc_t *dev, int32_t *x, int32_t *y)
{
    double xd = *x;
    double yd = *y;

    pgc_dto_raster(dev, &xd, &yd);
    *x = (int32_t) xd;
    *y = (int32_t) yd;
}

void
pgc_recalctimings(pgc_t *dev)
{
    double  disptime;
    double _dispontime;
    double _dispofftime;
    double  pixel_clock = (cpuclock / (dev->cga_selected ? 25175000.0 : dev->native_pixel_clock) * (double) (1ULL << 32));
    uint8_t crtc0 = 97; /* Value from MDA, taken from there due to the 25 MHz refresh rate. */
    uint8_t crtc1 = 80; /* Value from MDA, taken from there due to the 25 MHz refresh rate. */

    /* Multiply pixel clock by 8. */
    pixel_clock     *= 8.0;
    /* Use a fixed 640x400 display. */
    disptime         = crtc0 + 1;
    _dispontime      = crtc1;
    _dispofftime     = disptime - _dispontime;
    _dispontime     *= pixel_clock;
    _dispofftime    *= pixel_clock;
    dev->dispontime  = (uint64_t) (int64_t) (_dispontime);
    dev->dispofftime = (uint64_t) (int64_t) (_dispofftime);
}

/* Write to CGA registers are copied into the transfer memory buffer. */
void
pgc_out(uint16_t addr, uint8_t val, void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

    pgc_log("PGC: out(%04x, %02x)\n", addr, val);

    switch (addr) {
        case 0x03d0: /* CRTC Index register */
        case 0x03d2:
        case 0x03d4:
        case 0x03d6:
            dev->mapram[0x03d0] = val;
            break;

        case 0x03d1: /* CRTC Data register */
        case 0x03d3:
        case 0x03d5:
        case 0x03d7:
            if (dev->mapram[0x03d0] < 18)
                dev->mapram[0x03e0 + dev->mapram[0x03d0]] = val;
            break;

        case 0x03d8: /* CRTC Mode Control register */
            dev->mapram[0x03d8] = val;
            break;

        case 0x03d9: /* CRTC Color Select register */
            dev->mapram[0x03d9] = val;
            break;

        default:
            break;
    }
}

/* Read back the CGA registers. */
uint8_t
pgc_in(uint16_t addr, void *priv)
{
    const pgc_t *dev = (pgc_t *) priv;
    uint8_t      ret = 0xff;

    switch (addr) {
        case 0x03d0: /* CRTC Index register */
        case 0x03d2:
        case 0x03d4:
        case 0x03d6:
            ret = dev->mapram[0x03d0];
            break;

        case 0x03d1: /* CRTC Data register */
        case 0x03d3:
        case 0x03d5:
        case 0x03d7:
            if (dev->mapram[0x03d0] < 18)
                ret = dev->mapram[0x03e0 + dev->mapram[0x03d0]];
            break;

        case 0x03d8: /* CRTC Mode Control register */
            ret = dev->mapram[0x03d8];
            break;

        case 0x03d9: /* CRTC Color Select register */
            ret = dev->mapram[0x03d9];
            break;

        case 0x03da: /* CRTC Status register */
            ret = dev->mapram[0x03da];
            break;

        default:
            break;
    }

    pgc_log("PGC: in(%04x) = %02x\n", addr, ret);

    return ret;
}

/* Memory write to the transfer buffer. */
/* TODO: Check the CGA mapping repeat stuff. */
void
pgc_write(uint32_t addr, uint8_t val, void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

    /*
     * It seems variable whether the PGC maps 1K or 2K at 0xc6000.
     *
     * Map 2K here in case a clone requires it.
     */
    if (addr >= 0xc6000 && addr < 0xc6800) {
        addr &= 0x7ff;

        /*
         * The card owns its status block: both the IBM PGC ROM and IM-1024
         * firmware 2.21 write the version, model id and self-test signature
         * at cold boot only, so a host fill of the window must not destroy
         * them. C63FF stays writable - that one is the host's reboot request.
         */
        if (addr >= 0x3f8 && addr <= 0x3fe)
            return;

        /*
         * Anything the drawing thread may be waiting on wakes it; it
         * re-tests its own condition, so a wake it did not need is
         * harmless, while one it needed and did not get is a hang.
         */
        if (dev->mapram[addr] != val) {
            dev->mapram[addr] = val;

            switch (addr) {
                case 0x300: /* input write pointer */
                case 0x303: /* output read pointer */
                case 0x305: /* error read pointer */
                    pgc_wake(dev);
                    break;

                case 0x306: /* cold start flag: the drawing thread acknowledges it */
                    /*
                     * Both firmwares treat it as the power-on restart
                     * (IBM CS:f3ac, IM-1024 e004:6b67) and clear the flag
                     * at the end of that init, so the host's spin on C6306
                     * must last until the card state is actually reset.
                     */
                    pgc_wake(dev);
                    break;

                case 0x307: /* warm start flag: the drawing thread acknowledges it */
                    pgc_wake(dev);
                    break;

                case 0x30c: /* display type */
                    pgc_setdisplay(priv, dev->mapram[0x30c]);
                    dev->mapram[0x30d] = dev->mapram[0x30c];
                    break;

                case 0x3ff: /* reboot the PGC */
                    pgc_wake(dev);
                    break;

                default:
                    break;
            }
        }
    }

    if (addr >= 0xb8000 && addr < 0xc0000 && dev->cga_enabled) {
        addr &= 0x3fff;
        dev->cga_vram[addr] = val;
    }
}

/* TODO: Check the CGA mapping repeat stuff. */
uint8_t
pgc_read(uint32_t addr, void *priv)
{
    const pgc_t *dev = (pgc_t *) priv;
    uint8_t      ret = 0xff;

    if (addr >= 0xc6000 && addr < 0xc6800) {
        addr &= 0x7ff;
        ret = dev->mapram[addr];
    } else if (addr >= 0xb8000 && addr < 0xc0000 && dev->cga_enabled) {
        addr &= 0x3fff;
        ret = dev->cga_vram[addr];
    }

    return ret;
}

/* Draw the display in CGA (640x400) text mode. */
void
pgc_cga_text(pgc_t *dev, int w)
{
    uint8_t        chr;
    uint8_t        attr;
    int            drawcursor = 0;
    uint32_t       cols[2];
    int            pitch = (dev->mapram[0x3e9] + 1) * 2;
    uint16_t       scanline    = (dev->displine & 0x0f) % pitch;
    uint16_t       memaddr    = (dev->mapram[0x3ed] | (dev->mapram[0x3ec] << 8)) & 0x3fff;
    uint16_t       cursoraddr    = (dev->mapram[0x3ef] | (dev->mapram[0x3ee] << 8)) & 0x3fff;
    const uint8_t *addr;
    uint32_t       val;
    int            cw = (w == 80) ? 8 : 16;

    addr = &dev->cga_vram[((memaddr + ((dev->displine / pitch) * w)) * 2) & 0x3ffe];
    memaddr += (dev->displine / pitch) * w;

    for (int x = 0; x < w; x++) {
        chr  = *addr++;
        attr = *addr++;

        /* Cursor enabled? */
        if (memaddr == cursoraddr && (dev->cgablink & 8) && (dev->mapram[0x3ea] & 0x60) != 0x20) {
            drawcursor = ((dev->mapram[0x3ea] & 0x1f) <= (scanline >> 1)) && ((dev->mapram[0x3eb] & 0x1f) >= (scanline >> 1));
        } else
            drawcursor = 0;

        if (dev->mapram[0x3d8] & 0x20) {
            cols[1] = (attr & 15) + 16;
            cols[0] = ((attr >> 4) & 7) + 16;
            if ((dev->cgablink & 8) && (attr & 0x80) && !drawcursor)
                cols[1] = cols[0];
        } else {
            cols[1] = (attr & 15) + 16;
            cols[0] = (attr >> 4) + 16;
        }

        for (int c = 0; c < cw; c++) {
            if (drawcursor)
                val = cols[(fontdatm[chr + dev->fontbase][scanline] & (1 << (c ^ 7))) ? 1 : 0] ^ 0x0f;
            else
                val = cols[(fontdatm[chr + dev->fontbase][scanline] & (1 << (c ^ 7))) ? 1 : 0];
            if (cw == 8) /* 80x25 CGA text screen. */
                dev->monitor->target_buffer->line[dev->displine][(x * cw) + c] = val;
            else { /* 40x25 CGA text screen. */
                dev->monitor->target_buffer->line[dev->displine][(x * cw) + (c * 2)]     = val;
                dev->monitor->target_buffer->line[dev->displine][(x * cw) + (c * 2) + 1] = val;
            }
        }

        memaddr++;
    }
}

/* Draw the display in CGA (320x200) graphics mode. */
void
pgc_cga_gfx40(pgc_t *dev)
{
    uint32_t       cols[4];
    int            col;
    uint16_t       memaddr = (dev->mapram[0x3ed] | (dev->mapram[0x3ec] << 8)) & 0x3fff;
    const uint8_t *addr;
    uint16_t       dat;

    cols[0] = (dev->mapram[0x3d9] & 15) + 16;
    col     = ((dev->mapram[0x3d9] & 16) ? 8 : 0) + 16;

    /* From John Elliott's site:
       On a real CGA, if bit 2 of port 03D8h and bit 5 of port 03D9h are both set,
       the palette used in graphics modes is red/cyan/white. On a PGC, it's
       magenta/cyan/white. You still get red/cyan/white if bit 5 of port 03D9h is
       not set. This is a firmware issue rather than hardware. */
    if (dev->mapram[0x3d9] & 32) {
        cols[1] = col | 3;
        cols[2] = col | 5;
        cols[3] = col | 7;
    } else if (dev->mapram[0x3d8] & 4) {
        cols[1] = col | 3;
        cols[2] = col | 4;
        cols[3] = col | 7;
    } else {
        cols[1] = col | 2;
        cols[2] = col | 4;
        cols[3] = col | 6;
    }

    for (uint8_t x = 0; x < 40; x++) {
        addr = &dev->cga_vram[(memaddr + 2 * x + 80 * (dev->displine >> 2) + 0x2000 * ((dev->displine >> 1) & 1)) & 0x3fff];
        dat  = (addr[0] << 8) | addr[1];
        dev->memaddr++;
        for (uint8_t c = 0; c < 8; c++) {
            dev->monitor->target_buffer->line[dev->displine][(x << 4) + (c << 1)] = dev->monitor->target_buffer->line[dev->displine][(x << 4) + (c << 1) + 1] = cols[dat >> 14];
            dat <<= 2;
        }
    }
}

/* Draw the display in CGA (640x200) graphics mode. */
void
pgc_cga_gfx80(pgc_t *dev)
{
    uint32_t       cols[2];
    uint16_t       memaddr = (dev->mapram[0x3ed] | (dev->mapram[0x3ec] << 8)) & 0x3fff;
    const uint8_t *addr;
    uint16_t       dat;

    cols[0] = 16;
    cols[1] = (dev->mapram[0x3d9] & 15) + 16;

    for (uint8_t x = 0; x < 40; x++) {
        addr = &dev->cga_vram[(memaddr + 2 * x + 80 * (dev->displine >> 2) + 0x2000 * ((dev->displine >> 1) & 1)) & 0x3fff];
        dat  = (addr[0] << 8) | addr[1];
        dev->memaddr++;
        for (uint8_t c = 0; c < 16; c++) {
            dev->monitor->target_buffer->line[dev->displine][(x << 4) + c] = cols[dat >> 15];
            dat <<= 1;
        }
    }
}

/* Draw the screen in CGA mode. */
void
pgc_cga_poll(pgc_t *dev)
{
    uint32_t cols[2];

    if (!dev->linepos) {
        timer_advance_u64(&dev->timer, dev->dispofftime);
        dev->mapram[0x03da] |= 1;
        dev->linepos = 1;

        if (dev->cgadispon) {
            if (dev->displine == 0)
                video_wait_for_buffer_monitor(dev->monitor);

            if ((dev->mapram[0x03d8] & 0x12) == 0x12)
                pgc_cga_gfx80(dev);
            else if (dev->mapram[0x03d8] & 0x02)
                pgc_cga_gfx40(dev);
            else if (dev->mapram[0x03d8] & 0x01)
                pgc_cga_text(dev, 80);
            else
                pgc_cga_text(dev, 40);
        } else {
            cols[0] = ((dev->mapram[0x03d8] & 0x12) == 0x12) ? 0 : ((dev->mapram[0x03d9] & 15) + 16);
            hline(dev->monitor->target_buffer, 0, dev->displine, PGC_CGA_WIDTH, cols[0]);
        }

        video_process_8_monitor(PGC_CGA_WIDTH, dev->displine, dev->monitor);

        if (++dev->displine == PGC_CGA_HEIGHT) {
            dev->mapram[0x3da] |= 8;
            dev->cgadispon = 0;
        }
        if (dev->displine == PGC_CGA_HEIGHT + 32) {
            dev->mapram[0x3da] &= ~8;
            dev->cgadispon = 1;
            dev->displine  = 0;
        }
    } else {
        if (dev->cgadispon)
            dev->mapram[0x3da] &= ~1;
        timer_advance_u64(&dev->timer, dev->dispontime);
        dev->linepos = 0;

        if (dev->displine == PGC_CGA_HEIGHT) {
            if (PGC_CGA_WIDTH != dev->monitor->mon_xsize || PGC_CGA_HEIGHT != dev->monitor->mon_ysize) {
                dev->monitor->mon_xsize = PGC_CGA_WIDTH;
                dev->monitor->mon_ysize = PGC_CGA_HEIGHT;
                set_screen_size_monitor(dev->monitor->mon_xsize, dev->monitor->mon_ysize, dev->monitor);

                if (video_force_resize_get_monitor(dev->monitor))
                    video_force_resize_set_monitor(0, dev->monitor);
            }
            video_blit_memtoscreen_monitor(0, 0, dev->monitor->mon_xsize, dev->monitor->mon_ysize, dev->monitor);
            frames++;
            dev->vsyncs++;
            pgc_wake(dev);

            /* We have a fixed 640x400 screen for CGA modes. */
            dev->monitor->mon_res_x = PGC_CGA_WIDTH;
            dev->monitor->mon_res_y = PGC_CGA_HEIGHT;
            switch (dev->mapram[0x3d8] & 0x12) {
                case 0x12:
                    dev->monitor->mon_bpp = 1;
                    break;

                case 0x02:
                    dev->monitor->mon_bpp = 2;
                    break;

                default:
                    dev->monitor->mon_bpp = 0;
                    break;
            }
            dev->cgablink++;
        }
    }
}

/* Draw the screen in CGA or native mode. */
void
pgc_poll(void *priv)
{
    pgc_t  *dev = (pgc_t *) priv;
    int32_t y;

    if (dev->cga_selected) {
        pgc_cga_poll(dev);
        return;
    }

    /* Not CGA, so must be native mode. */
    if (!dev->linepos) {
        timer_advance_u64(&dev->timer, dev->dispofftime);
        dev->mapram[0x3da] |= 1;
        dev->linepos = 1;
        if (dev->cgadispon && (uint32_t) dev->displine < dev->maxh) {
            if (dev->displine == 0)
                video_wait_for_buffer_monitor(dev->monitor);

            /* Rows outside the framebuffer are blank; columns wrap. */
            y = dev->scan_top + dev->displine;
            for (uint32_t x = 0; x < dev->screenw; x++) {
                if (y >= 0 && y < (int32_t) dev->maxh)
                    dev->monitor->target_buffer->line[dev->displine][x] = dev->palette[dev->vram[y * dev->maxw + ((uint32_t) dev->scan_left + x) % dev->maxw]];
                else
                    dev->monitor->target_buffer->line[dev->displine][x] = dev->palette[0];
            }
        } else {
            hline(dev->monitor->target_buffer, 0, dev->displine, dev->screenw, dev->palette[0]);
        }

        if (++dev->displine == dev->screenh) {
            dev->mapram[0x3da] |= 8;
            dev->cgadispon = 0;
        }

        if (dev->displine == dev->screenh + 32) {
            dev->mapram[0x3da] &= ~8;
            dev->cgadispon = 1;
            dev->displine  = 0;
        }
    } else {
        if (dev->cgadispon)
            dev->mapram[0x3da] &= ~1;
        timer_advance_u64(&dev->timer, dev->dispontime);
        dev->linepos = 0;

        if (dev->displine == dev->screenh) {
            if (dev->screenw != dev->monitor->mon_xsize || dev->screenh != dev->monitor->mon_ysize) {
                dev->monitor->mon_xsize = dev->screenw;
                dev->monitor->mon_ysize = dev->screenh;
                set_screen_size_monitor(dev->monitor->mon_xsize, dev->monitor->mon_ysize, dev->monitor);

                if (video_force_resize_get_monitor(dev->monitor))
                    video_force_resize_set_monitor(0, dev->monitor);
            }
            video_blit_memtoscreen_monitor(0, 0, dev->monitor->mon_xsize, dev->monitor->mon_ysize, dev->monitor);
            frames++;
            dev->vsyncs++;
            pgc_wake(dev);

            dev->monitor->mon_res_x = dev->screenw;
            dev->monitor->mon_res_y = dev->screenh;
            dev->monitor->mon_bpp   = 8;
            dev->cgablink++;
        }
    }
}

void
pgc_speed_changed(void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

    pgc_recalctimings(dev);
}

void
pgc_close_common(void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

    /*
     * Close down the worker thread by setting a
     * flag, and then simulating a reset so it
     * stops reading data.
     */
#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: telling thread to stop...\n");
#endif
    dev->stopped       = 1;
    dev->mapram[0x3ff] = 1;
    /* Immediate wake-up, whichever wait the thread is parked in. */
    wake_timer(priv);

    /* Wait for thread to stop. */
#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: waiting for thread to stop...\n");
#endif
    // while (dev->stopped);
    thread_wait(dev->pgc_thread);
#ifdef ENABLE_PGC_LOG
    pgc_log("PGC: thread stopped, closing up.\n");
#endif

    if (dev->cga_vram)
        free(dev->cga_vram);
    if (dev->vram)
        free(dev->vram);
    for (int i = 0; i < 256; i++) {
        free(dev->tdef[i]);
        dev->tdef[i] = NULL;
    }
}

void
pgc_close(void *priv)
{
    pgc_t *dev = (pgc_t *) priv;

    pgc_close_common(priv);

    free(dev);
}

/*
 * Initialization code common to the PGC and its subclasses.
 *
 * Pass the 'input byte' function in since this is overridden in
 * the IM-1024, and needs to be set before the drawing thread is
 * launched.
 */
void
pgc_init(pgc_t *dev, int maxw, int maxh, int visw, int vish,
         int (*inpbyte)(pgc_t *, uint8_t *), double npc)
{
    dev->monitor = video_monitor_pending;

    /* Make it a 16k mapping at C4000 (will be C4000-C7FFF),
       because of the emulator's granularity - the original
       mapping will conflict with hard disk controller BIOS'es. */
    mem_mapping_add(&dev->mapping, 0xc4000, 16384,
                    pgc_read, NULL, NULL, pgc_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_add(&dev->cga_mapping, 0xb8000, 32768,
                    pgc_read, NULL, NULL, pgc_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    io_sethandler(0x03d0, 16,
                  pgc_in, NULL, NULL, pgc_out, NULL, NULL, dev);

    dev->maxw = maxw;
    dev->maxh = maxh;
    dev->visw = visw;
    dev->vish = vish;
    dev->img_w = visw;
    dev->img_h = vish;

    dev->vram = (uint8_t *) calloc((size_t) maxw, maxh);
    memset(dev->vram, 0x00, (size_t) maxw * maxh);
    dev->cga_vram = (uint8_t *) calloc(1, 16384);
    memset(dev->cga_vram, 0x00, 16384);

    /* Create and initialize command lists. */
    dev->clist = (pgc_cl_t *) calloc(256, sizeof(pgc_cl_t));
    memset(dev->clist, 0x00, 256 * sizeof(pgc_cl_t));
    for (uint16_t i = 0; i < 256; i++) {
        dev->clist[i].list    = NULL;
        dev->clist[i].listmax = 0;
        dev->clist[i].wrptr   = 0;
        dev->clist[i].rdptr   = 0;
        dev->clist[i].repeat  = 0;
        dev->clist[i].chain   = NULL;
    }
    dev->clcur              = NULL;
    dev->native_pixel_clock = npc;

    pgc_reset(dev);

    dev->inputbyte = inpbyte;
    dev->master = dev->commands = pgc_commands;
    dev->pgc_wake_thread        = thread_create_event();
    dev->pgc_thread             = thread_create(pgc_thread, dev);

    timer_add(&dev->timer, pgc_poll, dev, 1);

    timer_add(&dev->wake_timer, wake_timer, dev, 0);
}

/*
 * Walk the font's stroke programs in the program ROM: a 256-entry pointer
 * table at CS:4E60 (CS = 0025h, so linear = offset + 250h), one byte per
 * step, the high nibble moving the pen, a non-zero low nibble naming the
 * shape inked at the new position. At the default size a pen unit is a PEL.
 */
static void
pgc_load_font(void)
{
    uint8_t *rom = (uint8_t *) calloc(1, 0x10000);

    memset(pgc_font, 0x00, sizeof(pgc_font));

    if (!rom_load_linear(PGC_ROM_LOW, 0x0000, 0x8000, 0, rom) ||
        !rom_load_linear(PGC_ROM_HIGH, 0x8000, 0x8000, 0, rom)) {
        free(rom);
        return;
    }

    for (int ch = 0; ch < 256; ch++) {
        uint32_t addr = 0x250 + rom[0x50b0 + 2 * ch] + (rom[0x50b1 + 2 * ch] << 8);
        int      x    = 0;
        int      y    = 0;
        int      done = 0;

        while (!done && addr < 0xfffd) {
            uint8_t op = rom[addr++];

            switch (op >> 4) {
                case 0x1:
                    x = y = 0;
                    break;
                case 0x2:
                    x++;
                    break;
                case 0x3:
                    y++;
                    break;
                case 0x4:
                    x--;
                    break;
                case 0x5:
                    y--;
                    break;
                case 0x6:
                    x++;
                    y++;
                    break;
                case 0x7:
                    x--;
                    y++;
                    break;
                case 0x8:
                    x++;
                    y--;
                    break;
                case 0x9:
                    x--;
                    y--;
                    break;
                case 0xa:
                    x += (int8_t) rom[addr];
                    y -= (int8_t) rom[addr + 1];
                    addr += 2;
                    break;
                default:
                    /* 0 and B end the program. */
                    done = 1;
                    continue;
            }

            if ((op & 0x0f) && (x >= 0) && (x < PGC_CELL_W) && (y >= 0) && (y < PGC_CELL_H))
                pgc_font[ch][y] |= (uint32_t) (op & 0x0f) << ((PGC_CELL_W - 1 - x) * 4);
        }
    }

    free(rom);
}

static void *
pgc_standalone_init(const device_t *info)
{
    pgc_t *dev;

    dev = (pgc_t *) calloc(1, sizeof(pgc_t));
    dev->type = info->local;

    pgc_load_font();

    /* Framebuffer and screen are both 640x480. */
    pgc_init(dev, 640, 480, 640, 480, input_byte, 25175000.0);

    video_inform_card(NULL, &timing_pgc, VIDEO_FLAG_TYPE_CGA, dev->monitor);

    return dev;
}

static int
pgc_available(void)
{
    return rom_present(PGC_ROM_LOW) && rom_present(PGC_ROM_HIGH);
}

const device_t pgc_device = {
    .name          = "IBM PGC",
    .internal_name = "pgc",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = pgc_standalone_init,
    .close         = pgc_close,
    .reset         = NULL,
    .available     = pgc_available,
    .speed_changed = pgc_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
