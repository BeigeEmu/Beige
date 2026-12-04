/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: the text report.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "bios_id.h"

static const char *
pci_class_name(uint32_t c)
{
    switch (c >> 16) {
        case 0x00: return "pre-2.0";
        case 0x01: return "storage";
        case 0x02: return "network";
        case 0x03: return "display";
        case 0x04: return "multimedia";
        case 0x06: return "bridge";
        case 0x07: return "communication";
        case 0x0c: return "serial bus";
        default:   return "other";
    }
}

static const char *
kind_of(const bid_info_t *in)
{
    if (in->is_system && in->is_optrom)
        return "system+option ROM";
    if (in->is_system)
        return "system BIOS";
    if (in->is_optrom) {
        for (int i = 0; i < in->n_optroms; i++) {
            if ((in->optroms[i].off == 0) && in->optroms[i].has_pcir && ((in->optroms[i].pci_class >> 16) == 0x03))
                return "video BIOS";
        }
        if (strstr(in->notes, "VGA-compatible") || strstr(in->notes, "video BIOS text"))
            return "video BIOS?";
        return "option ROM";
    }
    if (in->is_intel_bio)
        return "Intel .BIO";
    return "unknown";
}

static const char *
short_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

void
bid_print_entry(FILE *f, const bid_entry_t *e, int detail)
{
    const bid_info_t *in = e->info;

    if (!detail) {
        char what[160];
        if (in->bios_id[0])
            snprintf(what, sizeof(what), "%s", in->bios_id);
        else if (in->version[0])
            snprintf(what, sizeof(what), "%s", in->version);
        else if (in->n_optroms && in->optroms[0].off == 0 && in->optroms[0].has_pcir)
            snprintf(what, sizeof(what), "PCI %04X:%04X %s", in->optroms[0].pci_vendor, in->optroms[0].pci_device,
                     in->optroms[0].text);
        else if (in->n_optroms && in->optroms[0].off == 0)
            snprintf(what, sizeof(what), "%s", in->optroms[0].text);
        else
            what[0] = 0;

        fprintf(f, "%s", e->pieces[0]);
        for (int i = 1; i < e->n_pieces; i++)
            fprintf(f, " + %s", short_name(e->pieces[i]));
        fprintf(f, "\n    %-17s %-10s %5uK %-8s %s\n", kind_of(in), bid_set_kind_name(e->kind), in->size / 1024,
                in->vendor[0] ? in->vendor : "-", what);
        if (e->match_level)
            fprintf(f, "    match: %s -> %s\n", bid_match_name(e->match_level), e->match);
        return;
    }

    fprintf(f, "==== %s\n", e->pieces[0]);
    fprintf(f, "Kind:        %s (%s)\n", kind_of(in), bid_set_kind_name(e->kind));
    if (e->n_pieces > 1) {
        fprintf(f, "Pieces:      %d, paired by %s%s\n", e->n_pieces, e->paired_by,
                e->ambiguous ? " (both orders scored alike: check the order)" : "");
        for (int i = 0; i < e->n_pieces; i++)
            fprintf(f, "  %d: %s\n", i, e->pieces[i]);
    }
    if (e->a16_swapped)
        fprintf(f, "Layout:      read with the 64K halves swapped, as a board that inverts A16 sees it\n"
                   "             (the merged image stays in the chip's order)\n");
    fprintf(f, "Size:        %u bytes (%uK)\n", in->size, in->size / 1024);
    fprintf(f, "CRC32:       %08X\nSHA-1:       ", in->crc32);
    for (int i = 0; i < 20; i++)
        fprintf(f, "%02x", in->sha1[i]);
    fprintf(f, "\n8-bit sum:   %02X\n", in->sum8);
    if (in->vendor[0])
        fprintf(f, "Vendor:      %s\n", in->vendor);
    if (in->version[0])
        fprintf(f, "Version:     %s\n", in->version);
    if (in->bios_id[0])
        fprintf(f, "BIOS ID:     %s\n", in->bios_id);
    if (in->chipset[0])
        fprintf(f, "Chipset:     %s\n", in->chipset);
    if (in->chipset_family[0])
        fprintf(f, "Family:      %s (from %s)\n", in->chipset_family, in->chipset_from);
    if (in->board_key[0])
        fprintf(f, "Board key:   %s\n", in->board_key);
    if (in->reset[0])
        fprintf(f, "Reset:       %s\n", in->reset);
    if (in->ibm_date[0])
        fprintf(f, "Date:        %s (F000:FFF5), model %02X/%02X\n", in->ibm_date, in->model, in->submodel);
    if (in->notes[0])
        fprintf(f, "Notes:       %s\n", in->notes);
    if (e->match_level)
        fprintf(f, "Match:       %s -> %s\n", bid_match_name(e->match_level), e->match);

    if (in->n_modules) {
        fprintf(f, "Compressed modules (%d):\n", in->n_modules);
        for (int i = 0; i < in->n_modules; i++) {
            const bid_module_t *m = &in->modules[i];
            fprintf(f, "  %06X %-16s %s %7u -> %7u  id %08X  %s\n", m->off, m->name, m->method, m->packed, m->orig, m->id,
                    (m->crc_ok == 1) ? "decoded" : (m->crc_ok == 0) ? "CRC/decode failed" : "not decoded");
        }
    }
    if (in->n_optroms) {
        fprintf(f, "Option ROMs (%d):\n", in->n_optroms);
        for (int i = 0; i < in->n_optroms; i++) {
            const bid_optrom_t *r = &in->optroms[i];
            fprintf(f, "  %-14s %06X %6u bytes, sum %s", r->where, r->off, r->size, r->sum_ok ? "ok" : "off");
            if (r->has_pcir)
                fprintf(f, ", PCI %04X:%04X class %06X (%s)%s", r->pci_vendor, r->pci_device, r->pci_class,
                        pci_class_name(r->pci_class), r->code_type ? (r->code_type == 3 ? " EFI" : " non-x86") : "");
            if (r->has_pnp && (r->pnp_mfr[0] || r->pnp_product[0]))
                fprintf(f, ", PnP \"%s\" \"%s\"", r->pnp_mfr, r->pnp_product);
            if (r->text[0])
                fprintf(f, "\n                 \"%s\"", r->text);
            fprintf(f, "\n");
        }
    }
    if (in->n_microcode) {
        fprintf(f, "CPU microcode (%d):\n", in->n_microcode);
        for (int i = 0; i < in->n_microcode; i++) {
            const bid_microcode_t *m = &in->microcode[i];
            fprintf(f, "  %-14s %06X CPUID %05X rev %02X platforms %02X date %04X-%02X-%02X %5u bytes%s\n", m->where, m->off,
                    m->signature, m->revision, m->platforms, m->date & 0xffff, m->date >> 24, (m->date >> 16) & 0xff,
                    m->size, m->sum_ok ? "" : " (checksum off)");
        }
    }
    if (in->n_tables) {
        fprintf(f, "Tables (%d):\n", in->n_tables);
        for (int i = 0; i < in->n_tables; i++)
            fprintf(f, "  %-14s %06X %-8s %s\n", in->tables[i].where, in->tables[i].off, in->tables[i].kind, in->tables[i].info);
    }
    if (in->n_strings) {
        fprintf(f, "Strings (%d):\n", in->n_strings);
        for (int i = 0; i < in->n_strings; i++)
            fprintf(f, "  %-14s %06X %s\n", in->strings[i].where, in->strings[i].off, in->strings[i].s);
    }
    fprintf(f, "\n");
}
