/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          VBI data services of the video sources: what a channel sends in
 *          its vertical blanking interval.
 *
 *          Teletext (625 lines): World System Teletext, ETS 300 706 level 1.
 *          Each packet is 42 bytes after the framing code -- two Hamming
 *          8/4 address bytes (magazine, row) and 40 data bytes; a page
 *          header (row 0) carries the page number, subcode and control bits
 *          in 8 Hamming bytes and 32 characters (odd parity). The built-in
 *          service sends magazines 1 and 2 in serial mode (C11): page 100
 *          an index, 101 about the service, 102 colours and attributes, 103
 *          mosaic graphics, 104 the character set, 105 a clock with two
 *          subpages, 200 a page of magazine 2; the header shows the channel
 *          name, the date and the host's time. Before the service moves
 *          to the other magazine, a time filling header (page FF, subcode
 *          3F7F) closes the magazine's last page. A .t42 file (consecutive
 *          42-byte packets, the format of zvbi, VLC and the teletext
 *          archivists' captures) is played instead, in a loop. Up to 12
 *          packets a field, on lines 7-18 of both fields; a built-in page's
 *          header is the last packet of its field, its rows follow from the
 *          next field.
 *
 *          Captions (525 lines): EIA-608 on line 21 of the first field,
 *          two bytes with odd parity a frame; caption channel 1 in roll-up
 *          mode (RU2, CR, a preamble for row 15, the text), a new line every
 *          two seconds -- built-in lines (the channel, the time) or the
 *          lines of a text file. The second field's line 21 carries nulls.
 *
 *          Raw waveforms, for cards whose VBI capture samples the line:
 *          teletext NRZ at 6.9375 Mbit/s from 10.3 us after 0H (clock run-in
 *          55h 55h, framing code 27h, LSB first), '1' at 66% of white;
 *          captions a 7-cycle 503.5 kHz run-in, the start bits 0 0 1 (the 1
 *          from 27.38 us) and 16 bits at 503.5 kbit/s, '1' at 50 IRE. Edges
 *          are raised-cosine (a bit wide for teletext, half a bit for
 *          captions), so slicers see a band-limited signal.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/plat.h>
#include <beige/version.h>
#include <beige/vid_vbi.h>

#ifndef M_PI
#    define M_PI 3.14159265358979323846
#endif

#define VBI_TTX_FIRST     7  /* the first teletext line of a field */
#define VBI_TTX_PER_FIELD 12 /* lines 7-18 */
#define VBI_T42_MAX       (64 << 20)
#define VBI_CC_LINE       21
#define VBI_CC_MAX_LINES  256
#define VBI_CC_PAUSE      60 /* frames between caption lines */
#define VBI_CC_QUEUE      64

/* --- Coding ---------------------------------------------------------------- */

static const uint8_t ham84_tab[16] = {
    0x15, 0x02, 0x49, 0x5e, 0x64, 0x73, 0x38, 0x2f,
    0xd0, 0xc7, 0x8c, 0x9b, 0xa1, 0xb6, 0xfd, 0xea
};

uint8_t
vbi_ham84(int nibble)
{
    return ham84_tab[nibble & 0x0f];
}

int
vbi_unham84(uint8_t b)
{
    int best = -1;
    int bd   = 9;

    for (int i = 0; i < 16; i++) {
        uint8_t x = b ^ ham84_tab[i];
        int     d = 0;

        while (x) {
            d += x & 1;
            x >>= 1;
        }
        if (d < bd) {
            bd   = d;
            best = i;
        }
    }
    return (bd <= 1) ? best : -1;
}

uint8_t
vbi_odd_parity(uint8_t c)
{
    int n = 0;

    c &= 0x7f;
    for (int i = 0; i < 7; i++)
        n += (c >> i) & 1;
    return (n & 1) ? c : (c | 0x80);
}

/* Text into the English G0 set (teletext) or the 608 basic set (captions):
   the codes those sets give other glyphs become plain ones. */
static char
vbi_plain(unsigned char c, int cc)
{
    if ((c < 0x20) || (c > 0x7e))
        return '?';
    switch (c) {
        case '#': /* teletext: pound sign */
            return cc ? '#' : 'n';
        case '[':
        case '{':
            return '(';
        case ']':
        case '}':
            return ')';
        case '\\':
            return '/';
        case '^':
        case '`':
            return '\'';
        case '_':
        case '~':
            return '-';
        case '|':
            return '!';
        case '*':
            return cc ? '+' : '*';
        default:
            return (char) c;
    }
}

/* --- Services -------------------------------------------------------------- */

struct vbi_svc_t {
    char     name[64];
    int      ttx;  /* 0 none, 1 built-in, 2 file */
    uint8_t *t42;
    uint32_t t42_count;
    int      cc;   /* 0 none, 1 built-in, 2 file */
    char   **cc_lines;
    int      cc_count;
};

struct vbi_gen_t {
    /* teletext */
    int      page;  /* the built-in page now being sent */
    int      row;   /* its next row; 0 = the header */
    int      filler; /* the magazine's closing header (page FF) was sent */
    uint8_t  rows[25][40];
    uint32_t t42_pos;
    /* captions */
    uint8_t  q[VBI_CC_QUEUE][2];
    int      q_len;
    int      q_pos;
    int      cc_wait;
    int      cc_next;
    int      cc_mode; /* RU2 sent */
};

static int
vbi_ends_with(const char *s, const char *ext)
{
    size_t ls = strlen(s);
    size_t le = strlen(ext);

    if (ls < le)
        return 0;
    for (size_t i = 0; i < le; i++) {
        char a = s[ls - le + i];

        if ((a >= 'A') && (a <= 'Z'))
            a += 'a' - 'A';
        if (a != ext[i])
            return 0;
    }
    return 1;
}

static void
vbi_load_t42(vbi_svc_t *svc, const char *fn)
{
    FILE *fp = plat_fopen(fn, "rb");
    long  size;

    if (!fp) {
        pclog("VBI: cannot open the teletext file %s, sending the built-in pages\n", fn);
        return;
    }
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if ((size < 42) || (size > VBI_T42_MAX)) {
        pclog("VBI: %s is not a .t42 file of 42-byte packets (%li bytes), sending the built-in pages\n", fn, size);
        fclose(fp);
        return;
    }
    svc->t42_count = (uint32_t) (size / 42);
    svc->t42       = malloc(svc->t42_count * 42);
    if (fread(svc->t42, 42, svc->t42_count, fp) != svc->t42_count) {
        free(svc->t42);
        svc->t42       = NULL;
        svc->t42_count = 0;
    } else {
        svc->ttx = 2;
        pclog("VBI: teletext from %s, %u packets\n", fn, svc->t42_count);
    }
    fclose(fp);
}

static void
vbi_load_captions(vbi_svc_t *svc, const char *fn)
{
    FILE *fp = plat_fopen(fn, "r");
    char  line[512];

    if (!fp) {
        pclog("VBI: cannot open the captions file %s, sending the built-in captions\n", fn);
        return;
    }
    svc->cc_lines = calloc(VBI_CC_MAX_LINES, sizeof(char *));
    while ((svc->cc_count < VBI_CC_MAX_LINES) && fgets(line, sizeof(line), fp)) {
        char  *p = line;
        size_t n;

        if (((uint8_t) p[0] == 0xef) && ((uint8_t) p[1] == 0xbb) && ((uint8_t) p[2] == 0xbf))
            p += 3;
        n = strlen(p);
        while (n && ((p[n - 1] == '\n') || (p[n - 1] == '\r') || (p[n - 1] == ' ')))
            p[--n] = 0;
        if (!n)
            continue;
        svc->cc_lines[svc->cc_count++] = strdup(p);
    }
    fclose(fp);
    if (svc->cc_count) {
        svc->cc = 2;
        pclog("VBI: captions from %s, %i lines\n", fn, svc->cc_count);
    }
}

vbi_svc_t *
vbi_svc_open(const char *name, const char *teletext, const char *captions)
{
    vbi_svc_t *svc = calloc(1, sizeof(vbi_svc_t));

    snprintf(svc->name, sizeof(svc->name), "%s", (name && name[0]) ? name : EMU_DISPLAY_NAME);
    svc->ttx = 1;
    svc->cc  = 1;
    if (teletext && teletext[0]) {
        if (!strcmp(teletext, "none"))
            svc->ttx = 0;
        else if (vbi_ends_with(teletext, ".t42"))
            vbi_load_t42(svc, teletext);
        else
            pclog("VBI: %s is not a .t42 file, sending the built-in pages\n", teletext);
    }
    if (captions && captions[0]) {
        if (!strcmp(captions, "none"))
            svc->cc = 0;
        else
            vbi_load_captions(svc, captions);
    }
    return svc;
}

void
vbi_svc_close(vbi_svc_t *svc)
{
    if (!svc)
        return;
    free(svc->t42);
    for (int i = 0; i < svc->cc_count; i++)
        free(svc->cc_lines[i]);
    free(svc->cc_lines);
    free(svc);
}

vbi_gen_t *
vbi_gen_new(void)
{
    return calloc(1, sizeof(vbi_gen_t));
}

void
vbi_gen_free(vbi_gen_t *gen)
{
    free(gen);
}

void
vbi_gen_reset(vbi_gen_t *gen)
{
    if (gen)
        memset(gen, 0, sizeof(vbi_gen_t));
}

/* --- The built-in teletext pages ------------------------------------------ */

/* Level 1 spacing attributes */
#define A_RED     "\x01"
#define A_GREEN   "\x02"
#define A_YELLOW  "\x03"
#define A_BLUE    "\x04"
#define A_MAGENTA "\x05"
#define A_CYAN    "\x06"
#define A_WHITE   "\x07"
#define A_FLASH   "\x08"
#define A_STEADY  "\x09"
#define A_DOUBLE  "\x0d"
#define A_CONCEAL "\x18"
#define A_SEP     "\x1a"
#define A_BLACKBG "\x1c"
#define A_NEWBG   "\x1d"

typedef struct ttx_page_t {
    int mag;  /* 1-8 */
    int page; /* BCD, 00-99 */
    int subs; /* subpages (rotating every 8 s) */
} ttx_page_t;

static const ttx_page_t ttx_pages[] = {
    { 1, 0x00, 1 },
    { 1, 0x01, 1 },
    { 1, 0x02, 1 },
    { 1, 0x03, 1 },
    { 1, 0x04, 1 },
    { 1, 0x05, 2 },
    { 2, 0x00, 1 },
};
#define TTX_PAGES ((int) (sizeof(ttx_pages) / sizeof(ttx_pages[0])))

static const char *const day_names[7]  = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *const mon_names[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

/* Raw bytes (attributes included) at a row's column. */
static void
ttx_put(uint8_t rows[25][40], int r, int col, const char *s)
{
    for (; *s && (col < 40); s++, col++)
        rows[r][col] = (uint8_t) *s;
}

/* Text: made plain for the English set. */
static void
ttx_text(uint8_t rows[25][40], int r, int col, const char *s)
{
    for (; *s && (col < 40); s++, col++)
        rows[r][col] = (uint8_t) vbi_plain((unsigned char) *s, 0);
}

/* A mosaic character from its six cells (bit 0 top left ... bit 5 bottom right). */
static uint8_t
ttx_sixel(int s)
{
    return (uint8_t) (0x20 + (s & 0x1f) + ((s & 0x20) ? 0x40 : 0));
}

static void
ttx_title(uint8_t rows[25][40], const char *bg, const char *fg, const char *title)
{
    ttx_put(rows, 1, 0, bg);
    ttx_put(rows, 1, 1, A_NEWBG);
    ttx_put(rows, 1, 2, fg);
    ttx_put(rows, 1, 3, A_DOUBLE);
    ttx_text(rows, 1, 5, title);
}

static void
ttx_footer(uint8_t rows[25][40])
{
    ttx_put(rows, 23, 0, A_RED "Index 100" A_GREEN "About 101" A_YELLOW "Colours" A_CYAN "Graphics");
}

static void
ttx_build(const vbi_svc_t *svc, int idx, int sub, const struct tm *tm, uint8_t rows[25][40])
{
    char buf[64];

    memset(rows, ' ', 25 * 40);
    switch (idx) {
        case 0: /* 100: the index */
            ttx_title(rows, A_BLUE, A_YELLOW, "BEIGE TELETEXT");
            ttx_put(rows, 4, 0, A_WHITE);
            ttx_text(rows, 4, 1, "The emulated teletext service of");
            ttx_put(rows, 5, 0, A_CYAN);
            ttx_text(rows, 5, 1, svc->name);
            ttx_put(rows, 7, 0, A_YELLOW "101" A_WHITE "About this service");
            ttx_put(rows, 8, 0, A_YELLOW "102" A_WHITE "Colours and attributes");
            ttx_put(rows, 9, 0, A_YELLOW "103" A_WHITE "Mosaic graphics");
            ttx_put(rows, 10, 0, A_YELLOW "104" A_WHITE "Character set");
            ttx_put(rows, 11, 0, A_YELLOW "105" A_WHITE "Clock (two subpages)");
            ttx_put(rows, 12, 0, A_YELLOW "200" A_WHITE "Magazine 2");
            for (int c = 0; c < 6; c++) {
                rows[15][c * 6 + 1] = (uint8_t) (0x11 + c); /* mosaic red..cyan */
                for (int k = 0; k < 5; k++)
                    rows[15][c * 6 + 2 + k] = 0x7f;
            }
            ttx_put(rows, 17, 0, A_GREEN);
            snprintf(buf, sizeof(buf), "%s %02i %s %04i", day_names[tm->tm_wday], tm->tm_mday, mon_names[tm->tm_mon],
                     tm->tm_year + 1900);
            ttx_text(rows, 17, 1, buf);
            ttx_footer(rows);
            break;
        case 1: /* 101: about */
            ttx_title(rows, A_GREEN, A_BLUE, "ABOUT THIS SERVICE");
            ttx_put(rows, 4, 0, A_WHITE);
            ttx_text(rows, 4, 1, "These pages are made by the emulator");
            ttx_put(rows, 5, 0, A_WHITE);
            ttx_text(rows, 5, 1, "and sent in the vertical blanking");
            ttx_put(rows, 6, 0, A_WHITE);
            ttx_text(rows, 6, 1, "interval of the channel, lines 7-18.");
            ttx_put(rows, 8, 0, A_CYAN);
            ttx_text(rows, 8, 1, "Channel:");
            ttx_put(rows, 8, 10, A_YELLOW);
            ttx_text(rows, 8, 11, svc->name);
            ttx_put(rows, 10, 0, A_WHITE);
            ttx_text(rows, 10, 1, "A recorded service replaces them:");
            ttx_put(rows, 11, 0, A_WHITE);
            ttx_text(rows, 11, 1, "give the channel in the channel list");
            ttx_put(rows, 12, 0, A_YELLOW);
            ttx_text(rows, 12, 1, "beige-teletext=\"file.t42\"");
            ttx_put(rows, 14, 0, A_WHITE);
            ttx_text(rows, 14, 1, "Pages in serial mode, magazines 1-2.");
            ttx_footer(rows);
            break;
        case 2: /* 102: colours and attributes */
            {
                static const char *const names[7] = { "Red", "Green", "Yellow", "Blue", "Magenta", "Cyan", "White" };

                ttx_title(rows, A_RED, A_WHITE, "COLOURS");
                for (int c = 0; c < 7; c++) {
                    rows[3 + c][0] = (uint8_t) (0x01 + c);
                    ttx_text(rows, 3 + c, 1, names[c]);
                    rows[3 + c][12] = (uint8_t) (0x01 + c);
                    rows[3 + c][13] = 0x1d; /* its background */
                    rows[3 + c][14] = (uint8_t) ((c == 6) ? 0x04 : 0x07);
                    ttx_text(rows, 3 + c, 15, "on its own background");
                }
                ttx_put(rows, 11, 0, A_FLASH A_YELLOW "Flashing" A_STEADY A_WHITE "and steady text");
                ttx_put(rows, 13, 0, A_CYAN A_DOUBLE "Double height");
                ttx_put(rows, 16, 0, A_WHITE "Concealed:" A_CONCEAL A_GREEN "revealed text");
                ttx_put(rows, 18, 0, A_BLUE A_NEWBG A_YELLOW "Boxed in blue" A_BLACKBG);
                ttx_footer(rows);
            }
            break;
        case 3: /* 103: mosaics */
            ttx_title(rows, A_MAGENTA, A_WHITE, "MOSAIC GRAPHICS");
            /* colour bars, contiguous */
            for (int r = 3; r < 8; r++) {
                static const uint8_t bars[7] = { 0x17, 0x13, 0x16, 0x12, 0x15, 0x11, 0x14 };

                for (int c = 0; c < 7; c++) {
                    rows[r][c * 5 + 1] = bars[c];
                    for (int k = 1; k < 5; k++)
                        rows[r][c * 5 + 1 + k] = 0x7f;
                }
            }
            /* separated cells */
            rows[9][0] = 0x16;
            rows[9][1] = 0x1a;
            for (int k = 2; k < 40; k++)
                rows[9][k] = 0x7f;
            /* every cell pattern */
            for (int s = 0; s < 64; s++) {
                const int r = 11 + (s / 32) * 2;
                const int c = 2 + (s % 32);

                rows[r][0]  = 0x13; /* mosaic yellow */
                rows[r][c] = ttx_sixel(s);
            }
            /* a ramp of diagonal blocks */
            rows[16][0] = 0x15;
            for (int k = 1; k < 40; k++)
                rows[16][k] = ttx_sixel((k & 1) ? 0x15 : 0x2a);
            ttx_put(rows, 18, 0, A_WHITE);
            ttx_text(rows, 18, 1, "Contiguous, separated and all 64 cells");
            ttx_footer(rows);
            break;
        case 4: /* 104: the character set */
            ttx_title(rows, A_CYAN, A_BLUE, "CHARACTER SET");
            for (int ch = 0x20; ch < 0x80; ch++) {
                const int i = ch - 0x20;

                rows[4 + (i / 32) * 2][0]          = 0x07;
                rows[4 + (i / 32) * 2][4 + i % 32] = (uint8_t) ch;
            }
            ttx_put(rows, 13, 0, A_WHITE);
            ttx_text(rows, 13, 1, "G0, English national option");
            ttx_footer(rows);
            break;
        case 5: /* 105: the clock */
            ttx_title(rows, A_YELLOW, A_BLUE, "CLOCK");
            snprintf(buf, sizeof(buf), "%02i:%02i:%02i", tm->tm_hour, tm->tm_min, tm->tm_sec);
            ttx_put(rows, 6, 0, A_WHITE A_DOUBLE);
            ttx_text(rows, 6, 2, buf);
            snprintf(buf, sizeof(buf), "%s %02i %s %04i", day_names[tm->tm_wday], tm->tm_mday, mon_names[tm->tm_mon],
                     tm->tm_year + 1900);
            ttx_put(rows, 9, 0, A_CYAN);
            ttx_text(rows, 9, 1, buf);
            snprintf(buf, sizeof(buf), "Subpage %i of 2", sub + 1);
            ttx_put(rows, 12, 0, sub ? A_MAGENTA : A_GREEN);
            ttx_text(rows, 12, 1, buf);
            ttx_footer(rows);
            break;
        default: /* 200 */
            ttx_title(rows, A_WHITE, A_RED, "MAGAZINE 2");
            ttx_put(rows, 4, 0, A_WHITE);
            ttx_text(rows, 4, 1, "Page 200, the first of magazine 2.");
            ttx_put(rows, 6, 0, A_GREEN);
            ttx_text(rows, 6, 1, svc->name);
            ttx_footer(rows);
            break;
    }
}

static int
ttx_blank_row(const uint8_t *r)
{
    for (int i = 0; i < 40; i++) {
        if (r[i] != ' ')
            return 0;
    }
    return 1;
}

static void
ttx_mrag(uint8_t *p, int mag, int row)
{
    p[0] = vbi_ham84((mag & 7) | ((row & 1) << 3));
    p[1] = vbi_ham84(row >> 1);
}

/* A page header: page 'page' of 'mag', subcode 'sub', C4 'erase'; the text shows
   the page 'shown' (a time filling header shows the page it closes). */
static void
ttx_header(uint8_t *p, const vbi_svc_t *svc, int mag, int page, int sub, int erase, const ttx_page_t *shown,
           const struct tm *tm)
{
    char hdr[48];
    char name[16];
    int  n = 0;

    for (const char *c = svc->name; *c && (n < 9); c++)
        name[n++] = vbi_plain((unsigned char) *c, 0);
    name[n] = 0;
    snprintf(hdr, sizeof(hdr), "%i%02X %-9.9s %s %02i %s%02i:%02i:%02i", shown->mag, shown->page, name,
             day_names[tm->tm_wday], tm->tm_mday, mon_names[tm->tm_mon], tm->tm_hour, tm->tm_min, tm->tm_sec);

    ttx_mrag(p, mag, 0);
    p[2] = vbi_ham84(page & 0x0f);
    p[3] = vbi_ham84(page >> 4);
    p[4] = vbi_ham84(sub & 0x0f);                                 /* S1 */
    p[5] = vbi_ham84(((sub >> 4) & 7) | (erase ? 0x08 : 0x00));  /* S2, C4 erase page */
    p[6] = vbi_ham84((sub >> 8) & 0x0f);                          /* S3 */
    p[7] = vbi_ham84((sub >> 12) & 3);                            /* S4, C5, C6 */
    p[8] = vbi_ham84(0);                                          /* C7-C10 */
    p[9] = vbi_ham84(0x01);                                       /* C11 serial; C12-C14 English */
    for (int i = 0; i < 32; i++)
        p[10 + i] = vbi_odd_parity((uint8_t) ((i < (int) strlen(hdr)) ? hdr[i] : ' '));
}

/* The next packet of the built-in service. A magazine's last page before the
   service moves on to another magazine is closed by a time filling header (page
   FF of that magazine, subcode 3F7F), as broadcasters do: decoders that end a
   page only at the next header of its own magazine (Philips' WSTDEC, Teletext
   1.3) otherwise never finish a magazine's only page, 200. */
static int
ttx_builtin_packet(vbi_gen_t *g, const vbi_svc_t *svc, uint8_t *p)
{
    for (;;) {
        const ttx_page_t *pg  = &ttx_pages[g->page % TTX_PAGES];
        const time_t      now = time(NULL);
        struct tm         tm  = *localtime(&now);

        if (g->row == 0) {
            const int sub = (pg->subs > 1) ? (int) ((now / 8) % pg->subs) : 0;
            const int s   = sub + ((pg->subs > 1) ? 1 : 0); /* subcode: 0 single, 1.. rotating */

            ttx_build(svc, g->page % TTX_PAGES, sub, &tm, g->rows);
            ttx_header(p, svc, pg->mag, pg->page, s, 1, pg, &tm);
            g->row = 1;
            return 1;
        }
        while ((g->row <= 23) && ttx_blank_row(g->rows[g->row]))
            g->row++;
        if (g->row > 23) {
            const ttx_page_t *next = &ttx_pages[(g->page + 1) % TTX_PAGES];

            if ((next->mag != pg->mag) && !g->filler) {
                ttx_header(p, svc, pg->mag, 0xff, 0x3f7f, 0, pg, &tm);
                g->filler = 1;
                return 0;
            }
            g->filler = 0;
            g->page   = (g->page + 1) % TTX_PAGES;
            g->row    = 0;
            continue;
        }
        ttx_mrag(p, pg->mag, g->row);
        for (int i = 0; i < 40; i++)
            p[2 + i] = vbi_odd_parity(g->rows[g->row][i]);
        g->row++;
        return 0;
    }
}

/* --- Captions ---------------------------------------------------------------- */

static void
cc_push(vbi_gen_t *g, uint8_t a, uint8_t b)
{
    if (g->q_len < VBI_CC_QUEUE) {
        g->q[g->q_len][0] = a;
        g->q[g->q_len][1] = b;
        g->q_len++;
    }
}

/* The next caption line, as roll-up 2 on caption channel 1: RU2, CR and the
   preamble for row 15 (each sent twice, as control codes are), then the
   text two characters a frame. */
static void
cc_queue_line(vbi_gen_t *g, const vbi_svc_t *svc)
{
    char        text[64];
    const char *src;
    int         n;

    if (svc->cc == 2)
        src = svc->cc_lines[g->cc_next % svc->cc_count];
    else {
        const time_t now = time(NULL);
        struct tm    tm  = *localtime(&now);

        switch (g->cc_next % 4) {
            case 0:
                src = "Beige closed captions";
                break;
            case 1:
                snprintf(text, sizeof(text), "Channel: %.40s", svc->name);
                src = text;
                break;
            case 2:
                snprintf(text, sizeof(text), "The time is %02i:%02i:%02i", tm.tm_hour, tm.tm_min, tm.tm_sec);
                src = text;
                break;
            default:
                src = "Line 21, caption channel 1";
                break;
        }
    }
    g->cc_next++;

    g->q_len = 0;
    g->q_pos = 0;
    for (int i = 0; i < 2; i++)
        cc_push(g, 0x14, 0x25); /* RU2 */
    for (int i = 0; i < 2; i++)
        cc_push(g, 0x14, 0x2d); /* CR */
    for (int i = 0; i < 2; i++)
        cc_push(g, 0x14, 0x60); /* row 15, column 0, white */
    n = (int) strlen(src);
    if (n > 32)
        n = 32;
    for (int i = 0; i < n; i += 2)
        cc_push(g, (uint8_t) vbi_plain((unsigned char) src[i], 1),
                (i + 1 < n) ? (uint8_t) vbi_plain((unsigned char) src[i + 1], 1) : 0x00);
    g->cc_wait = VBI_CC_PAUSE;
}

static void
cc_next_pair(vbi_gen_t *g, const vbi_svc_t *svc, uint8_t *pair)
{
    if (g->q_pos >= g->q_len) {
        if (g->cc_wait > 0) {
            g->cc_wait--;
            pair[0] = pair[1] = 0x80;
            return;
        }
        cc_queue_line(g, svc);
    }
    pair[0] = vbi_odd_parity(g->q[g->q_pos][0]);
    pair[1] = vbi_odd_parity(g->q[g->q_pos][1]);
    g->q_pos++;
}

/* --- Fields ------------------------------------------------------------------ */

void
vbi_gen_field(vbi_gen_t *gen, const vbi_svc_t *svc, int pal, int field, vinput_vbi_t *out)
{
    out->ttx_n   = 0;
    out->cc_line = 0;
    if (!svc || !gen)
        return;

    if (pal && svc->ttx) {
        for (int i = 0; i < VBI_TTX_PER_FIELD; i++) {
            uint8_t *p = out->ttx[i];

            if (svc->ttx == 2) {
                memcpy(p, svc->t42 + (size_t) (gen->t42_pos % svc->t42_count) * 42, 42);
                gen->t42_pos = (gen->t42_pos + 1) % svc->t42_count;
                out->ttx_line[i] = (uint8_t) (VBI_TTX_FIRST + i);
                out->ttx_n++;
            } else {
                const int hdr = ttx_builtin_packet(gen, svc, p);

                out->ttx_line[i] = (uint8_t) (VBI_TTX_FIRST + i);
                out->ttx_n++;
                /* A page header (erase page set) ends the field and its
                   rows follow from the next field, so a decoder has a field
                   to clear the page before they come (a precaution; the
                   tests with Philips' Teletext 1.3 ran with it). */
                if (hdr)
                    break;
            }
        }
    }
    if (!pal && svc->cc) {
        out->cc_line = VBI_CC_LINE;
        if (field == 0)
            cc_next_pair(gen, svc, out->cc);
        else
            out->cc[0] = out->cc[1] = 0x80;
    }
}

/* --- Waveforms ---------------------------------------------------------------- */

static int
raw_bit(const uint8_t *bits, int nb, int k)
{
    return ((k >= 0) && (k < nb)) ? bits[k] : 0;
}

int
vbi_raw_line(const vinput_vbi_t *d, int pal, int line, uint8_t *out, int n, double rate_hz, double t0_us, int blank,
             int white)
{
    uint8_t bits[45 * 8];
    int     nb = 0;
    double  t_bits;  /* the first bit's leading edge, us */
    double  t_bit;   /* a bit, us */
    double  t_runin = 0.0;
    double  amp;
    double  width;
    int     cc = 0;

    if (!d || (n <= 0) || (rate_hz <= 0.0))
        return 0;
    if (pal) {
        const uint8_t *pkt = NULL;
        uint8_t        bytes[45];

        for (int i = 0; i < d->ttx_n; i++) {
            if (d->ttx_line[i] == line) {
                pkt = d->ttx[i];
                break;
            }
        }
        if (!pkt) {
            memset(out, blank, n);
            return 0;
        }
        bytes[0] = 0x55;
        bytes[1] = 0x55;
        bytes[2] = 0x27;
        memcpy(&bytes[3], pkt, 42);
        for (int b = 0; b < 45; b++)
            for (int i = 0; i < 8; i++)
                bits[nb++] = (bytes[b] >> i) & 1;
        t_bit  = 1.0 / 6.9375;
        t_bits = 10.3;
        amp    = 0.66 * (white - blank);
        width  = 1.0;
    } else {
        if (!d->cc_line || (d->cc_line != line)) {
            memset(out, blank, n);
            return 0;
        }
        cc     = 1;
        t_bit  = 1.0 / 0.503496; /* 32 x fH */
        t_bits = 27.382 - 2.0 * t_bit;
        t_runin = t_bits - 7.0 * t_bit;
        bits[nb++] = 0;
        bits[nb++] = 0;
        bits[nb++] = 1;
        for (int b = 0; b < 2; b++)
            for (int i = 0; i < 8; i++)
                bits[nb++] = (d->cc[b] >> i) & 1;
        amp   = 0.5 * (white - blank);
        width = 0.5;
    }

    for (int i = 0; i < n; i++) {
        const double t = t0_us + (double) i * 1.0e6 / rate_hz;
        double       v;
        int          s;

        if (cc && (t >= t_runin) && (t < t_bits))
            v = 0.5 - 0.5 * cos(2.0 * M_PI * (t - t_runin) / t_bit);
        else {
            const double u    = (t - t_bits) / t_bit;
            const int    k    = (int) floor(u);
            const double frac = u - k;

            if (frac < width / 2.0) {
                const double w = 0.5 - 0.5 * cos(M_PI * (frac + width / 2.0) / width);

                v = raw_bit(bits, nb, k - 1) * (1.0 - w) + raw_bit(bits, nb, k) * w;
            } else if (frac > 1.0 - width / 2.0) {
                const double w = 0.5 - 0.5 * cos(M_PI * (frac - (1.0 - width / 2.0)) / width);

                v = raw_bit(bits, nb, k) * (1.0 - w) + raw_bit(bits, nb, k + 1) * w;
            } else
                v = raw_bit(bits, nb, k);
        }
        s = (int) lround(blank + amp * v);
        out[i] = (uint8_t) ((s < 0) ? 0 : ((s > 255) ? 255 : s));
    }
    return 1;
}
