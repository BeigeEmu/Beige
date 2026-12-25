/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          DVD-RAM disc image handling module.
 *
 *          A DVD-RAM disc is random-writable: the drive reads and writes
 *          any 2048-byte block at any time, like a removable hard disk.
 *          Its image is therefore kept in a hard disk image format (raw,
 *          VHD or QCOW2) and accessed through hdd_image.c, in a hard disk
 *          slot reserved for each CD-ROM drive (HDD_DVDRAM_SLOT()).
 *
 *          A raw image has the extension .dvdram, so that it can not be
 *          mistaken for a DVD-ROM ISO image; .vhd and .qcow2 images are
 *          always DVD-RAM discs, as no CD or DVD image uses those formats.
 *
 *          Beige: a .iso never is one, whatever it holds: a DVD-RAM image is
 *          opened for writing, and a guest must not change an ISO file.
 *
 * Authors: Cacodemon345
 *
 *          Copyright 2026 Cacodemon345.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/log.h>
#include <beige/path.h>
#include <beige/plat.h>
#include <beige/hdd.h>
#include <beige/cdrom.h>
#include <beige/cdrom_image_dvdram.h>
#include <beige/scsi_device.h>

/* Each 2048-byte block is four 512-byte hard disk sectors. */
#define DVDRAM_HDD_SPB      4

/* Physical sector number of the first user block on a DVD-RAM disc. */
#define DVDRAM_PSN_START    0x031000

typedef struct dvdram_t {
    cdrom_t *dev;
    void    *log;
    int      slot;
    uint32_t blocks;
} dvdram_t;

#ifdef ENABLE_DVDRAM_LOG
int dvdram_do_log = ENABLE_DVDRAM_LOG;

static void
dvdram_log(void *priv, const char *fmt, ...)
{
    if (dvdram_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define dvdram_log(priv, fmt, ...)
#endif

static const char *
dvdram_strip_wp(const char *fn, int *force_wp)
{
    if (force_wp != NULL)
        *force_wp = 0;

    if ((fn != NULL) && (strstr(fn, "wp://") == fn)) {
        if (force_wp != NULL)
            *force_wp = 1;
        return fn + 5;
    }

    return fn;
}

int
cdrom_image_is_dvdram(const char *fn)
{
    const char *path = dvdram_strip_wp(fn, NULL);

    if ((path == NULL) || (path[0] == 0x00))
        return 0;

    if (!strcasecmp(path_get_extension((char *) path), "dvdram"))
        return 1;

    /* By extension only: the signature is checked when the image is opened. */
    return image_is_vhd(path, 0) || image_is_qcow2(path, 0);
}

/*
   A geometry that holds exactly the given number of 512-byte sectors, so that
   a VHD (whose size follows its geometry) loses none of them. Falls back to
   one sector per track, which raw and QCOW2 images do not mind.
 */
static void
dvdram_calc_geometry(const uint64_t sectors, uint32_t *c, uint32_t *h, uint32_t *s)
{
    for (uint32_t spt = 63; spt >= 1; spt--) {
        for (uint32_t hpc = 16; hpc >= 1; hpc--) {
            const uint64_t per_cyl = (uint64_t) spt * hpc;

            if (((sectors % per_cyl) == 0) && ((sectors / per_cyl) <= 65535)) {
                *c = (uint32_t) (sectors / per_cyl);
                *h = hpc;
                *s = spt;
                return;
            }
        }
    }

    *c = (uint32_t) (sectors / DVDRAM_HDD_SPB);
    *h = 1;
    *s = DVDRAM_HDD_SPB;
}

/* Whether a hard disk or another DVD-RAM drive has the image open. */
static int
dvdram_in_use(const char *path, const int slot)
{
    char fn[sizeof(hdd[0].fn)];

    if (strlen(path) >= sizeof(fn))
        return 0;
    strcpy(fn, path);
    path_normalize(fn);

    for (int i = 0; i < HDD_SLOTS; i++) {
        if ((i != slot) && (hdd[i].fn[0] != 0x00) && !strcmp(hdd[i].fn, fn))
            return 1;
    }

    return 0;
}

int
cdrom_create_dvdram(const char *fn, const uint32_t blocks)
{
    const uint32_t            num    = blocks ? blocks : DVDRAM_BLOCKS_4_7GB;
    const uint64_t            size   = (uint64_t) num * COOKED_SECTOR_SIZE;
    hdd_image_create_params_t params = { 0 };

    if ((fn == NULL) || (fn[0] == 0x00))
        return 1;

    /* An image this machine has open would be cut off under it. */
    if (dvdram_in_use(fn, -1))
        return 1;

    params.path        = fn;
    params.sector_size = 512u;
    if (image_is_vhd(fn, 0)) {
        params.format        = IMG_FMT_VHD_DYNAMIC;
        params.vhd_blocksize = HDD_VHD_BLOCK_LARGE;
    } else if (image_is_qcow2(fn, 0))
        params.format = IMG_FMT_QCOW2;
    else {
        /* Takes room on the host only as it is written. */
        params.format    = IMG_FMT_RAW;
        params.raw_alloc = HDD_IMAGE_ALLOC_SPARSE;
    }
    dvdram_calc_geometry(size >> 9, &params.cylinders, &params.heads, &params.spt);

    return (hdd_image_create(&params) == HDD_IMAGE_OK) ? 0 : 1;
}

static uint32_t
dvdram_get_last_block(const void *local)
{
    const dvdram_t *img = (const dvdram_t *) local;

    return img->blocks ? (img->blocks - 1) : 0;
}

/* A single Mode 1 data track, followed by the lead-out. */
static int
dvdram_get_track_info(const void *local, const uint32_t track,
                      const int end, track_info_t *ti)
{
    const dvdram_t *img = (const dvdram_t *) local;
    uint32_t        pos;

    if ((track != 1) && (track != 0xaa))
        return 0;

    if ((track == 0xaa) || end)
        pos = img->blocks + 150;
    else
        pos = 150;

    ti->number = track;
    ti->attr   = 0x14;
    ti->m      = (pos / 75) / 60;
    ti->s      = (pos / 75) % 60;
    ti->f      = pos % 75;

    return 1;
}

static void
dvdram_get_raw_track_info(const void *local, int *num, uint8_t *buffer)
{
    const dvdram_t *img     = (const dvdram_t *) local;
    const uint32_t  lead_out = img->blocks + 150;
    /* Point, PMIN, PSEC, PFRAME. */
    const uint8_t   entries[4][4] = {
        { 0xa0, 0x01, 0x00, 0x00 },    /* First track 1, CD-DA or CD-ROM disc. */
        { 0xa1, 0x01, 0x00, 0x00 },    /* Last track 1. */
        /* The minutes wrap past 255: a disc this size does not fit MSF addresses. */
        { 0xa2, (lead_out / 75 / 60) & 0xff, (lead_out / 75) % 60, lead_out % 75 },
        { 0x01, 0x00, 0x02, 0x00 }     /* Track 1 at 00:02:00 (LBA 0). */
    };
    int             len     = 0;

    for (int i = 0; i < 4; i++) {
        buffer[len++] = 0x01;           /* Session. */
        buffer[len++] = 0x14;           /* ADR 1, data track. */
        buffer[len++] = 0x00;           /* TNO. */
        buffer[len++] = entries[i][0];  /* Point. */
        buffer[len++] = 0x00;           /* M, S, F, zero. */
        buffer[len++] = 0x00;
        buffer[len++] = 0x00;
        buffer[len++] = 0x00;
        buffer[len++] = entries[i][1];  /* PM, PS, PF. */
        buffer[len++] = entries[i][2];
        buffer[len++] = entries[i][3];
    }

    *num = 4;
}

/* Returns 2: the sector is built here, its EDC and ECC are left to cdrom.c. */
static int
dvdram_read_sector(const void *local, uint8_t *buffer, const uint32_t sector)
{
    const dvdram_t *img = (const dvdram_t *) local;
    const uint32_t  lba = (sector == 0xffffffff) ? img->dev->seek_pos : sector;
    int             m;
    int             s;
    int             f;

    if (lba >= img->blocks)
        return 0;

    memset(buffer, 0x00, 2448);

    if (hdd_image_read(img->slot, lba * DVDRAM_HDD_SPB, DVDRAM_HDD_SPB, buffer + 16) < 0) {
        dvdram_log(img->log, "Read error at block %u\n", lba);
        return -1;
    }

    /* A Mode 1 sector header, as for any other cooked image. */
    memset(buffer + 1, 0xff, 10);
    FRAMES_TO_MSF(lba + 150, &m, &s, &f);
    buffer[12] = bin2bcd(m & 0xff);
    buffer[13] = bin2bcd(s & 0xff);
    buffer[14] = bin2bcd(f & 0xff);
    buffer[15] = 0x01;

    return 2;
}

static int
dvdram_write_blocks(void *local, const uint8_t *buffer, const uint32_t lba, const uint32_t count)
{
    const dvdram_t *img = (const dvdram_t *) local;

    if (img->dev->dvd_ram_wp || (lba >= img->blocks) || (count > (img->blocks - lba)))
        return -1;

    if (hdd_image_write(img->slot, lba * DVDRAM_HDD_SPB, count * DVDRAM_HDD_SPB, (uint8_t *) buffer) < 0) {
        dvdram_log(img->log, "Write error at block %u\n", lba);
        return -1;
    }

    return 0;
}

static uint8_t
dvdram_get_track_type(UNUSED(const void *local), UNUSED(const uint32_t sector))
{
    /* Mode 1 data. */
    return 0x00;
}

static void
dvdram_put_be32(uint8_t *b, const uint32_t val)
{
    b[0] = (val >> 24) & 0xff;
    b[1] = (val >> 16) & 0xff;
    b[2] = (val >> 8) & 0xff;
    b[3] = val & 0xff;
}

/*
   The DVD-RAM structures of MMC (READ DVD STRUCTURE); returns 0 for those
   cdrom.c answers the same way for every DVD (copyright and manufacturing
   information).
 */
static int
dvdram_read_dvd_structure(const void *local, const uint8_t layer, const uint8_t format,
                          uint8_t *buffer, uint32_t *info)
{
    const dvdram_t *img = (const dvdram_t *) local;
    const uint8_t   wp  = img->dev->dvd_ram_wp;
    int             ret = 0;

    if ((layer != 0) && (format < 0xc0)) {
        *info = layer;
        return CDROM_DVD_STRUCTURE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
    }

    switch (format) {
        case 0x00: /* Physical format information. */
            buffer[4] = 0x16;    /* DVD-RAM book, revision 6. */
            buffer[5] = 0x02;    /* 120 mm disc, 10.08 Mbps. */
            buffer[6] = 0x04;    /* One layer, rewritable recording layer. */
            buffer[7] = 0x00;
            dvdram_put_be32(&(buffer[8]), DVDRAM_PSN_START);
            dvdram_put_be32(&(buffer[12]), DVDRAM_PSN_START + (img->blocks * 16 / 15));
            buffer[20] = 0x00;   /* No BCA. */
            ret        = 2048 + 2;
            break;

        case 0x08: /* Disc definition structure. */
            buffer[4] = 0x0a;    /* DDS identifier. */
            buffer[5] = 0x0a;
            buffer[7] = 0x00;    /* Disc certified, no in-progress formatting. */
            buffer[8] = 0x00;    /* DDS/PDL update count. */
            buffer[9] = 0x00;
            buffer[10] = 0x00;
            buffer[11] = 0x01;
            buffer[15] = 0x01;   /* One group. */
            ret        = 2048 + 2;
            break;

        case 0x09: /* DVD-RAM medium status. */
            /* No cartridge; CWP shows the image's write protection. */
            buffer[4] = wp ? 0x04 : 0x00;
            buffer[5] = 0x10;    /* Disc type: no write-protect tab needed to write. */
            buffer[7] = 0x00;    /* RAM-SWI information. */
            ret       = 4 + 2;
            break;

        case 0x0a: /* DVD-RAM spare area information. */
            dvdram_put_be32(&(buffer[4]), 12800);   /* Unused primary spare blocks. */
            dvdram_put_be32(&(buffer[8]), 0);       /* Unused supplementary spare blocks. */
            dvdram_put_be32(&(buffer[12]), 0);      /* Allocated supplementary spare blocks. */
            ret = 12 + 2;
            break;

        case 0xc0: /* Write protection status. */
            buffer[4] = wp ? 0x04 : 0x00;           /* CWP. */
            ret       = 4 + 2;
            break;

        case 0xff: /* Structure list. */
            {
                static const uint8_t list[][2] = {
                    { 0x00, 0x40 }, { 0x01, 0x40 }, { 0x04, 0x40 }, { 0x08, 0x40 },
                    { 0x09, 0x40 }, { 0x0a, 0x40 }, { 0xc0, 0x40 }, { 0xff, 0x40 }
                };
                static const uint16_t lens[] = { 2048 + 4, 4 + 4, 2048 + 4, 2048 + 4,
                                                 4 + 4, 12 + 4, 4 + 4, 32 + 4 };
                uint8_t *b = &(buffer[4]);

                for (size_t i = 0; i < (sizeof(lens) / sizeof(lens[0])); i++) {
                    b[0] = list[i][0];
                    b[1] = list[i][1];  /* Readable with READ DVD STRUCTURE. */
                    b[2] = lens[i] >> 8;
                    b[3] = lens[i] & 0xff;
                    b   += 4;
                }
                ret = (int) (sizeof(lens) / sizeof(lens[0])) * 4 + 2;
            }
            break;

        default:
            break;
    }

    return ret;
}

static int
dvdram_is_dvd(UNUSED(const void *local))
{
    return 1;
}

static int
dvdram_has_audio(UNUSED(const void *local))
{
    return 0;
}

static int
dvdram_has_data(UNUSED(const void *local))
{
    return 1;
}

/* SYNCHRONIZE CACHE. */
static int
dvdram_flush(void *local)
{
    const dvdram_t *img = (const dvdram_t *) local;

    return hdd_image_flush(img->slot);
}

static void
dvdram_close(void *local)
{
    dvdram_t *img = (dvdram_t *) local;

    if (img != NULL) {
        hdd_image_close(img->slot);
        memset(hdd[img->slot].fn, 0x00, sizeof(hdd[img->slot].fn));

        if (img->dev != NULL) {
            img->dev->dvd_ram    = 0;
            img->dev->dvd_ram_wp = 0;
        }

        if (img->log != NULL)
            log_close(img->log);

        free(img);
    }
}

static const cdrom_ops_t dvdram_ops = {
    .get_track_info     = dvdram_get_track_info,
    .get_raw_track_info = dvdram_get_raw_track_info,
    .read_sector        = dvdram_read_sector,
    .get_track_type     = dvdram_get_track_type,
    .get_last_block     = dvdram_get_last_block,
    .read_dvd_structure = dvdram_read_dvd_structure,
    .is_dvd             = dvdram_is_dvd,
    .has_audio          = dvdram_has_audio,
    .has_data           = dvdram_has_data,
    .close              = dvdram_close,
    .write_blocks       = dvdram_write_blocks,
    .flush              = dvdram_flush
};

void *
dvdram_image_open(cdrom_t *dev, const char *path)
{
    const int        slot     = HDD_DVDRAM_SLOT(dev->id);
    hdd_image_info_t info     = { 0 };
    hard_disk_t     *hd       = &(hdd[slot]);
    int              force_wp = 0;
    const char      *real_path = dvdram_strip_wp(path, &force_wp);
    dvdram_t        *img;
    char             fn[sizeof(hd->fn)];
    char             n[64];

    if ((real_path == NULL) || (strlen(real_path) >= sizeof(fn)))
        return NULL;

    /* As hdd_image_load() has the other images' names. */
    strcpy(fn, real_path);
    path_normalize(fn);

    /* hdd_image_load() would create a missing image and die on a bad VHD. */
    if (hdd_image_probe(fn, &info) != HDD_IMAGE_OK) {
        warning("Unable to open the DVD-RAM image \"%s\"\n", real_path);
        return NULL;
    }

    /*
       Nor may a file only be named .vhd or .qcow2: it would be opened as a raw
       image, and take the guest's writes.
     */
    if (((info.type != HDD_IMAGE_RAW) && (info.type != HDD_IMAGE_VHD) && (info.type != HDD_IMAGE_QCOW2)) ||
        ((info.type != HDD_IMAGE_VHD) && image_is_vhd(fn, 0)) ||
        ((info.type != HDD_IMAGE_QCOW2) && image_is_qcow2(fn, 0)) || info.is_block_device ||
        (info.sector_size != 512u) || (info.size_bytes < COOKED_SECTOR_SIZE) ||
        ((info.type == HDD_IMAGE_RAW) && ((info.size_bytes % COOKED_SECTOR_SIZE) != 0))) {
        warning("\"%s\" is not a usable DVD-RAM image\n", real_path);
        return NULL;
    }

    /* It would also die on an image that is already in use. */
    if (dvdram_in_use(fn, slot)) {
        warning("The DVD-RAM image \"%s\" is already in use\n", real_path);
        return NULL;
    }

    if (hdd_image_is_loaded(slot))
        hdd_image_close(slot);

    memset(hd, 0x00, sizeof(hard_disk_t));
    strcpy(hd->fn, fn);
    hd->bus_type = HDD_BUS_DISABLED;

    if (info.type == HDD_IMAGE_VHD) {
        hd->tracks = info.cylinders;
        hd->hpc    = info.heads;
        hd->spt    = info.spt;
    } else {
        /* The geometry decides how much of a raw or QCOW2 image is used. */
        hd->tracks = (uint32_t) (info.size_bytes / COOKED_SECTOR_SIZE);
        hd->hpc    = 1;
        hd->spt    = DVDRAM_HDD_SPB;
    }

    if (!hdd_image_load(slot) || !hdd_image_is_loaded(slot)) {
        memset(hd->fn, 0x00, sizeof(hd->fn));
        warning("Unable to load the DVD-RAM image \"%s\"\n", real_path);
        return NULL;
    }

    img = (dvdram_t *) calloc(1, sizeof(dvdram_t));
    if (img == NULL) {
        hdd_image_close(slot);
        memset(hd->fn, 0x00, sizeof(hd->fn));
        return NULL;
    }

    snprintf(n, sizeof(n), "CD-ROM %i DVD-RAM", dev->id + 1);
    img->log    = log_open(n);
    img->dev    = dev;
    img->slot   = slot;
    img->blocks = (uint32_t) (((uint64_t) hdd_image_get_last_sector(slot) + 1) / DVDRAM_HDD_SPB);

    if (img->blocks == 0) {
        dvdram_close(img);
        return NULL;
    }

    dev->ops         = &dvdram_ops;
    dev->dvd_ram     = 1;
    dev->dvd_ram_wp  = (force_wp || hdd_image_is_read_only(slot)) ? 1 : 0;
    dev->sector_size = COOKED_SECTOR_SIZE;

    dvdram_log(img->log, "Opened \"%s\": %u blocks%s\n", real_path, img->blocks,
               dev->dvd_ram_wp ? ", write-protected" : "");

    return img;
}
