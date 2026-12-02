/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          CD-ROM image file handling module header.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          RichardG, <richardg867@gmail.com>
 *          Cacodemon345
 *
 *          Copyright 2016-2025 Miran Grca.
 *          Copyright 2016-2025 RichardG.
 *          Copyright 2024-2025 Cacodemon345.
 */
#ifndef CDROM_IMAGE_H
#define CDROM_IMAGE_H

/* Track file struct. */
typedef struct track_file_t {
    int (*read)(void *priv, uint8_t *buffer, uint64_t seek, size_t count);
    uint64_t (*get_length)(void *priv);
    void (*close)(void *priv);

    char  fn[260];
    FILE *fp;
    void *priv;
    void *log;

    int motorola;
} track_file_t;

/* MDS DPM angle table, data[i] is the angle at the end of interval i in 1/256 turn. */
typedef struct mds_dpm_t {
    uint32_t  start;
    uint32_t  resolution;
    uint32_t  count;
    uint32_t *data;
} mds_dpm_t;

extern int  mds_load_dpm_blocks(FILE *fp, const uint32_t offs, mds_dpm_t *dpm,
                                uint32_t **bad_sectors, uint32_t *bad_sectors_num);
extern int  mds_dpm_get(const mds_dpm_t *dpm, const uint32_t sector,
                        double *angle, double *density);
extern void mds_dpm_free(mds_dpm_t *dpm);

extern void *image_open(cdrom_t *dev, const char *path);
extern void *aaru_image_open(cdrom_t *dev, const char *path);
extern void *chd_image_open(cdrom_t *dev, const char *path);
extern void *ccd_image_open(cdrom_t *dev, const char *path);

#endif /*CDROM_IMAGE_H*/
