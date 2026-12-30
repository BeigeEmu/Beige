/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          What a TV card's tuner receives: the channel plans (where each
 *          channel's vision carrier is) and the channel list, an extended
 *          M3U file (IPTV lists are M3U too):
 *
 *            #EXTM3U
 *            #EXTINF:-1 beige-channel="E5",News
 *            D:\Video\news.mp4
 *            #EXTINF:-1 beige-freq="203.25",Cartoons
 *            D:\Video\Cartoons\
 *            #EXTINF:-1,An IPTV channel
 *            http://example.invalid/live.m3u8
 *            #EXTINF:-1 beige-input="composite",VCR
 *            bars:
 *            #EXTINF:-1 beige-band="fm" beige-freq="96.4",Radio
 *            http://example.invalid/radio.mp3
 *            #EXTBEIGE-INCLUDE:D:\IPTV\provider.m3u
 *
 *          beige-channel names a channel of the card's plan, beige-freq
 *          gives the vision carrier (or FM station) in MHz; an entry with
 *          neither takes the plan's next free channel, so a plain IPTV list
 *          fills the band in order. beige-input="composite"/"svideo" makes
 *          the entry what that socket carries. beige-teletext="pages.t42"
 *          gives the channel recorded teletext (42-byte packets, looped)
 *          and beige-captions="lines.txt" caption lines (525-line plans);
 *          "none" turns either off; without them a channel carries the
 *          built-in pages and captions (vid_vbi.c). #EXTBEIGE-INCLUDE reads
 *          another list (relative paths from the including file's folder).
 *          Relative paths in entries are from the list's folder.
 *
 *          A channel's source is opened when first tuned and kept, so it
 *          keeps "broadcasting" in the port's time.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <wchar.h>

#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/plat.h>
#include <beige/vid_vinput.h>
#include <beige/vid_tv.h>

#define TV_AFC_WINDOW_KHZ 1000 /* within this of a carrier, the set locks */
#define TV_FM_WINDOW_KHZ  100
#define TV_FM_MIN_KHZ     87500  /* the FM broadcast band, 87.5-108.0 MHz */
#define TV_FM_MAX_KHZ     108000
#define TV_MAX_CHANNELS   512
#define TV_MAX_INCLUDE    4

struct tv_chanlist_t {
    int        plan;
    int        pal;
    int        count;
    tv_chan_t *ch;
    char       base[1024];
};

/* --- Channel plans ------------------------------------------------------- */

typedef struct tv_range_t {
    const char *prefix;
    int         first;
    int         last;
    int         base_khz; /* the first channel's vision carrier */
    int         step_khz;
} tv_range_t;

static const tv_range_t plan_pal_bg[] = {
    { "E", 2, 2, 48250, 7000 },
    { "E", 3, 3, 55250, 7000 },
    { "E", 4, 4, 62250, 7000 },
    { "S", 1, 10, 105250, 7000 },
    { "E", 5, 12, 175250, 7000 },
    { "S", 11, 20, 231250, 7000 },
    { "S", 21, 41, 303250, 8000 },
    { "E", 21, 69, 471250, 8000 },
    { NULL, 0, 0, 0, 0 }
};

static const tv_range_t plan_pal_i[] = {
    { "", 21, 69, 471250, 8000 },
    { NULL, 0, 0, 0, 0 }
};

static const tv_range_t plan_pal_dk[] = {
    { "R", 1, 1, 49750, 0 },
    { "R", 2, 2, 59250, 0 },
    { "R", 3, 3, 77250, 0 },
    { "R", 4, 5, 85250, 8000 },
    { "R", 6, 12, 175250, 8000 },
    { "", 21, 69, 471250, 8000 },
    { NULL, 0, 0, 0, 0 }
};

/* The mainland's 8 MHz raster, with gaps between DS-5 and DS-6 and between DS-12 and DS-13; the sound carrier is
   6.5 MHz above the vision carrier. */
static const tv_range_t plan_pal_dk_cn[] = {
    { "DS-", 1, 3, 49750, 8000 },
    { "DS-", 4, 5, 77250, 8000 },
    { "DS-", 6, 12, 168250, 8000 },
    { "DS-", 13, 24, 471250, 8000 },
    { "DS-", 25, 68, 607250, 8000 },
    { NULL, 0, 0, 0, 0 }
};

static const tv_range_t plan_ntsc_air[] = {
    { "", 2, 4, 55250, 6000 },
    { "", 5, 6, 77250, 6000 },
    { "", 7, 13, 175250, 6000 },
    { "", 14, 69, 471250, 6000 },
    { NULL, 0, 0, 0, 0 }
};

static const tv_range_t plan_ntsc_cable[] = {
    { "", 1, 1, 73250, 0 },
    { "", 2, 4, 55250, 6000 },
    { "", 5, 6, 77250, 6000 },
    { "", 7, 13, 175250, 6000 },
    { "", 14, 22, 121250, 6000 },
    { "", 23, 94, 217250, 6000 },
    { "", 95, 99, 91250, 6000 },
    { "", 100, 125, 649250, 6000 },
    { NULL, 0, 0, 0, 0 }
};

static const tv_range_t *const plans[TV_PLAN_COUNT] = {
    plan_pal_bg, plan_pal_i, plan_pal_dk, plan_ntsc_air, plan_ntsc_cable, plan_pal_dk_cn
};

/* The plan's channels in band order: label and frequency of the n-th. */
static int
tv_plan_nth(int plan, int n, char *label, size_t label_len)
{
    const tv_range_t *r = plans[plan];

    for (; r->prefix; r++) {
        const int count = r->last - r->first + 1;

        if (n < count) {
            if (label)
                snprintf(label, label_len, "%s%i", r->prefix, r->first + n);
            return r->base_khz + n * r->step_khz;
        }
        n -= count;
    }
    return 0;
}

int
tv_plan_freq(int plan, const char *label)
{
    char buf[8];
    int  f;

    if ((plan < 0) || (plan >= TV_PLAN_COUNT) || !label)
        return 0;
    for (int n = 0; (f = tv_plan_nth(plan, n, buf, sizeof(buf))); n++) {
        if (!strcasecmp(buf, label))
            return f;
    }
    return 0;
}

/* --- The list ------------------------------------------------------------ */

static void
tv_trim(char *s)
{
    size_t len = strlen(s);

    while (len && ((s[len - 1] == '\r') || (s[len - 1] == '\n') || (s[len - 1] == ' ') || (s[len - 1] == '\t')))
        s[--len] = 0;
}

/* attr="value" from an #EXTINF line's attribute part */
static int
tv_attr(const char *line, const char *name, char *out, size_t out_len)
{
    const size_t nl = strlen(name);
    const char  *p  = line;

    while ((p = strstr(p, name))) {
        if (((p == line) || (p[-1] == ' ') || (p[-1] == '\t')) && (p[nl] == '=') && (p[nl + 1] == '"')) {
            const char *v = p + nl + 2;
            const char *e = strchr(v, '"');
            size_t      len;

            if (!e)
                return 0;
            len = (size_t) (e - v);
            if (len >= out_len)
                len = out_len - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return 1;
        }
        p += nl;
    }
    return 0;
}

static int
tv_is_absolute(const char *s)
{
    if (strstr(s, "://") || (strchr(s, ':') && !((s[1] == ':') && isalpha((unsigned char) s[0]))))
        return 1; /* a URL or a scheme such as "bars:", "dshow:" */
    if ((s[0] == '/') || (s[0] == '\\'))
        return 1;
    if (isalpha((unsigned char) s[0]) && (s[1] == ':'))
        return 1;
    return 0;
}

static void
tv_resolve(const char *base, const char *in, char *out, size_t out_len)
{
    if (!base[0] || tv_is_absolute(in))
        snprintf(out, out_len, "%s", in);
    else
        snprintf(out, out_len, "%s%s", base, in);
}

static void
tv_dirname(const char *fn, char *out, size_t out_len)
{
    const char *s1 = strrchr(fn, '/');
    const char *s2 = strrchr(fn, '\\');
    const char *s  = (s1 > s2) ? s1 : s2;

    if (!s) {
        out[0] = 0;
        return;
    }
    snprintf(out, out_len, "%.*s", (int) (s - fn + 1), fn);
}

typedef struct tv_pending_t {
    char name[64];
    char channel[16];
    char freq[16];
    char band[8];
    char input[16];
    char teletext[512];
    char captions[512];
    int  have;
} tv_pending_t;

static tv_chan_t *
tv_add(tv_chanlist_t *cl)
{
    if (cl->count >= TV_MAX_CHANNELS)
        return NULL;
    return &cl->ch[cl->count++];
}

static void
tv_read_list(tv_chanlist_t *cl, const char *fn, int depth)
{
    FILE        *fp = plat_fopen(fn, "r");
    char         line[2048];
    char         base[1024];
    tv_pending_t pend;

    if (!fp) {
        pclog("TV card: cannot open the channel list %s\n", fn);
        return;
    }
    tv_dirname(fn, base, sizeof(base));
    memset(&pend, 0, sizeof(pend));

    while (fgets(line, sizeof(line), fp)) {
        char *p = line;

        if (((uint8_t) p[0] == 0xef) && ((uint8_t) p[1] == 0xbb) && ((uint8_t) p[2] == 0xbf))
            p += 3; /* UTF-8 BOM */
        tv_trim(p);
        while ((*p == ' ') || (*p == '\t'))
            p++;
        if (!*p)
            continue;

        if (!strncmp(p, "#EXTINF:", 8)) {
            const char *comma = NULL;
            int         inq   = 0;

            memset(&pend, 0, sizeof(pend));
            pend.have = 1;
            for (const char *q = p + 8; *q; q++) {
                if (*q == '"')
                    inq = !inq;
                else if ((*q == ',') && !inq) {
                    comma = q;
                    break;
                }
            }
            if (comma)
                snprintf(pend.name, sizeof(pend.name), "%s", comma + 1);
            tv_attr(p, "beige-channel", pend.channel, sizeof(pend.channel));
            tv_attr(p, "beige-freq", pend.freq, sizeof(pend.freq));
            tv_attr(p, "beige-band", pend.band, sizeof(pend.band));
            tv_attr(p, "beige-input", pend.input, sizeof(pend.input));
            tv_attr(p, "beige-teletext", pend.teletext, sizeof(pend.teletext));
            tv_attr(p, "beige-captions", pend.captions, sizeof(pend.captions));
            continue;
        }
        if (!strncmp(p, "#EXTBEIGE-INCLUDE:", 18)) {
            char inc[1024];

            tv_resolve(base, p + 18, inc, sizeof(inc));
            if (depth < TV_MAX_INCLUDE)
                tv_read_list(cl, inc, depth + 1);
            continue;
        }
        if (p[0] == '#')
            continue;

        {
            tv_chan_t *ch = tv_add(cl);

            if (!ch)
                break;
            memset(ch, 0, sizeof(tv_chan_t));
            tv_resolve(base, p, ch->url, sizeof(ch->url));
            snprintf(ch->name, sizeof(ch->name), "%.*s", (int) sizeof(ch->name) - 1, (pend.have && pend.name[0]) ? pend.name : p);
            if (pend.teletext[0])
                tv_resolve(strcmp(pend.teletext, "none") ? base : "", pend.teletext, ch->teletext, sizeof(ch->teletext));
            if (pend.captions[0])
                tv_resolve(strcmp(pend.captions, "none") ? base : "", pend.captions, ch->captions, sizeof(ch->captions));
            ch->band  = !strcasecmp(pend.band, "fm") ? TV_BAND_FM : TV_BAND_TV;
            ch->input = TV_INPUT_TUNER;
            if (!strcasecmp(pend.input, "composite"))
                ch->input = TV_INPUT_COMPOSITE;
            else if (!strcasecmp(pend.input, "svideo") || !strcasecmp(pend.input, "s-video"))
                ch->input = TV_INPUT_SVIDEO;
            if (pend.freq[0]) {
                ch->freq = (int) (atof(pend.freq) * 1000.0 + 0.5);
                if ((ch->band == TV_BAND_FM) && ((ch->freq < TV_FM_MIN_KHZ) || (ch->freq > TV_FM_MAX_KHZ))) {
                    pclog("TV card: %.2f MHz is outside the FM band (87.5-108.0 MHz), placed in it instead (%s)\n",
                          ch->freq / 1000.0, ch->name);
                    ch->freq = 0;
                }
            }
            else if (pend.channel[0]) {
                ch->freq = tv_plan_freq(cl->plan, pend.channel);
                snprintf(ch->label, sizeof(ch->label), "%s", pend.channel);
                if (!ch->freq)
                    pclog("TV card: no channel %s in this plan (%s)\n", pend.channel, ch->name);
            }
            if (ch->input != TV_INPUT_TUNER)
                ch->freq = 0;
            memset(&pend, 0, sizeof(pend));
        }
    }
    fclose(fp);
}

static int
tv_freq_taken(const tv_chanlist_t *cl, int band, int freq)
{
    for (int i = 0; i < cl->count; i++) {
        if ((cl->ch[i].input == TV_INPUT_TUNER) && (cl->ch[i].band == band) && cl->ch[i].freq &&
            (abs(cl->ch[i].freq - freq) < ((band == TV_BAND_FM) ? TV_FM_WINDOW_KHZ : TV_AFC_WINDOW_KHZ)))
            return 1;
    }
    return 0;
}

/* Entries without a place take the plan's free channels in order (TV) or
   the FM band (87.5-108.0 MHz) from 87.5 MHz in 0.4 MHz steps (radio). */
static void
tv_place(tv_chanlist_t *cl)
{
    int n  = 0;
    int fm = TV_FM_MIN_KHZ;

    for (int i = 0; i < cl->count; i++) {
        tv_chan_t *ch = &cl->ch[i];

        if ((ch->input != TV_INPUT_TUNER) || ch->freq)
            continue;
        if (ch->band == TV_BAND_FM) {
            while ((fm <= TV_FM_MAX_KHZ) && tv_freq_taken(cl, TV_BAND_FM, fm))
                fm += 400;
            if (fm > TV_FM_MAX_KHZ) {
                pclog("TV card: the FM band is full, %s has no frequency\n", ch->name);
                continue;
            }
            ch->freq = fm;
            fm += 400;
            continue;
        }
        for (;;) {
            char lab[8];
            int  f = tv_plan_nth(cl->plan, n++, lab, sizeof(lab));

            if (!f)
                break;
            if (!tv_freq_taken(cl, TV_BAND_TV, f)) {
                ch->freq = f;
                snprintf(ch->label, sizeof(ch->label), "%s", lab);
                break;
            }
        }
    }
    for (int i = 0; i < cl->count; i++) {
        const tv_chan_t *ch = &cl->ch[i];

        if (ch->input == TV_INPUT_TUNER)
            pclog("TV card: %s %-5s %8.2f MHz  %s\n", (ch->band == TV_BAND_FM) ? "FM" : "TV", ch->label,
                  ch->freq / 1000.0, ch->name);
        else
            pclog("TV card: %s input: %s\n", (ch->input == TV_INPUT_COMPOSITE) ? "composite" : "S-Video", ch->name);
    }
}

tv_chanlist_t *
tv_chanlist_load(const char *fn, int plan, int pal)
{
    tv_chanlist_t *cl = calloc(1, sizeof(tv_chanlist_t));

    cl->plan = ((plan >= 0) && (plan < TV_PLAN_COUNT)) ? plan : TV_PLAN_PAL_BG;
    cl->pal  = pal;
    cl->ch   = calloc(TV_MAX_CHANNELS, sizeof(tv_chan_t));

    if (fn && fn[0])
        tv_read_list(cl, fn, 0);

    if (!cl->count) {
        /* the built-in list: the test pattern on the plan's first channel,
           a test card on the next, bars on the sockets */
        static const struct {
            const char *name;
            const char *url;
            int         input;
        } builtin[] = {
            { "Test pattern", "bars:", TV_INPUT_TUNER },
            { "Test card", "testcard:", TV_INPUT_TUNER },
            { "Composite input", "bars:", TV_INPUT_COMPOSITE },
            { "S-Video input", "testcard:", TV_INPUT_SVIDEO },
        };

        for (size_t i = 0; i < sizeof(builtin) / sizeof(builtin[0]); i++) {
            tv_chan_t *ch = &cl->ch[cl->count++];

            snprintf(ch->name, sizeof(ch->name), "%s", builtin[i].name);
            snprintf(ch->url, sizeof(ch->url), "%s", builtin[i].url);
            ch->input = builtin[i].input;
        }
    }
    tv_place(cl);
    return cl;
}

void
tv_chanlist_close(tv_chanlist_t *cl)
{
    if (!cl)
        return;
    for (int i = 0; i < cl->count; i++)
        vinput_src_close(cl->ch[i].src);
    free(cl->ch);
    free(cl);
}

tv_chan_t *
tv_chanlist_find(tv_chanlist_t *cl, int band, int freq_khz, int *off_khz)
{
    tv_chan_t *best = NULL;
    int        bd   = 0;
    const int  win  = (band == TV_BAND_FM) ? TV_FM_WINDOW_KHZ : TV_AFC_WINDOW_KHZ;

    if (!cl || !freq_khz)
        return NULL;
    for (int i = 0; i < cl->count; i++) {
        tv_chan_t *ch = &cl->ch[i];
        int        d;

        if ((ch->input != TV_INPUT_TUNER) || (ch->band != band) || !ch->freq)
            continue;
        d = freq_khz - ch->freq;
        if ((abs(d) <= win) && (!best || (abs(d) < abs(bd)))) {
            best = ch;
            bd   = d;
        }
    }
    if (off_khz)
        *off_khz = bd;
    return best;
}

tv_chan_t *
tv_chanlist_input(tv_chanlist_t *cl, int input)
{
    if (!cl)
        return NULL;
    for (int i = 0; i < cl->count; i++) {
        if (cl->ch[i].input == input)
            return &cl->ch[i];
    }
    return NULL;
}

tv_chan_t *
tv_chanlist_input_nth(tv_chanlist_t *cl, int input, int n)
{
    if (!cl)
        return NULL;
    for (int i = 0; i < cl->count; i++) {
        if ((cl->ch[i].input == input) && !n--)
            return &cl->ch[i];
    }
    return NULL;
}

vinput_src_t *
tv_chan_source(tv_chanlist_t *cl, tv_chan_t *ch)
{
    if (!ch)
        return NULL;
    if (!ch->src) {
        ch->src = vinput_src_open(ch->url, cl->pal);
        /* its blanking interval: the channel's teletext and captions */
        if (ch->band == TV_BAND_TV)
            vinput_src_set_vbi(ch->src, ch->name, ch->teletext, ch->captions);
    }
    return ch->src;
}
