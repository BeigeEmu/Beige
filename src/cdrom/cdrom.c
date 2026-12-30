/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Generic CD-ROM drive core.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2018-2021 Miran Grca.
 */
#include <inttypes.h>
#include <math.h>
#ifdef ENABLE_CDROM_LOG
#include <stdarg.h>
#endif
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
/* timer.h also in the unit tests: cdrom_dpm_now_us() reads tsc. */
#include <beige/timer.h>
#ifndef IS_TEST
#include <beige/config.h>
/* lpt.h declares lpt_t only if timer.h has been seen first. */
#include <beige/lpt.h>
#endif
#include <beige/hdd.h>
#include <beige/cdrom.h>
#include <beige/cdrom_image.h>
#include <beige/cdrom_image_dvdram.h>
#include <beige/cdrom_interface.h>
#include <beige/cdrom_mitsumi.h>
#include <beige/cdrom_hitachi.h>
#include <beige/cdrom_philips.h>
#include <beige/cdrom_sony.h>
#include <beige/cdrom_cm153.h>
#include <beige/cdrom_mke.h>
#include <beige/crc.h>
#ifndef TEST
#include <beige/log.h>
#endif
#include <beige/plat.h>
#ifndef IS_TEST
#include <beige/plat_cdrom_ioctl.h>
#endif
#include <beige/bswap.h>
#ifndef IS_TEST
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/scsi_cdrom.h>
#include <beige/sound.h>
#endif
#include <beige/ui.h>
#include <beige/media.h>

#define RAW_SECTOR_SIZE    2352

#define MIN_SEEK                       2000
#define MAX_SEEK                       333333

#define DPM_LONG_SEEK       200
#define DPM_LONG_SEEK_TURNS 4.0

#define SUBCH_RAW_P_TO_W_PRESENT       0x03

cdrom_t cdrom[CDROM_NUM] = { 0 };

uint16_t subq_crc16_table[256] = { 0 };

uint8_t  __attribute__((aligned(16))) cdrom_scramble_table[2352] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

int cdrom_interface_current;
int cdrom_assigned_letters = 0;

#ifdef ENABLE_CDROM_LOG
int cdrom_do_log = ENABLE_CDROM_LOG;

static void
cdrom_log(void *priv, const char *fmt, ...)
{
    if (cdrom_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define cdrom_log(priv, fmt, ...)
#endif

static void    process_mode1(cdrom_t *dev, const int cdrom_sector_flags,
                             uint8_t *b);
static void    process_mode2_non_xa(cdrom_t *dev, const int cdrom_sector_flags,
                                    uint8_t *b);
static void    process_mode2_xa_form1(cdrom_t *dev, const int cdrom_sector_flags,
                                      uint8_t *b);
static void    process_mode2_xa_form2(cdrom_t *dev, const int cdrom_sector_flags,
                                      uint8_t *b);

typedef void (*cdrom_process_data_t)(cdrom_t *dev, const int cdrom_sector_flags,
                                     uint8_t *b);

static cdrom_process_data_t cdrom_process_data[4] = { process_mode1, process_mode2_non_xa,
                                                      process_mode2_xa_form1, process_mode2_xa_form2 };
#ifdef ENABLE_CDROM_LOG
static char *               cdrom_req_modes[14]   = { "Any", "Audio", "Mode 1", "Mode 2",
                                                      "CD-I/XA Mode 2 Form 1", "CD-I/XA Mode 2 Form 2", "Unk", "Unk",
                                                      "Any Data", "Any Data - 4",
                                                      "CD-I/XA Mode 2 Form 1", "CD-I/XA Mode 2 Form 1 - 4",
                                                      "Any CD-I/XA Data", "Any CD-I/XA Data - 4" };
static char *               cdrom_modes[4]        = { "Mode 1", "Mode 2", "CD-I/XA Mode 2 Form 1", "CD-I/XA Mode 2 Form 2" };
#endif
static uint8_t              cdrom_mode_masks[14]  = { 0x0f, 0x00, 0x01, 0x02, 0x04, 0x08, 0x00, 0x00,
                                                      0x05, 0x05, 0x04, 0x04, 0x0c, 0x0c };

static uint8_t              status_codes[2][CD_STATUS_MASK + 1] = { { 0x13, 0x15, 0x15, 0x15, 0x12, 0x11, 0x13, 0x13,
                                                        0x12, 0x15, 0x15, 0x15, 0x15, 0x15, 0x15, 0x15 },
                                                      { 0x00, 0x00, 0x00, 0x00, 0x15, 0x11, 0x00, 0x00,
                                                        0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } };
static int                  mult                  = 1;
static int                  part                  = 0;
static int                  ecc_diff              = 288;

#ifndef IS_TEST
static const device_t cdrom_interface_none_device = {
    .name          = "None",
    .internal_name = "none",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const struct {
    const device_t *device;
} controllers[] = {
    // clang-format off
    { &cdrom_interface_none_device  },
    { &hitachi_cdrom_isa_device     },
    { &mke_cdrom_noncreative_device },
    { &mke_cdrom_device             },
    { &philips_cm153_device         },
    { &philips_cm250_device         },
    { &sony_cdu31a_device           },
    { &sony_creative_device         },
    { &teac_cdrom_device            },
    { &mitsumi_cdrom_device         },
    { &teac_cdrom_16bit_device      },
    { &hitachi_cdrom_mca_device     },
    { NULL                          }
    // clang-format on
};
#endif

/* Private functions. */
static void
cdrom_generate_name(const int type, char *name, const int internal)
{
    char  elements[3][512] = { 0 };

    memcpy(elements[0], cdrom_drive_types[type].vendor,
           strlen(cdrom_drive_types[type].vendor) + 1);
    if (internal)  for (int i = 0; i < strlen(elements[0]); i++)
        if (elements[0][i] == ' ')
            elements[0][i] = '_';

    if (internal) {
        int j = 0;
        for (int i = 0; i <= strlen(cdrom_drive_types[type].model); i++)
            if (cdrom_drive_types[type].model[i] != ':')
                elements[1][j++] = cdrom_drive_types[type].model[i];
    } else
        memcpy(elements[1], cdrom_drive_types[type].model,
               strlen(cdrom_drive_types[type].model) + 1);
    char *s = strstr(elements[1], "  ");
    if (s != NULL)
        s[0] = 0x00;
    if (internal)  for (int i = 0; i < strlen(elements[1]); i++)
        if (elements[1][i] == ' ')
            elements[1][i] = '_';

    memcpy(elements[2], cdrom_drive_types[type].revision,
           strlen(cdrom_drive_types[type].revision) + 1);
    s = strstr(elements[2], " ");
    if (s != NULL)
        s[0] = 0x00;
    if (internal)  for (int i = 0; i < strlen(elements[2]); i++)
        if (elements[2][i] == ' ')
            elements[2][i] = '_';

    if (internal)
        sprintf(name, "%s_%s_%s", elements[0], elements[1], elements[2]);
    else
        sprintf(name, "%s %s %s", elements[0], elements[1], elements[2]);
}

static double
cdrom_get_short_seek(const cdrom_t *dev)
{
    switch (dev->cur_speed) {
        case 0:
#ifdef IS_TEST
            exit(-1);
#else
            log_fatal(dev->log, "0x speed\n");
#endif
            return 0.0;
        case 1:
            return 240.0;
        case 2:
            return 160.0;
        case 3:
            return 150.0;
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 9:
        case 10:
        case 11:
            return 112.0;
        case 12:
        case 13:
        case 14:
        case 15:
            return 75.0;
        case 16:
        case 17:
        case 18:
        case 19:
            return 58.0;
        case 20:
        case 21:
        case 22:
        case 23:
        case 40:
        case 41:
        case 42:
        case 43:
        case 44:
        case 45:
        case 46:
        case 47:
        case 48:
            return 50.0;
        default:
            /* 24-32, 52+ */
            return 45.0;
    }
}

static double
cdrom_get_long_seek(const cdrom_t *dev)
{
    switch (dev->cur_speed) {
        case 0:
#ifdef IS_TEST
            exit(-1);
#else
            log_fatal(dev->log, "0x speed\n");
#endif
            return 0.0;
        case 1:
            return 1446.0;
        case 2:
            return 1000.0;
        case 3:
            return 900.0;
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 9:
        case 10:
        case 11:
            return 675.0;
        case 12:
        case 13:
        case 14:
        case 15:
            return 400.0;
        case 16:
        case 17:
        case 18:
        case 19:
            return 350.0;
        case 20:
        case 21:
        case 22:
        case 23:
        case 40:
        case 41:
        case 42:
        case 43:
        case 44:
        case 45:
        case 46:
        case 47:
        case 48:
            return 300.0;
        default:
            /* 24-32, 52+ */
            return 270.0;
    }
}

static void
msf_from_bcd(int *m, int *s, int *f)
{
    *m = bcd2bin(*m);
    *s = bcd2bin(*s);
    *f = bcd2bin(*f);
}

static void
msf_to_bcd(int *m, int *s, int *f)
{
    *m = bin2bcd(*m);
    *s = bin2bcd(*s);
    *f = bin2bcd(*f);
}

void
cdrom_compute_ecc_block(cdrom_t *dev, uint8_t *parity, const uint8_t *data,
                        uint32_t major_count, uint32_t minor_count,
                        uint32_t major_mult, uint32_t minor_inc, int m2f1)
{
    uint32_t size = major_count * minor_count;

    for (uint32_t major = 0; major < major_count; ++major) {
        uint32_t index = (major >> 1) * major_mult + (major & 1);

        uint8_t ecc_a = 0;
        uint8_t ecc_b = 0;

        for (uint32_t minor = 0; minor < minor_count; ++minor) {
            uint8_t temp = data[index];

            if (m2f1 && (index < 4))
                temp = 0x00;

            index += minor_inc;

            if (index >= size)
                index -= size;

            ecc_a ^= temp;
            ecc_b ^= temp;
            ecc_a = dev->_F_LUT[ecc_a];
        }

        parity[major] = dev->_B_LUT[dev->_F_LUT[ecc_a] ^ ecc_b];
        parity[major + major_count] = parity[major] ^ ecc_b;
    }
}

static void
cdrom_generate_ecc_data(cdrom_t *dev, const uint8_t *data, int m2f1)
{
    /* Compute ECC P code. */
    cdrom_compute_ecc_block(dev, dev->p_parity, data, 86, 24, 2, 86, m2f1);

    /* Compute ECC Q code. */
    cdrom_compute_ecc_block(dev, dev->q_parity, data, 52, 43, 86, 88, m2f1);
}

static void
cdrom_check_for_formed_mode2(cdrom_t *dev, const uint8_t *b)
{
    if (dev->cd_status != CD_STATUS_DVD) {
        /* XA Mode 2 Form 1 */
        uint32_t crc = cdrom_crc32(0xffffffff, &(b[16]), 2056) ^ 0xffffffff;

        dev->formed_mode2 = dev->formed_mode2 || (crc == (*(uint32_t *) &(b[2072])));

        if ((*(uint32_t *) &(b[2348])) != 0x00000000) {
            /* XA Mode 2 Form 2 */
            crc = cdrom_crc32(0xffffffff, &(b[16]), 2332) ^ 0xffffffff;

            dev->formed_mode2 = dev->formed_mode2 || (crc == (*(uint32_t *) &(b[2348])));
        }
    }
}

// CRC16-CCITT
unsigned short
cdrom_crc16(unsigned short crc, const unsigned char *buf, size_t len)
{
    crc_t res;
    res.word = ~crc;
    for (int i = 0; i < len; i++)
        crc16_calc(subq_crc16_table, buf[i], &res);
    res.word = ~res.word;
    return res.word;
}

void
cdrom_deinterleave_subch(uint8_t *d, const uint8_t *s)
{
    for (int i = 0; i < 8 * 12; i++) {
        int dmask = 0x80;
        int smask = 1 << (7 - (i / 12));

        (*d) = 0;

        for (int j = 0; j < 8; j++) {
            (*d) |= (s[(i % 12) * 8 + j] & smask) ? dmask : 0;
            dmask >>= 1;
        }

        d++;
    }
}

static int
cdrom_is_sector_good(cdrom_t *dev, const uint8_t *b, const uint8_t mode2, const uint8_t form)
{
    int            ret = 1;

    if (!dev->no_check && (dev->cd_status != CD_STATUS_DVD) && (!mode2 || (form >= 1))) {
        if (mode2 && (form == 1)) {
            const uint32_t crc = cdrom_crc32(0xffffffff, &(b[16]), 2056) ^ 0xffffffff;

            ret = ret && (crc == (*(uint32_t *) &(b[2072])));
        } else if (mode2 && (form == 2) && ((*(uint32_t *) &(b[2348])) != 0x00000000)) {
            /* CRC on the 2324 user bytes + the 8 bytes of the sub-headers and no EDC. */
            const uint32_t crc = cdrom_crc32(0xffffffff, &(b[16]), 2332) ^ 0xffffffff;

            ret = ret && (crc == (*(uint32_t *) &(b[2348])));
        } else if (!mode2) {
            const uint32_t crc = cdrom_crc32(0xffffffff, b, 2064) ^ 0xffffffff;

            ret = ret && (crc == (*(uint32_t *) &(b[2064])));
        }

        if (!mode2 || (form == 1)) {
            cdrom_generate_ecc_data(dev, &(b[12]), mode2 && (form == 1));

            ret = ret && !memcmp(dev->p_parity, &(b[2076]), 172);
            ret = ret && !memcmp(dev->q_parity, &(b[2248]), 104);
        }
    }

    return ret;
}

static void
add_edc_ecc(cdrom_t *dev)
{
    uint8_t *b = dev->raw_buffer[dev->cur_buf];

    if (dev->edc_missing) {
        const uint32_t crc = cdrom_crc32(0xffffffff, b, 2064) ^ 0xffffffff;

        memcpy(&(b[2064]), &crc, 4);
        cdrom_generate_ecc_data(dev, &(b[12]), 0);
        memcpy(&(b[2076]), dev->p_parity, 172);
        memcpy(&(b[2248]), dev->q_parity, 104);
        dev->edc_missing = 0;
    }
}

/* The emulation reads the disc while the audio thread does, when a guest asks
   for the sub-channel of the sector being played: one read at a time, as an
   image has one file position. */
static int
cdrom_read_disc(cdrom_t *dev, uint8_t *buffer, const uint32_t lba)
{
    while (__atomic_test_and_set(&dev->disc_lock, __ATOMIC_ACQUIRE))
        ;

    const int ret = dev->ops->read_sector(dev->local, buffer, lba);

    __atomic_clear(&dev->disc_lock, __ATOMIC_RELEASE);

    return ret;
}

static int
read_data(cdrom_t *dev, const uint32_t lba, int check)
{
    int ret  = 1;
    int form = 0;

    if (dev->cached_sector != lba) {
        dev->cached_sector = lba;
        dev->audio_read    = 0;

        /* The head leaves the last sector played, unless play goes on. */
        if ((dev->cd_status != CD_STATUS_PLAYING) && (dev->cd_status != CD_STATUS_PAUSED))
            dev->audio_handed = 0;

        dev->formed_mode2  = 0;

        if ((dev->ops != NULL) && (dev->ops->read_sector != NULL))
            ret = cdrom_read_disc(dev, dev->raw_buffer[dev->cur_buf ^ 1], lba);
        else
            ret = 0;

        /* Sectors built by us are always good. */
        dev->edc_missing = (ret == 2);

        if (!dev->edc_missing)
            cdrom_check_for_formed_mode2(dev, dev->raw_buffer[dev->cur_buf ^ 1]);

        if ((ret > 0) && check) {
            if (dev->mode2) {
                if (dev->raw_buffer[dev->cur_buf ^ 1][0x000f] == 0x01)
                    /*
                       Use Mode 1, since evidently specification-violating
                       discs exist.
                     */
                        dev->mode2 = 0;
                else if (dev->raw_buffer[dev->cur_buf ^ 1][0x0012] ==
                         dev->raw_buffer[dev->cur_buf ^ 1][0x0016])
                    form = ((dev->raw_buffer[dev->cur_buf ^ 1][0x0012] &
                            0x20) >> 5) + 1;
            } else if (dev->raw_buffer[dev->cur_buf ^ 1][0x000f] == 0x02) {
                dev->mode2 = 1;

                if (dev->formed_mode2 && (dev->raw_buffer[dev->cur_buf ^ 1][0x0012] ==
                    dev->raw_buffer[dev->cur_buf ^ 1][0x0016]))
                    form = ((dev->raw_buffer[dev->cur_buf ^ 1][0x0012] &
                            0x20) >> 5) + 1;
            }

            if (!dev->edc_missing &&
                !cdrom_is_sector_good(dev, dev->raw_buffer[dev->cur_buf ^ 1], dev->mode2, form))
                ret = -1;
        }

        if (ret <= 0) {
            memset(dev->raw_buffer[dev->cur_buf ^ 1], 0x00, 2448);

            dev->cached_sector = -1;
            dev->subc_sector = -1;
        }

        dev->cur_buf ^= 1;
        dev->subc_sector= -1;
    }

    return ret;
}

/* About one Q frame in a hundred carries the catalog number (ADR 2) or an
   ISRC (ADR 3) instead of the position. Reported as the current position,
   such a frame reads as a jump back to 00:00:xx, and Lesser Mern pauses its
   CD audio voice lines when it sees one. Continue the last position frame up
   to this sector instead, if it is at most a second old and the track time
   does not run back past the start of index 00. */
static int
cdrom_q_continue(const uint8_t *last, const uint32_t last_lba, uint8_t *q, const uint32_t lba)
{
    if ((lba < last_lba) || ((lba - last_lba) > CD_FPS))
        return 0;

    const uint32_t diff  = lba - last_lba;
    uint32_t       rel   = MSF_TO_FRAMES(bcd2bin(last[3]), bcd2bin(last[4]), bcd2bin(last[5]));
    int            m;
    int            s;
    int            f;

    /* Track time counts down through index 00 and up from index 01. */
    if (last[2] == 0x00) {
        if (rel < diff)
            return 0;
        rel -= diff;
    } else
        rel += diff;

    memcpy(q, last, 3);
    FRAMES_TO_MSF(rel, &m, &s, &f);
    q[3] = bin2bcd(m);
    q[4] = bin2bcd(s);
    q[5] = bin2bcd(f);
    q[6] = 0x00;
    FRAMES_TO_MSF(lba + 150, &m, &s, &f);
    q[7] = bin2bcd(m);
    q[8] = bin2bcd(s);
    q[9] = bin2bcd(f);

    return 1;
}

/* Raw Q of a sector read with its subchannel, which sits in bit 6. */
static void
cdrom_decode_q(const uint8_t *raw, uint8_t *q)
{
    memset(q, 0x00, 12);
    for (int i = 0; i < 12; i++)
        for (int j = 0; j < 8; j++)
            q[i] |= ((raw[RAW_SECTOR_SIZE + (i << 3) + j] >> 6) & 0x01) << (7 - j);
}

/* A Q frame is a position frame if its ADR is 1 and its CRC is good. A zero
   CRC counts as good, for images that do not store one. */
static int
cdrom_q_is_position(const uint8_t *q)
{
    const uint16_t crc = (q[10] << 8) | q[11];

    return ((q[0] & 0x0f) == 0x01) && (!crc || (crc == cdrom_crc16(0xffff, q, 10)));
}

/* A position Q frame for an audio or data sector, from the TOC alone: track,
   index 1, track and absolute time. A pregap reads as the end of the track
   before it. Also tells whether a track or the lead-out starts in
   (from, lba]. Returns 0 if the TOC does not place the sector in a track. */
static int
cdrom_toc_q(const cdrom_t *dev, const uint32_t from, const uint32_t lba, uint8_t *q,
            int *crossed)
{
    uint8_t                 rti[65536];
    const raw_track_info_t *trti  = (const raw_track_info_t *) rti;
    int                     num   = 0;
    int                     track = -1;
    uint32_t                start = 0;
    uint32_t                end   = 0xffffffff;
    int                     m;
    int                     s;
    int                     f;

    *crossed = 0;

    if ((dev->ops == NULL) || (dev->ops->get_raw_track_info == NULL))
        return 0;

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    for (int i = 0; i < num; i++) {
        const uint8_t point = trti[i].point;

        if (((point < 0x01) || (point > 0x63)) && (point != 0xa2))
            continue;

        const uint32_t pos = MSF_TO_FRAMES(trti[i].pm, trti[i].ps, trti[i].pf) - 150;

        if ((pos > from) && (pos <= lba))
            *crossed = 1;

        if (point == 0xa2) {
            if (pos < end)
                end = pos;
        } else if ((pos <= lba) && ((track == -1) || (pos >= start))) {
            track = i;
            start = pos;
        }
    }

    if ((track == -1) || (lba >= end))
        return 0;

    memset(q, 0x00, 12);
    q[0] = ((trti[track].adr_ctl & 0x0f) << 4) | 0x01;
    q[1] = bin2bcd(trti[track].point);
    q[2] = 0x01;
    FRAMES_TO_MSF(lba - start, &m, &s, &f);
    q[3] = bin2bcd(m);
    q[4] = bin2bcd(s);
    q[5] = bin2bcd(f);
    FRAMES_TO_MSF(lba + 150, &m, &s, &f);
    q[7] = bin2bcd(m);
    q[8] = bin2bcd(s);
    q[9] = bin2bcd(f);

    return 1;
}

/* While audio plays, is paused or has just finished, the current position is
   the last sector handed to the audio thread. */
static int
cdrom_audio_position_active(const cdrom_t *dev)
{
    const int status = dev->cd_status & CD_STATUS_MASK;

    return dev->audio_handed &&
           ((status == CD_STATUS_PLAYING) || (status == CD_STATUS_PAUSED) ||
            (status == CD_STATUS_PLAYING_COMPLETED));
}

/* Sector the current position comes from: the last one played, until a data
   read moves the head. */
static uint32_t
cdrom_q_sector(const cdrom_t *dev)
{
    if (dev->audio_handed && (cdrom_audio_position_active(dev) || (dev->cached_sector == -1)))
        return dev->audio_sector;

    return (dev->cached_sector == -1) ? dev->seek_pos : (uint32_t) dev->cached_sector;
}

/* A position read needs no disc access: the sector is cached, or the
   position comes from the frames the audio thread played. */
int
cdrom_position_cached(const cdrom_t *dev)
{
    return (dev->cached_sector != -1) || cdrom_audio_position_active(dev);
}

static void
cdrom_audio_q_lock(cdrom_t *dev)
{
    while (__atomic_test_and_set(&dev->audio_q_lock, __ATOMIC_ACQUIRE))
        ;
}

static void
cdrom_audio_q_unlock(cdrom_t *dev)
{
    __atomic_clear(&dev->audio_q_lock, __ATOMIC_RELEASE);
}

/* The last position frame the audio thread played, if it belongs to this
   playback. */
static int
cdrom_audio_last_q(cdrom_t *dev, uint8_t *q, uint32_t *lba)
{
    cdrom_audio_q_lock(dev);
    const int valid = dev->audio_q_valid && (dev->audio_q_gen == dev->audio_gen);
    memcpy(q, dev->audio_q, 10);
    *lba = dev->audio_q_lba;
    cdrom_audio_q_unlock(dev);

    return valid;
}

/* Audio thread: publish the position frame of a sector it played. */
static void
cdrom_audio_publish_q(cdrom_t *dev, const uint8_t *q, const uint32_t lba, const uint32_t gen)
{
    cdrom_audio_q_lock(dev);
    memcpy(dev->audio_q, q, 10);
    dev->audio_q_lba   = lba;
    dev->audio_q_gen   = gen;
    dev->audio_q_valid = 1;
    cdrom_audio_q_unlock(dev);
}

static void
cdrom_get_subchannel(cdrom_t *dev, const uint32_t lba, const int cooked)
{
    uint8_t  q[16]     = { 0 };
    uint8_t  last[10]  = { 0 };
    uint32_t last_lba  = 0;
    int      have_last = 0;
    int      cache     = 0;

    if (cdrom_audio_position_active(dev) && (lba == dev->audio_sector)) {
        /* Start from what the audio thread played. Reading the disc here
           would race with the thread's own reads. */
        have_last        = cdrom_audio_last_q(dev, last, &last_lba);
        dev->subc_sector = -1;
    } else {
        if (lba != dev->cached_sector) {
            dev->cached_sector = -1;
            dev->subc_sector   = -1;
        }

        if (dev->subc_sector != -1)
            return;

        (void) read_data(dev, lba, 0);
        cdrom_decode_q(dev->raw_buffer[dev->cur_buf], q);
        cache = 1;

        if (cdrom_q_is_position(q)) {
            memcpy(dev->pos_q, q, 10);
            dev->pos_q_lba   = lba;
            dev->pos_q_valid = 1;
        } else if (dev->pos_q_valid) {
            memcpy(last, dev->pos_q, 10);
            last_lba  = dev->pos_q_lba;
            have_last = 1;
        }
    }

    if (!cache || !cdrom_q_is_position(q)) {
        /* No frame of this sector, or a catalog number, an ISRC or a damaged
           frame instead of its position. Continue the last position frame if
           no track starts in between, else take the position from the TOC. */
        uint8_t   toc_q[12];
        int       crossed;
        const int toc = cdrom_toc_q(dev, have_last ? last_lba : lba, lba, toc_q, &crossed);

        if (!(have_last && !crossed && cdrom_q_continue(last, last_lba, q, lba)) && toc)
            memcpy(q, toc_q, 10);
    }

    if (cooked) {
        uint8_t temp = (q[0] >> 4) | ((q[0] & 0xf) << 4);
        q[0] = temp;

        for (int i = 1; i < 10; i++) {
            temp = bcd2bin(q[i]);
            q[i] = temp;
        }
    }

    memcpy(&dev->cached_subc, q, 10);

    if (cache)
        dev->subc_sector = dev->cached_sector;
}

static void
read_toc_identify_sessions(const raw_track_info_t *rti, const int num, unsigned char *b)
{
    /* Bytes 2 and 3 = Number of first and last sessions */
    b[2] = 0xff;
    b[3] = 0x00;

    for (int i = (num - 1); i >= 0; i--) {
         if (rti[i].session < b[2])
             b[2] = rti[i].session;
    }

    for (int i = 0; i < num; i++) {
         if (rti[i].session > b[3])
             b[3] = rti[i].session;
    }
}

static int
find_track(const raw_track_info_t *trti, const int num, const int first)
{
    int ret = -1;

    if (first) {
        for (int i = 0; i < num; i++)
            if ((trti[i].point >= 1) && (trti[i].point <= 99)) {
                ret = i;
                break;
            }
    } else {
        for (int i = (num - 1); i >= 0; i--)
            if ((trti[i].point >= 1) && (trti[i].point <= 99)) {
                ret = i;
                break;
            }
    }

    return ret;
}

static int
find_last_lead_out(const raw_track_info_t *trti, const int num)
{
    int ret = -1;

    for (int i = (num - 1); i >= 0; i--)
        if (trti[i].point == 0xa2) {
            ret = i;
            break;
        }

    return ret;
}

static int
find_specific_track(const raw_track_info_t *trti, const int num, const int track)
{
    int ret = -1;

    if ((track >= 1) && (track <= 99)) {
        for (int i = (num - 1); i >= 0; i--)
            if (trti[i].point == track) {
                ret = i;
                break;
            }
    }

    return ret;
}

static int
read_toc_normal(const cdrom_t *dev, unsigned char *b,
                unsigned char start_track, const int msf,
                const int sony)
{
    uint8_t                 rti[65536]  = { 0 };
    uint8_t                 prti[65536] = { 0 };
    const raw_track_info_t *trti        = (raw_track_info_t *) rti;
    raw_track_info_t *      tprti       = (raw_track_info_t *) prti;
    int                     num         = 0;
    int                     len         = 4;
    int                     t           = -1;

    if ((dev->is_bcd || dev->is_chinon) && (start_track < 0xa0))
        start_track = bcd2bin(start_track);

    cdrom_log(dev->log, "read_toc_normal(%016" PRIXPTR ", %016" PRIXPTR ", %02X, %i, %i)\n",
              (uintptr_t) dev, (uintptr_t) b, start_track, msf, sony);

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    if (num > 0) {
        int j = 0;
        for (int i = 0; i < num; i++) {
            if ((trti[i].point >= 0x01) && (trti[i].point <= 0x63)) {
                tprti[j] = trti[i];
                if ((t == -1) && (tprti[j].point >= start_track))
                    t = j;
                cdrom_log(dev->log, "Sorted %03i = Unsorted %03i\n", j, i);
                j++;
            }
        }

        /* Bytes 2 and 3 = Number of first and last tracks found before lead out */
        b[2] = tprti[0].point;
        b[3] = tprti[j - 1].point;

        for (int i = (num - 1); i >= 0; i--) {
            if (trti[i].point == 0xa2) {
                tprti[j] = trti[i];
                tprti[j].point = 0xaa;
                if ((t == -1) && (tprti[j].point >= start_track))
                    t = j;
                cdrom_log(dev->log, "Sorted %03i = Unsorted %03i\n", j, i);
                j++;
                break;
            }
        }

        if (t != -1)  for (int i = t; i < j; i++) {
#ifdef ENABLE_CDROM_LOG
            uint8_t *c = &(b[len]);
#endif

            if (!sony)
                b[len++] = 0;                /* Reserved */
            b[len++] = tprti[i].adr_ctl; /* ADR/CTL */
            if ((dev->is_bcd || dev->is_chinon) && (tprti[i].point >= 1) &&
                (tprti[i].point <= 99))
                b[len++] = bin2bcd(tprti[i].point);   /* Track number */
            else
                b[len++] = tprti[i].point;   /* Track number */
            if (!sony)
                b[len++] = 0;                /* Reserved */

            if (msf) {
                b[len++] = 0;

                /* NEC CDR-260 speaks BCD. */
                if (dev->is_bcd) {
                    int m = tprti[i].pm;
                    int s = tprti[i].ps;
                    int f = tprti[i].pf;
                    msf_to_bcd(&m, &s, &f);
                    b[len++] = m;
                    b[len++] = s;
                    b[len++] = f;
                } else {
                    b[len++] = tprti[i].pm;
                    b[len++] = tprti[i].ps;
                    b[len++] = tprti[i].pf;
                }
            } else {
                const uint32_t temp = MSFtoLBA(tprti[i].pm, tprti[i].ps,
                                               tprti[i].pf) - 150;

                b[len++] = temp >> 24;
                b[len++] = temp >> 16;
                b[len++] = temp >> 8;
                b[len++] = temp;
            }

#ifdef ENABLE_CDROM_LOG
            cdrom_log(dev->log, "Track %02X: %02X %02X %02X %02X %02X %02X %02X %02X\n",
                      i, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7]);
#endif
        }
    } else
        b[2] = b[3] = 0;

    return len;
}

static int
read_toc_session(const cdrom_t *dev, unsigned char *b, const int msf)
{
    uint8_t                 rti[65536] = { 0 };
    const raw_track_info_t *t          = (raw_track_info_t *) rti;
    const raw_track_info_t *first      = NULL;
    int                     num        = 0;
    int                     len        = 4;
    uint8_t                 ft         = 0;

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    /* Bytes 2 and 3 = Number of first and last sessions */
    read_toc_identify_sessions((raw_track_info_t *) rti, num, b);

    cdrom_log(dev->log, "read_toc_session(%016" PRIXPTR ", %016" PRIXPTR ", %i)\n",
              (uintptr_t) dev, (uintptr_t) b, msf);

    if (num != 0) {
        for (int i = 0; i < num; i++) {
            if ((t[i].session == b[3]) && (t[i].point == 0xa0)) {
                first = &(t[i]);
                break;
            }
        }

        if (first != NULL) {
            b[len++] = 0x00;
            b[len++] = first->adr_ctl;
            ft = first->pm;
            if ((dev->is_bcd || dev->is_chinon) && (ft >= 1) && (ft <= 99))
                b[len++] = bin2bcd(ft);
            else
                b[len++] = ft;
            b[len++] = 0x00;

            first = NULL;
            for (int i = 0; i < num; i++) {
                if ((t[i].session == b[3]) && (t[i].point == ft)) {
                    first = &(t[i]);
                    break;
                }
            }

            if (first != NULL) {
                if (msf) {
                    b[len++] = 0x00;

                    /* NEC CDR-260 speaks BCD. */
                    if (dev->is_bcd) {
                        int m = first->pm;
                        int s = first->ps;
                        int f = first->pf;

                        msf_to_bcd(&m, &s, &f);

                        b[len++] = m;
                        b[len++] = s;
                        b[len++] = f;
                    } else {
                        b[len++] = first->pm;
                        b[len++] = first->ps;
                        b[len++] = first->pf;
                    }
                } else {
                    const uint32_t temp = MSFtoLBA(first->pm, first->ps,
                                                   first->pf) - 150;

                    b[len++] = temp >> 24;
                    b[len++] = temp >> 16;
                    b[len++] = temp >> 8;
                    b[len++] = temp;
                }
            } else {
                memset(&(b[len]), 0x00, 4);
                len += 4;
            }
        } else {
            memset(&(b[len]), 0x00, 8);
            len += 8;
        }
    } else {
        memset(&(b[len]), 0x00, 8);
        len += 8;
    }

    return len;
}

static int
read_toc_raw(const cdrom_t *dev, unsigned char *b, const unsigned char start_track)
{
    uint8_t                 rti[65536] = { 0 };
    const raw_track_info_t *t          = (raw_track_info_t *) rti;
    int                     num        = 0;
    int                     len        = 4;

    cdrom_log(dev->log, "read_toc_raw(%016" PRIXPTR ", %016" PRIXPTR ", %02X)\n",
              (uintptr_t) dev, (uintptr_t) b, start_track);

    if ((dev != NULL) && (dev->ops != NULL) && (dev->ops->get_raw_track_info != NULL))
        dev->ops->get_raw_track_info(dev->local, &num, rti);

    /* Bytes 2 and 3 = Number of first and last sessions */
    read_toc_identify_sessions((raw_track_info_t *) rti, num, b);

    if (num != 0)  for (int i = 0; i < num; i++)
        if (t[i].session >= start_track) {
            unsigned char *e = &b[len];
            memcpy(e, &(t[i]), 11);

            if ((dev->is_bcd || dev->is_chinon) && (e[3] >= 1) && (e[3] <= 99))
                e[3] = bin2bcd(e[3]);

            if (dev->is_bcd)  for (int j = 0; j < 3; j++) {
                e[4 + j] = bin2bcd(e[4 + j]);
                e[8 + j] = bin2bcd(e[8 + j]);
            }

            len += 11;
        }

    return len;
}

static int
track_type_is_valid(UNUSED(const cdrom_t *dev), const int type, const int flags, const int audio,
                    const int mode2)
{
    if (!(flags & 0x70) && (flags & 0xf8)) { /* 0x08/0x80/0x88 are illegal modes */
        cdrom_log(dev->log, "[Any Mode] 0x08/0x80/0x88 are illegal modes\n");
        return 0;
    }

    if ((type != 1) && !audio) {
        if ((flags & 0x06) == 0x06) {
            cdrom_log(dev->log, "[Any Data Mode] Invalid error flags\n");
            return 0;
        }

        if (((flags & 0x700) == 0x300) || ((flags & 0x700) > 0x400)) {
            cdrom_log(dev->log, "[Any Data Mode] Invalid subchannel data flags (%02X)\n",
                      flags & 0x700);
            return 0;
        }

        if ((flags & 0x18) == 0x08) { /* EDC/ECC without user data is an illegal mode */
            cdrom_log(dev->log, "[Any Data Mode] EDC/ECC without user data is an "
                      "illegal mode\n");
            return 0;
        }

        if (((flags & 0xf0) == 0x90) || ((flags & 0xf0) == 0xc0)) { /* 0x90/0x98/0xC0/0xC8 are illegal modes */
            cdrom_log(dev->log, "[Any Data Mode] 0x90/0x98/0xC0/0xC8 are illegal modes\n");
            return 0;
        }

        if (((type > 3) && (type != 8)) || (mode2 && (mode2 & 0x03))) {
            if ((flags & 0xf0) == 0x30) { /* 0x30/0x38 are illegal modes */
                cdrom_log(dev->log, "[Any XA Mode 2] 0x30/0x38 are illegal modes\n");
                return 0;
            }
            if (((flags & 0xf0) == 0xb0) || ((flags & 0xf0) == 0xd0)) { /* 0xBx and 0xDx are illegal modes */
                cdrom_log(dev->log, "[Any XA Mode 2] 0xBx and 0xDx are illegal modes\n");
                return 0;
            }
        }
    }

    return 1;
}

static int
read_audio(cdrom_t *dev, const uint32_t lba, const int cdrom_sector_flags, uint8_t *b)
{
    const int ret = read_data(dev, lba, 0);

    if ((cdrom_sector_flags & 0xf8) != 0) {
        memcpy(b, dev->raw_buffer[dev->cur_buf], 2352);
        dev->cdrom_sector_size = 2352;
    } else
        dev->cdrom_sector_size = 0;

    return ret;
}


static void
process_mode1(cdrom_t *dev, const int cdrom_sector_flags, uint8_t *b)
{
    dev->cdrom_sector_size = 0;

    if (cdrom_sector_flags & 0x80) {
        /* Sync */
        cdrom_log(dev->log, "[Mode 1] Sync\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf], 12);
        dev->cdrom_sector_size += 12;
        b += 12;
    }

    if (cdrom_sector_flags & 0x20) {
        /* Header */
        cdrom_log(dev->log, "[Mode 1] Header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 12, 4);
        dev->cdrom_sector_size += 4;
        b += 4;
    }

    if (cdrom_sector_flags & 0x40) {
        /* Sub-header */
        if (!(cdrom_sector_flags & 0x10)) {
            /* No user data */
            cdrom_log(dev->log, "[Mode 1] Sub-header\n");
            memcpy(b, dev->raw_buffer[dev->cur_buf] + 16, 8);
            dev->cdrom_sector_size += 8;
            b += 8;
        }
    }

    if (cdrom_sector_flags & 0x10) {
        /* User data */
        cdrom_log(dev->log, "[Mode 1] User data\n");
        if (mult > 1) {
            memcpy(b, dev->raw_buffer[dev->cur_buf] + 16 +
                   (part * dev->sector_size), dev->sector_size);
            dev->cdrom_sector_size += dev->sector_size;
            b += dev->sector_size;
        } else {
            memcpy(b, dev->raw_buffer[dev->cur_buf] + 16, 2048);
            dev->cdrom_sector_size += 2048;
            b += 2048;
        }
    }

    if (cdrom_sector_flags & 0x08) {
        /* EDC/ECC */
        cdrom_log(dev->log, "[Mode 1] EDC/ECC\n");
        add_edc_ecc(dev);
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 2064, (288 - ecc_diff));
        dev->cdrom_sector_size += (288 - ecc_diff);
    }
}

static void
process_mode2_non_xa(cdrom_t *dev, const int cdrom_sector_flags,
                     uint8_t *b)
{
    dev->cdrom_sector_size = 0;

    if (cdrom_sector_flags & 0x80) {
        /* Sync */
        cdrom_log(dev->log, "[Mode 2 Formless] Sync\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf], 12);
        dev->cdrom_sector_size += 12;
        b += 12;
    }

    if (cdrom_sector_flags & 0x20) {
        /* Header */
        cdrom_log(dev->log, "[Mode 2 Formless] Header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 12, 4);
        dev->cdrom_sector_size += 4;
        b += 4;
    }

    /* Mode 1 sector, expected type is 1 type. */
    if (cdrom_sector_flags & 0x40) {
        /* Sub-header */
        cdrom_log(dev->log, "[Mode 2 Formless] Sub-header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 16, 8);
        dev->cdrom_sector_size += 8;
        b += 8;
    }

    if (cdrom_sector_flags & 0x10) {
        /* User data */
        cdrom_log(dev->log, "[Mode 2 Formless] User data\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 24, (2336 - ecc_diff));
        dev->cdrom_sector_size += (2336 - ecc_diff);
    }
}

static void
process_mode2_xa_form1(cdrom_t *dev, const int cdrom_sector_flags,
                       uint8_t *b)
{
    dev->cdrom_sector_size = 0;

    if (cdrom_sector_flags & 0x80) {
        /* Sync */
        cdrom_log(dev->log, "[XA Mode 2 Form 1] Sync\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf], 12);
        dev->cdrom_sector_size += 12;
        b += 12;
    }

    if (cdrom_sector_flags & 0x20) {
        /* Header */
        cdrom_log(dev->log, "[XA Mode 2 Form 1] Header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 12, 4);
        dev->cdrom_sector_size += 4;
        b += 4;
    }

    if (cdrom_sector_flags & 0x40) {
        /* Sub-header */
        cdrom_log(dev->log, "[XA Mode 2 Form 1] Sub-header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 16, 8);
        dev->cdrom_sector_size += 8;
        b += 8;
    }

    if (cdrom_sector_flags & 0x10) {
        /* User data */
        cdrom_log(dev->log, "[XA Mode 2 Form 1] User data\n");
        if (mult > 1) {
            memcpy(b, dev->raw_buffer[dev->cur_buf] + 24 +
                   (part * dev->sector_size), dev->sector_size);
            dev->cdrom_sector_size += dev->sector_size;
            b += dev->sector_size;
        } else {
            memcpy(b, dev->raw_buffer[dev->cur_buf] + 24, 2048);
            dev->cdrom_sector_size += 2048;
            b += 2048;
        }
    }

    if (cdrom_sector_flags & 0x08) {
        /* EDC/ECC */
        cdrom_log(dev->log, "[XA Mode 2 Form 1] EDC/ECC\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 2072, (280 - ecc_diff));
        dev->cdrom_sector_size += (280 - ecc_diff);
    }
}

static void
process_mode2_xa_form2(cdrom_t *dev, const int cdrom_sector_flags,
                       uint8_t *b)
{
    dev->cdrom_sector_size = 0;

    if (cdrom_sector_flags & 0x80) {
        /* Sync */
        cdrom_log(dev->log, "[XA Mode 2 Form 2] Sync\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf], 12);
        dev->cdrom_sector_size += 12;
        b += 12;
    }

    if (cdrom_sector_flags & 0x20) {
        /* Header */
        cdrom_log(dev->log, "[XA Mode 2 Form 2] Header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 12, 4);
        dev->cdrom_sector_size += 4;
        b += 4;
    }

    if (cdrom_sector_flags & 0x40) {
        /* Sub-header */
        cdrom_log(dev->log, "[XA Mode 2 Form 2] Sub-header\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 16, 8);
        dev->cdrom_sector_size += 8;
        b += 8;
    }

    if (cdrom_sector_flags & 0x10) {
        /* User data */
        cdrom_log(dev->log, "[XA Mode 2 Form 2] User data\n");
        memcpy(b, dev->raw_buffer[dev->cur_buf] + 24,
               (2328 - ecc_diff));
        dev->cdrom_sector_size += (2328 - ecc_diff);
    }
}

static void
process_c2(cdrom_t *dev, const int cdrom_sector_flags, uint8_t *b)
{
    if ((cdrom_sector_flags & 0x06) == 0x02) {
        /* Add error flags. */
        cdrom_log(dev->log, "Error flags\n");
        memcpy(b + dev->cdrom_sector_size, dev->extra_buffer, 294);
        dev->cdrom_sector_size += 294;
    } else if ((cdrom_sector_flags & 0x06) == 0x04) {
        /* Add error flags. */
        cdrom_log(dev->log, "Full error flags\n");
        memcpy(b + dev->cdrom_sector_size, dev->extra_buffer, 296);
        dev->cdrom_sector_size += 296;
    }
}

static void
process_c2_and_subch(cdrom_t *dev, const int cdrom_sector_flags,
                      uint8_t *b)
{
     if (dev->c2_first)
         process_c2(dev, cdrom_sector_flags, b);

     if ((cdrom_sector_flags & 0x700) == 0x100) {
         cdrom_log(dev->log, "Raw subchannel data\n");
         memcpy(b + dev->cdrom_sector_size, dev->raw_buffer[dev->cur_buf] +
                2352, 96);
         dev->cdrom_sector_size += 96;
     } else if ((cdrom_sector_flags & 0x700) == 0x200) {
         uint8_t deinterleaved_subch[96] = { };
         cdrom_log(dev->log, "Q subchannel data\n");
         cdrom_deinterleave_subch(deinterleaved_subch,
                                  dev->raw_buffer[dev->cur_buf] + 2352);
         bool p_bit = !!deinterleaved_subch[0]; // all P bits in a subchannel are either 0 or 1.
         memcpy(b + dev->cdrom_sector_size, deinterleaved_subch + 12, 12);
         *(b + dev->cdrom_sector_size + 12) = 0;
         *(b + dev->cdrom_sector_size + 13) = 0;
         *(b + dev->cdrom_sector_size + 14) = 0;
         *(b + dev->cdrom_sector_size + 15) = ((uint8_t)p_bit) << 7;
         dev->cdrom_sector_size += 16;
     } else if ((cdrom_sector_flags & 0x700) == 0x400) {
         cdrom_log(dev->log, "R/W subchannel data\n");
         cdrom_deinterleave_subch(b + dev->cdrom_sector_size,
                                  dev->raw_buffer[dev->cur_buf] + 2352);
         dev->cdrom_sector_size += 96;
     }

     if (!dev->c2_first)
         process_c2(dev, cdrom_sector_flags, b);
}

static void
cdrom_drive_reset(cdrom_t *dev)
{
    dev->priv          = NULL;
    dev->insert        = NULL;
    dev->close         = NULL;
    dev->get_volume    = NULL;
    dev->get_channel   = NULL;

    dev->cached_sector = -1;
    dev->subc_sector = -1;
    dev->audio_handed = 0;

    dev->dpm_angle = -1.0;

    if (cdrom_is_generic(dev->type))
        dev->real_speed  = dev->speed;
    else
        dev->real_speed  = cdrom_get_speed(dev->type);
    dev->disc_speed = 0;
}

static void
cdrom_unload(cdrom_t *dev)
{
    if (dev->log != NULL) {
        cdrom_log(dev->log, "CDROM: cdrom_unload(%s)\n", dev->image_path);
    }

    dev->cd_status     = CD_STATUS_EMPTY;

    dev->cached_sector = -1;
    dev->subc_sector = -1;
    dev->pos_q_valid = 0;
    dev->audio_handed = 0;
    __atomic_add_fetch(&dev->audio_gen, 1, __ATOMIC_RELEASE);

    dev->dpm_angle = -1.0;

    if (dev->local != NULL) {
        dev->ops->close(dev->local);
        dev->local = NULL;
    }

    dev->ops         = NULL;
    dev->media_type  = CDROM_MEDIA_CD_ROM;
    dev->dvd_ram     = 0;
    dev->dvd_ram_wp  = 0;
}

#ifdef ENABLE_CDROM_LOG
static void
cdrom_toc_dump(cdrom_t *dev)
{
    uint8_t     b[65536] = { 0 };
    int         len      = cdrom_read_toc(dev, b, CD_TOC_RAW, 0, 0, 65536);
    const char *fn2      = "toc_cue.dmp";
    FILE *      fp        = fopen(fn2, "wb");
    fwrite(b, 1, len, fp);
    fflush(fp);
    fclose(fp);
    cdrom_log(dev->log, "Written TOC of %i bytes to %s\n", len, fn2);

    memset(b, 0x00, 65536);
    len      = cdrom_read_toc(dev, b, CD_TOC_NORMAL, 0, 0, 65536);
    fn2      = "toc_cue_cooked.dmp";
    fp        = fopen(fn2, "wb");
    fwrite(b, 1, len, fp);
    fflush(fp);
    fclose(fp);
    cdrom_log(dev->log, "Written cooked TOC of %i bytes to %s\n", len, fn2);

    memset(b, 0x00, 65536);
    len      = cdrom_read_toc(dev, b, CD_TOC_SESSION, 0, 0, 65536);
    fn2      = "toc_cue_session.dmp";
    fp        = fopen(fn2, "wb");
    fwrite(b, 1, len, fp);
    fflush(fp);
    fclose(fp);
    cdrom_log(dev->log, "Written session TOC of %i bytes to %s\n", len, fn2);
}
#endif

#ifndef IS_TEST
/* Reset the CD-ROM Interface, whichever one that is. */
void
cdrom_interface_reset(void)
{
    /* On a Tandy VIS machine, add the Mitsumi controller; it has no ISA slots
       for another one, and that one would clash with it at 0x310. */
    if (machines[machine].init == machine_at_tandy_vis_init)
        device_add(&mitsumi_cdrom_vis_device);
    /* If we have a valid controller, add its device. */
    else  if ((cdrom_interface_current > 0) &&
             controllers[cdrom_interface_current].device)
        device_add(controllers[cdrom_interface_current].device);

    /* Mitsumi drives no card took go to the parallel port BackPacks. */
    lpt_bpmcd_attach_drives();
}

const char *
cdrom_interface_get_internal_name(const int cdinterface)
{
    return device_get_internal_name(controllers[cdinterface].device);
}

int
cdrom_interface_get_from_internal_name(const char *s)
{
    int c = 0;

    while (controllers[c].device != NULL) {
        if (!strcmp(controllers[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

const device_t *
cdrom_interface_get_device(const int cdinterface)
{
    return (controllers[cdinterface].device);
}

int
cdrom_interface_has_config(const int cdinterface)
{
    const device_t *dev = cdrom_interface_get_device(cdinterface);

    if (dev == NULL)
        return 0;

    if (!device_has_config(dev))
        return 0;

    return 1;
}

int
cdrom_interface_get_flags(const int cdinterface)
{
    return (controllers[cdinterface].device->flags);
}

int
cdrom_interface_available(const int cdinterface)
{
    return (device_available(controllers[cdinterface].device));
}

int
cdrom_interface_hidden(const int cdinterface)
{
    if (cdinterface <= 0)
        return 0;
    const device_t *dev = cdrom_interface_get_device(cdinterface);
    /* These two controllers model circuitry embedded in Sound Blaster
       cards.  Keep them loadable for old configurations, but do not offer
       them as separate add-in controllers in the UI. */
    return (dev == &mke_cdrom_device) || (dev == &sony_creative_device);
}

int
cdrom_interface_has_owner(const int i)
{
    return (i >= 0 && i < CDROM_NUM && cdrom[i].interface_owner != NULL);
}

void
cdrom_interface_owner_get(const int i, const void **device, int *instance)
{
    *device   = (i >= 0 && i < CDROM_NUM) ? (const void *) cdrom[i].interface_owner : NULL;
    *instance = (i >= 0 && i < CDROM_NUM) ? cdrom[i].interface_owner_instance : 0;
}
#endif

char *
cdrom_get_vendor(const int type)
{
    return (char *) cdrom_drive_types[type].vendor;
}

void
cdrom_get_model(const int type, char *name, const int id)
{
    if (!strcmp(cdrom_drive_types[type].vendor, EMU_NAME))
        sprintf(name, "%s%02i", cdrom_drive_types[type].model, id);
    else
        sprintf(name, "%s", cdrom_drive_types[type].model);
}

char *
cdrom_get_inquiry_vendor(const int type)
{
    if (cdrom_drive_types[type].inquiry_vendor != NULL)
        return (char *) cdrom_drive_types[type].inquiry_vendor;

    return (char *) cdrom_drive_types[type].vendor;
}

void
cdrom_get_inquiry_model(const int type, char *name, const int id)
{
    if (cdrom_drive_types[type].inquiry_model != NULL) {
        sprintf(name, "%s", cdrom_drive_types[type].inquiry_model);
        return;
    }

    cdrom_get_model(type, name, id);
}

char *
cdrom_get_revision(const int type)
{
    return (char *) cdrom_drive_types[type].revision;
}

int
cdrom_get_scsi_std(const int type)
{
    return cdrom_drive_types[type].scsi_std;
}

int
cdrom_is_early(const int type)
{
    return (cdrom_drive_types[type].scsi_std == 1);
}

int
cdrom_is_legacy_atapi(const int type)
{
    return cdrom_drive_types[type].legacy_atapi;
}

/**
 * @brief A drive type's read speed for a disc type.
 *
 * @param type  The drive type, an index in cdrom_drive_types[].
 * @param media The disc type, CDROM_MEDIA_*.
 * @return The speed, 0 if the drive does not read the disc, -1 if the user picks the speed.
 */
static int
cdrom_get_media_read_speed(const int type, const int media)
{
    return cdrom_drive_types[type].media[media].read;
}

int
cdrom_reads_media(const int type, const int media)
{
    return (cdrom_get_media_read_speed(type, media) != 0);
}

int
cdrom_is_dvd(const int type)
{
    return cdrom_reads_media(type, CDROM_MEDIA_DVD_ROM);
}

int
cdrom_is_hd_dvd(const int type)
{
    return cdrom_reads_media(type, CDROM_MEDIA_HDDVD_ROM);
}

int
cdrom_is_bd(const int type)
{
    return cdrom_reads_media(type, CDROM_MEDIA_BD_ROM);
}

int
cdrom_is_generic(const int type)
{
    return (cdrom_get_media_read_speed(type, CDROM_MEDIA_CD_ROM) == -1);
}

int
cdrom_is_caddy(const int type)
{
    return cdrom_drive_types[type].caddy;
}

/** @return The CD read speed, -1 if the user picks it. */
int
cdrom_get_speed(const int type)
{
    return cdrom_get_media_read_speed(type, CDROM_MEDIA_CD_ROM);
}

/** @return The DVD-ROM read speed, 0 if the drive reads no DVD, -1 if the user picks it. */
int
cdrom_get_dvd_speed(const int type)
{
    return cdrom_get_media_read_speed(type, CDROM_MEDIA_DVD_ROM);
}

/**
 * @return The Blu-ray read speed, else the HD DVD one; 0 if the drive reads neither,
 *         -1 if the user picks it.
 */
int
cdrom_get_hd_speed(const int type)
{
    const int bd = cdrom_get_media_read_speed(type, CDROM_MEDIA_BD_ROM);

    return (bd != 0) ? bd : cdrom_get_media_read_speed(type, CDROM_MEDIA_HDDVD_ROM);
}

/**
 * @brief The read speed of the disc in the drive.
 *
 * A disc the drive does not read, taken with the capacity restriction off,
 * goes at the speed of the closest type the drive reads.
 *
 * @return The speed, 0 if the drive reads nothing close, -1 if the user picks it.
 */
static int
cdrom_get_disc_read_speed(const cdrom_t *dev)
{
    int speed = cdrom_get_media_read_speed(dev->type, dev->media_type);

    if (speed == 0) {
        switch (dev->media_type) {
            case CDROM_MEDIA_CD_R:
            case CDROM_MEDIA_CD_RW:
                speed = cdrom_get_media_read_speed(dev->type, CDROM_MEDIA_CD_ROM);
                break;
            case CDROM_MEDIA_DVD_RAM:
                speed = cdrom_get_media_read_speed(dev->type, CDROM_MEDIA_DVD_ROM);
                break;
            case CDROM_MEDIA_HDDVD_ROM:
                speed = cdrom_get_media_read_speed(dev->type, CDROM_MEDIA_BD_ROM);
                break;
            case CDROM_MEDIA_BD_ROM:
                speed = cdrom_get_media_read_speed(dev->type, CDROM_MEDIA_HDDVD_ROM);
                break;
            default:
                break;
        }
    }

    return speed;
}

/** @brief Whether a drive type writes DVD-RAM discs, not only reads them. */
int
cdrom_writes_dvdram(const int type)
{
    return cdrom_drive_types[type].media[CDROM_MEDIA_DVD_RAM].write != 0;
}

/** @brief The speed a drive writes a DVD-RAM disc at. */
int
cdrom_get_dvdram_write_speed(const cdrom_t *dev)
{
    const int speed = cdrom_drive_types[dev->type].media[CDROM_MEDIA_DVD_RAM].write;

    /* With the speed left to the user, as reading, but no faster than 5x discs take. */
    return (speed > 0) ? speed : MIN(cdrom_get_active_speed(dev), 5);
}

/** @brief Whether the disc in the drive is a DVD-RAM the drive can write to. */
int
cdrom_dvdram_writable(const cdrom_t *dev)
{
    return dev->dvd_ram && !dev->dvd_ram_wp && cdrom_writes_dvdram(dev->type) &&
           (dev->ops != NULL) && (dev->ops->write_blocks != NULL);
}

/** @brief Writes 2048-byte blocks to a DVD-RAM disc; 0, or -1 on failure. */
int
cdrom_dvdram_write(cdrom_t *dev, const uint8_t *buffer, const uint32_t lba, const uint32_t count)
{
    /* The drive may hold one of them in its read cache. */
    dev->cached_sector = -1;

    if (!cdrom_dvdram_writable(dev))
        return -1;

    return dev->ops->write_blocks(dev->local, buffer, lba, count);
}

/** @brief SYNCHRONIZE CACHE for a DVD-RAM disc; 0, or -1 on failure. */
int
cdrom_dvdram_flush(const cdrom_t *dev)
{
    if (!cdrom_dvdram_writable(dev) || (dev->ops->flush == NULL))
        return 0;

    return dev->ops->flush(dev->local);
}

static void
cdrom_put_be32(uint8_t *b, const uint32_t val)
{
    b[0] = (val >> 24) & 0xff;
    b[1] = (val >> 16) & 0xff;
    b[2] = (val >> 8) & 0xff;
    b[3] = val & 0xff;
}

/**
 * @brief The READ FORMAT CAPACITIES data of a DVD-RAM recorder.
 * @return Its length in bytes.
 */
int
cdrom_dvdram_format_capacities(const cdrom_t *dev, uint8_t *b)
{
    const uint32_t blocks = dev->dvd_ram ? (dev->cdrom_capacity + 1) : DVDRAM_BLOCKS_4_7GB;

    memset(b, 0x00, 20);

    /* Formatted disc, or the largest there is without one the drive can format. */
    b[3]  = dev->dvd_ram ? 16 : 8;
    cdrom_put_be32(&(b[4]), blocks);
    b[8]  = dev->dvd_ram ? 0x02 : 0x03;
    b[10] = COOKED_SECTOR_SIZE >> 8;

    if (!dev->dvd_ram)
        return 12;

    /* Full format (type 00h) to the same size. */
    cdrom_put_be32(&(b[12]), blocks);
    b[18] = COOKED_SECTOR_SIZE >> 8;

    return 20;
}

/* The most the drive does with the disc in it, counted in that disc's own 1x. */
int
cdrom_get_full_speed(const cdrom_t *dev)
{
    const int speed = cdrom_get_disc_read_speed(dev);

    switch (dev->cd_status) {
        case CD_STATUS_DVD:
            if (speed == -1)
                return (dev->dvd_speed > 0) ? dev->dvd_speed : dev->speed;
            if (speed != 0)
                return speed;
            break;
        case CD_STATUS_HDDVD:
        case CD_STATUS_BLURAY:
            if (speed == -1)
                return (dev->hd_speed > 0) ? dev->hd_speed : 1;
            if (speed != 0)
                return speed;
            break;
        case CD_STATUS_DATA_ONLY:
        case CD_STATUS_PAUSED:
        case CD_STATUS_PLAYING:
        case CD_STATUS_STOPPED:
        case CD_STATUS_PLAYING_COMPLETED:
        case CD_STATUS_HOLD:
            /* A CD-R or CD-RW the drive reads slower than a pressed CD. */
            if ((speed > 0) && (speed < cdrom_get_speed(dev->type)))
                return speed;
            break;
        default:
            break;
    }
    if (cdrom_get_speed(dev->type) == -1)
        return dev->speed;
    return cdrom_get_speed(dev->type);
}

/* Returns the speed that should be used for transfer-rate calculations
   given the currently inserted media. */
int
cdrom_get_active_speed(const cdrom_t *dev)
{
    const int full = cdrom_get_full_speed(dev);

    switch (dev->cd_status) {
        case CD_STATUS_DVD:
        case CD_STATUS_HDDVD:
        case CD_STATUS_BLURAY:
            return (dev->disc_speed > 0) ? MIN(dev->disc_speed, full) : full;
        default:
            break;
    }

    /* A CD-R or CD-RW the drive reads slower than a pressed CD. */
    const int cd = (cdrom_get_speed(dev->type) == -1) ? dev->speed : cdrom_get_speed(dev->type);
    return (full < cd) ? MIN(dev->cur_speed, full) : full;
}

int
cdrom_get_inquiry_len(const int type)
{
    return cdrom_drive_types[type].inquiry_len;
}

int
cdrom_get_transfer_max(const int type, const int mode)
{
    return cdrom_drive_types[type].transfer_max[mode];
}

int
cdrom_has_dma(const int type)
{
    return (cdrom_drive_types[type].transfer_max[2] != -1);
}

int
cdrom_get_type_count(void)
{
    int count = 0;

    while (1) {
        if (strlen(cdrom_drive_types[count].vendor) == 0)
            break;
        else
            count++;
    }

    return count;
}

void
cdrom_generate_name_mke(const int type, char *name)
{
    char  elements[2][512] = { 0 };

    memcpy(elements[0], cdrom_drive_types[type].model,
           strlen(cdrom_drive_types[type].model) + 1);
    char *s = strstr(elements[0], "  ");
    if (s != NULL)
        s[0] = 0x00;

    memcpy(elements[1], cdrom_drive_types[type].revision,
           strlen(cdrom_drive_types[type].revision) + 1);
    s = strstr(elements[1], " ");
    if (s != NULL)
        s[0] = 0x00;

    sprintf(name, "%s%s", elements[0], elements[1]);
}

void
cdrom_get_identify_model(const int type, char *name, const int id)
{
    char  elements[3][512] = { 0 };

    if (cdrom_drive_types[type].identify_model != NULL) {
        sprintf(name, "%s", cdrom_drive_types[type].identify_model);
        return;
    }

    memcpy(elements[0], cdrom_drive_types[type].vendor,
           strlen(cdrom_drive_types[type].vendor) + 1);

    memcpy(elements[1], cdrom_drive_types[type].model,
           strlen(cdrom_drive_types[type].model) + 1);

    memcpy(elements[2], cdrom_drive_types[type].bios_name,
           strlen(cdrom_drive_types[type].bios_name) + 1);

    char *s = strstr(elements[1], "  ");

    if (s != NULL)
        s[0] = 0x00;

    else if (!strcmp(cdrom_drive_types[type].bios_name, ""))
        if (!strcmp(cdrom_drive_types[type].vendor, EMU_NAME))
             sprintf(name, "%s%02i", elements[1], id);
        else if (!strcmp(cdrom_drive_types[type].vendor, "ASUS"))
            sprintf(name, "%s    %s", elements[0], elements[1]);
        else if (!strcmp(cdrom_drive_types[type].vendor, "NEC"))
            sprintf(name, "%s                 %s", elements[0], elements[1]);
        else if (!strcmp(cdrom_drive_types[type].vendor, "LITEON"))
            sprintf(name, "%s", elements[1]);
        else
            sprintf(name, "%s %s", elements[0], elements[1]);
    else
        sprintf(name, "%s", elements[2]);

}

void
cdrom_get_name(const int type, char *name)
{
    char n[2048] = { 0 };

    cdrom_generate_name(type, n, 0);

    if (cdrom_drive_types[type].bus_type == BUS_TYPE_SCSI)
        sprintf(name, "[SCSI-%i] %s", cdrom_drive_types[type].scsi_std, n);
    else
        sprintf(name, "%s", n);
}

char *
cdrom_get_internal_name(const int type)
{
    return (char *) cdrom_drive_types[type].internal_name;
}

int
cdrom_get_from_internal_name(const char *s)
{
    int  c       = 0;
    int  found   = 0;

    while (strlen(cdrom_drive_types[c].internal_name) > 0) {
        if (!strcmp((char *) cdrom_drive_types[c].internal_name, s)) {
            found = 1;
            break;
        }
        c++;
    }

    if (!found)
        c = -1;

    return c;
}

/* TODO: Configuration migration, remove when no longer needed. */
int
cdrom_get_from_name(const char *s)
{
    int  c       = 0;
    int  found   = 0;
    char n[2048] = { 0 };

    if (strcmp(s, "none")) {
        while (strlen(cdrom_drive_types[c].internal_name) > 0) {
            memset(n, 0x00, 2048);
            cdrom_generate_name(c, n, 1);
            /* Special case some names. */
            if ((!strcmp(s, "BEIGE_CD-ROM_1.00") && !strcmp(n, "Beige_CD_3.50")) ||
                (!strcmp(s, "TEAC_CD_532E_2.0A") && !strcmp(n, "TEAC_CD-532E_2.0A")) ||
                !strcmp(n, s)) {
                found = 1;
                break;
            }
            c++;
        }
    }

    if (!found) {
#ifndef IS_TEST
        if (strcmp(s, "none") != 0)
            warning("WARNING: CD-ROM \"%s\" not found - contact Beige support\n", s);
#endif
        c = -1;
    }

    return c;
}

void
cdrom_set_type(const int model, const int type)
{
    cdrom[model].type = type;
}

int
cdrom_get_type(const int model)
{
    return cdrom[model].type;
}

int
cdrom_lba_to_msf_accurate(const int lba)
{
    int       pos = lba + 150;
    const int f   = pos % 75;
    pos -= f;
    pos /= 75;
    const int s = pos % 60;
    pos -= s;
    pos /= 60;
    const int m = pos;

    return ((m << 16) | (s << 8) | f);
}

void
cdrom_interleave_subch(uint8_t *d, const uint8_t *s)
{
    memset(d, 0x00, 96);

    for (int i = 0; i < 8 * 12; i++) {
        int smask = 0x80;
        int dmask = 1 << (7 - (i / 12));

        for (int j = 0; j < 8; j++) {
            d[(i % 12) * 8 + j] |= ((*s) & smask) ? dmask : 0;
            smask >>= 1;
        }

        s++;
    }
}

static int
cdrom_dpm_get(const cdrom_t *dev, const uint32_t sector, double *angle, double *density)
{
    int ret = -1;

    if ((dev->ops != NULL) && (dev->ops->get_dpm != NULL) && (dev->local != NULL))
        ret = dev->ops->get_dpm(dev->local, sector, angle, density);

    return ret;
}

/* Emulated time in us. */
static double
cdrom_now_us(void)
{
    return ((double) tsc * 4294967296.0) / (double) TIMER_USEC;
}

int
cdrom_has_dpm(const cdrom_t *dev)
{
    return cdrom_dpm_get(dev, 0, NULL, NULL) >= 0;
}

double
cdrom_dpm_period(cdrom_t *dev, const int num)
{
    double to, density;

    int seek_lba = dev->seek_pos - num;

    if (seek_lba < 0)
        return -1.0;
    if (cdrom_dpm_get(dev, (uint32_t) seek_lba, &to, &density) <= 0)
        return -1.0;

    const double now  = cdrom_now_us();
    double       turn_us_1x;
    int          speed = cdrom_get_active_speed(dev);

    if ((dev->cd_status == CD_STATUS_HDDVD) || (dev->cd_status == CD_STATUS_BLURAY))
        turn_us_1x = 74700.0;
    else if (dev->cd_status == CD_STATUS_DVD)
        turn_us_1x = 104000.0;
    else {
        turn_us_1x = 260000.0;
        speed      = dev->cur_speed;
    }

    const double turn_us = turn_us_1x / (double) MAX(speed, 1);

    /* Rotational latency (in us) to reach seek_lba from current head angle, plus extra turns for long seeks. */
    double seek = 0.0;
    if (dev->seek_diff != 0 && dev->dpm_angle >= 0.0) {
        const double turned = (now > dev->dpm_time)
                            ? ((now - dev->dpm_time) / turn_us) : 0.0;
        const double wait   = to - dev->dpm_angle - turned;

        seek = (wait - floor(wait)) * turn_us;
        if ((seek == 0.0) && (to == dev->dpm_angle))
            seek = turn_us;
        if (dev->seek_diff > DPM_LONG_SEEK)
            seek += DPM_LONG_SEEK_TURNS * turn_us;
    }

    /* Transfer time (in us) for num sectors from seek_lba, scaled by DPM density and drive speed. */
    double transfer = density * turn_us;
    for (int i = 1; i < num; i++) {
        if (cdrom_dpm_get(dev, (uint32_t) (seek_lba + i), NULL, &density) <= 0)
            return -1.0;
        transfer += density * turn_us;
    }

    dev->dpm_angle = fmod(to + transfer / turn_us, 1.0);
    dev->dpm_time  = now + seek + transfer;

    return seek + transfer;
}

double
cdrom_seek_time(const cdrom_t *dev)
{
    uint32_t       diff = dev->seek_diff;
    const double   sd   = (double) (MAX_SEEK - MIN_SEEK);

    if (diff < MIN_SEEK)
        return 0.0;
    if (diff > MAX_SEEK)
        diff = MAX_SEEK;

    diff -= MIN_SEEK;

    return cdrom_get_short_seek(dev) +
           ((cdrom_get_long_seek(dev) * ((double) diff)) / sd);
}

/* Seek time in us to reach the given LBA from the current head position. Call
   before cdrom_seek(), which moves the head position. */
double
cdrom_seek_time_to(cdrom_t *dev, const uint32_t lba)
{
    dev->seek_diff = (lba > dev->seek_pos) ? (lba - dev->seek_pos) : (dev->seek_pos - lba);

    return cdrom_seek_time(dev);
}

/* Playback starts or moves: forget what was handed to the audio thread. */
static void
cdrom_audio_restart(cdrom_t *dev)
{
    dev->cd_buflen     = 0;
    dev->audio_handed  = 0;
    dev->pos_q_valid   = 0;
    __atomic_add_fetch(&dev->audio_gen, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&dev->audio_failed, 0, __ATOMIC_RELAXED);
    /* Once play stops, the position is where it got to, not a sector read
       before it started. */
    dev->cached_sector = -1;
    dev->subc_sector   = -1;
}

void
cdrom_stop(cdrom_t *dev)
{
    /* Only a CD stops: other discs keep their type, and a disc just put in stays new. */
    if (CD_STATUS_IS_AUDIO(dev->cd_status))
        dev->cd_status = CD_STATUS_STOPPED | (dev->cd_status & CD_STATUS_TRANSITION);

    /* Sectors still on their way to the audio thread are not played. */
    __atomic_add_fetch(&dev->audio_gen, 1, __ATOMIC_RELEASE);
}

void
cdrom_seek(cdrom_t *dev, const uint32_t pos, const uint8_t vendor_type)
{
    int      m;
    int      s;
    int      f;
    uint32_t real_pos = pos;

    if (dev == NULL)
        return;

    cdrom_log(dev->log, "Seek to LBA %08X, vendor type = %02x.\n", pos, vendor_type);

    switch (vendor_type) {
        case 0x40:
            m = bcd2bin((pos >> 24) & 0xff);
            s = bcd2bin((pos >> 16) & 0xff);
            f = bcd2bin((pos >> 8) & 0xff);
            real_pos = MSFtoLBA(m, s, f) - 150;
            break;
        case 0x80:
            real_pos = bcd2bin((pos >> 24) & 0xff);
            break;
        default:
            break;
    }

    cdrom_stop(dev);
    cdrom_audio_restart(dev);

    dev->seek_pos      = real_pos;

    dev->cached_sector = -1;
    dev->subc_sector = -1;
}

int
cdrom_has_data(cdrom_t *dev)
{
    int ret = 0;

    if ((dev != NULL) && (dev->ops != NULL) && (dev->ops->has_data != NULL))
        ret = dev->ops->has_data(dev->local);

    return ret;
}

#include <beige/filters.h>

static void
cdrom_audio_deemphasize(int16_t *buffer)
{
    for (int i = 0; i < 588; i++)
        for (int j = 0; j < 2; j++)
            buffer[(i * 2) + j] = deemph_iir(j, buffer[(i * 2) + j]);
}

/* Emulation side, once per sector of emulated time: the next sector to play,
   or -1 if nothing plays. The position, the end of play and a failed read
   all follow emulated time, however late the audio thread runs. */
int32_t
cdrom_audio_advance(cdrom_t *dev, uint32_t *gen)
{
    *gen = dev->audio_gen;

    if (dev->cd_status != CD_STATUS_PLAYING)
        return -1;

    if (__atomic_load_n(&dev->audio_failed, __ATOMIC_ACQUIRE) == (dev->audio_gen + 1)) {
        cdrom_log(dev->log, "Read LBA %08X failed\n", dev->audio_sector);
        __atomic_store_n(&dev->audio_failed, 0, __ATOMIC_RELAXED);
        dev->cd_status    = CD_STATUS_STOPPED;
        return -1;
    }

    if (dev->seek_pos >= dev->cd_end) {
        cdrom_log(dev->log, "Playing completed\n");
        dev->cd_status = CD_STATUS_PLAYING_COMPLETED;
        return -1;
    }

    dev->audio_read   = 1;
    dev->audio_sector = dev->seek_pos;
    dev->audio_handed = 1;

    return (int32_t) dev->seek_pos++;
}

/* Audio thread: read one sector handed over by cdrom_audio_advance() into
   RAW_SECTOR_SIZE / 2 samples. Returns 0 if there is nothing to hear. */
int
cdrom_audio_render(cdrom_t *dev, const int32_t lba, const uint32_t gen, int16_t *output)
{
    uint8_t *raw = dev->audio_raw;
    uint8_t  q[12];

    /* Stopped, moved or ejected since this sector was handed over. */
    if ((gen != __atomic_load_n(&dev->audio_gen, __ATOMIC_ACQUIRE)) || (dev->ops == NULL) ||
        (dev->ops->read_sector == NULL)) {
        memset(output, 0x00, RAW_SECTOR_SIZE);
        return 0;
    }

    const int ret = cdrom_read_disc(dev, raw, (uint32_t) lba);

    if (ret <= 0) {
        cdrom_log(dev->log, "Read LBA %08X failed\n", lba);
        memset(output, 0x00, RAW_SECTOR_SIZE);
        /* No disc stops play; an unreadable sector plays as silence. */
        if (ret == 0)
            __atomic_store_n(&dev->audio_failed, gen + 1, __ATOMIC_RELEASE);
        return 0;
    }

    cdrom_log(dev->log, "Read LBA %08X successful\n", lba);

    cdrom_decode_q(raw, q);
    if (cdrom_q_is_position(q))
        cdrom_audio_publish_q(dev, q, (uint32_t) lba, gen);

    /* Q subchannel data in bit 6: 4-5-6-7-0-1-2-3. */
    if (!dev->sound_on || ((raw[2353] >> 6) & 0x01)) {
        /* Muted, or a data sector: silence. */
        memset(output, 0x00, RAW_SECTOR_SIZE);
        return 0;
    }

    memcpy(output, raw, RAW_SECTOR_SIZE);
    if ((raw[2355] >> 6) & 0x01)
        /* De-emphasize pre-emphasized audio. */
        cdrom_audio_deemphasize(output);

    return 1;
}

/* Both halves at once, for a caller without an audio thread. */
int
cdrom_audio_callback(cdrom_t *dev, int16_t *output, const int len)
{
    int ret = 1;

    while (dev->cd_buflen < len) {
        uint32_t      gen;
        const int32_t lba = cdrom_audio_advance(dev, &gen);

        if (lba < 0) {
            memset(&dev->cd_buffer[dev->cd_buflen], 0x00, (CD_BUF_SIZE - dev->cd_buflen) * 2);
            dev->cd_buflen = len;
            ret            = 0;
            break;
        }

        (void) cdrom_audio_render(dev, lba, gen, &dev->cd_buffer[dev->cd_buflen]);

        if (__atomic_load_n(&dev->audio_failed, __ATOMIC_ACQUIRE)) {
            __atomic_store_n(&dev->audio_failed, 0, __ATOMIC_RELAXED);
            dev->cd_status    = CD_STATUS_STOPPED;
            memset(&dev->cd_buffer[dev->cd_buflen], 0x00, (CD_BUF_SIZE - dev->cd_buflen) * 2);
            dev->cd_buflen = len;
            ret            = 0;
            break;
        }

        dev->cd_buflen += (RAW_SECTOR_SIZE / 2);
    }

    memcpy(output, dev->cd_buffer, len * 2);
    memmove(dev->cd_buffer, &dev->cd_buffer[len], (CD_BUF_SIZE - len) * 2);
    dev->cd_buflen -= len;

    if (!dev->sound_on)
        ret = 0;

    cdrom_log(dev->log, "Audio callback returning %i\n", ret);
    return ret;
}

uint8_t
cdrom_audio_play(cdrom_t *dev, const uint32_t pos, const uint32_t len, const int ismsf)
{
    track_info_t ti;
    uint32_t      pos2      = pos;
    uint32_t      len2      = len;
    int           ret       = 0;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        cdrom_log(dev->log, "Play audio - %08X %08X %i\n", pos2, len, ismsf);

        if (ismsf & 0x100) {
            /* Track-relative audio play. */
            pos2 = ismsf & 0xff;
            if ((dev->is_bcd || dev->is_chinon) && (pos2 < 0xa0))
                pos2 = bcd2bin(pos2);
            ret = dev->ops->get_track_info(dev->local, ismsf & 0xff, 0, &ti);
            if (ret)
               pos2 += MSFtoLBA(ti.m, ti.s, ti.f) - 150;
            else {
                cdrom_log(dev->log, "Unable to get the starting position for "
                          "track %08X\n", ismsf & 0xff);
                cdrom_stop(dev);
            }
        } else if ((ismsf == 2) || (ismsf == 3)) {
            if ((dev->is_bcd || dev->is_chinon) && (pos2 < 0xa0))
                pos2 = bcd2bin(pos2);
            ret = dev->ops->get_track_info(dev->local, pos2, 0, &ti);
            if (ret) {
                pos2 = MSFtoLBA(ti.m, ti.s, ti.f) - 150;
                if (ismsf == 2) {
                    /* We have to end at the *end* of the specified track,
                       not at the beginning. */
                    if ((dev->is_bcd || dev->is_chinon) && (len2 < 0xa0))
                        len2 = bcd2bin(len2);
                    ret = dev->ops->get_track_info(dev->local, len2, 1, &ti);
                    if (ret)
                        len2 = MSFtoLBA(ti.m, ti.s, ti.f) - 150;
                    else {
                        cdrom_log(dev->log, "Unable to get the ending position for "
                                  "track %08X\n", pos2);
                        cdrom_stop(dev);
                    }
                }
            } else {
                cdrom_log(dev->log, "Unable to get the starting position for "
                          "track %08X\n", pos2);
                cdrom_stop(dev);
            }
        } else if (ismsf == 1) {
            int m = (pos >> 16) & 0xff;
            int s = (pos >> 8) & 0xff;
            int f = pos & 0xff;

            /* NEC CDR-260 speaks BCD. */
            if (dev->is_bcd)
                msf_from_bcd(&m, &s, &f);

            if (pos == 0xffffff) {
                cdrom_log(dev->log, "Playing from current position (MSF)\n");
                pos2 = dev->seek_pos;
            } else
                pos2 = MSFtoLBA(m, s, f) - 150;

            m = (len >> 16) & 0xff;
            s = (len >> 8) & 0xff;
            f = len & 0xff;

            /* NEC CDR-260 speaks BCD. */
            if (dev->is_bcd)
                msf_from_bcd(&m, &s, &f);

            len2 = MSFtoLBA(m, s, f) - 150;

            ret = 1;

            cdrom_log(dev->log, "MSF - pos = %08X len = %08X\n", pos2, len);
        } else if (ismsf == 0) {
            if (pos == 0xffffffff) {
                cdrom_log(dev->log, "Playing from current position\n");
                pos2 = dev->seek_pos;
            }
            len2 += pos2;

            ret  = 1;
        }
    }

    if (ret) {
        /*
           Do this at this point, since it's at this point that we know the
           actual LBA position to start playing from.
         */
        ret = (dev->ops->get_track_type(dev->local, pos2) == CD_TRACK_AUDIO);

        if (ret) {
            dev->seek_diff     = ABS(dev->seek_pos - pos2);
            dev->seek_pos      = pos2;
            dev->cd_end        = len2;
            dev->cd_status     = CD_STATUS_PLAYING;
            cdrom_audio_restart(dev);

            if (dev->cached_sector != dev->seek_pos) {
                dev->cached_sector = -1;
                dev->subc_sector = -1;
            }
        } else {
            cdrom_log(dev->log, "LBA %08X not on an audio track\n", pos);
            cdrom_stop(dev);
        }
    }

    return ret;
}

uint8_t
cdrom_audio_track_search(cdrom_t *dev, const uint32_t pos,
                         const int type, const uint8_t playbit)
{
    uint32_t pos2 = pos;
    uint8_t  ret  = 0;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        cdrom_log(dev->log,"Audio Track Search: MSF = %06x, type = %02x, "
                  "playbit = %02x\n", pos, type, playbit);

        ret = 1;

        switch (type) {
            case 0x00:
                if (pos == 0xffffffff) {
                    cdrom_log(dev->log, "(Type 0) Search from current position\n");
                    pos2 = dev->seek_pos;
                }
                dev->seek_pos = pos2;
                break;
            case 0x40: {
                const int m   = bcd2bin((pos >> 24) & 0xff);
                const int s   = bcd2bin((pos >> 16) & 0xff);
                const int f   = bcd2bin((pos >> 8) & 0xff);
                if (pos == 0xffffffff) {
                    cdrom_log(dev->log, "(Type 1) Search from current position\n");
                    pos2 = dev->seek_pos;
                } else
                    pos2 = MSFtoLBA(m, s, f) - 150;

                cdrom_log(dev->log,"M=%d, S=%d, F=%d.\n", m, s, f);
                dev->seek_pos = pos2;
                break;
            } case 0x80: {
                track_info_t ti;

                pos2 = (pos2 >> 24) & 0xff;
                if (pos2 < 0xa0)
                    pos2 = bcd2bin(pos2);
                ret = dev->ops->get_track_info(dev->local, pos2, 1, &ti);
                if (ret)
                    dev->seek_pos = MSFtoLBA(ti.m, ti.s, ti.f) - 150;
                else {
                    cdrom_log(dev->log, "Unable to get the starting position for "
                              "track %08X\n", pos2 & 0xff);
                    cdrom_stop(dev);
                }
                break;
            } default:
                break;
        }

        if (ret) {
            if (pos2 != 0x00000000)
                pos2--;

            cdrom_log(dev->log, "Track Search Toshiba: LBA=%08X.\n", pos);

            dev->cd_end    = dev->cdrom_capacity;
            cdrom_audio_restart(dev);

            dev->cd_status = playbit ? CD_STATUS_PLAYING : CD_STATUS_HOLD;

            ret            = 1;
        }
    }

    return ret;
}

uint8_t
cdrom_audio_track_search_pioneer(cdrom_t *dev, const uint32_t pos,
                         const int type, const uint8_t playbit)
{
    uint32_t pos2 = pos;
    uint8_t  ret  = 0;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        cdrom_log(dev->log,"Audio Track Search Pioneer: MSF = %06x, type = %02x, "
                  "playbit = %02x\n", pos, type, playbit);

        ret = 1;

        switch (type) {
            case 0x00:
                if (pos == 0xffffffff) {
                    cdrom_log(dev->log, "(Type 0) Search from current position\n");
                    pos2 = dev->seek_pos;
                }
                dev->seek_pos = pos2;
                break;
            case 0x40: {
                const int m   = bcd2bin((pos >> 16) & 0xff);
                const int s   = bcd2bin((pos >> 8) & 0xff);
                const int f   = bcd2bin(pos & 0xff);
                if (pos == 0xffffffff) {
                    cdrom_log(dev->log, "(Type 1) Search from current position\n");
                    pos2 = dev->seek_pos;
                } else
                    pos2 = MSFtoLBA(m, s, f) - 150;

                cdrom_log(dev->log,"M=%d, S=%d, F=%d.\n", m, s, f);
                dev->seek_pos = pos2;
                break;
            } default:
                break;
        }

        if (ret) {
            if (pos2 != 0x00000000)
                pos2--;

            cdrom_log(dev->log, "Track Search Pioneer: LBA=%08X.\n", pos);

            dev->cd_end    = dev->cdrom_capacity;
            cdrom_audio_restart(dev);

            dev->cd_status = playbit ? CD_STATUS_PLAYING : CD_STATUS_HOLD;

            ret            = 1;
        }
    }

    return ret;
}

uint8_t
cdrom_audio_play_pioneer(cdrom_t *dev, const uint32_t pos)
{
    uint8_t  ret  = 0;
    uint32_t pos2 = pos;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        const int f    = bcd2bin(pos & 0xff);
        const int s    = bcd2bin((pos >> 8) & 0xff);
        const int m    = bcd2bin((pos >> 16) & 0xff);

        if (pos == 0xffffffff)
            pos2 = dev->cd_end;
        else
            pos2 = MSFtoLBA(m, s, f) - 150;

        dev->cd_end = pos2;

        cdrom_audio_restart(dev);

        dev->cd_status = CD_STATUS_PLAYING;

        ret = 1;
    }

    return ret;
}

uint8_t
cdrom_audio_play_toshiba(cdrom_t *dev, const uint32_t pos, const int type)
{
    uint32_t pos2 = pos;
    uint8_t  ret  = 0;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        /* Preliminary support, revert if too incomplete. */
        ret = 1;

        switch (type) {
            case 0x00:
                dev->cd_end = pos2;
                break;
            case 0x40: {
                const int m   = bcd2bin((pos >> 24) & 0xff);
                const int s   = bcd2bin((pos >> 16) & 0xff);
                const int f   = bcd2bin((pos >> 8) & 0xff);
                pos2 = MSFtoLBA(m, s, f) - 150;
                dev->cd_end = pos2;
                break;
            } case 0x80: {
                track_info_t ti;

                pos2 = (pos2 >> 24) & 0xff;
                if (pos2 < 0xa0)
                    pos2 = bcd2bin(pos2);
                ret = dev->ops->get_track_info(dev->local, pos2, 1, &ti);
                if (ret)
                    dev->cd_end = MSFtoLBA(ti.m, ti.s, ti.f) - 150;
                else {
                    cdrom_log(dev->log, "Unable to get the starting position for "
                              "track %08X\n", pos2 & 0xff);
                    cdrom_stop(dev);
                }
                break;
            } case 0xc0:
                if (pos == 0xffffffff) {
                    cdrom_log(dev->log, "Playing from current position\n");
                    pos2 = dev->cd_end;
                }
                dev->cd_end = pos2;
                break;
            default:
                break;
        }

        if (ret) {
            cdrom_log(dev->log, "Toshiba Play Audio: LBA=%08X.\n", pos2);

            dev->cd_status = CD_STATUS_PLAYING;
            cdrom_audio_restart(dev);
        }
    }

    return ret;
}

uint8_t
cdrom_audio_scan(cdrom_t *dev, const uint32_t pos)
{
    uint32_t      pos2      = pos;
    uint8_t       ret       = 0;

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        cdrom_log(dev->log, "Audio Scan: MSF = %06x\n", pos);

        if (pos == 0xffffffff) {
            cdrom_log(dev->log, "(Type 0) Search from current position\n");
            pos2 = dev->seek_pos;
        }
        dev->seek_pos = pos2;

        /* Do this at this point, since it's at this point that we know the
           actual LBA position to start playing from. */
        if (dev->ops->get_track_type(dev->local, pos) & CD_TRACK_AUDIO) {
            cdrom_audio_restart(dev);
            ret            = 1;
        } else {
            cdrom_log(dev->log, "LBA %08X not on an audio track\n", pos);
            cdrom_stop(dev);
        }
    }

    return ret;
}

void
cdrom_audio_pause_resume(cdrom_t *dev, const uint8_t resume)
{
    if ((dev->cd_status == CD_STATUS_PLAYING) || (dev->cd_status == CD_STATUS_PAUSED))
        dev->cd_status = (dev->cd_status & 0xfe) | (resume & 0x01);
}

uint8_t
cdrom_get_current_status(const cdrom_t *dev)
{
    const uint8_t ret = status_codes[dev->is_chinon]
                                    [dev->cd_status & CD_STATUS_MASK];

    return ret;
}

/* Policenauts waits for relative Q time to decrease after the logo jingle.
   Model the repeated one-turn jumps seen in the CDR-260 M16A firmware
   and MAME's CDR-52 emulation. Actual pickup timing may differ. */
static void
cdrom_audio_hold_position(subchannel_t *q)
{
    /* M16A (1.01) estimates the length of a turn in quarter frames by
       absolute minute (34E3h), returning 89 from minute 80 onwards.
       Assume the same geometry for 1.00. */
    static const uint8_t quarter_frames[] = {
        37, 38, 40, 41, 42, 43, 44, 45, 45, 46,
        47, 48, 49, 50, 51, 52, 52, 53, 54, 55,
        56, 56, 57, 58, 58, 59, 60, 61, 61, 62,
        63, 63, 64, 65, 65, 66, 67, 67, 68, 68,
        69, 70, 70, 71, 71, 72, 73, 73, 74, 74,
        75, 75, 76, 77, 77, 78, 78, 79, 79, 80,
        80, 81, 81, 82, 82, 83, 83, 84, 84, 85,
        85, 86, 86, 87, 87, 88, 88, 89, 89, 90
    };

    if ((q->attr & 0x04) || (q->index != 1))
        return;

    const uint32_t turn     = (q->abs_m < sizeof(quarter_frames)) ? quarter_frames[q->abs_m] : 89;
    const uint32_t max_back = (turn - 1) / 4;
    const uint32_t absolute = MSF_TO_FRAMES(q->abs_m, q->abs_s, q->abs_f);
    const uint32_t relative = MSF_TO_FRAMES(q->rel_m, q->rel_s, q->rel_f);

    /* Keep the whole turn within the current track and the program area. */
    if ((relative < max_back) || (absolute < 150u + max_back))
        return;

    /* Keep fractional frames across turns, then report a whole Q frame. */
    const uint64_t ticks = (uint64_t) (cdrom_now_us() * CD_FPS / 1000000.0);
    const uint32_t back  = (turn - 1 - ((ticks * 4) % turn)) / 4;

    FRAMES_TO_MSF(absolute - back, &q->abs_m, &q->abs_s, &q->abs_f);
    FRAMES_TO_MSF(relative - back, &q->rel_m, &q->rel_s, &q->rel_f);
}

void
cdrom_get_current_subchannel(cdrom_t *dev, uint8_t *b, const int msf)
{
    const uint8_t       format    = b[0];
    const subchannel_t *subc      = &dev->cached_subc;
    subchannel_t        position;
    int                 base      = 0;
    int                 diff      = 4;

    cdrom_get_subchannel(dev, cdrom_q_sector(dev), 1);

    if ((format == 0x01) && (dev->bus_type == CDROM_BUS_ATAPI) &&
        (dev->cd_status == CD_STATUS_PLAYING_COMPLETED) && dev->audio_read &&
        (dev->seek_pos == dev->cd_end) && cdrom_drive_types[dev->type].audio_hold) {
        position = *subc;
        cdrom_audio_hold_position(&position);
        subc = &position;
    }

    cdrom_log(dev->log, "Returned subchannel absolute at %02i:%02i.%02i, "
              "relative at %02i:%02i.%02i, seek pos = %08x, cd_end = %08x.\n",
              subc->abs_m, subc->abs_s, subc->abs_f, subc->rel_m, subc->rel_s, subc->rel_f,
              dev->seek_pos, dev->cd_end);

    /* Format code. */
    switch (format) {
        /*
           Mode 0 = Q subchannel mode, first 16 bytes are identical to mode 1 (current
                    position), the rest are stuff like ISRC etc., which can be all zeroes.
         */
        case 0x00:
            if (dev->bus_type == CDROM_BUS_ATAPI)
                break;
            diff = 0;
            fallthrough;
        case 0x01:
            /* Current position. */
            b[1] = subc->attr;
            if ((dev->is_bcd || dev->is_chinon) &&
                (subc->track >= 1) && (subc->track <= 99))
                b[2] = bin2bcd(subc->track);
            else
                b[2] = subc->track;
            b[3] = subc->index;

            if (msf) {
                b[4] = b[8] = 0x00;

                /* NEC CDR-260 speaks BCD. */
                if (dev->is_bcd) {
                    b[5]  = bin2bcd(subc->abs_m);
                    b[6]  = bin2bcd(subc->abs_s);
                    b[7]  = bin2bcd(subc->abs_f);

                    b[9]  = bin2bcd(subc->rel_m);
                    b[10] = bin2bcd(subc->rel_s);
                    b[11] = bin2bcd(subc->rel_f);
                } else {
                    b[5]  = subc->abs_m;
                    b[6]  = subc->abs_s;
                    b[7]  = subc->abs_f;

                    b[9]  = subc->rel_m;
                    b[10] = subc->rel_s;
                    b[11] = subc->rel_f;
                }
            } else {
                uint32_t dat   = MSFtoLBA(subc->abs_m, subc->abs_s, subc->abs_f) - 150;
                b[4]  = (dat >> 24) & 0xff;
                b[5]  = (dat >> 16) & 0xff;
                b[6]  = (dat >> 8) & 0xff;
                b[7]  = dat & 0xff;

                dat   = MSFtoLBA(subc->rel_m, subc->rel_s, subc->rel_f);
                b[8]  = (dat >> 24) & 0xff;
                b[9]  = (dat >> 16) & 0xff;
                b[10] = (dat >> 8) & 0xff;
                b[11] = dat & 0xff;
            }
            if (format != 0x00)
                break;
            base += 12;
            fallthrough;
        case 0x02:
            /* Media Catalog Number, as ASCII digits (MMC format 2). */
            memset(&(b[base]), 0x00, 20 - diff);
            base += diff;
            memset(&(b[base + 1]), 0x30, 13);
            b[base + 14] = 0x00;
            if ((dev->ops != NULL) && (dev->ops->get_mcn != NULL) &&
                dev->ops->get_mcn(dev->local, &(b[base + 1])))
                b[base] = 0x80; /* MCVAL */
            /* NEC CDR-260 speaks BCD. */
            if (dev->is_bcd)
                b[base + 15] = bin2bcd(subc->abs_f);
            else
                b[base + 15] = subc->abs_f;
            if (format != 0x00)
                break;
            base += 16;
            fallthrough;
        case 0x03:
            /* ISRC - TODO: Finding and reporting the actual ISRC data. */
            memset(&(b[base]), 0x00, 20 - diff);
            base += diff;
            memset(&(b[base]), 0x30, 12);
            /* NEC CDR-260 speaks BCD. */
            if (dev->is_bcd)
                b[base + 14] = bin2bcd(subc->abs_f);
            else
                b[base + 14] = subc->abs_f;
            break;
        default:
            cdrom_log(dev->log, "b[0] = %02X\n", b[0]);
            break;
    }
}

void
cdrom_get_current_subchannel_sony(cdrom_t *dev, uint8_t *b, const int msf)
{
    const subchannel_t *subc = &dev->cached_subc;

    cdrom_get_subchannel(dev, cdrom_q_sector(dev), 1);

    cdrom_log(dev->log, "Returned subchannel at %02i:%02i.%02i, seek pos = %08x, "
              "cd_end = %08x, msf = %x.\n",
              subc->abs_m, subc->abs_s, subc->abs_f, dev->seek_pos, dev->cd_end, msf);

    b[0] = subc->attr;
    b[1] = subc->track;
    b[2] = subc->index;

    if (msf) {
        b[3] = subc->rel_m;
        b[4] = subc->rel_s;
        b[5] = subc->rel_f;
        b[6] = subc->abs_m;
        b[7] = subc->abs_s;
        b[8] = subc->abs_f;
    } else {
        uint32_t dat      = MSFtoLBA(subc->rel_m, subc->rel_s, subc->rel_f);
        b[3] = (dat >> 16) & 0xff;
        b[4] = (dat >> 8) & 0xff;
        b[5] = dat & 0xff;
        dat      = MSFtoLBA(subc->abs_m, subc->abs_s, subc->abs_f) - 150;
        b[6] = (dat >> 16) & 0xff;
        b[7] = (dat >> 8) & 0xff;
        b[8] = dat & 0xff;
    }
}

uint8_t
cdrom_get_audio_status_pioneer(cdrom_t *dev, uint8_t *b)
{
    uint8_t             ret;
    const subchannel_t *subc = &dev->cached_subc;

    cdrom_get_subchannel(dev, cdrom_q_sector(dev), 0);

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        if (dev->cd_status == CD_STATUS_PLAYING)
            ret = dev->sound_on ? 0x00 : 0x02;
        else if (dev->cd_status == CD_STATUS_PAUSED)
            ret = 0x01;
        else
            ret = 0x03;
    } else
        ret = 0x05;

    b[0] = 0;
    b[1] = subc->abs_m;
    b[2] = subc->abs_s;
    b[3] = subc->abs_f;

    return ret;
}

uint8_t
cdrom_get_audio_status_sony(cdrom_t *dev, uint8_t *b, const int msf)
{
    const subchannel_t *subc = &dev->cached_subc;
    uint8_t             ret;

    cdrom_get_subchannel(dev, cdrom_q_sector(dev), 1);

    if (CD_STATUS_IS_AUDIO(dev->cd_status)) {
        if (dev->cd_status == CD_STATUS_PLAYING)
            ret = dev->sound_on ? 0x00 : 0x02;
        else if (dev->cd_status == CD_STATUS_PAUSED)
            ret = 0x01;
        else
            ret = 0x03;
    } else
        ret = 0x05;

    if (msf) {
        b[0] = 0;
        b[1] = subc->abs_m;
        b[2] = subc->abs_s;
        b[3] = subc->abs_f;
    } else {
        const uint32_t dat = MSFtoLBA(subc->abs_m, subc->abs_s, subc->abs_f) - 150;
        b[0] = (dat >> 24) & 0xff;
        b[1] = (dat >> 16) & 0xff;
        b[2] = (dat >> 8) & 0xff;
        b[3] = dat & 0xff;
    }

    return ret;
}

/* NEC's DDh differs in two ways:
 * - It returns the Q channel's own CONTROL/ADR byte (CONTROL high, ADR low).
 *   NEC CD-ROM drivers test bit 0 (ADR = 1) before they take the play times,
 *   and ignore them otherwise.
 * - After a play completes, it reports the position the play stopped at, the
 *   exclusive end address, not the last sector played. Policenauts waits for
 *   the position to step back that way (the next track's relative 00:00:00)
 *   to tell that its logo jingle has ended. */
void
cdrom_get_current_subcodeq(cdrom_t *dev, uint8_t *b, const int nec)
{
    const subchannel_t *subc = &dev->cached_subc;

    if (nec && (dev->cd_status == CD_STATUS_PLAYING_COMPLETED))
        cdrom_get_subchannel(dev, dev->seek_pos, 0);
    else
        cdrom_get_subchannel(dev, cdrom_q_sector(dev), 0);

    b[0] = nec ? subc->attr : ((subc->attr >> 4) | ((subc->attr & 0xf) << 4));
    b[1] = subc->track;
    b[2] = subc->index;
    b[3] = subc->rel_m;
    b[4] = subc->rel_s;
    b[5] = subc->rel_f;
    b[6] = subc->abs_m;
    b[7] = subc->abs_s;
    b[8] = subc->abs_f;

    cdrom_log(dev->log,"SubCodeQ: b0=%02X b1=%02X b2=%02X b3=%02X b4=%02X b5=%02X b6=%02X b7=%02X "
              "b8=%02X\n",
              b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8]);
}

uint8_t
cdrom_get_current_subcodeq_playstatus(cdrom_t *dev, uint8_t *b, const int nec)
{
    uint8_t ret;

    cdrom_get_current_subcodeq(dev, b, nec);

    switch (dev->cd_status) {
        default:                     case CD_STATUS_EMPTY:
        case CD_STATUS_DATA_ONLY:    case CD_STATUS_DVD:
        case CD_STATUS_STOPPED:      case CD_STATUS_PLAYING_COMPLETED:
        case CD_STATUS_DVD_REJECTED:
            ret = 0x03;
            break;
        case CD_STATUS_HOLD:
            ret = 0x02;
            break;
        case CD_STATUS_PAUSED:
            ret = 0x01;
            break;
        case CD_STATUS_PLAYING:
            ret = 0x00;
            break;
    }

    cdrom_log(dev->log, "SubCodeQ: Play Status: Seek LBA=%08x, CDEND=%08x.\n",
              dev->seek_pos, dev->cd_end);
    return ret;
}

int
cdrom_read_toc(const cdrom_t *dev, uint8_t *b, const int type,
               const uint8_t start_track, const int msf, const int max_len)
{
    int len;

    switch (type) {
        case CD_TOC_NORMAL:
            len = read_toc_normal(dev, b, start_track, msf, 0);
            break;
        case CD_TOC_SESSION:
            len = read_toc_session(dev, b, msf);
            break;
        case CD_TOC_RAW:
            len = read_toc_raw(dev, b, start_track);
            break;
        default:
            cdrom_log(dev->log, "Unknown TOC read type: %i\n", type);
            return 0;
    }

    /* The length is that of the whole TOC, even if not all of it is transferred. */
    b[0] = (uint8_t) (((len - 2) >> 8) & 0xff);
    b[1] = (uint8_t) ((len - 2) & 0xff);

    return MIN(len, max_len);
}

int
cdrom_read_toc_sony(const cdrom_t *dev, uint8_t *b, const uint8_t start_track,
                    const int msf, const int max_len)
{
    int len = read_toc_normal(dev, b, start_track, msf, 1);

    len = MIN(len, max_len);

    b[0] = (uint8_t) (((len - 2) >> 8) & 0xff);
    b[1] = (uint8_t) ((len - 2) & 0xff);

    return len;
}

/* New API calls for Mitsumi CD-ROM. */
void
cdrom_get_track_buffer(cdrom_t *dev, uint8_t *buf)
{
    uint8_t           rti[65536]  = { 0 };
    raw_track_info_t *trti        = (raw_track_info_t *) rti;
    int               num         = 0;
    int               first       = -1;
    int               last        = -1;

    if (dev != NULL)
        dev->ops->get_raw_track_info(dev->local, &num, rti);

    if (num > 0) {
        first = find_track(trti, num, 1);
        last = find_track(trti, num, 0);
    }

    if (first != -1) {
        buf[0] = trti[first].point;
        buf[2] = trti[first].pm;
        buf[3] = trti[first].ps;
        buf[4] = trti[first].pf;
    } else {
        buf[0] = 0x01;
        buf[2] = 0x00;
        buf[3] = 0x02;
        buf[4] = 0x00;
    }

    if (last != -1) {
        buf[1] = trti[last].point;
        buf[5] = trti[last].pm;
        buf[6] = trti[last].ps;
        buf[7] = trti[last].pf;
    } else {
        buf[1] = 0x01;
        buf[5] = 0x00;
        buf[6] = 0x02;
        buf[7] = 0x00;
    }

    buf[8] = 0x00;
}

int
cdrom_get_q(cdrom_t *dev, uint8_t *buf, int curtoctrk, uint8_t mode)
{
    int               num = 0;
    uint8_t           rti[65536]  = { 0 };
    raw_track_info_t *t        = (raw_track_info_t *) rti;

    if (!mode) {
        const subchannel_t *subc = &dev->cached_subc;

        cdrom_get_subchannel(dev, cdrom_q_sector(dev), 0);

        buf[0] = subc->attr;
        buf[1] = subc->track;
        buf[2] = subc->index;
        buf[3] = subc->rel_m;
        buf[4] = subc->rel_s;
        buf[5] = subc->rel_f;
        buf[6] = 0;
        buf[7] = subc->abs_m;
        buf[8] = subc->abs_s;
        buf[9] = subc->abs_f;
        return curtoctrk;
    }

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    if (num <= 0) {
        memset(buf, 0x00, 10);
        return 0;
    }

    if (curtoctrk < 0)
        curtoctrk = 0;

    buf[0] = (t[curtoctrk].adr_ctl >> 4) | ((t[curtoctrk].adr_ctl & 0xf) << 4);
    buf[1] = 0;
    buf[2] = (t[curtoctrk].point > 99)? t[curtoctrk].point : bin2bcd(t[curtoctrk].point);
    buf[3] = bin2bcd(t[curtoctrk].m);
    buf[4] = bin2bcd(t[curtoctrk].s);
    buf[5] = bin2bcd(t[curtoctrk].f);
    buf[6] = bin2bcd(t[curtoctrk].zero);
    buf[7] = bin2bcd(t[curtoctrk].pm);
    buf[8] = bin2bcd(t[curtoctrk].ps);
    buf[9] = bin2bcd(t[curtoctrk].pf);

    curtoctrk++;

    if (curtoctrk >= num)
        curtoctrk = 0;

    return curtoctrk;
}

uint8_t
cdrom_read_disc_info_toc(cdrom_t *dev, uint8_t *b,
                         const uint8_t track, const int type)
{
    uint8_t                 rti[65536]  = { 0 };
    const raw_track_info_t *trti        = (raw_track_info_t *) rti;
    int                     num         = 0;
    int                     first       = -1;
    int                     t           = -1;
    uint8_t                 ret         = 1;
    int                     len         = 2;
    uint32_t                temp;

    cdrom_log(dev->log,"Read DISC Info TOC Type = %d, track = %d\n", type, track);

    dev->inv_field = track;
    dev->ops->get_raw_track_info(dev->local, &num, rti);

    switch (type) {
        case 0:
            if (num > 0) {
                if (num < 4)
                    ret = 0;
                else {
                    b[0] = bin2bcd(trti[0].pm);
                    b[1] = bin2bcd(trti[1].pm);
                    b[2] = 0x00;
                    b[3] = 0x00;

                    cdrom_log(dev->log, "Returned Toshiba/NEC disc information (type 0) "
                              "at %02i:%02i\n", b[0], b[1]);
                }
            } else
                ret = 0;
            break;
        case 1:
            if (num > 0)
                t = find_last_lead_out(trti, num);

            if (t == -1)
                ret = 0;
            else {
                b[0] = bin2bcd(trti[t].pm);
                b[1] = bin2bcd(trti[t].ps);
                b[2] = bin2bcd(trti[t].pf);
                b[3] = 0x00;

                cdrom_log(dev->log, "Returned Toshiba/NEC disc information (type 1) at "
                          "%02i:%02i.%02i\n", b[0], b[1], b[2]);
            }
            break;
        case 2:
            if (num > 0)
                t = find_specific_track(trti, num, bcd2bin(track));

            if (t == -1)
                ret = 0;
            else {
                b[0] = bin2bcd(trti[t].pm);
                b[1] = bin2bcd(trti[t].ps);
                b[2] = bin2bcd(trti[t].pf);
                b[3] = trti[t].adr_ctl;

                cdrom_log(dev->log, "Returned Toshiba/NEC disc information (type 2) at "
                          "%02i:%02i.%02i, track=%d, attr=%02x.\n", b[0], b[1],
                          b[2], bcd2bin(track), b[3]);
            }
            break;
        case 3:
            if (dev->is_nec) { /* Undocumented on NEC CD-ROM's, from information based on sr_vendor.c from the Linux kernel */
                if ((track == 0xa0) || (track == 0xb0)) { /*TOC type session */
                    int last = -1;

                    if (num > 0) {
                        first = find_track(trti, num, 1);
                        last  = find_track(trti, num, 0);
                    }

                    if (first == -1)
                        ret = 0;
                    else {
                        const int multi = (trti[last].session != trti[first].session);

                        /* The first track of the last session. */
                        while ((trti[first].session != trti[last].session) ||
                               (trti[first].point < 1) || (trti[first].point > 99))
                            first++;

                        b[2]  = (trti[first].adr_ctl >> 4) | (trti[first].adr_ctl << 4);

                        /*
                           B0h and the start of the last session, in BCD M:S:F without the
                           2-second offset, or zeroes if there is only one session. Both
                           sr_vendor.c and the PC-98 Windows 98 SCSI1HLP.VXD read it so.
                         */
                        temp  = multi ? (MSFtoLBA(trti[first].pm, trti[first].ps,
                                                  trti[first].pf) - 150) : 0;
                        b[14] = multi ? 0xb0 : 0x00;
                        b[15] = bin2bcd(temp / 4500);
                        b[16] = bin2bcd((temp / 75) % 60);
                        b[17] = bin2bcd(temp % 75);
                    }
                } else {
                    if (num != 0) {
                        for (int i = 0; i < num; i++) {
                            unsigned char *e = &(b[len]);
                            unsigned char *a = ((unsigned char *) &(trti[i])) + 1;

                            memcpy(e, a, 10);

                            if ((e[2] >= 1) && (e[2] <= 99))
                                e[2] = bin2bcd(e[2]);

                            for (int j = 0; j < 3; j++) {
                                e[3 + j] = bin2bcd(e[3 + j]);
                                e[7 + j] = bin2bcd(e[7 + j]);
                            }

                            uint8_t adr_ctl = (uint8_t) ((e[0] >> 4) | (e[0] << 4));
                            e[0] = adr_ctl;

                            len += 10;
                        }
                    } else
                        ret = 0;
                }
            } else {
                b[0] = trti[0].ps;    /* Disc type. */

                if (num > 0)
                    first = find_track(trti, num, 1);

                if (first == -1)
                    ret = 0;
                else {
                    temp = MSFtoLBA(trti[first].pm, trti[first].ps, trti[first].pf) - 150;
                    b[1] = temp >> 24;
                    b[2] = temp >> 16;
                    b[3] = temp >> 8;
                }
            }
            break;
        default:
            break;
    }

    return ret;
}

uint8_t
cdrom_read_toc_nec(cdrom_t *dev, uint8_t *b,
                         const uint8_t track, const int type, const int len)
{
    uint8_t ret;

    ret = cdrom_read_disc_info_toc(dev, b, track, type);

    if (type == 3) {
        b[0] = (uint8_t) (((len - 2) >> 8) & 0xff);
        b[1] = (uint8_t) ((len - 2) & 0xff);
    }
    return ret;
}

uint8_t
cdrom_read_toc_pioneer(cdrom_t *dev, uint8_t *b,
                         const uint8_t track, const int type)
{
    uint8_t                 rti[65536]  = { 0 };
    const raw_track_info_t *trti        = (raw_track_info_t *) rti;
    int                     num         = 0;
    int                     t           = -1;
    uint8_t                 ret         = 1;

    cdrom_log(dev->log,"Read Pioneer DISC Info TOC Type = %d, track = %d\n", type, track);

    dev->inv_field = track;
    dev->ops->get_raw_track_info(dev->local, &num, rti);

    switch (type) {
        case 0:
            if (num > 0) {
                if (num < 4)
                    ret = 0;
                else {
                    b[0] = bin2bcd(trti[0].pm);
                    b[1] = bin2bcd(trti[1].pm);
                    b[2] = 0x00;
                    b[3] = 0x00;

                    cdrom_log(dev->log, "Returned Pioneer disc information (type 0) "
                              "at %02i:%02i\n", b[0], b[1]);
                }
            } else
                ret = 0;
            break;
        case 1:
            if (num > 0)
                t = find_last_lead_out(trti, num);

            if (t == -1)
                ret = 0;
            else {
                b[0] = bin2bcd(trti[t].pm);
                b[1] = bin2bcd(trti[t].ps);
                b[2] = bin2bcd(trti[t].pf);
                b[3] = 0x00;

                cdrom_log(dev->log, "Returned Pioneer disc information (type 1) at "
                          "%02i:%02i.%02i\n", b[0], b[1], b[2]);
            }
            break;
        case 2:
            if (num > 0)
                t = find_specific_track(trti, num, bcd2bin(track));

            if (t == -1)
                ret = 0;
            else {
                b[0] = trti[t].adr_ctl;
                b[1] = bin2bcd(trti[t].pm);
                b[2] = bin2bcd(trti[t].ps);
                b[3] = bin2bcd(trti[t].pf);

                cdrom_log(dev->log, "Returned Pioneer disc information (type 2) at "
                          "%02i:%02i.%02i, track=%d, attr=%02x.\n", b[1], b[2],
                          b[3], bcd2bin(track), b[0]);
            }
            break;
        default:
            break;
    }

    return ret;
}

static uint32_t
cdrom_msf_to_lba(const int sector, const int ismsf,
                 int cdrom_sector_type, const uint8_t vendor_type)
{
    int      pos = sector;
    uint32_t lba;

    if ((cdrom_sector_type & 0x0f) >= 0x08 && !ismsf) {
        mult               = cdrom_sector_type >> 4;
        pos               /= mult;
    }

    if (ismsf) {
        const int m = (pos >> 16) & 0xff;
        const int s = (pos >> 8) & 0xff;
        const int f = pos & 0xff;

        lba = MSFtoLBA(m, s, f) - 150;

        if ((cdrom_sector_type & 0x0f) >= 0x08) {
            mult  = cdrom_sector_type >> 4;
            lba  /= mult;
        }
    } else {
        switch (vendor_type) {
            case 0x00:
                lba = pos;
                break;
            case 0x40: {
                const int m = bcd2bin((pos >> 24) & 0xff);
                const int s = bcd2bin((pos >> 16) & 0xff);
                const int f = bcd2bin((pos >> 8) & 0xff);

                lba = MSFtoLBA(m, s, f) - 150;
                break;
            } case 0x80:
                lba = bcd2bin((pos >> 24) & 0xff);
                break;
            /* Never used values but the compiler complains. */
            default:
                lba = 0;
        }
    }

    return lba;
}

int
cdrom_is_track_audio(cdrom_t *dev, const int sector,
                     const int ismsf, int cdrom_sector_type,
                     const uint8_t vendor_type)
{
    int      audio = 0;
    uint32_t lba   = cdrom_msf_to_lba(sector, ismsf,
                                      cdrom_sector_type, vendor_type);

    if (dev->ops->get_track_type)
        audio = dev->ops->get_track_type(dev->local, lba);

    audio        &= CD_TRACK_AUDIO;

    return audio;
}

void
cdrom_generate_scramble_lut(uint8_t *b)
{
    /* 15 bits wide (0x0001 is the preset value). */
    uint16_t shift_reg = 0x0001;
    uint8_t  tbl_val;

    for (int32_t i = 12; i < 2352; i++) {
        tbl_val = 0;

        for (int32_t j = 0; j < 8; j++) {
            /* Get the 1st and 2nd LSBs from the shift register. */
            uint8_t s0 = ((shift_reg) & (1 << 0)) ? 1 : 0;
            uint8_t s1 = ((shift_reg) & (1 << 1)) ? 1 : 0;

            /* Perform the XOR operation. */
            uint8_t xor_res = s0 ^ s1;

            /* Shift the register right by 1 bit. */
            shift_reg >>= 1;

            /* Push the XOR result into the MSB of the shift register. */
            if (xor_res != 0)
                shift_reg += 16384; // Set bit 15

            /* Set the bit in the table byte. */
            tbl_val |= (s0 << j);
        }

        b[i] = tbl_val;
    }
}

int
cdrom_readsector_raw(cdrom_t *dev, uint8_t *buffer, const int sector, const int ismsf,
                     int cdrom_sector_type, const int cdrom_sector_flags,
                     int *len, const uint8_t vendor_type)
{
    int       pos      = sector;
    int       ret      = 0;
    const int old_type = cdrom_sector_type;

    if ((cdrom_sector_type & 0x0f) >= 0x08) {
        mult               = cdrom_sector_type >> 4;
        cdrom_sector_type &= 0x0f;
        part               = pos % mult;
        pos               /= mult;
        ecc_diff           = (cdrom_sector_type & 0x01) ? 4 : 0;
    } else {
        mult               = 1;
        part               = 0;
        ecc_diff           = 0;
    }

    if ((dev->cd_status != CD_STATUS_EMPTY) && (dev->cd_status != CD_STATUS_DVD_REJECTED)) {
        uint8_t *temp_b;
        uint8_t *b      = temp_b = buffer;
        int      audio  = 0;
        uint32_t lba    = cdrom_msf_to_lba(sector, ismsf,
                                           old_type, vendor_type);
        int      mode2  = 0;

        *len = 0;

        if (dev->ops->get_track_type)
            audio = dev->ops->get_track_type(dev->local, lba);

        const int dm  = audio & CD_TRACK_MODE_MASK;
        audio        &= CD_TRACK_AUDIO;

        if (dm != CD_TRACK_NORMAL)
            mode2 = 1;

        dev->mode2 = mode2;

        memset(dev->extra_buffer, 0, 296);

        if ((cdrom_sector_flags & 0xf8) == 0x08) {
            /* 0x08 is an illegal mode */
            cdrom_log(dev->log, "[Mode 1] 0x08 is an illegal mode\n");
        } else if ((cdrom_sector_type > 5) && (cdrom_sector_type < 8)) {
            cdrom_log(dev->log, "Attempting to read an unrecognized sector "
                      "type from an image\n");
            return 0;
        } else {
            if (cdrom_sector_flags & CD_SECTOR_FLAG_SCRAMBLED) {
                ret = read_data(dev, lba, 0);
                add_edc_ecc(dev);
                if (ret > 0 && !audio) {
                    for (int i = 0; i < 2352; i++) {
                        dev->raw_buffer[dev->cur_buf][i] ^= cdrom_scramble_table[i];
                    }
                }

                if ((cdrom_sector_flags & 0xff) == 0 && ((cdrom_sector_flags >> 8) & 7)) {
                    dev->cdrom_sector_size = 0;
                } else {
                    memcpy(temp_b, dev->raw_buffer[dev->cur_buf], 2352);
                    dev->cdrom_sector_size = 2352;
                }
            } else if ((cdrom_sector_type > 1) && audio &&
                CD_STATUS_IS_AUDIO(dev->cd_status)) {
                cdrom_log(dev->log, "[%s] Attempting to read a data sector "
                          "from an audio track\n",
                          cdrom_req_modes[cdrom_sector_type]);
            } else if ((cdrom_sector_type == 1) &&
                       (!audio || !CD_STATUS_IS_AUDIO(dev->cd_status))) {
                cdrom_log(dev->log, "[Audio] Attempting to read an audio "
                          "sector from a data track\n");
            } else if (audio) {
                if (!track_type_is_valid(dev, cdrom_sector_type,
                                         cdrom_sector_flags, 1, 0x00))
                    ret = 0;
                else
                    ret = read_audio(dev, lba, cdrom_sector_flags, temp_b);
            } else {
                ret = read_data(dev, lba, 1);

                /* Return with error if we had one. */
                if (ret > 0) {
                    int form = 0;

                    if ((dev->raw_buffer[dev->cur_buf][0x000f] == 0x00) ||
                        (dev->raw_buffer[dev->cur_buf][0x000f] > 0x02)) {
                        cdrom_log(dev->log, "[%s] Unknown mode: %02X\n",
                                  cdrom_req_modes[cdrom_sector_type],
                                  dev->raw_buffer[dev->cur_buf][0x000f]);
                        ret = 0;
                    } else if (mode2) {
                        if (dev->raw_buffer[dev->cur_buf][0x000f] == 0x01)
                            /*
                               Use Mode 1, since evidently specification-violating
                               discs exist.
                             */
                            mode2 = 0;
                        else if (dev->raw_buffer[dev->cur_buf][0x0012] !=
                                 dev->raw_buffer[dev->cur_buf][0x0016]) {
                            cdrom_log(dev->log, "[%s] XA Mode 2 sector with "
                                      "malformed sub-header\n",
                                      cdrom_req_modes[cdrom_sector_type]);
                            ret = 0;
                        } else
                            form = ((dev->raw_buffer[dev->cur_buf][0x0012] &
                                    0x20) >> 5) + 1;
                    } else if (dev->raw_buffer[dev->cur_buf][0x000f] == 0x02) {
                        mode2 = 1;

                        if (dev->formed_mode2 && (dev->raw_buffer[dev->cur_buf][0x0012] ==
                            dev->raw_buffer[dev->cur_buf][0x0016]))
                            form = ((dev->raw_buffer[dev->cur_buf][0x0012] &
                                    0x20) >> 5) + 1;
                    }

                    if (ret > 0) {
                        const int mode_id = mode2 + form;

                        cdrom_log(dev->log, "[%s] %s detected\n",
                                  cdrom_req_modes[cdrom_sector_type],
                                  cdrom_modes[mode_id]);

                        if (!track_type_is_valid(dev, cdrom_sector_type,
                                                 cdrom_sector_flags, 0,
                                                 (mode2 << 2) + form)) {
                            cdrom_log(dev->log, "[%s] Invalid track type\n",
                                      cdrom_req_modes[cdrom_sector_type]);
                            ret = 0;
                        } else if (cdrom_mode_masks[cdrom_sector_type] &
                                   (1 << mode_id))
                            cdrom_process_data[mode_id](dev, cdrom_sector_flags,
                                                        temp_b);
                        else {
                            cdrom_log(dev->log, "[%s] Attempting to read a "
                                      "%s sector\n",
                                      cdrom_req_modes[cdrom_sector_type],
                                      cdrom_modes[mode_id]);
                            ret = 0;
                        }
                    }
                }
            }

            if (ret > 0) {
                process_c2_and_subch(dev, cdrom_sector_flags, b);
                *len = dev->cdrom_sector_size;
            }
        }
    }

    return ret;
}

/*
   Read DVD Structure

   Yes, +2 instead of +4 is correct, I have verified this via Windows IOCTL, and it also matches
   the MMC specification.
 */
int
cdrom_read_dvd_structure(const cdrom_t *dev, const uint8_t layer, const uint8_t format,
                         uint8_t *buffer, uint32_t *info)
{
    int      max_layer       = 0;
    int      ret             = 0;
    uint64_t total_sectors;

    /* DVD-RAM has structures of its own, the write protection one (C0h) among them. */
    if (dev->dvd_ram && (dev->cd_status == CD_STATUS_DVD) &&
        (dev->ops != NULL) && (dev->ops->read_dvd_structure != NULL)) {
        ret = dev->ops->read_dvd_structure(dev->local, layer, format, buffer, info);
        if (ret != 0)
            return ret;
    }

    if (format < 0xc0) {
        if (dev->cd_status != CD_STATUS_DVD) {
            *info = format;
#ifdef IS_TEST
            ret   = -1;
#else
            ret   = CDROM_DVD_STRUCTURE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INCOMPATIBLE_FORMAT);
#endif
        } else if ((dev->ops != NULL) && (dev->ops->read_dvd_structure != NULL))
            ret   = dev->ops->read_dvd_structure(dev->local, layer, format, buffer, info);
    }

    if (ret == 0)  switch (format) {
        case 0x00:    /* Physical format information */
            total_sectors = (uint64_t) dev->cdrom_capacity + 1;

            if (total_sectors > DVD_LAYER_0_SECTORS)
                max_layer++;

            if (layer > max_layer) {
                *info = layer;
#ifdef IS_TEST
                ret   = -1;
#else
                ret   = CDROM_DVD_STRUCTURE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
#endif
            } else {
                if (total_sectors == 0) {
                    *info = 0x00000000;
#ifdef IS_TEST
                    ret   = -1;
#else
                    ret   = CDROM_DVD_STRUCTURE_ERROR(SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT);
#endif
                } else {
                    buffer[4] = 0x01;    /* DVD-ROM, part version 1. */
                    buffer[5] = 0x0f;    /* 120mm disc, minimum rate unspecified .*/
                    if (max_layer == 1)
                        /* Two layers, OTP track path, read-only (per MMC-2 spec). */
                        buffer[6] = 0x31;
                    else
                        /* One layer, read-only (per MMC-2 spec). */
                        buffer[6] = 0x01;
                    buffer[7] = 0x10;    /* Default densities. */

                    /* Start sector. */
                    buffer[8]  = 0x00;
                    buffer[9]  = (0x030000 >> 16) & 0xff;
                    buffer[10] = (0x030000 >> 8) & 0xff;
                    buffer[11] = 0x030000 & 0xff;

                    /* End sector. */
                    buffer[12] = 0x00;
                    if (layer == 1) {
                        buffer[13] = ((total_sectors - DVD_LAYER_0_SECTORS) >> 16) & 0xff;
                        buffer[14] = ((total_sectors - DVD_LAYER_0_SECTORS) >> 8) & 0xff;
                        buffer[15] = (total_sectors - DVD_LAYER_0_SECTORS) & 0xff;
                    } else if (max_layer == 1) {
                        buffer[13] = (DVD_LAYER_0_SECTORS >> 16) & 0xff;
                        buffer[14] = (DVD_LAYER_0_SECTORS >> 8) & 0xff;
                        buffer[15] = DVD_LAYER_0_SECTORS & 0xff;
                    } else {
                        buffer[13] = (total_sectors >> 16) & 0xff;
                        buffer[14] = (total_sectors >> 8) & 0xff;
                        buffer[15] = total_sectors & 0xff;
                    }

                    /* Layer 0 end sector. */
                    buffer[16] = 0x00;
                    buffer[17] = (total_sectors >> 16) & 0xff;
                    buffer[18] = (total_sectors >> 8) & 0xff;
                    buffer[19] = total_sectors & 0xff;

                    buffer[20] = 0x00;    /* No BCA */

                    /* 2048 bytes of data + 2 byte header */
                    ret = (2048 + 2);
                }
            }
            break;

        case 0x01:    /* DVD copyright information */
            buffer[4] = 0;    /* No copyright data. */
            buffer[5] = 0;    /* No region restrictions. */

            /* 4 bytes of data + 2 byte header. */
            ret = (4 + 2);
            break;

        case 0x04:    /* DVD disc manufacturing information. */
            /* 2048 bytes of data + 2 byte header */
            ret = (2048 + 2);
            break;

        case 0xff:
            /*
             * This lists all the command capabilities above.  Add new ones
             * in order and update the length and buffer return values.
             */

            buffer[4]  = 0x00; /* Physical format */
            buffer[5]  = 0x40; /* Not writable, is readable */
            buffer[6]  = ((2048 + 4) >> 8) & 0xff;
            buffer[7]  = (2048 + 4) & 0xff;

            buffer[8]  = 0x01; /* Copyright info */
            buffer[9]  = 0x40; /* Not writable, is readable */
            buffer[10] = ((4 + 2) >> 8) & 0xff;
            buffer[11] = (4 + 2) & 0xff;

            buffer[12] = 0x03; /* BCA info */
            buffer[13] = 0x40; /* Not writable, is readable */
            buffer[14] = ((188 + 2) >> 8) & 0xff;
            buffer[15] = (188 + 2) & 0xff;

            buffer[16] = 0x04; /* Manufacturing info */
            buffer[17] = 0x40; /* Not writable, is readable */
            buffer[18] = ((2048 + 2) >> 8) & 0xff;
            buffer[19] = (2048 + 2) & 0xff;

            /* data written + 4 byte header */
            ret = (16 + 2);
            break;

        default:
            *info = format;
#ifdef IS_TEST
            ret   = -1;
#else
            ret   = CDROM_DVD_STRUCTURE_ERROR(SENSE_ILLEGAL_REQUEST, ASC_INV_FIELD_IN_CMD_PACKET);
#endif
            break;
    }

    return ret;
}

void
cdrom_read_disc_information(const cdrom_t *dev, uint8_t *buffer)
{
    uint8_t           rti[65536] = { 0 };
    raw_track_info_t *t          = (raw_track_info_t *) rti;
    int               num        = 0;
    int               first      = 0;
    int               sessions   = 0;
    int               ls_first   = 0;
    int               ls_last    = 0;
    int               t_b0       = -1;

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    for (int i = 0; i < num; i++)
        if (t[i].session > sessions)
            sessions = t[i].session;
        else if ((first == 0) && (t[i].point >= 1) && (t[i].point <= 99))
            first    = t[i].point;

    for (int i = 0; i < num; i++)
        if ((t[i].session == sessions) && (t[i].point >= 1) && (t[i].point <= 99)) {
            ls_first = t[i].point;
            break;
        }

    for (int i = (num - 1); i >= 0; i--)
        if ((t[i].session == sessions) && (t[i].point >= 1) && (t[i].point <= 99)) {
            ls_last  = t[i].point;
            break;
        }

    for (int i = (num - 1); i >= 0; i--)
        if (t[i].point == 0xb0) {
            t_b0 = i;
            break;
        }

    memset(buffer, 0x00, 34);

    buffer[ 0] = 0x00;        /* Disc Information Length (MSB) */
    buffer[ 1] = 0x20;        /* Disc Information Lenght (LSB) */
    if (dev->dvd_ram)
        buffer[ 2] = 0x1f;    /* Erasable, last session complete, random-writable disc */
    else
        buffer[ 2] = 0x0e;    /* Last session complete, disc finalized */
    buffer[ 3] = first;       /* Number of First Track on Disc */
    buffer[ 4] = sessions;    /* Number of Sessions (LSB) */
    buffer[ 5] = ls_first;    /* First Track Number in Last Session (LSB) */
    buffer[ 6] = ls_last;     /* Last Track Number in Last Session (LSB) */
    buffer[ 7] = 0x20;        /* Unrestricted use */
    buffer[ 8] = t[0].ps;     /* Disc Type */
    buffer[ 9] = 0x00;        /* Number Of Sessions (MSB) */
    buffer[10] = 0x00;        /* First Track Number in Last Session (MSB) */
    buffer[11] = 0x00;        /* Last Track Number in Last Session (MSB) */

    if (t_b0 == -1) {
        /* Single-session disc.  */

        /* Last Session Lead-in Start Time MSF is 00:00:00 */

        /* Last Possible Start Time for Start of Lead-out */
        buffer[20] = t[2].pm;
        buffer[21] = t[2].ps;
        buffer[22] = t[2].pf;
    } else {
        /* Multi-session disc.  */

        /* Last Session Lead-in Start Time MSF */
        buffer[17] = t[t_b0].m;
        buffer[18] = t[t_b0].s;
        buffer[19] = t[t_b0].f;

        /* Last Possible Start Time for Start of Lead-out */
        buffer[20] = t[t_b0].pm;
        buffer[21] = t[t_b0].ps;
        buffer[22] = t[t_b0].pf;
    }
}

int
cdrom_read_track_information(cdrom_t *dev, const uint8_t *cdb, uint8_t *buffer)
{
    uint8_t                 rti[65536] = { 0 };
    const raw_track_info_t *t          = (raw_track_info_t *) rti;
    const raw_track_info_t *track      = NULL;
    const raw_track_info_t  lead_in    = { 0 };
    const uint32_t          pos        = (cdb[2] << 24) | (cdb[3] << 16) |
                                         (cdb[4] << 8) | cdb[5];
    uint32_t                real_pos   = pos;
    int                     num        = 0;
    int                     ret;

    dev->ops->get_raw_track_info(dev->local, &num, rti);

    switch (cdb[1] & 0x03) {
        default:
            ret = -cdb[1];
            break;
        case 0x00:
            if (num < 4)
                ret = -pos;
            else {
                for (int i = 0; i < num; i++) {
                     const raw_track_info_t *ct    = &(t[i]);
                     const uint32_t          start = ((ct->pm * 60 * 75) + (ct->ps * 75) +
                                                      ct->pf) - 150;
                     if (pos > start) {
                         track = ct;
                         break;
                     }
                }

                if (track == NULL)
                    ret = -cdb[1];
                else
                    ret = 36;
            }
            break;
        case 0x01:
            switch (pos) {
                default:
                    /*
                       TODO: Does READ TRACK INFORMATION use track AAh
                             or the raw A0h, A1h, and A2h?
                     */
                    if (pos == 0xaa)
                        real_pos = 0xa2;

                    for (int i = 0; i < num; i++) {
                        const raw_track_info_t *ct    = &(t[i]);
                        if (ct->point == real_pos) {
                            track = ct;
                            break;
                        }
                    }

                    if (track == NULL)
                        ret   = -pos;
                    else
                        ret   = 36;
                    break;
                case 0x00:
                    track = &lead_in;
                    ret   = 36;
                    break;
                case 0xff:
                    ret = -pos;
                    break;
            }
            break;
        case 0x02:
            for (int i = 0; i < num; i++) {
                 const raw_track_info_t *ct    = &(t[i]);
                 if ((ct->session == pos) && (ct->point >= 1) && (ct->point <= 99)) {
                     track = ct;
                     break;
                 }
             }

             if (track == NULL)
                 ret   = -pos;
             else
                 ret   = 36;
             break;
    }

    if (ret == 36) {
         uint32_t start = ((track->pm * 60 * 75) + (track->ps * 75) +
                           track->pf) - 150;
         uint32_t len   = 0x00000000;
         uint8_t  mode  = 0xf;

         memset(buffer, 0, 36);
         buffer[0] = 0x00;
         buffer[1] = 0x22;
         buffer[2] = track->point;             /* Track number (LSB). */
         buffer[3] = track->session;           /* Session number (LSB). */
         /* Not damaged, primary copy. */
         buffer[5] = track->adr_ctl & 0x04;

         if ((track->point >= 1) && (track->point >= 99)) {
             for (int i = 0; i < num; i++) {
                 const raw_track_info_t *ct = &(t[i]);
                 const uint32_t          ts = ((ct->pm * 60 * 75) + (ct->ps * 75) +
                                               ct->pf) - 150;
                 if ((ts > start) && ((ct->point == 0xa2) || ((ct->point >= 1) &&
                     (ct->point <= 99)))) {
                     len = ts - start;
                     break;
                 }
             }

             if (track->adr_ctl & 0x04) {
                 ret  = read_data(dev, start, 0);
                 mode = dev->raw_buffer[dev->cur_buf][3];
             }
         } else if (track->point != 0xa2)
             start = 0x00000000;

         /* Not reserved track, not blank, not packet writing, not fixed packet. */
         buffer[ 6] = mode << 0;
         /* Last recorded address not valid, next recordable address not valid. */
         buffer[ 7] = 0x00;

         buffer[ 8] = (start >> 24) & 0xff;
         buffer[ 9] = (start >> 16) & 0xff;
         buffer[10] = (start >> 8) & 0xff;
         buffer[11] = start & 0xff;

         buffer[24] = (len >> 24) & 0xff;
         buffer[25] = (len >> 16) & 0xff;
         buffer[26] = (len >> 8) & 0xff;
         buffer[27] = len & 0xff;
    }

    return ret;
}

uint8_t
cdrom_get_current_mode(cdrom_t *dev)
{
    if (dev->cached_sector == -1)
        (void) read_data(dev, dev->seek_pos, 0);
    else
        (void) read_data(dev, dev->cached_sector, 0);

    return dev->raw_buffer[dev->cur_buf][3];
}

void
cdrom_set_empty(cdrom_t *dev)
{
    dev->cd_status      = CD_STATUS_EMPTY;

    dev->cached_sector  = -1;
    dev->subc_sector    = -1;
}


/**
 * @brief The most sectors a disc may have with the capacity restriction on: those
 *        of the largest disc type the drive reads, Blu-ray on a drive that also
 *        reads HD DVD.
 */
static uint32_t
cdrom_drive_max_sectors(const cdrom_t *dev)
{
    if (cdrom_reads_media(dev->type, CDROM_MEDIA_BD_ROM))
        return BD_MAX_SECTORS;
    if (cdrom_reads_media(dev->type, CDROM_MEDIA_HDDVD_ROM))
        return HDDVD_MAX_SECTORS;
    if (cdrom_reads_media(dev->type, CDROM_MEDIA_DVD_ROM) ||
        cdrom_reads_media(dev->type, CDROM_MEDIA_DVD_RAM))
        return DVD_MAX_SECTORS;
    return CD_MAX_SECTORS;
}

/**
 * @brief The type of the disc the drive has open.
 *
 * @param media What ops->is_dvd() returned for it.
 * @return The CDROM_MEDIA_*.
 */
static int
cdrom_detect_media_type(const cdrom_t *dev, const int media)
{
    switch (media) {
        case 1:
            return dev->dvd_ram ? CDROM_MEDIA_DVD_RAM : CDROM_MEDIA_DVD_ROM;
        case 2:
            return CDROM_MEDIA_HDDVD_ROM;
        case 3:
            return CDROM_MEDIA_BD_ROM;
        default:
            break;
    }

    if ((dev->ops != NULL) && (dev->ops->get_cd_media_type != NULL))
        return dev->ops->get_cd_media_type(dev->local);

    return CDROM_MEDIA_CD_ROM;
}

static uint32_t
cdrom_clamp_capacity(cdrom_t *dev, int media)
{
    if (!dev->restricted_capacity)
        return dev->cdrom_capacity;
    uint32_t max = cdrom_drive_max_sectors(dev);
    /* Also never report more than the media type itself allows. */
    if (media == 0 && max > CD_MAX_SECTORS) max = CD_MAX_SECTORS;
    else if (media == 1 && max > DVD_MAX_SECTORS) max = DVD_MAX_SECTORS;
    else if (media == 2 && max > HDDVD_MAX_SECTORS) max = HDDVD_MAX_SECTORS;
    else if (media == 3 && max > BD_MAX_SECTORS) max = BD_MAX_SECTORS;
    if (dev->cdrom_capacity > max)
        dev->cdrom_capacity = max;
    return dev->cdrom_capacity;
}

/* Returns 1 if the media should be rejected under the current restriction policy. */
static int
cdrom_media_rejected(const cdrom_t *dev, int media_type, uint32_t capacity)
{
    if (!dev->restricted_capacity)
        return 0;
    if (!cdrom_reads_media(dev->type, media_type))
        return 1;
    /* Size exceeds what this drive type is allowed to accept. */
    if (capacity > cdrom_drive_max_sectors(dev))
        return 1;
    return 0;
}

void
cdrom_update_status(cdrom_t *dev)
{
    const int  was_empty = (dev->cd_status == CD_STATUS_EMPTY);

    if (dev->ops->load != NULL)
        dev->ops->load(dev->local);

    /* All good, reset state. */
    dev->seek_pos       = 0;
    cdrom_audio_restart(dev);

    int media = dev->ops->is_dvd(dev->local);
    uint32_t capacity = dev->ops->get_last_block(dev->local);
    dev->cdrom_capacity = capacity;
    dev->media_type     = cdrom_detect_media_type(dev, media);

    int rejected = cdrom_media_rejected(dev, dev->media_type, capacity);

    if (media == 1) { /* DVD */
        dev->cd_status = rejected ? CD_STATUS_DVD_REJECTED : CD_STATUS_DVD;
    } else if (media == 2) { /* HD DVD */
        dev->cd_status = rejected ? CD_STATUS_HDDVD_REJECTED : CD_STATUS_HDDVD;
    } else if (media == 3) { /* Blu-ray */
        dev->cd_status = rejected ? CD_STATUS_BLURAY_REJECTED : CD_STATUS_BLURAY;
    } else {
        /* CD or unknown. Still reject if it somehow exceeds the drive max. */
        if (rejected)
            dev->cd_status = CD_STATUS_DVD_REJECTED; /* reuse closest rejection */
        else
            dev->cd_status = dev->ops->has_audio(dev->local) ? CD_STATUS_STOPPED :
                                                               CD_STATUS_DATA_ONLY;
    }

    if (!rejected)
        cdrom_clamp_capacity(dev, media);

    dev->cached_sector  = -1;
    dev->subc_sector    = -1;

    dev->dpm_angle = -1.0;

    if ((dev->cd_status != CD_STATUS_EMPTY) &&
        (dev->cd_status != CD_STATUS_DVD_REJECTED) &&
        (dev->cd_status != CD_STATUS_HDDVD_REJECTED) &&
        (dev->cd_status != CD_STATUS_BLURAY_REJECTED)) {
        /* Signal media change to the emulated machine. */
        cdrom_insert(dev->id);

        /* The drive was previously empty, transition directly to UNIT ATTENTION. */
        if (was_empty)
            cdrom_insert(dev->id);
    }
}

/* Reports a change of the disc to media.c. */
static void
cdrom_media_changed(const uint8_t id)
{
#ifndef IS_TEST
    media_changed(MEDIA_CDROM, id);
#else
    (void) id;
#endif
}

int
cdrom_load(cdrom_t *dev, const char *fn, const int skip_insert)
{
    const int  was_empty = cdrom_is_empty(dev->id);
    int        ret       = 0;

    /* Make sure to not STRCPY if the two are pointing
       at the same place. */
    if (fn != dev->image_path)
        strcpy(dev->image_path, fn);

    /* Open the target. */
#ifndef IS_TEST
    if ((strlen(dev->image_path) != 0) &&
        (strstr(dev->image_path, "ioctl://") == dev->image_path))
        dev->local = ioctl_open(dev, dev->image_path);
    else if (cdrom_image_is_dvdram(dev->image_path))
        dev->local = dvdram_image_open(dev, dev->image_path);
    else if ((strstr(dev->image_path, "hsf://") == dev->image_path) ||
             (strstr(dev->image_path, "udf://") == dev->image_path))
        dev->local = image_open(dev, dev->image_path);
    else if (cdrom_image_is_chd(dev->image_path))
        dev->local = chd_image_open(dev, dev->image_path);
    else if (cdrom_image_is_aaru(dev->image_path))
        dev->local = aaru_image_open(dev, dev->image_path);
    else
#endif
    {
        dev->local = image_open(dev, dev->image_path);
#ifndef IS_TEST
        if (!dev->local)
            dev->local = aaru_image_open(dev, dev->image_path);
#endif
    }

    if ((dev->local != NULL) && (strlen(dev->image_path) != 0))
        cdrom_log(dev->log, "Image \"%s\" %s\n", dev->image_path,
                  cdrom_has_dpm(dev) ? "has DPM" : "has no DPM");

    dev->cached_sector  = -1;
    dev->subc_sector    = -1;
    dev->pos_q_valid    = 0;

    dev->dpm_angle = -1.0;

    if (dev->local == NULL) {
        dev->ops           = NULL;
        dev->image_path[0] = 0;

        /* Let the frontend know the image was rejected. */
        cdrom_media_changed(dev->id);

        ret = 1;
    } else {
        /* All good, reset state. */
        dev->seek_pos       = 0;
        cdrom_audio_restart(dev);

        if ((dev->ops->is_empty != NULL) && dev->ops->is_empty(dev->local))
            dev->cd_status = CD_STATUS_EMPTY;
        else {
            int media = dev->ops->is_dvd(dev->local);
            uint32_t capacity = dev->ops->get_last_block(dev->local);
            dev->cdrom_capacity = capacity;
            dev->media_type     = cdrom_detect_media_type(dev, media);

            int rejected = cdrom_media_rejected(dev, dev->media_type, capacity);

#ifndef IS_TEST
            if (rejected)
                warning(plat_get_string(STRING_CDROM_IMAGE_TOO_LARGE), fn);
#endif

            if (media == 1) { /* DVD */
                dev->cd_status = rejected ? CD_STATUS_DVD_REJECTED : CD_STATUS_DVD;
            } else if (media == 2) { /* HD DVD */
                dev->cd_status = rejected ? CD_STATUS_HDDVD_REJECTED : CD_STATUS_HDDVD;
            } else if (media == 3) { /* Blu-ray */
                dev->cd_status = rejected ? CD_STATUS_BLURAY_REJECTED : CD_STATUS_BLURAY;
            } else {
                if (rejected)
                    dev->cd_status = CD_STATUS_DVD_REJECTED;
                else
                    dev->cd_status = dev->ops->has_audio(dev->local) ? CD_STATUS_STOPPED :
                                                                       CD_STATUS_DATA_ONLY;
            }

            if (!rejected)
                cdrom_clamp_capacity(dev, media);
        }

        cdrom_log(dev->log, "CD-ROM capacity: %i sectors (%" PRIi64 " bytes)\n",
                  dev->cdrom_capacity, ((uint64_t) dev->cdrom_capacity) << 11ULL);
    }

#ifdef ENABLE_CDROM_LOG
    cdrom_toc_dump(dev);
#endif

    if (!skip_insert && (dev->cd_status != CD_STATUS_EMPTY) && (dev->cd_status != CD_STATUS_DVD_REJECTED) && (dev->cd_status != CD_STATUS_HDDVD_REJECTED) && (dev->cd_status != CD_STATUS_BLURAY_REJECTED)) {
        /* Signal media change to the emulated machine. */
        cdrom_insert(dev->id);

        /* The drive was previously empty, transition directly to UNIT ATTENTION. */
        if (was_empty)
            cdrom_insert(dev->id);
    }

    /* Everything is set up, so the backend may report changes from here on. */
    if ((dev->local != NULL) && (dev->ops != NULL) && (dev->ops->activate != NULL))
        dev->ops->activate(dev->local);

    return ret;
}

/* Peform a master init on the entire module. */
void
cdrom_global_init(void)
{
    /* Clear the global data. */
    memset(cdrom, 0x00, sizeof(cdrom));

    /* Initialize the CRC16-CCITT table */
    crc16_setup(subq_crc16_table, 0x1021);

    /* Initialize the scramble table. */
    cdrom_generate_scramble_lut(cdrom_scramble_table);

    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        cdrom[i].cached_sector = -1;
        cdrom[i].subc_sector = -1;
    }
}

void
cdrom_hard_reset(void)
{
    cdrom_assigned_letters = 0;

#ifndef IS_TEST
    if (machines[machine].init == machine_at_tandy_vis_init) {
        bool mitsumi_bus_found = false;
        /* Ensure there's at least one Mitsumi bus type used. */
        for (uint8_t i = 0; i < CDROM_NUM; i++) {
            if (cdrom[i].bus_type == CDROM_BUS_MITSUMI) {
                mitsumi_bus_found = true;
                break;
            }
        }
        if (!mitsumi_bus_found) {
            uint8_t slot = 0;
            while ((slot < CDROM_NUM) && cdrom[slot].bus_type)
                slot++;
            if (slot == CDROM_NUM) {
                slot = 0;
                cdrom[0].priv        = NULL;
                cdrom[0].ops         = NULL;
                cdrom[0].local       = NULL;
                cdrom[0].insert      = NULL;
                cdrom[0].close       = NULL;
                cdrom[0].get_volume  = NULL;
                cdrom[0].get_channel = NULL;
                cdrom[0].res         = 0;
            }
            cdrom[slot].bus_type = CDROM_BUS_MITSUMI;
            cdrom[slot].type     = cdrom_get_from_internal_name(CDROM_MITSUMI_DEFAULT);
            cdrom[slot].speed    = cdrom_get_speed(cdrom[slot].type);
        }
    }
#endif

    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        cdrom_t *dev = &cdrom[i];

        if (dev->bus_type) {
            dev->id       = i;

            const char *vendor = cdrom_drive_types[dev->type].vendor;
            const char *model = cdrom_drive_types[dev->type].model;

            dev->is_early   = cdrom_is_early(dev->type);
            dev->is_bcd     = (dev->bus_type == CDROM_BUS_ATAPI) &&
                              !strcmp(vendor, "NEC") && !strcmp(model, "CD-ROM DRIVE:260");
            dev->is_nec     = (dev->bus_type == CDROM_BUS_SCSI) &&
                              !strcmp(vendor, "NEC");
            dev->is_chinon  = !strcmp(vendor, "CHINON");
            dev->is_pioneer = !strcmp(vendor, "PIONEER");
            dev->is_plextor = !strcmp(vendor, "PLEXTOR");
            dev->is_sony    = (dev->bus_type == CDROM_BUS_SCSI) &&
                              (!strcmp(vendor, "DEC") ||
                               !strcmp(vendor, "ShinaKen") ||
                               !strcmp(vendor, "SONY") ||
                               !strcmp(vendor, "TEXEL"));
            dev->is_toshiba = !strcmp(vendor, "TOSHIBA");

            dev->c2_first   = !strcmp(vendor, "NEC") ||
                              !strcmp(vendor, "PLEXTOR");

            cdrom_drive_reset(dev);

#ifndef IS_TEST
            char n[1024] = { 0 };

            sprintf(n, "CD-ROM %i      ", i + 1);
            dev->log = log_open(n);
#endif

            cdrom_log(dev->log, "Hard reset\n");

            switch (dev->bus_type) {
                case CDROM_BUS_ATAPI:
                case CDROM_BUS_SCSI:
#ifndef IS_TEST
                    scsi_cdrom_drive_reset(i);
#endif

                    break;

#ifndef IS_TEST
                case CDROM_BUS_LPT:
                    /*
                     * The bridge is not a device the user picks: assigning the drive
                     * to an LPT port is the whole configuration. It claims the port
                     * with lpt_attach(), first claim wins. The BackPack drives the
                     * drive itself; the others have an IDE board of their own, the
                     * drive is an ATAPI drive on it and needs it first.
                     */
                    if (dev->lpt_bridge == HDD_LPT_BPCK) {
                        scsi_cdrom_drive_reset(i);
                        device_add_inst(&lpt_bpck_device, dev->res + 1);
                    } else {
                        device_add_inst(hdd_lpt_bridge_device(dev->lpt_bridge), dev->res + 1);
                        scsi_cdrom_drive_reset(i);
                    }
                    break;
#endif

                default:
                    break;
            }

            dev->cd_status     = CD_STATUS_EMPTY;
            dev->host_letter = 0xff;

            dev->cached_sector = -1;
            dev->subc_sector = -1;

            if (strlen(dev->image_path) > 0) {
#ifdef _WIN32
                if ((strlen(dev->image_path) >= 1) && (dev->image_path[strlen(dev->image_path) - 1] == '/'))
                    dev->image_path[strlen(dev->image_path) - 1] = '\\';
#else
                if ((strlen(dev->image_path) >= 1) &&
                    (dev->image_path[strlen(dev->image_path) - 1] == '\\'))
                    dev->image_path[strlen(dev->image_path) - 1] = '/';
#endif

                cdrom_load(dev, dev->image_path, 0);
            }

            for (uint32_t j = 0; j < _LUT_SIZE; ++j) {
                dev->_F_LUT[j] = (j << 1) ^ (j & 0x80 ? 0x11d : 0);
                dev->_B_LUT[j ^ dev->_F_LUT[j]] = j;
            }
        }
    }

#ifndef IS_TEST
    sound_cd_thread_reset();
#endif
}

void
cdrom_close(void)
{
    for (uint8_t i = 0; i < CDROM_NUM; i++) {
        cdrom_t *dev = &cdrom[i];

#ifndef IS_TEST
        if (dev->bus_type == CDROM_BUS_SCSI)
            memset(&scsi_devices[dev->scsi_device_id], 0x00, sizeof(scsi_device_t));
#endif

        if (dev->close)
            dev->close(dev->priv);

        cdrom_unload(dev);

        dev->ops  = NULL;
        dev->priv = NULL;

        cdrom_drive_reset(dev);

        if (dev->log != NULL) {
            cdrom_log(dev->log, "Log closed\n");

#ifndef IS_TEST
            log_close(dev->log);
#endif
            dev->log = NULL;
        }
    }
}

/* Signal disc change to the emulated machine. */
void
cdrom_insert(const uint8_t id)
{
    cdrom_t *dev = &cdrom[id];

    dev->disc_speed = 0; /* a new disc runs as fast as it goes */

    dev->cached_sector = -1;
    dev->subc_sector = -1;

    if (dev->bus_type && dev->insert)
        dev->insert(dev->priv);
}

void
cdrom_exit(const uint8_t id)
{
    cdrom_t *dev = &cdrom[id];

    strcpy(dev->prev_image_path, dev->image_path);

    dev->cached_sector = -1;
    dev->subc_sector = -1;

    if (dev->ops) {
        cdrom_unload(dev);

        dev->ops = NULL;
    }

    memset(dev->image_path, 0, sizeof(dev->image_path));

    cdrom_log(dev->log, "cdrom_exit(): cdrom_insert()\n");
    cdrom_insert(id);
}

int
cdrom_is_empty(const uint8_t id)
{
    const cdrom_t *dev = &cdrom[id];
    int            ret = 0;

    /* This entire block should be in cdrom.c/cdrom_eject(dev*) ... */
    if ((strlen(dev->image_path) == 0) || (dev->cd_status == CD_STATUS_EMPTY))
        /* Switch from empty to empty. Do nothing. */
        ret = 1;

    return ret;
}

int
cdrom_is_playing(const uint8_t id)
{
    const cdrom_t *dev = &cdrom[id];

    return (dev->cd_status == CD_STATUS_PLAYING);
}

int
cdrom_is_paused(const uint8_t id)
{
    const cdrom_t *dev = &cdrom[id];

    return (dev->cd_status == CD_STATUS_PAUSED);
}

int
cdrom_mount(const uint8_t id, const char *path, UNUSED(int wp), int *left_out)
{
    cdrom_t  *dev       = &cdrom[id];
    const int was_empty = cdrom_is_empty(id);
    char      fn[MAX_IMAGE_PATH_LEN] = { 0 };

    if (left_out)
        *left_out = 0;

    if ((path == NULL) || (path[0] == 0x00)) {
        cdrom_eject(id);
        return 0;
    }

    /* Copy the path first: it may be the drive's own image_path. */
    snprintf(fn, sizeof(fn), "%s", path);

    cdrom_exit(id);

    memcpy(dev->image_path, fn, sizeof(dev->image_path));

    const size_t len = strlen(dev->image_path);
#ifdef _WIN32
    if (dev->image_path[len - 1] == '/')
        dev->image_path[len - 1] = '\\';
#else
    if (dev->image_path[len - 1] == '\\')
        dev->image_path[len - 1] = '/';
#endif

    cdrom_load(dev, dev->image_path, 1);

    dev->swapped = !was_empty;

    /* Signal media change to the emulated machine. */
    if (dev->insert) {
        dev->insert(dev->priv);

        /* The drive was previously empty, transition directly to UNIT ATTENTION. */
        if (was_empty)
            dev->insert(dev->priv);
    }

    cdrom_media_changed(id);

    return 0;
}

void
cdrom_eject(const uint8_t id)
{
    if (cdrom[id].image_path[0] == 0x00)
        return;

    cdrom_exit(id);
    cdrom_media_changed(id);
}

void
cdrom_reload(const uint8_t id)
{
    cdrom_t *dev = &cdrom[id];

    if ((dev->image_path[0] != 0x00) || (dev->prev_image_path[0] == 0x00) ||
        (strcmp(dev->image_path, dev->prev_image_path) == 0)) {
        /* Switch from empty to empty. Do nothing. */
        return;
    }

    cdrom_unload(dev);

    dev->ops = NULL;
    memset(dev->image_path, 0, sizeof(dev->image_path));

    /* Reload the previous image. */
    strcpy(dev->image_path, dev->prev_image_path);

    const size_t len = strlen(dev->image_path);
#ifdef _WIN32
    if (dev->image_path[len - 1] == '/')
        dev->image_path[len - 1] = '\\';
#else
    if (dev->image_path[len - 1] == '\\')
        dev->image_path[len - 1] = '/';
#endif

    cdrom_load(dev, dev->image_path, 0);
    cdrom_media_changed(id);
}

static int
cdrom_media_is_present(const uint8_t id)
{
    return cdrom[id].bus_type != CDROM_BUS_DISABLED;
}

static int
cdrom_media_is_empty(const uint8_t id)
{
    return cdrom[id].image_path[0] == 0x00;
}

static const char *
cdrom_media_get_path(const uint8_t id)
{
    return cdrom[id].image_path;
}

const media_ops_t cdrom_media_ops = {
    .count              = CDROM_NUM,
    .is_present         = cdrom_media_is_present,
    .is_empty           = cdrom_media_is_empty,
    .is_write_protected = NULL,
    .get_path           = cdrom_media_get_path,
    .mount              = cdrom_mount,
    .eject              = cdrom_eject,
    .reload             = cdrom_reload,
};
