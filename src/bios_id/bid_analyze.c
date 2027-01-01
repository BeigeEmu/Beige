/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: reading one image.
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bios_id.h"

#define MAX_STRINGS 50000

static uint16_t
rd16(const uint8_t *p)
{
    return (uint16_t) (p[0] | (p[1] << 8));
}

static uint32_t
rd32(const uint8_t *p)
{
    return (uint32_t) p[0] | ((uint32_t) p[1] << 8) | ((uint32_t) p[2] << 16) | ((uint32_t) p[3] << 24);
}

static int
is_text(uint8_t c)
{
    return (c >= 0x20) && (c < 0x7f);
}

static const uint8_t *
find_mem(const uint8_t *buf, uint32_t size, const char *pat, uint32_t from)
{
    const uint32_t n = (uint32_t) strlen(pat);

    if (n == 0 || size < n)
        return NULL;
    for (uint32_t i = from; i + n <= size; i++) {
        if ((buf[i] == (uint8_t) pat[0]) && !memcmp(buf + i, pat, n))
            return buf + i;
    }
    return NULL;
}

/* Copies the printable run at p (up to max-1 chars), trimmed. */
static void
copy_text(char *dst, int max, const uint8_t *p, const uint8_t *end)
{
    int n = 0;

    while ((p < end) && (n < max - 1) && is_text(*p))
        dst[n++] = (char) *p++;
    while ((n > 0) && (dst[n - 1] == ' '))
        n--;
    dst[n] = 0;
}

#define GROW(arr, n)                                                    \
    do {                                                                \
        if (((n) & 15) == 0)                                            \
            (arr) = realloc((arr), sizeof(*(arr)) * ((n) + 16));        \
        memset(&(arr)[(n)], 0, sizeof(*(arr)));                         \
    } while (0)

static void
add_note(bid_info_t *info, const char *s)
{
    size_t l = strlen(info->notes);

    if (strstr(info->notes, s))
        return;
    if (l && (l + 2 < sizeof(info->notes)))
        strcat(info->notes, "; ");
    strncat(info->notes, s, sizeof(info->notes) - strlen(info->notes) - 1);
}

/* ---- vendor and IDs ----------------------------------------------------- */

/* The first group make BIOSes for anyone; from "GLaBIOS" on they are
   machine makers, whose names video BIOSes also carry (compatibility
   checks), so those count for system BIOSes only. */
#define OEM_FROM 15

static const struct {
    const char *pat;
    const char *name;
} vendors[] = {
    { "Award Software",            "Award" },
    { "AWARD SOFTWARE",            "Award" },
    { "Award Modular BIOS",        "Award" },
    { "American Megatrends",       "AMI" },
    { "AMIBIOS",                   "AMI" },
    { "Phoenix Technologies",      "Phoenix" },
    { "PHOENIX TECHNOLOGIES",      "Phoenix" },
    { "Phoenix BIOS",              "Phoenix" },
    { "PhoenixBIOS",               "Phoenix" },
    { "Microid Research",          "MR BIOS" },
    { "MR BIOS",                   "MR BIOS" },
    { "SystemSoft",                "SystemSoft" },
    { "Insyde",                    "Insyde" },
    { "Quadtel",                   "Quadtel" },
    { "Chips and Technologies",    "Chips and Technologies" },
    { "GLaBIOS",                   "GLaBIOS" },
    { "COMPAQ",                    "Compaq" },
    { "Compaq Computer",           "Compaq" },
    { "Hewlett-Packard",           "HP" },
    { "Dell Computer",             "Dell" },
    { "Zenith Data Systems",       "Zenith" },
    { "Olivetti",                  "Olivetti" },
    { "TOSHIBA",                   "Toshiba" },
    { "Tandy",                     "Tandy" },
    { "Acer",                      "Acer" },
    { "DTK Computer",              "DTK" },
    { "ERSO",                      "ERSO" },
    { "Juko",                      "Juko" },
    { "Faraday",                   "Faraday" },
    { "COPR. IBM",                 "IBM" },
    { "IBM Corp",                  "IBM" },
    { "(C) Copyright IBM",         "IBM" },
};

static void
find_vendor(bid_info_t *info, const uint8_t *buf, uint32_t size)
{
    if (info->vendor[0])
        return;
    for (size_t i = 0; i < sizeof(vendors) / sizeof(vendors[0]); i++) {
        if ((i >= OEM_FROM) && !info->is_system)
            break;
        if (find_mem(buf, size, vendors[i].pat, 0)) {
            strcpy(info->vendor, vendors[i].name);
            return;
        }
    }
}

static int
match_shape(const uint8_t *p, const uint8_t *end, const char *shape)
{
    /* shape: '9' digit, 'A' alnum, '-' '/' literal. */
    for (; *shape; shape++, p++) {
        if (p >= end)
            return 0;
        switch (*shape) {
            case '9':
                if (!isdigit(*p))
                    return 0;
                break;
            case 'A':
                if (!isalnum(*p))
                    return 0;
                break;
            default:
                if (*p != (uint8_t) *shape)
                    return 0;
        }
    }
    return 1;
}

static void
split_fields(const char *s, char fields[10][40], int *n)
{
    int f = 0, k = 0;

    *n = 0;
    memset(fields, 0, 10 * 40);
    for (; *s && f < 10; s++) {
        if (*s == '-') {
            /* Award 6.0 doubles them: 08/21/2002--I845--<P4B> */
            if (k) {
                f++;
                k = 0;
            }
            continue;
        }
        if (k < 39)
            fields[f][k++] = *s;
    }
    *n = f + 1;
}

static void
find_award_id(bid_info_t *info, const uint8_t *buf, uint32_t size)
{
    const uint8_t *end = buf + size;

    if (info->bios_id[0] && !strncmp(info->board_key, "AWD:", 4))
        return;

    /* mm/dd/yy[yy]-CHIPSET-BOARDCODE-NN (the ID line Award shows at POST) */
    for (const uint8_t *p = buf; p + 20 < end; p++) {
        int dl;

        if ((p[2] != '/') || (p[5] != '/'))
            continue;
        if (match_shape(p, end, "99/99/99-"))
            dl = 9;
        else if (match_shape(p, end, "99/99/9999-"))
            dl = 11;
        else
            continue;

        char id[128];
        copy_text(id, sizeof(id), p, end);
        char *sp = strchr(id, ' ');
        if (sp)
            *sp = 0;
        if ((int) strlen(id) < dl + 6)
            continue;

        char fields[10][40];
        int  n;
        split_fields(id + dl, fields, &n);
        if ((n < 2) || !fields[0][0] || !fields[1][0])
            continue;

        char code[64] = "";
        int  last = n - 1, ch_end;
        if ((n >= 3) && (strlen(fields[last]) == 2) && isdigit((uint8_t) fields[last][0])) {
            /* Classic: ...-CODE-NN, chipset is everything before the code. */
            strncpy(code, fields[n - 2], sizeof(code) - 1);
            ch_end = n - 2;
        } else {
            /* OEM style (ASUS: 08/01/2002-i440BX-P2B-LS): the rest is the board. */
            for (int i = 1; i < n; i++) {
                if (i > 1)
                    strncat(code, "-", sizeof(code) - strlen(code) - 1);
                strncat(code, fields[i], sizeof(code) - strlen(code) - 1);
            }
            ch_end = 1;
        }

        memcpy(info->bios_id, id, sizeof(info->bios_id) - 1);
        info->chipset[0] = 0;
        for (int i = 0; i < ch_end; i++) {
            if (i)
                strncat(info->chipset, "-", sizeof(info->chipset) - strlen(info->chipset) - 1);
            const size_t len = strlen(info->chipset);
            snprintf(info->chipset + len, sizeof(info->chipset) - len, "%.*s", (int) (sizeof(info->chipset) - len) - 1, fields[i]);
        }
        snprintf(info->board_key, sizeof(info->board_key), "AWD:%.*s",
                 (strlen(code) >= 9 && isdigit((uint8_t) code[0])) ? 8 : 24, code);
        if (!info->vendor[0])
            strcpy(info->vendor, "Award");
        return;
    }
}

static void
find_ami_id(bid_info_t *info, const uint8_t *buf, uint32_t size)
{
    const uint8_t *end = buf + size;

    if (info->bios_id[0])
        return;

    /* NN-NNNN-NNNNNN-NNNNNNNN-NNNNNN-PART-K (AMI Hi-Flex and later) */
    for (const uint8_t *p = buf; p + 34 < end; p++) {
        if ((p[2] != '-') || !match_shape(p, end, "99-9999-"))
            continue;

        char id[128];
        copy_text(id, sizeof(id), p, end);
        char fields[10][40];
        int  n;
        split_fields(id, fields, &n);
        if ((n < 6) || (strlen(fields[2]) < 4) || (strlen(fields[4]) != 6))
            continue;
        int digits = 1;
        for (const char *q = fields[4]; *q; q++)
            digits &= isdigit((uint8_t) *q) ? 1 : 0;
        if (!digits)
            continue;

        memcpy(info->bios_id, id, sizeof(info->bios_id) - 1);
        strncpy(info->chipset, fields[5], sizeof(info->chipset) - 1);
        snprintf(info->board_key, sizeof(info->board_key), "AMI:%s-%s", fields[2], fields[5]);
        if (!info->vendor[0])
            strcpy(info->vendor, "AMI");
        return;
    }
}

static void
find_version(bid_info_t *info, const uint8_t *buf, uint32_t size)
{
    const uint8_t *end = buf + size;
    const uint8_t *p;

    if (info->version[0])
        return;

    if ((p = find_mem(buf, size, "Award Modular BIOS v", 0)) ||
        (p = find_mem(buf, size, "Award Medallion BIOS v", 0)) ||
        (p = find_mem(buf, size, "Award Plug and Play BIOS", 0)) ||
        (p = find_mem(buf, size, "AwardBIOS v", 0))) {
        copy_text(info->version, sizeof(info->version), p, end);
        return;
    }
    if ((p = find_mem(buf, size, "AMIBIOSC", 0))) {
        /* AMIBIOS 8: AMIBIOSC0800 / AMIBIOSC0801 */
        copy_text(info->version, 24, p, end);
        return;
    }
    if ((p = find_mem(buf, size, "AMIBIOS (C)", 0)) || (p = find_mem(buf, size, "AMIBIOS(C)", 0)) ||
        (p = find_mem(buf, size, "AMI BIOS (C)", 0))) {
        copy_text(info->version, sizeof(info->version), p, end);
        return;
    }
    if ((p = find_mem(buf, size, "PhoenixBIOS 4.0 Release", 0)) || (p = find_mem(buf, size, "Phoenix BIOS 4.0", 0)) ||
        (p = find_mem(buf, size, "PhoenixBIOS(TM)", 0)) || (p = find_mem(buf, size, "Phoenix 80386 ROM BIOS", 0)) ||
        (p = find_mem(buf, size, "Phoenix ROM BIOS", 0))) {
        copy_text(info->version, sizeof(info->version), p, end);
        return;
    }
    if ((p = find_mem(buf, size, "MR BIOS (r)", 0)) || (p = find_mem(buf, size, "MR BIOS", 0))) {
        copy_text(info->version, sizeof(info->version), p, end);
        return;
    }
}

/* ---- reset vector --------------------------------------------------------- */

static int
decode_reset(const uint8_t *top, char *out, int max)
{
    /* top = the image's last 16 bytes = F000:FFF0 */
    int i = 0;

    if ((top[0] == 0x0f) && (top[1] == 0x09)) { /* WBINVD first (P6 Award) */
        i = 2;
    } else if ((top[0] == 0x90) || (top[0] == 0xfa) || (top[0] == 0xfc))
        i = 1;

    if ((top[0] == 0x2e) && (top[1] == 0xff) && (top[2] == 0x26)) {
        /* JMP NEAR CS:[addr] (Intel/Phoenix: the target word sits in the top 16 bytes) */
        const uint16_t at = rd16(top + 3);
        if ((at >= 0xfff0) && (at <= 0xfffe)) {
            snprintf(out, max, "JMP NEAR [F000:%04X] -> F000:%04X", at, rd16(top + (at - 0xfff0)));
            return 5;
        }
    }
    if (top[i] == 0xea) {
        const uint16_t off = rd16(top + i + 1);
        const uint16_t seg = rd16(top + i + 3);
        snprintf(out, max, "%sJMP FAR %04X:%04X", i ? "(prefix) " : "", seg, off);
        return ((seg == 0xf000) || (seg == 0xe000) || (seg == 0xfc00) || (seg == 0xf800) || (seg == 0xfe00)) ? 6 : 0;
    }
    if (top[i] == 0xe9) {
        const uint16_t tgt = (uint16_t) (0xfff0 + i + 3 + rd16(top + i + 1));
        snprintf(out, max, "%sJMP NEAR F000:%04X", i ? "(prefix) " : "", tgt);
        return 4;
    }
    if (top[i] == 0xeb) {
        const uint16_t tgt = (uint16_t) (0xfff0 + i + 2 + (int8_t) top[i + 1]);
        snprintf(out, max, "%sJMP SHORT F000:%04X", i ? "(prefix) " : "", tgt);
        return 2;
    }
    out[0] = 0;
    return 0;
}

/* ---- option ROMs, microcode, tables, strings -------------------------- */

static void
scan_optroms(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where)
{
    for (uint32_t off = 0; off + 0x20 <= size; off += 0x200) {
        if ((buf[off] != 0x55) || (buf[off + 1] != 0xaa))
            continue;

        uint32_t len = buf[off + 2] * 512u;
        uint16_t pcir = rd16(buf + off + 0x18);
        int      has_pcir = (pcir >= 0x1c) && (off + pcir + 0x18 <= size) && !memcmp(buf + off + pcir, "PCIR", 4);

        if ((len == 0) && has_pcir)
            len = rd16(buf + off + pcir + 0x10) * 512u;
        if ((len == 0) || (off + len > size)) {
            if (!has_pcir)
                continue;
            len = size - off;
        }

        /* Entry point: a jump at offset 3 (or a far jump/call). */
        const uint8_t e = buf[off + 3];
        if (!has_pcir && (e != 0xe9) && (e != 0xeb) && (e != 0xea) && (e != 0xe8) && (e != 0xcb))
            continue;

        GROW(info->optroms, info->n_optroms);
        bid_optrom_t *r = &info->optroms[info->n_optroms++];
        strncpy(r->where, where, sizeof(r->where) - 1);
        r->off  = off;
        r->size = len;

        uint8_t sum = 0;
        for (uint32_t i = 0; i < len; i++)
            sum += buf[off + i];
        r->sum_ok = (sum == 0);

        if (has_pcir) {
            const uint8_t *p = buf + off + pcir;
            r->has_pcir   = 1;
            r->pci_vendor = rd16(p + 4);
            r->pci_device = rd16(p + 6);
            r->pci_class  = p[0x0d] | (p[0x0e] << 8) | (p[0x0f] << 16);
            r->code_type  = p[0x14];
        }

        uint16_t pnp = rd16(buf + off + 0x1a);
        if ((pnp >= 0x1c) && (off + pnp + 0x20 <= size) && !memcmp(buf + off + pnp, "$PnP", 4)) {
            const uint8_t *p = buf + off + pnp;
            uint16_t       m = rd16(p + 0x0e), pr = rd16(p + 0x10);
            r->has_pnp = 1;
            if (m && (off + m < size))
                copy_text(r->pnp_mfr, sizeof(r->pnp_mfr), buf + off + m, buf + size);
            if (pr && (off + pr < size))
                copy_text(r->pnp_product, sizeof(r->pnp_product), buf + off + pr, buf + size);
        }

        /* First readable line of some length. */
        const uint8_t *end = buf + off + ((len < 0x2000) ? len : 0x2000);
        for (const uint8_t *p = buf + off + 4; p < end; p++) {
            int n = 0;
            while ((p + n < end) && is_text(p[n]))
                n++;
            if (n >= 12) {
                copy_text(r->text, sizeof(r->text), p, end);
                break;
            }
            p += n;
        }
    }
}

static int
bcd_ok(uint8_t b)
{
    return ((b & 0x0f) <= 9) && ((b >> 4) <= 9);
}

static void
scan_microcode(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where)
{
    /* Every offset: Award's cpucode.exe has them on no 16-byte boundary.
       Off one, only an update whose checksum is right counts. */
    for (uint32_t off = 0; off + 48 <= size; off++) {
        const uint8_t *p = buf + off;

        if ((p[0] != 1) || (rd32(p) != 1) || (rd32(p + 0x14) != 1))
            continue;
        const uint32_t date = rd32(p + 8);
        const uint8_t  mon  = (uint8_t) (date >> 24), day = (uint8_t) (date >> 16);
        if (!bcd_ok(mon) || !bcd_ok(day) || (mon == 0) || (mon > 0x12) || (day == 0) || (day > 0x31))
            continue;
        if (((date & 0xffff) < 0x1990) || ((date & 0xffff) > 0x2030))
            continue;
        const uint32_t sig = rd32(p + 0x0c);
        if ((sig == 0) || (sig > 0x000fffff))
            continue;

        uint32_t dsize = rd32(p + 0x1c), tsize = rd32(p + 0x20);
        if (dsize == 0)
            dsize = 2000;
        if (tsize == 0)
            tsize = 2048;
        if ((tsize < dsize + 48) || (tsize > 0x10000) || (tsize & 3))
            continue;

        int sum_ok = 0;
        if (off + tsize <= size) {
            uint32_t sum = 0;
            for (uint32_t i = 0; i < tsize; i += 4)
                sum += rd32(p + i);
            sum_ok = (sum == 0);
        }
        if ((off & 15) && !sum_ok)
            continue;

        GROW(info->microcode, info->n_microcode);
        bid_microcode_t *m = &info->microcode[info->n_microcode++];
        strncpy(m->where, where, sizeof(m->where) - 1);
        m->off       = off;
        m->signature = sig;
        m->revision  = rd32(p + 4);
        m->date      = date;
        m->platforms = rd32(p + 0x18);
        m->size      = tsize;
        m->sum_ok    = sum_ok;
        if (sum_ok)
            off += tsize - 1;
    }
}

static void
add_table(bid_info_t *info, const char *where, const char *kind, uint32_t off, const char *fmt, ...)
{
    va_list ap;

    GROW(info->tables, info->n_tables);
    bid_table_t *t = &info->tables[info->n_tables++];
    strncpy(t->where, where, sizeof(t->where) - 1);
    strncpy(t->kind, kind, sizeof(t->kind) - 1);
    t->off = off;
    va_start(ap, fmt);
    vsnprintf(t->info, sizeof(t->info), fmt, ap);
    va_end(ap);
}

static int
text_field(const uint8_t *p, int n, char *out)
{
    int ok = 1;

    for (int i = 0; i < n; i++) {
        out[i] = (char) p[i];
        if (!is_text(p[i]) && p[i] != 0)
            ok = 0;
    }
    out[n] = 0;
    for (int i = n - 1; (i >= 0) && ((out[i] == ' ') || (out[i] == 0)); i--)
        out[i] = 0;
    return ok;
}

static uint8_t
sum8(const uint8_t *p, uint32_t n)
{
    uint8_t s = 0;

    while (n--)
        s += *p++;
    return s;
}

static void
scan_tables(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where)
{
    static const char *acpi_sigs[] = { "DSDT", "FACP", "RSDT", "XSDT", "APIC", "FACS", "SSDT", "BOOT", "SPCR", "HPET", "MCFG", "SLIC" };

    for (uint32_t off = 0; off + 16 <= size; off++) {
        const uint8_t *p = buf + off;

        switch (p[0]) {
            case '$':
                if (!memcmp(p, "$PIR", 4) && (off + 32 <= size)) {
                    const uint16_t tsize = rd16(p + 6);
                    if ((tsize >= 32) && (tsize < 0x1000) && ((tsize & 15) == 0))
                        add_table(info, where, "$PIR", off,
                                  "PCI IRQ routing v%u.%u, %u slots, router %02X:%02X.%u (%04X:%04X)%s",
                                  p[5], p[4], (tsize - 32) / 16, p[8], p[9] >> 3, p[9] & 7,
                                  rd16(p + 0x10), rd16(p + 0x12),
                                  ((off + tsize <= size) && !sum8(p, tsize)) ? "" : ", checksum off (template?)");
                } else if (!memcmp(p, "$PnP", 4) && ((off & 15) == 0) && (p[5] == 0x21)) {
                    add_table(info, where, "$PnP", off, "Plug and Play installation check v%u.%u%s",
                              p[4] >> 4, p[4] & 15, sum8(p, 0x21) ? ", checksum off" : "");
                } else if (!memcmp(p, "$DMI", 4)) {
                    add_table(info, where, "$DMI", off, "DMI/SMBIOS template");
                }
                break;
            case '_':
                if (!memcmp(p, "_MP_", 4) && ((off & 15) == 0) && (p[8] == 1)) {
                    add_table(info, where, "_MP_", off, "MP floating pointer, spec 1.%u, %s%s",
                              p[9], p[11] ? "default configuration " : "table",
                              sum8(p, 16) ? " (checksum off)" : "");
                    if (p[11]) {
                        char *i = info->tables[info->n_tables - 1].info;
                        snprintf(i + strlen(i), 16, "%u", p[11]);
                    }
                } else if (!memcmp(p, "_32_", 4) && ((off & 15) == 0) && (p[9] == 1)) {
                    add_table(info, where, "_32_", off, "BIOS32 service directory, entry %08X", rd32(p + 4));
                } else if (!memcmp(p, "_SM_", 4) && (p[5] >= 0x1f)) {
                    add_table(info, where, "_SM_", off, "SMBIOS entry point %u.%u", p[6], p[7]);
                } else if (!memcmp(p, "_DMI_", 5)) {
                    add_table(info, where, "_DMI_", off, "DMI entry point");
                }
                break;
            case 'P':
                if (!memcmp(p, "PCMP", 4) && (off + 44 <= size) && (p[6] == 1 || p[6] == 4)) {
                    char oem[9], prod[13];
                    if (text_field(p + 8, 8, oem) && text_field(p + 0x10, 12, prod))
                        add_table(info, where, "PCMP", off, "MP configuration table 1.%u: OEM \"%s\", product \"%s\", %u entries",
                                  p[6], oem, prod, rd16(p + 0x22));
                }
                break;
            case 'R':
                if (!memcmp(p, "RSD PTR ", 8) && (off + 20 <= size)) {
                    char oem[7];
                    if (text_field(p + 9, 6, oem))
                        add_table(info, where, "RSD PTR", off, "ACPI root pointer, OEM \"%s\", revision %u", oem, p[15]);
                }
                break;
            case 'B':
                if (!memcmp(p, "BCPSYS", 6))
                    add_table(info, where, "BCPSYS", off, "Phoenix BIOS configuration block");
                break;
            default:
                break;
        }

        if ((p[0] >= 'A') && (p[0] <= 'Z') && (off + 36 <= size)) {
            for (size_t k = 0; k < sizeof(acpi_sigs) / sizeof(acpi_sigs[0]); k++) {
                if (memcmp(p, acpi_sigs[k], 4))
                    continue;
                const uint32_t len = rd32(p + 4);
                char           oem[7], tid[9], creator[5];
                if ((len < 36) || (len > 0x40000) || (p[8] > 6))
                    break;
                if (!text_field(p + 10, 6, oem) || !text_field(p + 16, 8, tid) || !text_field(p + 28, 4, creator))
                    break;
                if (!oem[0])
                    break;
                add_table(info, where, acpi_sigs[k], off, "ACPI table, %u bytes, rev %u, OEM \"%s\" \"%s\" %08X, creator \"%s\" %08X%s",
                          len, p[8], oem, tid, rd32(p + 24), creator, rd32(p + 32),
                          ((off + len <= size) && !sum8(p, len)) ? "" : " (checksum off)");
                break;
            }
        }
    }
}

static void
scan_strings(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where, int min_str)
{
    for (uint32_t i = 0; i < size; i++) {
        uint32_t n = 0;

        while ((i + n < size) && (is_text(buf[i + n]) || buf[i + n] == '\t'))
            n++;
        if ((int) n >= min_str) {
            if (info->n_strings >= MAX_STRINGS)
                return;
            GROW(info->strings, info->n_strings);
            bid_string_t *s = &info->strings[info->n_strings++];
            strncpy(s->where, where, sizeof(s->where) - 1);
            s->off = i;
            s->s   = malloc(n + 1);
            memcpy(s->s, buf + i, n);
            s->s[n] = 0;
        }
        i += n;
    }
}

static void
analyze_region(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where, int min_str)
{
    find_vendor(info, buf, size);
    find_award_id(info, buf, size);
    find_ami_id(info, buf, size);
    find_version(info, buf, size);
    scan_optroms(info, buf, size, where);
    scan_microcode(info, buf, size, where);
    scan_tables(info, buf, size, where);
    bid_chipset_from_parts(info, buf, size, where);
    if (min_str > 0)
        scan_strings(info, buf, size, where, min_str);
}

/* ---- LHA modules (Award, also AMI's and others' -lh5- parts) ----------- */

static void
scan_modules(bid_info_t *info, const uint8_t *buf, uint32_t size)
{
    for (uint32_t off = 0; off + 24 < size; off++) {
        const uint8_t *p = buf + off;

        if ((p[2] != '-') || (p[3] != 'l') || (p[6] != '-'))
            continue;
        if (!((p[4] == 'h' && p[5] >= '0' && p[5] <= '7') || (p[4] == 'z' && (p[5] == 's' || p[5] == '4' || p[5] == '5'))))
            continue;

        const uint32_t hsize  = p[0];
        const uint32_t packed = rd32(p + 7);
        const uint32_t orig   = rd32(p + 11);
        const int      level  = p[20];
        const uint32_t nlen   = p[21];

        if ((hsize < 22 + nlen) || (level > 2) || (orig == 0) || (orig > 0x400000) || (packed == 0) ||
            (off + hsize + 2 + packed > size + 64))
            continue;
        /* Header checksum (levels 0 and 1). */
        if (level < 2) {
            uint8_t s = 0;
            for (uint32_t i = 2; i < hsize + 2; i++)
                s += p[i];
            if (s != p[1])
                continue;
        }

        GROW(info->modules, info->n_modules);
        bid_module_t *m = &info->modules[info->n_modules++];
        memcpy(m->method, p + 2, 5);
        m->method[5] = 0;
        copy_text(m->name, (nlen + 1 < sizeof(m->name)) ? nlen + 1 : sizeof(m->name), p + 22, p + 22 + nlen);
        m->off    = off;
        m->packed = packed;
        m->orig   = orig;
        m->id     = rd32(p + 15);
        m->level  = level;
        m->crc_ok = -1;

        uint32_t data  = off + hsize + 2;
        uint32_t clen  = packed;
        uint16_t crc16 = rd16(p + 22 + nlen);
        if (level == 1) {
            /* Extended headers follow, counted in the packed size. */
            uint32_t next = rd16(p + hsize);
            int      guard = 0;
            while (next && (data + next <= size) && (guard++ < 16)) {
                clen -= next;
                uint32_t nn = rd16(buf + data + next - 2);
                data += next;
                next = nn;
            }
        }
        if (data + clen > size)
            clen = size - data;

        if (!strncmp(m->method, "-lh", 3) && (m->method[3] != 'd')) {
            m->data = malloc(orig);
            if (bid_lh_decode(m->method, buf + data, clen, m->data, orig) == 0)
                m->crc_ok = (bid_crc16(m->data, orig) == crc16);
            else
                m->crc_ok = 0;
            if (!m->crc_ok) {
                free(m->data);
                m->data = NULL;
            }
        }

        off = data + clen - 1;
    }
}

/* ---- public ------------------------------------------------------------- */

int
bid_is_image(const uint8_t *buf, uint32_t size)
{
    char tmp[64];

    if (size < 0x800)
        return 0;
    if (decode_reset(buf + size - 16, tmp, sizeof(tmp)) >= 4)
        return 1;
    if ((buf[0] == 0x55) && (buf[1] == 0xaa) && buf[2] && (buf[2] * 512u <= size) && !sum8(buf, buf[2] * 512u) &&
        ((buf[3] == 0xe9) || (buf[3] == 0xeb)))
        return 1;
    return 0;
}

int
bid_score(const uint8_t *buf, uint32_t size)
{
    int  score = 0;
    char tmp[64];

    if (size < 0x800)
        return 0;

    score += decode_reset(buf + size - 16, tmp, sizeof(tmp));

    if ((buf[0] == 0x55) && (buf[1] == 0xaa)) {
        uint32_t len = buf[2] * 512u;
        score += 2;
        if (len && (len <= size) && !sum8(buf, len))
            score += 5;
        if ((buf[3] == 0xe9) || (buf[3] == 0xeb))
            score += 1;
    }

    for (size_t i = 0; i < sizeof(vendors) / sizeof(vendors[0]); i++) {
        if (find_mem(buf, size, vendors[i].pat, 0)) {
            score += 4;
            break;
        }
    }
    if (find_mem(buf, size, "Copyright", 0) || find_mem(buf, size, "COPYRIGHT", 0) || find_mem(buf, size, "(C)", 0))
        score += 2;
    if (find_mem(buf, size, "-lh5-", 0))
        score += 3;

    /* Words of text per 4 KB: interleaving the wrong way breaks them. */
    uint32_t runs = 0;
    for (uint32_t i = 0; i < size; i++) {
        uint32_t n = 0;
        while ((i + n < size) && isalpha(buf[i + n]))
            n++;
        if (n >= 6)
            runs++;
        i += n;
    }
    runs = runs * 4096 / size;
    score += (runs > 6) ? 6 : (int) runs;

    return score;
}

bid_info_t *
bid_analyze(const uint8_t *buf, uint32_t size, int min_str)
{
    bid_info_t *info = calloc(1, sizeof(bid_info_t));

    info->size  = size;
    info->crc32 = bid_crc32(buf, size);
    bid_sha1(buf, size, info->sha1);
    info->sum8 = sum8(buf, size);

    if (size >= 16) {
        info->is_system = decode_reset(buf + size - 16, info->reset, sizeof(info->reset)) >= 3;
        if (info->is_system) {
            char d[9];
            if (text_field(buf + size - 11, 8, d) && match_shape((const uint8_t *) d, (const uint8_t *) d + 8, "99/99/99"))
                strcpy(info->ibm_date, d);
            info->model    = buf[size - 2];
            info->submodel = buf[size - 1];
        }
    }
    info->is_optrom = (size >= 0x200) && (buf[0] == 0x55) && (buf[1] == 0xaa);

    /* Intel .BIO piece: description string, then at 21h the total size. */
    if (!info->is_system && !info->is_optrom && (size > 0x200) && is_text(buf[0]) &&
        (rd32(buf + 0x21) >= 0x10000) && (rd32(buf + 0x21) <= 0x200000) && !(rd32(buf + 0x21) & 0xfff)) {
        char d[33];
        copy_text(d, sizeof(d), buf, buf + 0x20);
        if (strlen(d) >= 4) {
            info->is_intel_bio = 1;
            add_note(info, "Intel .BIO flash piece");
        }
    }

    scan_modules(info, buf, size);
    analyze_region(info, buf, size, "image", min_str);
    for (int i = 0; i < info->n_modules; i++) {
        if (info->modules[i].data)
            analyze_region(info, info->modules[i].data, info->modules[i].orig, info->modules[i].name, min_str);
    }

    bid_chipset_finish(info);

    /* Video/option ROM signs. */
    if (info->is_optrom) {
        if ((size > 0x30) && !memcmp(buf + 0x1e, "IBM", 3))
            add_note(info, "\"IBM\" at 1Eh (VGA-compatible BIOS)");
        if (find_mem(buf, size, "VESA", 0))
            add_note(info, "mentions VESA");
        if (find_mem(buf, size, "VGA", 0) || find_mem(buf, size, "Video", 0) || find_mem(buf, size, "VIDEO", 0))
            add_note(info, "video BIOS text");
    }
    if (find_mem(buf, size, "*BBSS*", 0))
        add_note(info, "Award boot block (*BBSS*)");
    if (find_mem(buf, size, "$SGROM", 0))
        add_note(info, "Intel/Phoenix $SGROM");

    return info;
}

void
bid_free(bid_info_t *info)
{
    if (info == NULL)
        return;
    for (int i = 0; i < info->n_modules; i++)
        free(info->modules[i].data);
    for (int i = 0; i < info->n_strings; i++)
        free(info->strings[i].s);
    free(info->optroms);
    free(info->modules);
    free(info->microcode);
    free(info->tables);
    free(info->strings);
    free(info);
}
