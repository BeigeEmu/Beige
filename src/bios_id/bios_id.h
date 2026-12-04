/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BIOS identification: what a motherboard or option ROM image
 *          is, everything that can be read out of it, split sets, and
 *          the shared ROM set's matching images.  Plain C, no emulator
 *          state: used by beigebios-scan and the BIOS tester.
 */
#ifndef BEIGE_BIOS_ID_H
#define BEIGE_BIOS_ID_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BID_MAX_IMAGE 0x00200000 /* 2 MB */

/* ---- one image ---------------------------------------------------------- */

typedef struct bid_optrom_t {
    char     where[64];  /* "image" or the module it was found in */
    uint32_t off;
    uint32_t size;       /* from the length byte */
    int      sum_ok;     /* 8-bit sum over size is 0 */
    int      has_pcir;
    uint16_t pci_vendor;
    uint16_t pci_device;
    uint32_t pci_class;  /* 24 bits */
    uint8_t  code_type;  /* 0 x86, 1 Open Firmware, 3 EFI */
    int      has_pnp;
    char     pnp_mfr[64];
    char     pnp_product[64];
    char     text[96];   /* first readable text in the ROM */
} bid_optrom_t;

typedef struct bid_module_t {
    char     name[64];
    char     method[6];  /* "-lh5-" ... */
    uint32_t off;        /* of its header in the image */
    uint32_t packed;
    uint32_t orig;
    uint32_t id;         /* Award: the header's time field (load address / type) */
    int      level;
    int      crc_ok;     /* -1: not decoded */
    uint8_t *data;       /* decoded, or NULL */
} bid_module_t;

typedef struct bid_microcode_t {
    char     where[64];
    uint32_t off;
    uint32_t signature;  /* CPUID */
    uint32_t revision;
    uint32_t date;       /* BCD mmddyyyy */
    uint32_t platforms;
    uint32_t size;
    int      sum_ok;
} bid_microcode_t;

typedef struct bid_table_t {
    char     where[64];
    char     kind[12];   /* "$PIR", "_MP_", "RSD PTR", "DSDT", "$PnP", "_32_", "_SM_", "_DMI_", "$DMI", "BCPSYS" ... */
    uint32_t off;
    char     info[160];
} bid_table_t;

typedef struct bid_string_t {
    char     where[64];
    uint32_t off;
    char    *s;
} bid_string_t;

#define BID_PARTS_MAX 64

typedef struct bid_info_t {
    uint32_t size;
    uint32_t crc32;
    uint8_t  sha1[20];
    uint8_t  sum8;

    int      is_system;   /* reset vector holds a jump */
    int      is_optrom;   /* starts 55 AA */
    int      is_intel_bio;/* Intel .BIO piece (header + data) */
    char     reset[64];   /* the reset vector, decoded */
    char     ibm_date[12];/* F000:FFF5 */
    uint8_t  model;       /* F000:FFFE */
    uint8_t  submodel;

    char     vendor[48];
    char     version[96]; /* vendor's version line (Award "v4.51PG", AMIBIOS core date, Phoenix release) */
    char     bios_id[128];/* Award / AMI BIOS ID line */
    char     chipset[48]; /* from the BIOS ID, when it says */
    char     board_key[64];/* what "same board" matching compares */
    char     chipset_family[96]; /* Beige machine chipset(s), '|'-separated */
    char     chipset_from[40];   /* "BIOS ID" or the text it was found from */
    int      part_hits[BID_PARTS_MAX];
    char     notes[256];

    bid_optrom_t    *optroms;    int n_optroms;
    bid_module_t    *modules;    int n_modules;
    bid_microcode_t *microcode;  int n_microcode;
    bid_table_t     *tables;     int n_tables;
    bid_string_t    *strings;    int n_strings;
} bid_info_t;

/* min_str: shortest string kept (0 = no string list). */
bid_info_t *bid_analyze(const uint8_t *buf, uint32_t size, int min_str);
void        bid_free(bid_info_t *info);
/* 0 = not a ROM image; higher = more surely one.  Used to pick split orders. */
int         bid_score(const uint8_t *buf, uint32_t size);
/* 1 if it is an image by its structure alone: a reset vector jumping into the
   BIOS segment, or an option ROM header with a zero checksum. */
int         bid_is_image(const uint8_t *buf, uint32_t size);

/* ---- files and split sets ------------------------------------------------ */

enum {
    BID_SET_SINGLE = 0,
    BID_SET_ODDEVEN,   /* 2 chips, byte interleaved: pieces[0] even (low) bytes */
    BID_SET_QUAD,      /* 4 chips, byte interleaved */
    BID_SET_HALVES,    /* 2 pieces concatenated */
    BID_SET_INTEL_BIO  /* Intel .BIO chain (pieces listed, not merged) */
};

typedef struct bid_entry_t {
    int         kind;          /* BID_SET_* */
    int         n_pieces;
    char       *pieces[8];     /* paths, in merge order */
    const char *paired_by;     /* "name", "content", "header" */
    int         ambiguous;     /* another order scored the same */
    int         a16_swapped;   /* Intel set: analyzed with the 64K halves swapped
                                  (the board inverts A16); data stays chip order */
    uint8_t    *data;          /* merged image */
    uint32_t    size;
    bid_info_t *info;
    char        match[512];    /* ROM-set matches, if an index was given */
    int         match_level;   /* BID_MATCH_* */
} bid_entry_t;

enum {
    BID_MATCH_NONE = 0,
    BID_MATCH_CHIPSET,  /* same chipset in the BIOS ID */
    BID_MATCH_BOARD,    /* same board code, other version */
    BID_MATCH_PCI,      /* same PCI vendor:device (video/option ROMs) */
    BID_MATCH_EXACT     /* same bytes */
};

typedef struct bid_list_t {
    bid_entry_t *e;
    int          n;
} bid_list_t;

/* Reads every file in dir (and below with recurse), groups split sets,
   merges and analyzes them.  Files that are no ROM image are dropped
   unless keep_all. */
int  bid_scan_dir(const char *dir, int recurse, int keep_all, int min_str, bid_list_t *out);
void bid_list_free(bid_list_t *l);

const char *bid_set_kind_name(int kind);
const char *bid_match_name(int level);

/* ---- the shared ROM set ------------------------------------------------- */

typedef struct bid_index_t bid_index_t;

/* Builds (or loads from cache_file, refreshing what changed) the index of
   roms/machines and roms/video under rom_root. */
bid_index_t *bid_index_open(const char *rom_root, const char *cache_file);
void         bid_index_close(bid_index_t *idx);
int          bid_index_count(const bid_index_t *idx);
void         bid_index_match(const bid_index_t *idx, bid_entry_t *e);
/* What the index holds for one ROM-set file ("machines/p2bls/1014.awd"; a split
   set's piece gives the merged image): 1 if found. */
int          bid_index_file(const bid_index_t *idx, const char *rel, uint32_t *size, uint32_t *pci, char *chipset,
                            int cmax);

/* ---- chipsets ----------------------------------------------------------- */

/* Beige's machine chipset names ("Intel 440BX"...) for a chipset as a BIOS ID
   or text names it, '|'-separated when it could be several; "" if unknown. */
const char *bid_chipset_family(const char *name, char *out, int max);
/* Used by bid_analyze(): count part numbers in a region, then decide. */
void        bid_chipset_from_parts(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where);
void        bid_chipset_finish(bid_info_t *info);

/* ---- helpers ------------------------------------------------------------ */

uint32_t bid_crc32(const uint8_t *p, uint32_t n);
uint16_t bid_crc16(const uint8_t *p, uint32_t n);
void     bid_sha1(const uint8_t *p, uint32_t n, uint8_t out[20]);
/* Decodes LHA -lh5- (and -lh4-/-lh6-/-lh7-, -lh0-) data.  0 on success. */
int      bid_lh_decode(const char *method, const uint8_t *in, uint32_t in_len,
                       uint8_t *out, uint32_t out_len);

void bid_print_entry(FILE *f, const bid_entry_t *e, int detail);

#ifdef __cplusplus
}
#endif

#endif
