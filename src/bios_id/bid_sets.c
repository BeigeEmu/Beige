/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: reading a folder, grouping split sets
 *          (odd/even, four chips, halves, Intel .BIO chains), merging.
 */
#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "bios_id.h"

#define MIN_FILE  0x800
#define GOOD      10 /* bid_score() at which an image is taken as one */

typedef struct file_t {
    char    *path;
    char    *name; /* points into path */
    uint8_t *data;
    uint32_t size;
    int      score;
    int      image; /* bid_is_image() */
    int      used;
} file_t;

typedef struct files_t {
    file_t *f;
    int     n;
} files_t;

static const char *skip_ext[] = {
    "zip", "7z", "rar", "arj", "lzh", "exe", "com", "dll", "sys", "vxd", "drv", "txt", "md", "pdf",
    "doc", "docx", "htm", "html", "jpg", "jpeg", "png", "gif", "bmp", "ini", "cfg", "log", "nfo",
    "diz", "bat", "inf", "cat", "hlp", "pif", "lnk", "url", "nvr", "vhd", "img", "iso", "ima", "86f",
    "cue", "ccd", "mds", "py", "c", "h", "json", "xml", "csv", "tsv", NULL
};

const char *
bid_set_kind_name(int kind)
{
    switch (kind) {
        case BID_SET_SINGLE:    return "single";
        case BID_SET_ODDEVEN:   return "odd/even";
        case BID_SET_QUAD:      return "4-way";
        case BID_SET_HALVES:    return "halves";
        case BID_SET_INTEL_BIO: return "Intel .BIO";
        default:                return "?";
    }
}

const char *
bid_match_name(int level)
{
    switch (level) {
        case BID_MATCH_EXACT:   return "exact";
        case BID_MATCH_PCI:     return "same PCI ID";
        case BID_MATCH_BOARD:   return "same board";
        case BID_MATCH_CHIPSET: return "same chipset";
        default:                return "none";
    }
}

static const char *
ext_of(const char *name)
{
    const char *d = strrchr(name, '.');
    return d ? d + 1 : "";
}

static int
skipped(const char *name)
{
    const char *e = ext_of(name);

    for (int i = 0; skip_ext[i]; i++) {
        if (!strcasecmp(e, skip_ext[i]))
            return 1;
    }
    return 0;
}

static uint8_t *
read_file(const char *path, uint32_t *size)
{
    FILE    *fp = fopen(path, "rb");
    long     len;
    uint8_t *buf;

    if (fp == NULL)
        return NULL;
    fseek(fp, 0, SEEK_END);
    len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if ((len < MIN_FILE) || (len > BID_MAX_IMAGE)) {
        fclose(fp);
        return NULL;
    }
    buf = malloc(len);
    if (fread(buf, 1, len, fp) != (size_t) len) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *size = (uint32_t) len;
    return buf;
}

static void
collect(const char *dir, int recurse, files_t *fs, char ***subdirs, int *n_sub)
{
    DIR           *d = opendir(dir);
    struct dirent *de;

    if (d == NULL)
        return;
    while ((de = readdir(d)) != NULL) {
        char        path[1024];
        struct stat st;

        if (de->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (stat(path, &st))
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (recurse) {
                *subdirs            = realloc(*subdirs, sizeof(char *) * (*n_sub + 1));
                (*subdirs)[(*n_sub)++] = strdup(path);
            }
            continue;
        }
        if (skipped(de->d_name) || (st.st_size < MIN_FILE) || (st.st_size > BID_MAX_IMAGE))
            continue;

        uint32_t size;
        uint8_t *data = read_file(path, &size);
        if (data == NULL)
            continue;
        fs->f        = realloc(fs->f, sizeof(file_t) * (fs->n + 1));
        file_t *f    = &fs->f[fs->n++];
        f->path      = strdup(path);
        f->name      = strrchr(f->path, '/') + 1;
        f->data      = data;
        f->size      = size;
        f->score     = bid_score(data, size);
        f->image     = bid_is_image(data, size);
        f->used      = 0;
    }
    closedir(d);
}

/* ---- name pairing -------------------------------------------------------- */

static void
lower(char *dst, const char *src, int max)
{
    int i = 0;

    for (; src[i] && (i < max - 1); i++)
        dst[i] = (char) tolower((uint8_t) src[i]);
    dst[i] = 0;
}

/* Pairs of words that mark chips: { low/even, high/odd } */
static const char *pair_words[][2] = {
    { "even", "odd" }, { "evn", "odd" }, { "ev", "od" }, { "low", "high" }, { "lo", "hi" },
    { "lsb", "msb" }, { "e", "o" }, { "l", "h" }, { "0", "1" }, { "1", "2" }, { "a", "b" },
};

/* Splits a lower-cased name into runs of letters and runs of digits. */
static int
tokens(const char *name, char tok[24][32])
{
    int n = 0, k = 0;

    for (const char *p = name;; p++) {
        const int  c    = tolower((uint8_t) *p);
        const int  cls  = isalpha(c) ? 1 : isdigit(c) ? 2 : 0;
        const int  prev = k ? (isalpha((uint8_t) tok[n][k - 1]) ? 1 : 2) : 0;

        if (k && (cls != prev)) {
            tok[n][k] = 0;
            if (++n == 24)
                return n;
            k = 0;
        }
        if (!c)
            break;
        if (cls && (k < 31))
            tok[n][k++] = (char) c;
    }
    return n;
}

/* 1 if a and b are the same name but for tokens that mark chips (even/odd,
   lo/hi... or chip numbers a few apart); *a_low says whether a is the
   even/low chip by the name. */
static int
name_pair(const char *na, const char *nb, int *a_low)
{
    char ta[24][32], tb[24][32];
    int  n = tokens(na, ta), m = tokens(nb, tb);
    int  role = -1, num_role = -1, diffs = 0;

    if ((n != m) || !strcasecmp(na, nb))
        return 0;

    for (int i = 0; i < n; i++) {
        if (!strcmp(ta[i], tb[i]))
            continue;
        diffs++;

        int r = -1;
        for (size_t w = 0; w < sizeof(pair_words) / sizeof(pair_words[0]); w++) {
            if (!strcmp(ta[i], pair_words[w][0]) && !strcmp(tb[i], pair_words[w][1]))
                r = 1;
            else if (!strcmp(tb[i], pair_words[w][0]) && !strcmp(ta[i], pair_words[w][1]))
                r = 0;
        }
        if ((r >= 0) && !isdigit((uint8_t) ta[i][0])) {
            if ((role >= 0) && (role != r))
                return 0;
            role = r;
            continue;
        }
        if (isdigit((uint8_t) ta[i][0]) && isdigit((uint8_t) tb[i][0]) && (strlen(ta[i]) == strlen(tb[i]))) {
            const long va = strtol(ta[i], NULL, 10), vb = strtol(tb[i], NULL, 10);
            if (labs(va - vb) <= 4) {
                if (num_role < 0)
                    num_role = va < vb;
                continue;
            }
        }
        return 0;
    }
    if (!diffs)
        return 0;
    *a_low = (role >= 0) ? role : (num_role >= 0) ? num_role : 1;
    return 1;
}

/* Name stem and chip index 0-3 for four-way sets ("bios_0".."bios_3", "u1".."u4"). */
static int
quad_index(const char *name, char *stem, int max)
{
    char        n[256];
    const char *dot;
    int         l;

    lower(n, name, sizeof(n));
    dot = strrchr(n, '.');
    l   = dot ? (int) (dot - n) : (int) strlen(n);
    if ((l < 2) || !isdigit((uint8_t) n[l - 1]))
        return -1;
    int idx = n[l - 1] - '0';
    snprintf(stem, max, "%.*s|%s", l - 1, n, dot ? dot : "");
    return idx;
}

/* ---- merging --------------------------------------------------------------- */

static uint8_t *
merge_pieces(file_t **p, int n, int kind, uint32_t *size)
{
    uint32_t piece = p[0]->size;
    uint8_t *out;

    *size = piece * n;
    out   = malloc(*size);
    if (kind == BID_SET_HALVES) {
        for (int i = 0; i < n; i++)
            memcpy(out + i * piece, p[i]->data, piece);
    } else {
        for (uint32_t i = 0; i < piece; i++) {
            for (int k = 0; k < n; k++)
                out[i * n + k] = p[k]->data[i];
        }
    }
    return out;
}

static bid_entry_t *
new_entry(bid_list_t *l)
{
    l->e = realloc(l->e, sizeof(bid_entry_t) * (l->n + 1));
    memset(&l->e[l->n], 0, sizeof(bid_entry_t));
    return &l->e[l->n++];
}

static void
add_set(bid_list_t *l, file_t **p, int n, int kind, const char *how, int ambiguous, uint8_t *data, uint32_t size)
{
    bid_entry_t *e = new_entry(l);

    e->kind      = kind;
    e->n_pieces  = n;
    e->paired_by = how;
    e->ambiguous = ambiguous;
    for (int i = 0; i < n; i++) {
        e->pieces[i] = strdup(p[i]->path);
        p[i]->used   = 1;
    }
    e->data = data;
    e->size = size;
}

static int
try_pair(file_t *a, file_t *b, int prefer_a_low, int *best_low, uint8_t **best, uint32_t *best_size, int *ambiguous)
{
    file_t  *ab[2] = { a, b }, *ba[2] = { b, a };
    uint32_t s1, s2;
    uint8_t *m1 = merge_pieces(ab, 2, BID_SET_ODDEVEN, &s1);
    uint8_t *m2 = merge_pieces(ba, 2, BID_SET_ODDEVEN, &s2);
    int      sc1 = bid_score(m1, s1), sc2 = bid_score(m2, s2);

    *ambiguous = (sc1 == sc2);
    if ((sc1 > sc2) || ((sc1 == sc2) && prefer_a_low)) {
        *best_low  = 1;
        *best      = m1;
        *best_size = s1;
        free(m2);
        return sc1;
    }
    *best_low  = 0;
    *best      = m2;
    *best_size = s2;
    free(m1);
    return sc2;
}

/* ---- Intel .BIO chains ----------------------------------------------------- */

static int
cstr(const uint8_t *buf, uint32_t size, uint32_t off, char *out, int max)
{
    int n = 0;

    while ((off + n < size) && buf[off + n] && (n < max - 1)) {
        out[n] = (char) buf[off + n];
        n++;
    }
    out[n] = 0;
    return n;
}

typedef struct bio_hdr_t {
    uint32_t total;
    uint32_t pos;
    uint32_t size;
    uint32_t data;
    int      has_next;
    char     next[64];
    char     version[64];
} bio_hdr_t;

static int
bio_header(const file_t *f, bio_hdr_t *h)
{
    char     s[256];
    uint32_t o = 0x20;

    if (f->size < 0x100)
        return 0;
    memset(h, 0, sizeof(*h));
    h->total = f->data[o + 1] | (f->data[o + 2] << 8) | (f->data[o + 3] << 16) | ((uint32_t) f->data[o + 4] << 24);
    if ((h->total < 0x10000) || (h->total > 0x200000))
        return 0;
    o += ((cstr(f->data, f->size, 0x28, s, sizeof(s)) + 9) & ~15) + 0x10;
    o += ((cstr(f->data, f->size, o, s, sizeof(s)) + 1) & ~15) + 0x10;
    if (o + 0x20 > f->size)
        return 0;
    h->pos      = f->data[o] | (f->data[o + 1] << 8) | (f->data[o + 2] << 16) | ((uint32_t) f->data[o + 3] << 24);
    h->size     = f->data[o + 4] | (f->data[o + 5] << 8) | (f->data[o + 6] << 16) | ((uint32_t) f->data[o + 7] << 24);
    h->has_next = (f->data[o + 9] == 0);
    o += 0x10;
    o += ((cstr(f->data, f->size, o, h->next, sizeof(h->next)) + 1) & ~15) + 0x10;
    o += ((cstr(f->data, f->size, o, h->version, sizeof(h->version)) + 1) & ~15) + 0x10;
    h->data = o;
    return (h->data < f->size) && (h->pos < h->total + 0x10000);
}

static void
group_intel(files_t *fs, bid_list_t *l)
{
    for (int i = 0; i < fs->n; i++) {
        file_t   *f = &fs->f[i];
        bio_hdr_t h;

        if (f->used || strcasecmp(ext_of(f->name), "bio") || !bio_header(f, &h))
            continue;

        file_t  *chain[8] = { f };
        bio_hdr_t hdrs[8] = { h };
        int       n       = 1;
        uint32_t  total2  = (h.total + 0xffff) & ~0xffffu;

        /* The chain: same name, its own extension (".BI1"...). */
        while (hdrs[n - 1].has_next && (n < 6)) {
            file_t *nx = NULL;
            for (int k = 0; k < fs->n && !nx; k++) {
                if (!fs->f[k].used && (&fs->f[k] != chain[n - 1]) && !strcasecmp(fs->f[k].name, hdrs[n - 1].next))
                    nx = &fs->f[k];
            }
            if ((nx == NULL) || !bio_header(nx, &hdrs[n]))
                break;
            chain[n++] = nx;
        }
        const int n_bio = n;

        /* A recovery / boot block file of the same stem goes on top. */
        char    stem[256];
        file_t *bb = NULL;
        snprintf(stem, sizeof(stem), "%.*s", (int) (strrchr(f->name, '.') - f->name), f->name);
        for (int k = 0; k < fs->n && !bb; k++) {
            file_t *c = &fs->f[k];
            if (!c->used && !strncasecmp(c->name, stem, strlen(stem)) &&
                (!strcasecmp(ext_of(c->name), "rcv") || !strcasecmp(ext_of(c->name), "bbo")))
                bb = c;
        }
        if (bb)
            chain[n++] = bb;

        /* The chip's own order, as a flash programmer reads it: each piece
           at its position, the boot block on top.  Boards that invert A16
           see the 64K halves swapped; bios_load_intel() does that to an
           override too, so the merge stays board-neutral. */
        const uint32_t base = 0x100000 - total2;
        uint8_t       *img  = malloc(total2);
        memset(img, 0xff, total2);
        for (int k = 0; k < n_bio; k++) {
            const uint32_t off = hdrs[k].pos;
            if (off >= total2)
                continue;
            uint32_t       len = hdrs[k].size;
            if (off + len > total2)
                len = total2 - off;
            if (hdrs[k].data + len > chain[k]->size)
                len = chain[k]->size - hdrs[k].data;
            memcpy(img + off, chain[k]->data + hdrs[k].data, len);
        }
        /* The boot block goes on top: one under 64K covers the chain's top.
           One of 64K or more is put above the chain, which bios_load_intel()
           does by moving every block down (SE440BX-2's bare 64K .RCV, RC440BX's
           .BBO with a "Boot Block" header): the image grows by its size.  A
           file whose header says "SYSTEM BIOS" is a whole recovery BIOS (the
           Aurora's), which its board loads without: listed, not merged. */
        const char *how  = bb ? "header" : "header, no boot block file (.RCV/.BBO)";
        uint32_t    size = total2;
        if (bb) {
            const uint32_t bbo = bb->size & 0xfff, bbs = bb->size - bbo;
            char           type[32] = "";
            bio_hdr_t      bh;
            if (bio_header(bb, &bh))
                cstr(bb->data, bb->size, 0x28, type, sizeof(type));
            if (!strcasecmp(type, "SYSTEM BIOS"))
                how = "header; the recovery BIOS file is not merged";
            else if (bbs >= 0x10000) {
                img = realloc(img, total2 + bbs);
                memcpy(img + total2, bb->data + bbo, bbs);
                size = total2 + bbs;
            } else if (bbs && (bbs <= total2))
                memcpy(img + ((0x100000 - bbs) - base), bb->data + bbo, bbs);
        }

        add_set(l, chain, n, BID_SET_INTEL_BIO, how, 0, img, size);
    }
}

/* ---- the folder --------------------------------------------------------------- */

static void
group_folder(files_t *fs, bid_list_t *l, int keep_all)
{
    group_intel(fs, l);

    /* Four-way sets by name: stem + 0..3 or 1..4, same size, none an image alone. */
    for (int i = 0; i < fs->n; i++) {
        char    stem[300], s2[300];
        int     idx = quad_index(fs->f[i].name, stem, sizeof(stem));
        file_t *q[5] = { NULL };
        int     found = 0;

        if (fs->f[i].used || (idx < 0) || fs->f[i].image)
            continue;
        for (int k = 0; k < fs->n; k++) {
            int ix = quad_index(fs->f[k].name, s2, sizeof(s2));
            if ((ix >= 0) && (ix <= 4) && !fs->f[k].used && !strcmp(stem, s2) && (fs->f[k].size == fs->f[i].size) &&
                !fs->f[k].image && !q[ix]) {
                q[ix] = &fs->f[k];
                found++;
            }
        }
        file_t **set = q[0] ? q : q + 1;
        if ((found != 4) || !set[0] || !set[1] || !set[2] || !set[3])
            continue;
        uint32_t sz;
        uint8_t *m = merge_pieces(set, 4, BID_SET_QUAD, &sz);
        if (bid_is_image(m, sz) && (bid_score(m, sz) >= GOOD))
            add_set(l, set, 4, BID_SET_QUAD, "name", 0, m, sz);
        else
            free(m);
    }

    /* Pairs by name. */
    for (int i = 0; i < fs->n; i++) {
        for (int k = i + 1; k < fs->n; k++) {
            file_t *a = &fs->f[i], *b = &fs->f[k];
            int     a_low;

            if (a->used || b->used || (a->size != b->size) || !name_pair(a->name, b->name, &a_low))
                continue;

            /* Interleaved, both orders. */
            int      low, amb;
            uint8_t *mi;
            uint32_t szi;
            int      sci = try_pair(a, b, a_low, &low, &mi, &szi, &amb);

            /* Halves: the chip whose top holds the reset vector goes last
               (by the name's order when neither or both do). */
            file_t *lo_f = a_low ? a : b, *hi_f = a_low ? b : a;
            if ((lo_f->data[lo_f->size - 16] == 0xea) && (hi_f->data[hi_f->size - 16] != 0xea)) {
                file_t *t = lo_f;
                lo_f      = hi_f;
                hi_f      = t;
            }
            file_t  *ph[2] = { lo_f, hi_f };
            uint32_t szh;
            uint8_t *mh  = merge_pieces(ph, 2, BID_SET_HALVES, &szh);
            int      sch = bid_score(mh, szh);

            /* Taken only when the pieces are no images alone and the merge is
               one (two complete BIOS versions named alike stay apart). */
            const int alone = (a->score > b->score) ? a->score : b->score;
            const int ii = bid_is_image(mi, szi), ih = bid_is_image(mh, szh);
            if (a->image && b->image)
                sci = sch = 0;
            if (!ii)
                sci = 0;
            if (!ih || (lo_f->image == hi_f->image))
                sch = 0; /* halves: only the top half is an image alone */
            if ((sci >= GOOD) && (sci >= sch) && (sci >= alone)) {
                file_t *p[2] = { low ? a : b, low ? b : a };
                add_set(l, p, 2, BID_SET_ODDEVEN, "name", amb, mi, szi);
                free(mh);
            } else if ((sch >= GOOD) && (sch > alone)) {
                add_set(l, ph, 2, BID_SET_HALVES, "name", 0, mh, szh);
                free(mi);
            } else {
                free(mi);
                free(mh);
            }
        }
    }

    /* Pairs by content: equal sizes, neither an image alone. */
    for (int i = 0; i < fs->n; i++) {
        file_t  *a = &fs->f[i];
        int      best_k = -1, best_sc = 0, best_low = 0, best_amb = 0;
        uint8_t *best_m = NULL;
        uint32_t best_sz = 0;

        if (a->used || a->image)
            continue;
        for (int k = i + 1, tries = 0; (k < fs->n) && (tries < 64); k++) {
            file_t *b = &fs->f[k];
            if (b->used || (b->size != a->size) || b->image)
                continue;
            tries++;
            int      low, amb;
            uint8_t *m;
            uint32_t sz;
            int      sc = try_pair(a, b, 1, &low, &m, &sz, &amb);
            if (!bid_is_image(m, sz))
                sc = 0;
            if ((sc >= GOOD) && (sc > best_sc)) {
                free(best_m);
                best_k = k, best_sc = sc, best_low = low, best_amb = amb, best_m = m, best_sz = sz;
            } else
                free(m);
        }
        if (best_k >= 0) {
            file_t *b    = &fs->f[best_k];
            file_t *p[2] = { best_low ? a : b, best_low ? b : a };
            add_set(l, p, 2, BID_SET_ODDEVEN, "content", best_amb, best_m, best_sz);
        }
    }

    /* The rest, alone. */
    for (int i = 0; i < fs->n; i++) {
        file_t *f = &fs->f[i];
        if (f->used)
            continue;
        if (!keep_all && (f->score < 4))
            continue;
        file_t  *p[1] = { f };
        uint8_t *copy = malloc(f->size);
        memcpy(copy, f->data, f->size);
        add_set(l, p, 1, BID_SET_SINGLE, "", 0, copy, f->size);
    }
}

static int
cmp_entries(const void *a, const void *b)
{
    return strcmp(((const bid_entry_t *) a)->pieces[0], ((const bid_entry_t *) b)->pieces[0]);
}

int
bid_scan_dir(const char *dir, int recurse, int keep_all, int min_str, bid_list_t *out)
{
    files_t fs      = { NULL, 0 };
    char  **subdirs = NULL;
    int     n_sub   = 0;
    int     first   = out->n;
    struct stat st;

    if (!stat(dir, &st) && !S_ISDIR(st.st_mode)) {
        /* One file. */
        uint32_t size;
        uint8_t *data = read_file(dir, &size);
        if (data == NULL)
            return -1;
        fs.f       = calloc(1, sizeof(file_t));
        fs.f->path = strdup(dir);
        fs.f->name = fs.f->path;
        fs.f->data = data;
        fs.f->size = size;
        fs.f->score = bid_score(data, size);
        fs.f->image = bid_is_image(data, size);
        fs.n       = 1;
        keep_all   = 1;
    } else
        collect(dir, recurse, &fs, &subdirs, &n_sub);

    group_folder(&fs, out, keep_all);
    for (int i = first; i < out->n; i++) {
        bid_entry_t *e = &out->e[i];

        /* An Intel set is kept in the chip's order, which on boards that
           invert A16 has the reset vector in the other 64K half: read it
           the way such a board sees it when only that view is an image. */
        if ((e->kind == BID_SET_INTEL_BIO) && (e->size >= 0x20000) && !(e->size & 0x1ffff) && !bid_is_image(e->data, e->size)) {
            uint8_t *sw = malloc(e->size);
            for (uint32_t o = 0; o < e->size; o += 0x10000)
                memcpy(sw + (o ^ 0x10000), e->data + o, 0x10000);
            if (bid_is_image(sw, e->size)) {
                e->info = bid_analyze(sw, e->size, min_str);
                e->info->crc32 = bid_crc32(e->data, e->size);
                bid_sha1(e->data, e->size, e->info->sha1);
                e->a16_swapped = 1;
            }
            free(sw);
        }
        if (!e->info)
            e->info = bid_analyze(e->data, e->size, min_str);
    }
    qsort(out->e + first, out->n - first, sizeof(bid_entry_t), cmp_entries);

    for (int i = 0; i < fs.n; i++) {
        free(fs.f[i].path);
        free(fs.f[i].data);
    }
    free(fs.f);

    for (int i = 0; i < n_sub; i++) {
        bid_scan_dir(subdirs[i], 1, keep_all, min_str, out);
        free(subdirs[i]);
    }
    free(subdirs);

    return 0;
}

void
bid_list_free(bid_list_t *l)
{
    for (int i = 0; i < l->n; i++) {
        for (int k = 0; k < l->e[i].n_pieces; k++)
            free(l->e[i].pieces[k]);
        free(l->e[i].data);
        bid_free(l->e[i].info);
    }
    free(l->e);
    l->e = NULL;
    l->n = 0;
}
