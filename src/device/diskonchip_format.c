/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The contents of a new DiskOnChip, and what an existing image
 *          is of.
 *
 *          The chips were sold formatted, with a DOS driver in them, ready
 *          for use. This does the same as
 *          M-Systems' DFORMAT does with an erased chip, whose results it
 *          was compared with:
 *
 *            firmware       the loader and the driver, 48 KB
 *            media header   and the table of bad units; two copies
 *            data units     with a partition and an empty DOS file system
 *
 *          The structures are described in Linux's include/mtd/nftl-user.h,
 *          where the format is called NFTL. The later DiskOnChip 2000 has
 *          another one, INFTL, for which there is inftl-user.h:
 *
 *            boot code      1 KB, in two copies
 *            media header   two copies in one unit
 *            firmware       64 KB
 *            quick mount    left to the driver
 *            data units     as above
 *            bad blocks     a table at the end of each floor
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/mem.h>
#include <beige/plat.h>
#include <beige/random.h>
#include <beige/rom.h>
#include <beige/nand.h>
#include <beige/diskonchip.h>

#define SECTOR DOC_PAGE_DATA

/* The spare area: the code, the state of the sector twice, and eight bytes
   whose meaning depends on the place of the sector in its unit. */
#define OOB_STATE   6
#define OOB_EXTRA   8

#define SECTOR_USED 0x55

/* The firmware's file. Its first 1 KB is the boot code of the Millennium, in
   two copies: it reads that from its flash. The loader follows, and then
   modules with the layout of option ROMs. Before version 1.21 there was no
   Millennium, and the loader has the first 1 KB too. */
#define FW_LOADER      0x400
#define FW_DRIVER      0x2000
#define FW_LOADER_HALF 256 /* The boot ROM reads half pages of the loader. */
#define FW_DRIVER_PAGE 32
#define FW_AREA        0xc000  /* Set aside for all of it on the chip. */
#define FW_AREA_V5     0x10000 /* The same for TrueFFS 5, but for the Millennium. */
#define FW_MAX_SIZE    0x40000

/* The file of TrueFFS 5 has one firmware for each kind of DiskOnChip. After
   the name are the size of the file, the number of firmwares, and for each the
   kind, the start, the end, and the places of the loader and the driver. */
#define FW_FILE_NAME      "OSAK5140"
#define FW_FILE_NUM       12
#define FW_FILE_ENTRIES   16
#define FW_FILE_MAX       16 /* entries; there are 4 */
#define FW_ENTRY_KIND     0
#define FW_ENTRY_START    4
#define FW_ENTRY_END      8
#define FW_ENTRY_LOADER   12
#define FW_ENTRY_DRIVER   16
#define FW_ENTRY_SIZE     20
#define FW_KIND_NFTL      1 /* the DiskOnChip 2000 and the Millennium */
#define FW_KIND_LATE      3 /* the later DiskOnChip 2000 */

/* The fields that DFORMAT fills in at the start of the loader. The loader
   reads the size, and stops there. Next is a number that is another one each
   time: the loader does nothing if it finds a driver with the same in memory,
   so two chips in a PC need different ones. Then there is 8 and 12/1024 for
   each unit, which could be KB of memory for the driver. The last keeps the
   sum that the boot ROM checks.
   The loader of version 4.2 also has the place where it starts to look for
   the driver, as the file has it. Older ones have a text there.
   In TrueFFS 5 the size stays as it is, the number is odd and has only one
   byte, and the memory is in the driver instead, which has a sum of 0. */
#define FW_FIELD_SIZE        4 /* of the firmware's area, in sectors */
#define FW_FIELD_ID          5
#define FW_FIELD_UNITS       8
#define FW_FIELD_CHECK       9
#define FW_FIELD_VERSION     10 /* and the second part of it in the next */
#define FW_FIELD_DRIVER      43
#define FW_FIELD_V5_7        7
#define FW_FIELD_V5_8        8
#define FW_DRIVER_V5_MEMORY  0x0b
#define FW_DRIVER_V5_CHECK   0x0f
#define FW_CHECKSUM          0x55

/* INFTL. The first unit is that of the boot code, the second has the header. */
#define INFTL_HEADER        1
#define INFTL_FIRMWARE      2
#define INFTL_HEADER_COPY   8 /* The pages in a unit with more than data. */
#define INFTL_ERASE_MARK    2
#define INFTL_UNIT_COPY     4
#define INFTL_PERCENT       98
#define INFTL_BINARY        0x20000000
#define INFTL_BDTL          0x40000000
#define INFTL_LAST          0x80000000
#define INFTL_BLOCK_GOOD    0xff
#define INFTL_BLOCK_IN_USE  0x01 /* not for data */
#define INFTL_MAX_UNITS     0x8000

/* The versions, as in the loader. */
#define FW_V5                DOC_VERSION(5, 0)

#define MAX_UNITS(unit_size) ((unit_size) - SECTOR)
#define MANY_UNITS           0x3000
#define LARGE_UNIT           64 /* sectors */

/* A unit for data has its number in the first sector's spare area, all have
   the number of erasures and a mark in the second's. */
static const uint8_t erase_mark[8]    = { 0x01, 0x00, 0x00, 0x00, 0x69, 0x3c, 0x69, 0x3c };
static const uint8_t firmware_mark[4] = { 0x84, 0xa8, 0xac, 0xa0 };
static const uint8_t table_mark[8]    = { 'M', 'S', 'Y', 'S', '_', 'B', 'B', 'T' };

/* Starts the active partition, by way of the BIOS. */
static const uint8_t mbr_code[] = {
    // clang-format off
    0xfa, 0x31, 0xc0, 0x8e, 0xd0, 0xbc, 0x00, 0x7c, 0xfb, 0x8e, 0xd8, 0x8e,
    0xc0, 0xfc, 0xbe, 0x00, 0x7c, 0xbf, 0x00, 0x06, 0xb9, 0x00, 0x01, 0xf3,
    0xa5, 0xea, 0x1e, 0x06, 0x00, 0x00, 0xbe, 0xbe, 0x07, 0xb1, 0x04, 0xf6,
    0x04, 0x80, 0x75, 0x07, 0x83, 0xc6, 0x10, 0xe2, 0xf6, 0xcd, 0x18, 0xb8,
    0x01, 0x02, 0xbb, 0x00, 0x7c, 0x8a, 0x74, 0x01, 0x8b, 0x4c, 0x02, 0x56,
    0xcd, 0x13, 0x5e, 0x72, 0x0d, 0x81, 0x3e, 0xfe, 0x7d, 0x55, 0xaa, 0x75,
    0x05, 0xea, 0x00, 0x7c, 0x00, 0x00, 0xcd, 0x18,
    // clang-format on
};

/* Says that there is no system, waits for a key and starts over. */
static const uint8_t boot_code[] = {
    // clang-format off
    0x31, 0xc0, 0x8e, 0xd8, 0xbe, 0x5a, 0x7c, 0xfc, 0xac, 0x08, 0xc0, 0x74,
    0x09, 0xb4, 0x0e, 0xbb, 0x07, 0x00, 0xcd, 0x10, 0xeb, 0xf2, 0x31, 0xc0,
    0xcd, 0x16, 0xcd, 0x19, 0x0d, 0x0a, 0x4e, 0x6f, 0x20, 0x73, 0x79, 0x73,
    0x74, 0x65, 0x6d, 0x20, 0x6f, 0x6e, 0x20, 0x74, 0x68, 0x69, 0x73, 0x20,
    0x64, 0x69, 0x73, 0x6b, 0x2e, 0x20, 0x50, 0x72, 0x65, 0x73, 0x73, 0x20,
    0x61, 0x20, 0x6b, 0x65, 0x79, 0x2e, 0x0d, 0x0a, 0x00,
    // clang-format on
};

typedef struct doc_firmware_t {
    uint8_t *data;
    uint32_t kind;   /* as in the file */
    uint32_t loader; /* where that starts */
    uint32_t driver;
    uint32_t end;
    uint16_t version;
} doc_firmware_t;

typedef struct doc_layout_t {
    uint32_t unit_pages;
    uint32_t units;      /* In the whole chip. */
    uint32_t first;      /* The first after the firmware. */
    uint32_t data_units; /* What the disk has. */
    uint32_t quick;      /* The first for a quick mount, with INFTL. */
} doc_layout_t;

typedef struct doc_volume_t {
    nand_t  *nand;
    uint32_t unit_pages;
    uint32_t first; /* The first unit of the data. */
    int      inftl;
} doc_volume_t;

static void
put16(uint8_t *buf, uint16_t val)
{
    buf[0] = val & 0xff;
    buf[1] = val >> 8;
}

static void
put32(uint8_t *buf, uint32_t val)
{
    put16(buf, val & 0xffff);
    put16(buf + 2, val >> 16);
}

static uint32_t
get32(const uint8_t *buf)
{
    return buf[0] | (buf[1] << 8) | (buf[2] << 16) | ((uint32_t) buf[3] << 24);
}

/* Programs a page with its code, as used. */
static int
put_page(nand_t *nand, uint32_t num, const uint8_t *data, int len, const uint8_t *extra)
{
    uint8_t page[DOC_PAGE_SIZE];

    memset(page, 0xff, sizeof(page));
    memcpy(page, data, len);
    doc_calc_ecc(page, &page[SECTOR]);
    page[SECTOR + OOB_STATE]     = SECTOR_USED;
    page[SECTOR + OOB_STATE + 1] = SECTOR_USED;
    if (extra != NULL)
        memcpy(&page[SECTOR + OOB_EXTRA], extra, 8);

    return nand_store_page(nand, num, page);
}

/* Adds to the spare area of a page that has data, or none. */
static int
put_extra(nand_t *nand, uint32_t num, const uint8_t *extra)
{
    uint8_t page[DOC_PAGE_SIZE];

    if (!nand_load_page(nand, num, page))
        return 0;
    memcpy(&page[SECTOR + OOB_EXTRA], extra, 8);

    return nand_store_page(nand, num, page);
}

/* The number of a unit with INFTL, which is there twice in different orders. It
   comes with that of the unit it replaces, here none, two counters, and the
   parity of all four. That and the last byte are as DFORMAT writes them. */
static int
put_unit(const doc_volume_t *vol, uint32_t unit)
{
    uint32_t start  = (vol->first + unit) * vol->unit_pages;
    uint8_t  parity = 0x03; /* of the counters; that of FFFFh is 0 */
    uint8_t  extra[8];

    for (uint32_t i = unit; i != 0; i &= i - 1)
        parity ^= 0x08;

    put16(&extra[0], unit);
    put16(&extra[2], 0xffff);
    extra[4] = 1;
    extra[5] = 1;
    extra[6] = parity;
    extra[7] = 0xaa;
    if (!put_extra(vol->nand, start, extra))
        return 0;

    extra[0] = parity;
    extra[1] = 1;
    put16(&extra[2], 0xffff);
    put16(&extra[4], unit);
    extra[6] = 1;
    extra[7] = 0;

    return put_extra(vol->nand, start + INFTL_UNIT_COPY, extra);
}

/* Writes a sector of the disk, from the start on. */
static int
put_sector(doc_volume_t *vol, uint32_t num, const uint8_t *data)
{
    uint8_t  extra[8];
    uint32_t unit = num / vol->unit_pages;
    uint32_t page = num % vol->unit_pages;

    /* Its first sector can be one that is not written. */
    if (vol->inftl)
        return put_page(vol->nand, ((vol->first + unit) * vol->unit_pages) + page, data, SECTOR, NULL) && put_unit(vol, unit);

    if (page == 0) {
        memset(extra, 0xff, sizeof(extra));
        put16(&extra[0], unit);
        put16(&extra[4], unit);
    }

    return put_page(vol->nand, ((vol->first + unit) * vol->unit_pages) + page, data, SECTOR, page ? NULL : extra);
}

/* Finds the parts of the firmware that is in a file. */
static int
find_firmware(doc_firmware_t *fw, uint8_t *file, uint32_t size, int asic)
{
    uint32_t kind = (asic == DOC_ASIC_2000_LATE) ? FW_KIND_LATE : FW_KIND_NFTL;

    fw->kind   = FW_KIND_NFTL;
    fw->driver = FW_DRIVER;
    if ((size >= (FW_FILE_ENTRIES + (FW_FILE_MAX * FW_ENTRY_SIZE))) && !memcmp(file, FW_FILE_NAME, 8)) {
        const uint8_t *entry = &file[FW_FILE_ENTRIES];
        uint32_t       num   = get32(&file[FW_FILE_NUM]);
        uint32_t       start;
        uint32_t       end;
        uint32_t       loader;
        uint32_t       driver;

        while ((num > 0) && (num <= FW_FILE_MAX) && (get32(&entry[FW_ENTRY_KIND]) != kind)) {
            entry += FW_ENTRY_SIZE;
            num--;
        }
        if ((num == 0) || (num > FW_FILE_MAX))
            return 0;
        start  = get32(&entry[FW_ENTRY_START]);
        end    = get32(&entry[FW_ENTRY_END]);
        loader = get32(&entry[FW_ENTRY_LOADER]);
        driver = get32(&entry[FW_ENTRY_DRIVER]);
        if ((end > size) || (start >= end) || (loader < start) || ((loader - start) != FW_LOADER) || (driver <= loader) || (driver >= end))
            return 0;
        /* They are copied by the sector, and the first kind is as in a file without parts. */
        if (((driver - loader) % SECTOR) || ((kind == FW_KIND_NFTL) && ((driver - start) != FW_DRIVER)))
            return 0;
        fw->kind   = kind;
        fw->driver = driver - start;
        file += start;
        size = end - start;
    }
    if (size < fw->driver)
        return 0;

    /* Both begin with a jump and the mark of an option ROM, in either order. */
    fw->data   = file;
    fw->loader = 0;
    if ((file[0] == 0x55) && (file[1] == 0xaa))
        fw->loader = FW_LOADER;
    if ((file[fw->loader + 2] != 0x55) || (file[fw->loader + 3] != 0xaa))
        return 0;
    fw->version = (file[fw->loader + FW_FIELD_VERSION] << 8) | file[fw->loader + FW_FIELD_VERSION + 1];

    /* All modules, up to an empty one that fills the rest of the file: that
       has a RETF or, in version 1.05, a NOP where the others have a jump. */
    fw->end = fw->driver;
    while (((fw->end + 4) <= size) && (file[fw->end] == 0x55) && (file[fw->end + 1] == 0xaa) && (file[fw->end + 2] != 0) &&
           (file[fw->end + 3] != 0xcb) && (file[fw->end + 3] != 0x90))
        fw->end += file[fw->end + 2] * 512;

    return (fw->end > fw->driver) && (fw->end <= size);
}

static int
is_v5(const doc_firmware_t *fw)
{
    return fw->version >= FW_V5;
}

/* The size of the area for the firmware, in sectors. */
static uint32_t
get_area(const doc_firmware_t *fw, int asic)
{
    return ((is_v5(fw) && (asic != DOC_ASIC_MILLENNIUM)) ? FW_AREA_V5 : FW_AREA) / SECTOR;
}

/* What DFORMAT fills in. */
static void
set_fields(const doc_firmware_t *fw, int asic, uint32_t area, uint32_t units, uint16_t id)
{
    uint8_t *loader = &fw->data[fw->loader];
    uint8_t *driver = &fw->data[fw->driver];
    uint8_t  sum    = 0;

    put16(&loader[FW_FIELD_ID], id);
    if (is_v5(fw)) {
        uint8_t memory = 1 + ((units * 6) / 1024);

        loader[FW_FIELD_V5_7] = 0x0c;
        loader[FW_FIELD_V5_8] = 0x06;
        driver[FW_DRIVER_V5_CHECK] += driver[FW_DRIVER_V5_MEMORY] - memory;
        driver[FW_DRIVER_V5_MEMORY] = memory;
    } else {
        loader[FW_FIELD_SIZE]  = area;
        loader[FW_FIELD_UNITS] = 8 + ((units * 12) / 1024);
        if ((asic != DOC_ASIC_MILLENNIUM) && (get32(&loader[FW_FIELD_DRIVER]) == FW_DRIVER))
            put32(&loader[FW_FIELD_DRIVER], FW_DRIVER_PAGE * SECTOR);
    }

    loader[FW_FIELD_CHECK] = 0;
    for (uint32_t i = fw->loader; i < fw->driver; i++)
        sum += fw->data[i];
    /* The erased pages up to the driver add 4 * 256 * FFh, or 0. */
    loader[FW_FIELD_CHECK] = FW_CHECKSUM - sum;
}

/* Writes a page of the firmware or a header. Before version 1.21 these have
   nothing in the spare area. */
static int
put_plain_page(nand_t *nand, const doc_firmware_t *fw, uint32_t num, const uint8_t *data, int len)
{
    uint8_t page[DOC_PAGE_SIZE];

    if (fw->version >= DOC_VERSION_1_21)
        return put_page(nand, num, data, len, NULL);

    memset(page, 0xff, sizeof(page));
    memcpy(page, data, len);

    return nand_store_page(nand, num, page);
}

/* Marks the blocks of the area for the firmware, also where nothing else is,
   since version 1.23. In TrueFFS 5 each has its number too, and the last one
   FFFFh, in hexadecimal. */
static int
put_marks(nand_t *nand, const doc_firmware_t *fw, uint32_t start, uint32_t area)
{
    uint32_t step = nand_get_part(nand)->block_pages;
    uint8_t  extra[8];
    int      ok = 1;

    if (fw->version < DOC_VERSION_1_23)
        return 1;

    for (uint32_t i = 0; i < area; i += step) {
        char num[5] = "\xff\xff\xff\xff";

        if (is_v5(fw))
            snprintf(num, sizeof(num), "%04X", ((i + step) < area) ? (unsigned int) ((i / step) & 0xffff) : 0xffff);
        memcpy(extra, firmware_mark, sizeof(firmware_mark));
        memcpy(&extra[sizeof(firmware_mark)], num, 4);
        ok = ok && put_extra(nand, start + i, extra);
    }

    return ok;
}

static int
put_firmware(nand_t *nand, int asic, const doc_firmware_t *fw, uint32_t area)
{
    uint32_t page = 0;
    int      ok   = 1;

    if (asic == DOC_ASIC_MILLENNIUM) {
        if (fw->end > (area * SECTOR))
            return 0;
        for (uint32_t i = 0; i < fw->end; i += SECTOR)
            ok = ok && put_plain_page(nand, fw, page++, &fw->data[i], SECTOR);
    } else {
        if ((fw->end - FW_DRIVER + (FW_DRIVER_PAGE * SECTOR)) > (area * SECTOR))
            return 0;
        for (uint32_t i = fw->loader; i < FW_DRIVER; i += FW_LOADER_HALF)
            ok = ok && put_plain_page(nand, fw, page++, &fw->data[i], FW_LOADER_HALF);
        page = FW_DRIVER_PAGE;
        for (uint32_t i = FW_DRIVER; i < fw->end; i += SECTOR)
            ok = ok && put_plain_page(nand, fw, page++, &fw->data[i], SECTOR);
    }

    return ok && put_marks(nand, fw, 0, area);
}

/* The cylinders, heads and sectors that the driver gives a disk: 1024 by 16,
   or 32 if that takes more than 63 sectors, by as many sectors as it takes, and
   then as few of each as will do. */
static void
get_geometry(uint32_t size, uint32_t *cylinders, uint32_t *heads, uint32_t *sectors)
{
    *cylinders = 1024;
    *heads     = 16;
    while (size > (*cylinders * *heads * 63))
        *heads *= 2;
    *sectors = size / (*cylinders * *heads);
    if (size % (*cylinders * *heads)) {
        (*sectors)++;
        *heads = size / (*cylinders * *sectors);
        if (size % (*cylinders * *sectors)) {
            (*heads)++;
            *cylinders = size / (*heads * *sectors);
        }
    }
}

static void
put_chs(uint8_t *buf, uint32_t num, uint32_t heads, uint32_t sectors)
{
    uint32_t cylinder = num / (heads * sectors);

    buf[0] = (num / sectors) % heads;
    buf[1] = ((num % sectors) + 1) | ((cylinder >> 2) & 0xc0);
    buf[2] = cylinder & 0xff;
}

/* One partition with an empty file system. */
static int
put_disk(doc_volume_t *vol, uint32_t size, uint32_t serial)
{
    static const uint16_t root_entries = 240;

    uint8_t  buf[SECTOR];
    uint32_t cylinders;
    uint32_t heads;
    uint32_t sectors;
    uint32_t total;
    uint32_t cluster  = 4;
    uint32_t fat      = 0;
    uint32_t root     = root_entries / 16;
    uint32_t clusters = 0;
    int      fat16    = 0;
    int      ok;

    get_geometry(size, &cylinders, &heads, &sectors);
    size  = cylinders * heads * sectors;
    total = size - sectors;

    /* Clusters of 2 KB, or as much larger as leaves fewer than 32768. */
    for (;; cluster *= 2) {
        uint32_t need;

        clusters = (total - 1 - root) / cluster;
        fat16    = (clusters >= 4085);
        need     = fat16 ? ((clusters + 2) * 2) : ((((clusters + 2) * 3) + 1) / 2);
        fat      = (need + SECTOR - 1) / SECTOR;
        clusters = (total - 1 - root - (2 * fat)) / cluster;
        /* Not where the size of the FAT changes the kind of it. */
        if ((clusters < 32768) && (fat16 == (clusters >= 4085)))
            break;
    }

    memset(buf, 0, sizeof(buf));
    memcpy(buf, mbr_code, sizeof(mbr_code));
    buf[0x1be] = 0x80;
    put_chs(&buf[0x1bf], sectors, heads, sectors);
    buf[0x1c2] = !fat16 ? 0x01 : ((total < 65536) ? 0x04 : 0x06);
    put_chs(&buf[0x1c3], size - 1, heads, sectors);
    put32(&buf[0x1c6], sectors);
    put32(&buf[0x1ca], total);
    put16(&buf[0x1fe], 0xaa55);
    ok = put_sector(vol, 0, buf);

    /* The rest of the first track stays free. */
    memset(buf, 0, sizeof(buf));
    buf[0x00] = 0xeb;
    buf[0x01] = 0x3c;
    buf[0x02] = 0x90;
    memcpy(&buf[0x03], "Beige   ", 8);
    put16(&buf[0x0b], SECTOR);
    buf[0x0d] = cluster;
    buf[0x0e] = 1; /* reserved sectors */
    buf[0x10] = 2; /* FATs */
    put16(&buf[0x11], root_entries);
    put16(&buf[0x13], (total < 65536) ? total : 0);
    buf[0x15] = 0xf8;
    put16(&buf[0x16], fat);
    put16(&buf[0x18], sectors);
    put16(&buf[0x1a], heads);
    put32(&buf[0x1c], sectors); /* sectors before the partition */
    put32(&buf[0x20], (total < 65536) ? 0 : total);
    buf[0x24] = 0x80;
    buf[0x26] = 0x29;
    put32(&buf[0x27], serial);
    memcpy(&buf[0x2b], "NO NAME    ", 11);
    memcpy(&buf[0x36], fat16 ? "FAT16   " : "FAT12   ", 8);
    memcpy(&buf[0x3e], boot_code, sizeof(boot_code));
    put16(&buf[0x1fe], 0xaa55);
    ok = ok && put_sector(vol, sectors, buf);

    for (uint32_t i = 0; i < ((2 * fat) + root); i++) {
        memset(buf, 0, sizeof(buf));
        if ((i == 0) || (i == fat))
            put32(buf, fat16 ? 0xfffffff8 : 0x00fffff8);
        ok = ok && put_sector(vol, sectors + 1 + i, buf);
    }

    return ok;
}

/* The sizes of the volume, for a chip without bad blocks. The unit is a block
   of the flash, or the smallest multiple with which the table of all units
   fits in one with the header. If that leaves 12288 or more of less than 32 KB,
   as with 192 MB, it is twice as much. The disk gets 98% of the units, less those
   of the firmware and the two headers, and in TrueFFS 5 one more. */
static void
get_layout(const nand_t *nand, const doc_firmware_t *fw, uint32_t area, doc_layout_t *layout)
{
    uint32_t unit = nand_get_part(nand)->block_pages;

    while ((nand_pages(nand) / unit) > MAX_UNITS(unit * SECTOR))
        unit *= 2;
    if (((nand_pages(nand) / unit) >= MANY_UNITS) && (unit < LARGE_UNIT))
        unit *= 2;
    layout->unit_pages = unit;
    layout->units      = nand_pages(nand) / unit;
    layout->first      = (area + unit - 1) / unit;
    layout->data_units = ((layout->units * 98) / 100) - layout->first - 2;
    if (is_v5(fw))
        layout->data_units--;
}

/* All of the other kinds. */
static int
put_nftl(nand_t *nand, int asic, const doc_firmware_t *fw, uint16_t id)
{
    uint32_t     area;
    doc_layout_t layout;
    doc_volume_t vol;
    uint8_t      buf[SECTOR];
    int          ok;

    area = get_area(fw, asic);
    get_layout(nand, fw, area, &layout);
    area = layout.first * layout.unit_pages; /* It takes whole units. */
    set_fields(fw, asic, area, layout.units, id);
    ok = put_firmware(nand, asic, fw, area);

    for (uint32_t i = 0; i < 2; i++) {
        uint32_t start = (layout.first + i) * layout.unit_pages;

        /* The rest has a field for the blocks in a unit, FFh for one and FEh for
           two, which DFORMAT leaves as it is even where there are two. */
        memset(buf, is_v5(fw) ? 0x00 : 0xff, sizeof(buf));
        memcpy(buf, "ANAND", 6);
        put16(&buf[6], layout.units - layout.first);
        put16(&buf[8], layout.first);
        put32(&buf[10], layout.data_units * layout.unit_pages * SECTOR);
        ok = ok && put_plain_page(nand, fw, start, buf, SECTOR);

        /* One byte for each unit. All are good. */
        memset(buf, 0xff, sizeof(buf));
        for (uint32_t j = 0; j < layout.units; j += SECTOR)
            ok = ok && put_page(nand, start + 1 + (j / SECTOR), buf, SECTOR, j ? NULL : erase_mark);
    }

    vol.nand       = nand;
    vol.unit_pages = layout.unit_pages;
    vol.first      = layout.first + 2;
    vol.inftl      = 0;
    ok             = ok && put_disk(&vol, layout.data_units * layout.unit_pages, 0x86b00000 + id);

    /* All have been erased once, also those that wait to be used. */
    for (uint32_t i = vol.first; i < layout.units; i++)
        ok = ok && put_extra(nand, (i * layout.unit_pages) + 1, erase_mark);

    return ok;
}

/* The layout for INFTL, where the unit is as many blocks as give no more than
   32768 units. The header has their number, which is 98% without the units
   before the data and one for each floor. A quick mount takes a sector and three
   bytes for each unit. */
static void
get_inftl_layout(const nand_t *nand, uint32_t area, uint32_t floors, doc_layout_t *layout)
{
    uint32_t unit = nand_get_part(nand)->block_pages;
    uint32_t quick;

    while ((nand_pages(nand) / unit) > INFTL_MAX_UNITS)
        unit *= 2;
    layout->unit_pages = unit;
    layout->units      = nand_pages(nand) / unit;
    layout->quick      = INFTL_FIRMWARE + (area / unit);
    quick              = 1 + (((layout->units * 3) + SECTOR - 1) / SECTOR);
    layout->first      = layout->quick + ((quick + unit - 1) / unit);
    layout->data_units = ((layout->units * INFTL_PERCENT) / 100) - layout->first - floors;
}

static uint8_t *
put_partition(uint8_t *buf, uint32_t num, uint32_t first, uint32_t last, uint32_t flags, uint32_t spare, uint32_t start)
{
    put32(&buf[0], num);
    put32(&buf[4], first);
    put32(&buf[8], last);
    put32(&buf[12], flags);
    put32(&buf[16], spare);
    put32(&buf[20], start); /* that for a quick mount comes before the others */

    return &buf[28];
}

/* The end of each floor has a table with a byte for each of its blocks. All are
   good, but the first of all and those of the table are not for data. The units
   before that have been erased once, also those that wait to be used. */
static int
put_floors(nand_t *nand, uint32_t floors, const doc_layout_t *layout)
{
    uint32_t block  = nand_get_part(nand)->block_pages;
    uint32_t pages  = nand_pages(nand) / floors;
    uint32_t blocks = pages / block;
    uint32_t table  = blocks - ((blocks + (block * SECTOR) - 1) / (block * SECTOR));
    uint8_t  buf[SECTOR];
    int      ok = 1;

    for (uint32_t start = 0; start < nand_pages(nand); start += pages) {
        for (uint32_t i = 0; i < blocks; i += SECTOR) {
            for (uint32_t j = 0; j < SECTOR; j++)
                buf[j] = (((i + j) >= table) || ((start + i + j) == 0)) ? INFTL_BLOCK_IN_USE : INFTL_BLOCK_GOOD;
            ok = ok && put_page(nand, start + (table * block) + (i / SECTOR), buf, SECTOR, i ? NULL : table_mark);
        }
        for (uint32_t i = start / layout->unit_pages; i < ((start + (table * block)) / layout->unit_pages); i++) {
            if (i >= layout->first)
                ok = ok && put_extra(nand, (i * layout->unit_pages) + INFTL_ERASE_MARK, erase_mark);
        }
    }

    return ok;
}

/* The header, twice in one unit: after that of the boot code, and at the start of
   the other floors. Two partitions follow, one for the firmware and one for the
   disk, but only the first floor has their places. The last one still has the end. */
static int
put_inftl_header(nand_t *nand, const doc_layout_t *layout, uint32_t floor, uint32_t floors)
{
    uint32_t start = floor ? (floor * (nand_pages(nand) / floors)) : (INFTL_HEADER * layout->unit_pages);
    uint32_t last  = ((floor == 0) || (floor == (floors - 1))) ? (layout->units - 1) : 0;
    uint32_t shift = 0;
    uint8_t  buf[SECTOR];
    uint8_t *disk;
    int      ok;

    while (((uint32_t) nand_get_part(nand)->block_pages << shift) < layout->unit_pages)
        shift++;
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "BNAND\0\xff\xff", 8);
    put32(&buf[8], 0xffffffff); /* boot image blocks */
    put32(&buf[12], 1);         /* binary partitions */
    put32(&buf[16], 1);         /* and others */
    put32(&buf[20], shift);     /* blocks in a unit */
    put32(&buf[24], 1);         /* flags */
    memcpy(&buf[28], &FW_FILE_NAME[4], 4);
    put32(&buf[32], INFTL_PERCENT);
    if (floor == 0) {
        disk = put_partition(&buf[36], layout->quick - INFTL_FIRMWARE, INFTL_FIRMWARE, layout->quick - 1, INFTL_BINARY, 0, INFTL_FIRMWARE);
        put_partition(disk, layout->data_units, layout->first, last, INFTL_BDTL | INFTL_LAST, 2, layout->quick);
    } else {
        disk = put_partition(&buf[36], layout->quick - INFTL_FIRMWARE, 0, 0, INFTL_BINARY, 0, 0);
        put_partition(disk, layout->data_units, 0, last, INFTL_BDTL | INFTL_LAST, 2, 0);
    }
    ok = put_page(nand, start, buf, SECTOR, NULL);
    ok = ok && put_page(nand, start + INFTL_HEADER_COPY, buf, SECTOR, NULL);

    return ok && put_extra(nand, start + INFTL_ERASE_MARK, erase_mark);
}

/* All of a later DiskOnChip 2000. */
static int
put_inftl(nand_t *nand, uint32_t floors, const doc_firmware_t *fw, uint16_t id)
{
    uint32_t     area = FW_AREA_V5 / SECTOR;
    doc_layout_t layout;
    doc_volume_t vol;
    uint32_t     start;
    int          ok = 1;

    if ((fw->end - fw->loader) > FW_AREA_V5)
        return 0;
    get_inftl_layout(nand, area, floors, &layout);
    set_fields(fw, DOC_ASIC_2000_LATE, area, layout.units, id);

    /* The boot code, each half twice, and the rest of the firmware. */
    for (uint32_t i = 0; i < (2 * (FW_LOADER / SECTOR)); i++)
        ok = ok && put_page(nand, i, &fw->data[(i / 2) * SECTOR], SECTOR, NULL);
    start = INFTL_FIRMWARE * layout.unit_pages;
    for (uint32_t i = fw->loader; i < fw->end; i += SECTOR)
        ok = ok && put_page(nand, start + ((i - fw->loader) / SECTOR), &fw->data[i], SECTOR, NULL);
    ok = ok && put_marks(nand, fw, start, area);

    for (uint32_t i = 0; i < floors; i++)
        ok = ok && put_inftl_header(nand, &layout, i, floors);

    vol.nand       = nand;
    vol.unit_pages = layout.unit_pages;
    vol.first      = layout.first;
    vol.inftl      = 1;
    ok             = ok && put_disk(&vol, layout.data_units * layout.unit_pages, 0x86b00000 + id);

    return ok && put_floors(nand, floors, &layout);
}

#define DOC_FIRMWARE_ROW(name, id, size, file, version, cpu, phoenix) \
    { name, id, size, file, version, cpu, phoenix },
const doc_firmware_info_t doc_firmwares[] = {
    DOC_FIRMWARE_LIST(DOC_FIRMWARE_ROW)
    { .name = NULL }
};

const doc_firmware_info_t *
doc_get_firmware(const char *internal_name)
{
    for (int i = 0; doc_firmwares[i].name != NULL; i++) {
        if (!strcmp(doc_firmwares[i].internal_name, internal_name))
            return &doc_firmwares[i];
    }

    return NULL;
}

/* What DFORMAT of the version accepts: that of 1.05 has only the flash chips of
   4 and 8 MB, and before 5.1 there was nothing for the later controller. */
int
doc_takes_version(const doc_model_t *model, uint16_t version)
{
    return version >= model->oldest_version;
}

typedef struct doc_source_t {
    const doc_model_t *model;
    const char        *firmware;
    int                result;
} doc_source_t;

static int
program(nand_t *nand, void *priv)
{
    doc_source_t  *source = (doc_source_t *) priv;
    doc_firmware_t fw;
    uint8_t       *file;
    FILE          *fp;
    size_t         size;
    uint16_t       id = 0;
    int            ok;

    file = (uint8_t *) malloc(FW_MAX_SIZE);
    if (file == NULL)
        return 0;
    fp = rom_fopen(source->firmware, "rb");
    if (fp == NULL) {
        source->result = DOC_MAKE_NO_FIRMWARE;
        free(file);
        return 0;
    }
    size = fread(file, 1, FW_MAX_SIZE, fp);
    fclose(fp);

    if (!find_firmware(&fw, file, size, source->model->asic))
        source->result = DOC_MAKE_BAD_FIRMWARE;
    else if (!doc_takes_version(source->model, fw.version))
        source->result = DOC_MAKE_OLD_FIRMWARE;
    else if ((source->model->asic == DOC_ASIC_2000_LATE) != (fw.kind == FW_KIND_LATE))
        source->result = DOC_MAKE_BAD_FIRMWARE;
    if (source->result != DOC_MAKE_FAILED) {
        free(file);
        return 0;
    }

    while (id == 0)
        id = random_generate() | (random_generate() << 8);
    if (is_v5(&fw))
        id = (id & 0xff) | 0x01;

    if (source->model->asic == DOC_ASIC_2000_LATE)
        ok = put_inftl(nand, source->model->chips / doc_floor_chips(source->model), &fw, id);
    else
        ok = put_nftl(nand, source->model->asic, &fw, id);
    free(file);

    return ok;
}

int
doc_make(const doc_model_t *model, const char *path, const char *firmware)
{
    doc_source_t source = { model, firmware, DOC_MAKE_FAILED };

    if (nand_make(model->part, model->chips, path, (firmware != NULL) ? program : NULL, &source))
        return DOC_MAKE_OK;

    return source.result;
}

/* If the code in the spare area is the right one. */
static int
page_is_good(const uint8_t *page)
{
    uint8_t code[OOB_STATE];

    doc_calc_ecc(page, code);

    return !memcmp(&page[SECTOR], code, sizeof(code));
}

/* From the first and the third page. */
static int
doc_pages_asic(const uint8_t *first, const uint8_t *third)
{
    /* Boot code from the flash is an option ROM, and only loaded with a good
       error correction code. On a Millennium the loader is next, on the later
       DiskOnChip 2000 there is more of the boot code. */
    if ((first[0] == 0x55) && (first[1] == 0xaa) && page_is_good(first))
        return ((third[0] == 0xeb) && (third[2] == 0x55) && (third[3] == 0xaa)) ? DOC_ASIC_MILLENNIUM : DOC_ASIC_2000_LATE;

    /* The other's boot ROM loads half pages. M-Systems' loader begins with a
       jump over its fields, the first of which is the same mark. */
    if ((first[0] != 0xeb) || (first[2] != 0x55) || (first[3] != 0xaa))
        return -1;
    for (int i = DOC_PAGE_DATA / 2; i < DOC_PAGE_DATA; i++) {
        if (first[i] != 0xff)
            return -1;
    }

    return DOC_ASIC_2000;
}

int
doc_firmware_asic(const char *path)
{
    uint8_t first[DOC_PAGE_SIZE];
    uint8_t third[DOC_PAGE_SIZE];

    if ((nand_peek(path, DOC_PAGE_SIZE, 0, first) < 0) || (nand_peek(path, DOC_PAGE_SIZE, 2, third) < 0))
        return -1;

    return doc_pages_asic(first, third);
}

/* The models whose image has this size in bytes. */
static doc_candidates_t
doc_models_of_size(int64_t size)
{
    doc_candidates_t ret = { 0 };

    for (const doc_model_t *model = doc_models; (model->name != NULL) && (ret.num < 2); model++) {
        if (nand_file_size(model->part, model->chips) == size)
            ret.model[ret.num++] = model;
    }

    return ret;
}

doc_candidates_t
doc_image_models(const char *path)
{
    uint8_t          first[DOC_PAGE_SIZE];
    uint8_t          third[DOC_PAGE_SIZE];
    doc_candidates_t models = doc_models_of_size(nand_peek(path, DOC_PAGE_SIZE, 0, first));
    doc_candidates_t ret    = { 0 };
    int              asic;

    if ((models.num == 0) || (nand_peek(path, DOC_PAGE_SIZE, 2, third) < 0))
        return ret;

    asic = doc_pages_asic(first, third);
    for (int i = 0; i < models.num; i++) {
        if ((asic < 0) || (models.model[i]->asic == asic))
            ret.model[ret.num++] = models.model[i];
    }

    return ret;
}

const doc_model_t *
doc_identify(const char *path)
{
    doc_candidates_t models = doc_image_models(path);

    return (models.num == 1) ? models.model[0] : NULL;
}
