/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: the index of the shared ROM set
 *          (roms/machines, roms/video), cached per folder.
 */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "bios_id.h"

/* Raise when the analysis or grouping changes: the cache is then rebuilt. */
#define INDEX_HEADER "BEIGEBIOS-INDEX 11"

typedef struct idx_entry_t {
    char    *folder; /* "machines/p2bls" */
    char    *pieces; /* file names, ';' between */
    uint32_t crc;
    uint32_t size;
    uint32_t pci;    /* vendor << 16 | device of the image's own option ROM, or 0 */
    char     board_key[96];
    char     chipset[48];
    int      is_system;
} idx_entry_t;

typedef struct idx_folder_t {
    char    *folder;
    uint32_t sig;
    int      used;
} idx_folder_t;

struct bid_index_t {
    char         root[1024];
    idx_entry_t *e;
    int          n;
    idx_folder_t *f;
    int          nf;
};

static void
add_entry(bid_index_t *x, const char *folder, const char *pieces, uint32_t crc, uint32_t size, uint32_t pci,
          const char *board_key, const char *chipset, int is_system)
{
    if ((x->n & 255) == 0)
        x->e = realloc(x->e, sizeof(idx_entry_t) * (x->n + 256));
    idx_entry_t *e = &x->e[x->n++];
    memset(e, 0, sizeof(*e));
    e->folder = strdup(folder);
    e->pieces = strdup(pieces);
    e->crc    = crc;
    e->size   = size;
    e->pci    = pci;
    snprintf(e->board_key, sizeof(e->board_key), "%.*s", (int) sizeof(e->board_key) - 1, board_key);
    snprintf(e->chipset, sizeof(e->chipset), "%.*s", (int) sizeof(e->chipset) - 1, chipset);
    e->is_system = is_system;
}

static uint32_t
folder_sig(const char *dir)
{
    DIR           *d = opendir(dir);
    struct dirent *de;
    uint32_t       sig = 0x12345678;

    if (d == NULL)
        return 0;
    while ((de = readdir(d)) != NULL) {
        char        path[1024], line[1200];
        struct stat st;

        if (de->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (stat(path, &st) || S_ISDIR(st.st_mode))
            continue;
        int n = snprintf(line, sizeof(line), "%s|%lld|%lld", de->d_name, (long long) st.st_size, (long long) st.st_mtime);
        /* Order-free: add the names' CRCs. */
        sig += bid_crc32((const uint8_t *) line, n);
    }
    closedir(d);
    return sig;
}

static void
list_dirs(const char *dir, char ***out, int *n)
{
    DIR           *d = opendir(dir);
    struct dirent *de;

    if (d == NULL)
        return;
    *out          = realloc(*out, sizeof(char *) * (*n + 1));
    (*out)[(*n)++] = strdup(dir);
    while ((de = readdir(d)) != NULL) {
        char        path[1024];
        struct stat st;

        if (de->d_name[0] == '.')
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if (!stat(path, &st) && S_ISDIR(st.st_mode))
            list_dirs(path, out, n);
    }
    closedir(d);
}

static idx_folder_t *
find_folder(bid_index_t *x, const char *folder)
{
    for (int i = 0; i < x->nf; i++) {
        if (!strcmp(x->f[i].folder, folder))
            return &x->f[i];
    }
    return NULL;
}

static void
load_cache(bid_index_t *x, const char *file)
{
    FILE *fp = fopen(file, "r");
    char  line[2048];
    char *cur = NULL;

    if (fp == NULL)
        return;
    if (!fgets(line, sizeof(line), fp) || strncmp(line, INDEX_HEADER "\n", sizeof(INDEX_HEADER))) {
        fclose(fp);
        return;
    }
    while (fgets(line, sizeof(line), fp)) {
        char *f[9];
        int   n = 0;

        line[strcspn(line, "\r\n")] = 0;
        for (char *p = line; n < 9;) {
            f[n++] = p;
            p      = strchr(p, '\t');
            if (!p)
                break;
            *p++ = 0;
        }
        if ((line[0] == 'D') && (n == 3)) {
            x->f = realloc(x->f, sizeof(idx_folder_t) * (x->nf + 1));
            x->f[x->nf].folder = strdup(f[1]);
            x->f[x->nf].sig    = (uint32_t) strtoul(f[2], NULL, 16);
            x->f[x->nf].used   = 0;
            cur                = x->f[x->nf].folder;
            x->nf++;
        } else if ((line[0] == 'E') && (n == 8) && cur)
            add_entry(x, cur, f[7], (uint32_t) strtoul(f[1], NULL, 16), (uint32_t) strtoul(f[2], NULL, 10),
                      (uint32_t) strtoul(f[3], NULL, 16), f[4], f[5], atoi(f[6]));
    }
    fclose(fp);
}

static void
save_cache(const bid_index_t *x, const char *file)
{
    char  tmp[1100];
    FILE *fp;

    snprintf(tmp, sizeof(tmp), "%s.tmp", file);
    if ((fp = fopen(tmp, "w")) == NULL)
        return;
    fprintf(fp, INDEX_HEADER "\n");
    for (int i = 0; i < x->nf; i++) {
        if (!x->f[i].used)
            continue;
        fprintf(fp, "D\t%s\t%08X\n", x->f[i].folder, x->f[i].sig);
        for (int k = 0; k < x->n; k++) {
            const idx_entry_t *e = &x->e[k];
            if (strcmp(e->folder, x->f[i].folder))
                continue;
            fprintf(fp, "E\t%08X\t%u\t%08X\t%s\t%s\t%d\t%s\n", e->crc, e->size, e->pci, e->board_key, e->chipset,
                    e->is_system, e->pieces);
        }
    }
    fclose(fp);
    remove(file);
    rename(tmp, file);
}

bid_index_t *
bid_index_open(const char *rom_root, const char *cache_file)
{
    bid_index_t *x    = calloc(1, sizeof(bid_index_t));
    char       **dirs = NULL;
    int          nd   = 0;
    const size_t rl   = strlen(rom_root);

    strncpy(x->root, rom_root, sizeof(x->root) - 1);
    if (cache_file)
        load_cache(x, cache_file);

    /* Entries of folders that changed are dropped and the folders scanned again. */
    static const char *tops[] = { "machines", "video" };
    for (int t = 0; t < 2; t++) {
        char top[1100];
        snprintf(top, sizeof(top), "%s/%s", rom_root, tops[t]);
        list_dirs(top, &dirs, &nd);
    }

    for (int i = 0; i < nd; i++) {
        const char   *rel = dirs[i] + rl + ((dirs[i][rl] == '/') ? 1 : 0);
        uint32_t      sig = folder_sig(dirs[i]);
        idx_folder_t *f   = find_folder(x, rel);

        if (f && (f->sig == sig)) {
            f->used = 1;
            continue;
        }
        if (f) {
            /* Changed: forget its entries. */
            for (int k = 0; k < x->n; k++) {
                if (!strcmp(x->e[k].folder, rel))
                    x->e[k].folder[0] = 0;
            }
            f->sig  = sig;
            f->used = 1;
        } else {
            x->f = realloc(x->f, sizeof(idx_folder_t) * (x->nf + 1));
            x->f[x->nf].folder = strdup(rel);
            x->f[x->nf].sig    = sig;
            x->f[x->nf].used   = 1;
            x->nf++;
        }

        bid_list_t l = { NULL, 0 };
        bid_scan_dir(dirs[i], 0, 0, 0, &l);
        for (int k = 0; k < l.n; k++) {
            const bid_entry_t *e   = &l.e[k];
            const bid_info_t  *in  = e->info;
            char               pieces[1024] = "";
            uint32_t           pci = 0;

            for (int p = 0; p < e->n_pieces; p++) {
                const char *nm = strrchr(e->pieces[p], '/');
                if (p)
                    strncat(pieces, ";", sizeof(pieces) - strlen(pieces) - 1);
                strncat(pieces, nm ? nm + 1 : e->pieces[p], sizeof(pieces) - strlen(pieces) - 1);
            }
            for (int r = 0; r < in->n_optroms; r++) {
                if ((in->optroms[r].off == 0) && in->optroms[r].has_pcir && !strcmp(in->optroms[r].where, "image"))
                    pci = ((uint32_t) in->optroms[r].pci_vendor << 16) | in->optroms[r].pci_device;
            }
            add_entry(x, rel, pieces, in->crc32, in->size, pci, in->board_key, in->chipset, in->is_system);
        }
        bid_list_free(&l);
    }
    /* Folders gone from the set: forget their entries. */
    for (int i = 0; i < x->nf; i++) {
        if (x->f[i].used)
            continue;
        for (int k = 0; k < x->n; k++) {
            if (!strcmp(x->e[k].folder, x->f[i].folder))
                x->e[k].folder[0] = 0;
        }
    }

    for (int i = 0; i < nd; i++)
        free(dirs[i]);
    free(dirs);

    if (cache_file)
        save_cache(x, cache_file);
    return x;
}

void
bid_index_close(bid_index_t *x)
{
    if (x == NULL)
        return;
    for (int i = 0; i < x->n; i++) {
        free(x->e[i].folder);
        free(x->e[i].pieces);
    }
    for (int i = 0; i < x->nf; i++)
        free(x->f[i].folder);
    free(x->e);
    free(x->f);
    free(x);
}

int
bid_index_count(const bid_index_t *x)
{
    int n = 0;

    for (int i = 0; i < x->n; i++)
        n += (x->e[i].folder[0] != 0);
    return n;
}

static void
append(char *dst, size_t max, const char *s)
{
    const size_t len = strlen(dst);

    snprintf(dst + len, max - len, "%.*s", (int) (max - len) - 1, s);
}

/* A set whose pieces are each a single file of one ROM folder: an exact match
   even when the folder's files were not paired (the PS/2 Model 80's 72X7550,
   -53, -56, -59 give no set pattern by name). Returns 1 with e->match set. */
static int
pieces_match(const bid_index_t *x, bid_entry_t *e)
{
    uint32_t crc[8], size[8];

    if ((e->n_pieces < 2) || (e->n_pieces > 8))
        return 0;
    for (int p = 0; p < e->n_pieces; p++) {
        FILE *f = fopen(e->pieces[p], "rb");
        if (f == NULL)
            return 0;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *buf = (n > 0) ? malloc(n) : NULL;
        int      ok  = buf && (fread(buf, 1, n, f) == (size_t) n);
        fclose(f);
        if (!ok) {
            free(buf);
            return 0;
        }
        crc[p]  = bid_crc32(buf, (uint32_t) n);
        size[p] = (uint32_t) n;
        free(buf);
    }

    /* Folders holding the first piece, then every other piece in the same one. */
    for (int i = 0; i < x->n; i++) {
        const idx_entry_t *ie = &x->e[i];
        if (!ie->folder[0] || strchr(ie->pieces, ';') || (ie->crc != crc[0]) || (ie->size != size[0]))
            continue;
        char item[600];
        snprintf(item, sizeof(item), "%s/%s", ie->folder, ie->pieces);
        int all = 1;
        for (int p = 1; all && (p < e->n_pieces); p++) {
            int found = 0;
            for (int k = 0; !found && (k < x->n); k++) {
                const idx_entry_t *je = &x->e[k];
                if (je->folder[0] && !strchr(je->pieces, ';') && (je->crc == crc[p]) && (je->size == size[p])
                    && !strcmp(je->folder, ie->folder)) {
                    found = 1;
                    append(item, sizeof(item), ";");
                    append(item, sizeof(item), je->pieces);
                }
            }
            all = found;
        }
        if (all) {
            e->match[0] = 0;
            append(e->match, sizeof(e->match), item);
            e->match_level = BID_MATCH_EXACT;
            return 1;
        }
    }
    return 0;
}

void
bid_index_match(const bid_index_t *x, bid_entry_t *e)
{
    const bid_info_t *in  = e->info;
    uint32_t          pci = 0;
    int               level, shown = 0, more = 0;

    e->match[0]    = 0;
    e->match_level = BID_MATCH_NONE;
    if ((x == NULL) || (in == NULL))
        return;

    for (int r = 0; r < in->n_optroms; r++) {
        if ((in->optroms[r].off == 0) && in->optroms[r].has_pcir && !strcmp(in->optroms[r].where, "image"))
            pci = ((uint32_t) in->optroms[r].pci_vendor << 16) | in->optroms[r].pci_device;
    }

    /* The merged image first, then the pieces one by one, then the looser levels. */
    for (int i = 0; i < x->n; i++)
        if (x->e[i].folder[0] && (x->e[i].crc == in->crc32) && (x->e[i].size == in->size))
            goto levels;
    if (pieces_match(x, e))
        return;

levels:
    for (level = BID_MATCH_EXACT; level > BID_MATCH_NONE; level--) {
        char seen[64][600];
        int  nseen = 0;

        for (int i = 0; i < x->n; i++) {
            const idx_entry_t *ie = &x->e[i];
            int                hit = 0;

            if (!ie->folder[0])
                continue;
            switch (level) {
                case BID_MATCH_EXACT:
                    hit = (ie->crc == in->crc32) && (ie->size == in->size);
                    break;
                case BID_MATCH_PCI:
                    hit = pci && (ie->pci == pci);
                    break;
                case BID_MATCH_BOARD:
                    hit = in->board_key[0] && !strcasecmp(ie->board_key, in->board_key);
                    break;
                case BID_MATCH_CHIPSET:
                    hit = in->is_system && ie->is_system && in->chipset[0] && !strcasecmp(ie->chipset, in->chipset);
                    break;
            }
            if (!hit)
                continue;

            char item[600];
            if (level == BID_MATCH_EXACT)
                snprintf(item, sizeof(item), "%s/%s", ie->folder, ie->pieces);
            else
                snprintf(item, sizeof(item), "%s", ie->folder);
            int dup = 0;
            for (int s = 0; s < nseen; s++)
                dup |= !strcmp(seen[s], item);
            if (dup)
                continue;
            if (nseen < 64)
                snprintf(seen[nseen++], sizeof(seen[0]), "%s", item);
            if (shown < 6) {
                if (shown)
                    append(e->match, sizeof(e->match), ", ");
                append(e->match, sizeof(e->match), item);
                shown++;
            } else
                more++;
        }
        if (shown) {
            e->match_level = level;
            if (more) {
                char m[32];
                snprintf(m, sizeof(m), " (+%d more)", more);
                append(e->match, sizeof(e->match), m);
            }
            return;
        }
    }
}

int
bid_index_file(const bid_index_t *x, const char *rel, uint32_t *size, uint32_t *pci, char *chipset, int cmax)
{
    const char *slash = strrchr(rel, '/');

    if ((x == NULL) || (slash == NULL))
        return 0;
    const size_t flen = (size_t) (slash - rel);
    const char  *name = slash + 1;
    const size_t nlen = strlen(name);

    for (int i = 0; i < x->n; i++) {
        const idx_entry_t *e = &x->e[i];
        if (!e->folder[0] || (strlen(e->folder) != flen) || strncasecmp(e->folder, rel, flen))
            continue;
        /* name is one of the entry's ';'-separated pieces */
        for (const char *p = e->pieces; p && *p;) {
            const char  *q = strchr(p, ';');
            const size_t l = q ? (size_t) (q - p) : strlen(p);
            if ((l == nlen) && !strncasecmp(p, name, l)) {
                if (size)
                    *size = e->size;
                if (pci)
                    *pci = e->pci;
                if (chipset && cmax)
                    snprintf(chipset, cmax, "%s", e->chipset);
                return 1;
            }
            p = q ? q + 1 : NULL;
        }
    }
    return 0;
}
