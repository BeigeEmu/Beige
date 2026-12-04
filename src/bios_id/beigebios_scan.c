/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          beigebios-scan: lists the BIOS images in a folder (split sets
 *          merged), everything read out of each, and the ROM set's matches.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#    include <direct.h>
#    define MKDIR(p) _mkdir(p)
#else
#    define MKDIR(p) mkdir(p, 0755)
#endif
#include "bios_id.h"

static void
usage(void)
{
    printf("Usage: beigebios-scan [options] <folder or file>...\n"
           "  -r            include subfolders\n"
           "  -a            also list files that look like no ROM image\n"
           "  -d            details: modules, option ROMs, microcode, tables\n"
           "  -s N          also list strings of N or more characters (implies -d)\n"
           "  --roms DIR    the ROM set (its machines and video folders) to match against\n"
           "  --no-cache    rebuild the ROM set index instead of using the cache\n"
           "  --out DIR     write each merged image there (for Beige's --sys-bios / --vid-bios)\n"
           "  --modules DIR write each decoded compressed module there\n");
}

static void
slashes(char *p)
{
    for (; *p; p++) {
        if (*p == '\\')
            *p = '/';
    }
}

static const char *
cache_path(void)
{
    static char path[1024];
    const char *base = getenv("LOCALAPPDATA");

    if (base) {
        snprintf(path, sizeof(path), "%s/BeigeBIOS", base);
        MKDIR(path);
        snprintf(path, sizeof(path), "%s/BeigeBIOS/romindex.tsv", base);
    } else if ((base = getenv("HOME"))) {
        snprintf(path, sizeof(path), "%s/.cache", base);
        MKDIR(path);
        snprintf(path, sizeof(path), "%s/.cache/beigebios", base);
        MKDIR(path);
        snprintf(path, sizeof(path), "%s/.cache/beigebios/romindex.tsv", base);
    } else
        return NULL;
    slashes(path);
    return path;
}

static void
safe_name(char *dst, size_t max, const char *src)
{
    size_t i = 0;

    for (; *src && (i < max - 1); src++)
        dst[i++] = (strchr("/\\:*?\"<>|", *src) ? '_' : *src);
    dst[i] = 0;
}

int
main(int argc, char **argv)
{
    int         recurse = 0, keep_all = 0, detail = 0, min_str = 0, no_cache = 0;
    const char *roms = NULL, *out_dir = NULL, *mod_dir = NULL;
    bid_list_t  list = { NULL, 0 };
    int         n_inputs = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r"))
            recurse = 1;
        else if (!strcmp(argv[i], "-a"))
            keep_all = 1;
        else if (!strcmp(argv[i], "-d"))
            detail = 1;
        else if (!strcmp(argv[i], "-s") && (i + 1 < argc)) {
            min_str = atoi(argv[++i]);
            detail  = 1;
        } else if (!strcmp(argv[i], "--roms") && (i + 1 < argc))
            roms = argv[++i];
        else if (!strcmp(argv[i], "--no-cache"))
            no_cache = 1;
        else if (!strcmp(argv[i], "--out") && (i + 1 < argc))
            out_dir = argv[++i];
        else if (!strcmp(argv[i], "--modules") && (i + 1 < argc))
            mod_dir = argv[++i];
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage();
            return 0;
        } else if (argv[i][0] == '-') {
            usage();
            return 1;
        } else
            argv[n_inputs++] = argv[i]; /* scanned once every option is known */
    }
    for (int i = 0; i < n_inputs; i++) {
        char p[1024];
        snprintf(p, sizeof(p), "%s", argv[i]);
        slashes(p);
        size_t l = strlen(p);
        while ((l > 1) && (p[l - 1] == '/'))
            p[--l] = 0;
        if (bid_scan_dir(p, recurse, keep_all, min_str, &list) < 0)
            fprintf(stderr, "%s: cannot read it (or not 2 KB to 2 MB)\n", argv[i]);
    }
    if (!n_inputs) {
        usage();
        return 1;
    }

    bid_index_t *idx = NULL;
    if (roms) {
        char r[1024];
        snprintf(r, sizeof(r), "%s", roms);
        slashes(r);
        const char *cp = cache_path();
        if (no_cache && cp)
            remove(cp);
        idx = bid_index_open(r, cp);
        fprintf(stderr, "ROM set index: %d images from %s\n", bid_index_count(idx), r);
    }

    for (int i = 0; i < list.n; i++) {
        bid_entry_t *e = &list.e[i];

        if (idx)
            bid_index_match(idx, e);
        bid_print_entry(stdout, e, detail);

        if (out_dir) {
            char name[512], path[1200];
            const char *s = strrchr(e->pieces[0], '/');
            safe_name(name, sizeof(name), s ? s + 1 : e->pieces[0]);
            snprintf(path, sizeof(path), "%s/%s%s", out_dir, name, (e->kind == BID_SET_SINGLE) ? "" : ".merged.bin");
            if (e->kind != BID_SET_SINGLE) {
                FILE *fp = fopen(path, "wb");
                if (fp) {
                    fwrite(e->data, 1, e->size, fp);
                    fclose(fp);
                    printf("    written: %s\n", path);
                }
            }
        }
        if (mod_dir) {
            for (int m = 0; m < e->info->n_modules; m++) {
                const bid_module_t *mo = &e->info->modules[m];
                char                name[512], mname[128], path[1300];
                const char         *s = strrchr(e->pieces[0], '/');
                if (!mo->data)
                    continue;
                safe_name(name, sizeof(name), s ? s + 1 : e->pieces[0]);
                safe_name(mname, sizeof(mname), mo->name);
                snprintf(path, sizeof(path), "%s/%s", mod_dir, name);
                MKDIR(path);
                snprintf(path, sizeof(path), "%s/%s/%02d_%s", mod_dir, name, m, mname);
                FILE *fp = fopen(path, "wb");
                if (fp) {
                    fwrite(mo->data, 1, mo->orig, fp);
                    fclose(fp);
                }
            }
        }
    }
    if (!detail)
        printf("%d image(s)\n", list.n);

    bid_index_close(idx);
    bid_list_free(&list);
    return 0;
}
