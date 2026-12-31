/*
 * The drive table's per-disc-type speeds, and what follows from them: which
 * discs a drive takes, the speeds it reads and writes them at, and the
 * profiles GET CONFIGURATION reports. Discs come from a stand-in backend.
 */
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>
extern "C" {
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/cdrom.h>
#include <beige/hdc_ide.h>
#include <beige/scsi_cdrom.h>
}

namespace {
int
typeOf(const char *name)
{
    const int type = cdrom_get_from_internal_name(name);

    EXPECT_STRNE(cdrom_get_internal_name(type), "") << name;
    return type;
}

const cdrom_media_speed_t &
speedOf(const int type, const int media)
{
    return cdrom_drive_types[type].media[media];
}

bool
isGenericRow(const int type)
{
    return !std::strcmp(cdrom_drive_types[type].vendor, EMU_NAME);
}

/* Every row but the empty one at the end. */
std::vector<int>
allTypes()
{
    std::vector<int> types;

    for (int t = 0; cdrom_drive_types[t].internal_name[0] != '\0'; t++)
        types.push_back(t);
    return types;
}

TEST(DriveTableTest, EveryDriveReadsPressedCds)
{
    for (const int t : allTypes())
        EXPECT_NE(speedOf(t, CDROM_MEDIA_CD_ROM).read, 0) << cdrom_get_internal_name(t);
}

TEST(DriveTableTest, OnlyGenericDrivesLeaveSpeedsToTheUser)
{
    for (const int t : allTypes()) {
        if (isGenericRow(t))
            continue;
        for (int m = 0; m < CDROM_MEDIA_COUNT; m++) {
            EXPECT_GE(speedOf(t, m).read, 0) << cdrom_get_internal_name(t) << " medium " << m;
        }
    }
}

TEST(DriveTableTest, DriveFamiliesBuildOnEachOther)
{
    for (const int t : allTypes()) {
        const char *name = cdrom_get_internal_name(t);
        const bool  dvd  = speedOf(t, CDROM_MEDIA_DVD_ROM).read != 0;

        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_DVD_RAM).read == 0)) << name;
        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_HDDVD_ROM).read == 0)) << name;
        EXPECT_TRUE(dvd || (speedOf(t, CDROM_MEDIA_BD_ROM).read == 0)) << name;
    }
}

TEST(DriveTableTest, RecordableDiscsReadNoFasterThanPressedOnes)
{
    for (const int t : allTypes()) {
        if (isGenericRow(t))
            continue;
        const char *name = cdrom_get_internal_name(t);

        EXPECT_LE(speedOf(t, CDROM_MEDIA_CD_R).read, speedOf(t, CDROM_MEDIA_CD_ROM).read) << name;
        EXPECT_LE(speedOf(t, CDROM_MEDIA_CD_RW).read, speedOf(t, CDROM_MEDIA_CD_ROM).read) << name;
        EXPECT_LE(speedOf(t, CDROM_MEDIA_DVD_RAM).read, speedOf(t, CDROM_MEDIA_DVD_ROM).read) << name;
    }
}

TEST(DriveTableTest, InternalNamesAreUnique)
{
    /* Two rows share this one; configurations name it, so it can not simply change. */
    const std::set<std::string> known = { "liteon_812s" };
    std::set<std::string>       seen;

    for (const int t : allTypes()) {
        const std::string name = cdrom_get_internal_name(t);

        if (!seen.insert(name).second) {
            EXPECT_TRUE(known.count(name)) << name << " is used twice";
        }
    }
}

TEST(DriveTableTest, GenericHdDrivesTakeTheirOwnFormats)
{
    EXPECT_TRUE(cdrom_is_hd_dvd(typeOf("86hddvd")));
    EXPECT_FALSE(cdrom_is_bd(typeOf("86hddvd")));
    EXPECT_FALSE(cdrom_is_hd_dvd(typeOf("86bd")));
    EXPECT_TRUE(cdrom_is_bd(typeOf("86bd")));
    EXPECT_TRUE(cdrom_is_hd_dvd(typeOf("86ultra")));
    EXPECT_TRUE(cdrom_is_bd(typeOf("86ultra")));
    EXPECT_FALSE(cdrom_is_hd_dvd(typeOf("86dvd")));
    EXPECT_FALSE(cdrom_is_bd(typeOf("86dvd")));
}

TEST(DriveTableTest, SpeedGetters)
{
    EXPECT_EQ(cdrom_get_speed(typeOf("86cd")), -1);
    EXPECT_TRUE(cdrom_is_generic(typeOf("86cd")));
    EXPECT_FALSE(cdrom_is_generic(typeOf("asus_520")));
    EXPECT_EQ(cdrom_get_speed(typeOf("asus_520")), 52);
    EXPECT_EQ(cdrom_get_dvd_speed(typeOf("asus_520")), 0);
    EXPECT_EQ(cdrom_get_dvd_speed(typeOf("hldtst_4160")), 16);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("plextor_b900a")), 2);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("nec_hr1100a")), 2);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("86ultra")), -1);
    EXPECT_EQ(cdrom_get_hd_speed(typeOf("hldtst_4160")), 0);
}

/* A disc in the stand-in backend. */
struct Disc {
    int      is_dvd;   /* What ops->is_dvd() returns: 0 CD, 1 DVD, 2 HD DVD, 3 Blu-ray. */
    uint32_t sectors;
    int      cd_type;  /* What ops->get_cd_media_type() returns, -1 for no such op. */
};

const Disc kCd     = { 0, 300000, -1 };
const Disc kCdR    = { 0, 300000, CDROM_MEDIA_CD_R };
const Disc kCdRw   = { 0, 300000, CDROM_MEDIA_CD_RW };
const Disc kDvd    = { 1, 2000000, -1 };
const Disc kHdDvd  = { 2, 10000000, -1 };
const Disc kBd     = { 3, 12000000, -1 };
const Disc kBigBd  = { 3, 20000000, -1 };
const Disc kBigDvd = { 1, 9000000, -1 };

const Disc *current_disc;

int
discIsDvd(const void *)
{
    return current_disc->is_dvd;
}

uint32_t
discLastBlock(const void *)
{
    return current_disc->sectors;
}

int
discCdType(const void *)
{
    return current_disc->cd_type;
}

int
discNo(const void *)
{
    return 0;
}

int
discYes(const void *)
{
    return 1;
}

void
discClose(void *)
{
}

class MediaTest : public ::testing::Test {
protected:
    cdrom_t      *drv = &cdrom[0];
    scsi_cdrom_t *dev = nullptr;
    cdrom_ops_t   ops{};

    void SetUp() override
    {
        std::memset(scsi_devices, 0x00, sizeof(scsi_devices));
    }

    void TearDown() override
    {
        if (drv->priv != nullptr) {
            scsi_cdrom_t *d = static_cast<scsi_cdrom_t *>(drv->priv);

            free(d->buffer);
            free(d);
        }
        std::memset(drv, 0x00, sizeof(cdrom_t));
    }

    void attach(const char *name, const int restricted = 1, const int bus = CDROM_BUS_SCSI)
    {
        TearDown();
        drv->type                = typeOf(name);
        drv->bus_type            = bus;
        drv->is_early            = cdrom_is_early(drv->type);
        drv->speed               = 24;
        drv->dvd_speed           = 6;
        drv->hd_speed            = 2;
        drv->restricted_capacity = restricted;
        scsi_cdrom_drive_reset(0);

        dev = static_cast<scsi_cdrom_t *>(drv->priv);
        ASSERT_NE(dev, nullptr);

        drv->real_speed = cdrom_is_generic(drv->type) ? drv->speed : cdrom_get_speed(drv->type);
        drv->cur_speed  = drv->real_speed;
    }

    void insert(const Disc &disc)
    {
        current_disc           = &disc;
        ops                    = {};
        ops.is_dvd             = discIsDvd;
        ops.get_last_block     = discLastBlock;
        ops.has_audio          = discNo;
        ops.has_data           = discYes;
        ops.close              = discClose;
        ops.get_cd_media_type  = (disc.cd_type >= 0) ? discCdType : nullptr;
        drv->ops               = &ops;
        drv->local             = &ops;
        drv->cd_status         = CD_STATUS_EMPTY;
        cdrom_update_status(drv);
    }

    bool rejected() const
    {
        return (drv->cd_status == CD_STATUS_DVD_REJECTED) || (drv->cd_status == CD_STATUS_HDDVD_REJECTED) ||
               (drv->cd_status == CD_STATUS_BLURAY_REJECTED);
    }

    /*
     * GET CONFIGURATION, all features, as a guest sends it; the second try is past UNIT ATTENTION.
     */
    std::vector<uint8_t> configuration()
    {
        const uint8_t cdb[12] = { 0x46, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0, 0, 0 };

        for (int i = 0; i < 2; i++) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if ((dev->sense[2] & 0x0f) == 0)
                break;
        }
        EXPECT_EQ(dev->sense[2] & 0x0f, 0);

        const uint32_t len = (dev->buffer[0] << 24) | (dev->buffer[1] << 16) | (dev->buffer[2] << 8) | dev->buffer[3];
        return { dev->buffer, dev->buffer + len + 4 };
    }

    std::vector<int> profiles()
    {
        const auto       b = configuration();
        std::vector<int> list;

        EXPECT_EQ((b[8] << 8) | b[9], 0);
        for (int i = 12; i < (12 + b[11]); i += 4)
            list.push_back((b[i] << 8) | b[i + 1]);
        return list;
    }

    int currentProfile()
    {
        const auto b = configuration();

        return (b[6] << 8) | b[7];
    }

    bool hasFeature(const int code)
    {
        const auto b = configuration();

        for (size_t i = 8; (i + 4) <= b.size(); i += 4 + b[i + 3])
            if (((b[i] << 8) | b[i + 1]) == code)
                return true;
        return false;
    }
};

TEST_F(MediaTest, NecAtapiDeviceReset)
{
    const struct {
        const char *drive;
        uint8_t     status;
        uint16_t    cylinder;
    } cases[] = {
        { "nec_260_early", 0x50, 0x0000 },
        { "nec_260", 0x50, 0x0000 },
        { "nec_289", 0x00, 0xeb14 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        ide_t    ide{};
        ide_tf_t tf{};

        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach(c.drive, 1, CDROM_BUS_ATAPI);
        EXPECT_EQ(tf.atastat, c.status);
        EXPECT_EQ(tf.cylinder, c.cylinder);

        tf.atastat  = 0x80;
        tf.cylinder = 0x1234;
        ide.device_reset(ide.sc);
        ide_drives[0] = nullptr;

        EXPECT_EQ(tf.atastat, c.status);
        EXPECT_EQ(tf.cylinder, c.cylinder);
    }
}

TEST_F(MediaTest, NecAtapiRead10PhaseSize)
{
    const uint8_t cdb[12] = { 0x28, 0, 0, 0, 0, 23, 0, 0, 3 };
    const struct {
        const char *drive;
        int         bytes;
    } cases[] = {
        { "nec_260_early", 2048 },
        { "nec_260", 2048 },
        { "nec_289", 6144 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        ide_t    ide{};
        ide_tf_t tf{};

        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach(c.drive, 1, CDROM_BUS_ATAPI);
        insert(kCd);

        drv->cdrom_capacity = kCd.sectors;
        ops.read_sector     = [](const void *, uint8_t *buffer, uint32_t) {
            std::memset(buffer, 0, RAW_SECTOR_SIZE);
            buffer[15] = 1; /* Mode 1 */
            return 2;       /* Synthesized sector without EDC. */
        };

        for (int i = 0; i < 2; i++) {
            tf.request_length = 6144;
            ide.packet_command(ide.sc, cdb);
            if ((dev->packet_status != PHASE_ERROR) || ((tf.error >> 4) != SENSE_UNIT_ATTENTION))
                break;
        }
        ide_drives[0] = nullptr;

        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN);
        EXPECT_EQ(dev->packet_len, 6144);
        EXPECT_EQ(tf.request_length, c.bytes);
        EXPECT_EQ(dev->max_transfer_len, c.bytes);
    }
}

/*
 * Reads at the end of the disc. The backend, like an image, has nothing past
 * the last block. Windows 9x reads 8 KB at a time, also across the end, and
 * took a read that ended there without data or an error for a good one.
 */
class DiscEndTest : public MediaTest {
protected:
    enum Transfer { SCSI, PIO, DMA };

    const uint32_t last = kCd.sectors;
    ide_t          ide{};
    ide_tf_t       tf{};
    Transfer       how = SCSI;

    void setUp(const Transfer transfer)
    {
        how           = transfer;
        ide           = {};
        tf            = {};
        ide.tf        = &tf;
        ide_drives[0] = &ide;
        attach("86cd", 1, (how == SCSI) ? CDROM_BUS_SCSI : CDROM_BUS_ATAPI);
        insert(kCd);
        ops.read_sector = [](const void *, uint8_t *buffer, uint32_t lba) {
            if (lba > kCd.sectors)
                return 0;
            std::memset(buffer, static_cast<int>(lba & 0xff), RAW_SECTOR_SIZE);
            buffer[15] = 1; /* Mode 1 */
            return 2;       /* Synthesized sector without EDC. */
        };
        /* Past UNIT ATTENTION. */
        command({ 0x00 });
        command({ 0x00 });
    }

    ~DiscEndTest() override
    {
        ide_drives[0] = nullptr;
    }

    void command(const std::array<uint8_t, 12> &cdb)
    {
        tf.request_length = 65534;
        tf.features       = (how == DMA) ? 1 : 0;
        if (how == SCSI) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb.data());
        } else
            ide.packet_command(ide.sc, cdb.data());
    }

    void read10(const uint32_t lba, const int count)
    {
        command({ 0x28, 0, static_cast<uint8_t>(lba >> 24), static_cast<uint8_t>(lba >> 16),
                  static_cast<uint8_t>(lba >> 8), static_cast<uint8_t>(lba), 0,
                  static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count) });
    }

    void read12(const uint32_t lba, const uint32_t count)
    {
        command({ 0xa8, 0, static_cast<uint8_t>(lba >> 24), static_cast<uint8_t>(lba >> 16),
                  static_cast<uint8_t>(lba >> 8), static_cast<uint8_t>(lba),
                  static_cast<uint8_t>(count >> 24), static_cast<uint8_t>(count >> 16),
                  static_cast<uint8_t>(count >> 8), static_cast<uint8_t>(count) });
    }

    /* The drive has the whole read, block for block. */
    void expectData(const uint32_t lba, const int count, const int size = 2048)
    {
        ASSERT_EQ(dev->packet_status, (how == PIO) ? PHASE_DATA_IN : PHASE_DATA_IN_DMA);
        while ((how == DMA) && (dev->sector_len > 0)) { /* A sector for each transfer. */
            ide.read(ide.sc);
            ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        }
        EXPECT_EQ(dev->buffer_pos, static_cast<uint32_t>(count * size));
        for (int i = 0; i < count; i++) {
            const uint8_t want = ((lba + i) * size / 2048) & 0xff;

            EXPECT_EQ(dev->buffer[i * size], want) << "block " << i;
            EXPECT_EQ(dev->buffer[((i + 1) * size) - 1], want) << "block " << i;
        }
        command({ 0x00 }); /* Done with it. */
    }

    void expectError(const int key, const int asc)
    {
        EXPECT_EQ(dev->packet_status, PHASE_ERROR);
        EXPECT_TRUE(dev->tf->status & ERR_STAT);
        EXPECT_EQ(dev->sense[2] & 0x0f, key);
        EXPECT_EQ(dev->sense[12], asc);
        EXPECT_EQ(dev->buffer_pos, 0u) << "data before the error";
    }

    void expectOutOfRange(const uint32_t first)
    {
        expectError(SENSE_ILLEGAL_REQUEST, ASC_LBA_OUT_OF_RANGE);
        EXPECT_EQ((dev->sense[3] << 24) | (dev->sense[4] << 16) | (dev->sense[5] << 8) | dev->sense[6],
                  static_cast<int>(first));
    }
};

TEST_F(DiscEndTest, ReadsUpToTheLastBlock)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        setUp(t);
        read10(last, 1);
        expectData(last, 1);
        read10(last - 3, 4);
        expectData(last - 3, 4);
        read12(last - 15, 16);
        expectData(last - 15, 16);
    }
}

TEST_F(DiscEndTest, ReadsAcrossTheEndFailWithoutData)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        for (const auto &[lba, count] : std::vector<std::pair<uint32_t, int>> {
                 { last - 2, 4 }, { last, 2 }, { last - 14, 16 }, { last + 1, 1 }, { last + 100, 4 } }) {
            SCOPED_TRACE(lba);
            setUp(t);
            read10(lba, count);
            expectOutOfRange(std::max(lba, last + 1));
            /* Then the guest reads what there is, block by block. */
            if (lba <= last) {
                read10(lba, 1);
                expectData(lba, 1);
            }
        }
        setUp(t);
        read12(last, 0xffffffff);
        expectOutOfRange(last + 1);
    }
}

TEST_F(DiscEndTest, SmallBlocksReachTheEndOfTheDisc)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        const uint32_t end = (last + 1) * 4;

        setUp(t);
        drv->sector_size  = 512;
        dev->sector_type  = 0x48;
        dev->sector_flags = 0x0010;
        read10(end - 4, 4);
        expectData(end - 4, 4, 512);
        read10(end - 1, 2);
        expectOutOfRange(end);
    }
}

/* Whatever the reason, a read that fails says so. */
TEST_F(DiscEndTest, FailedReadsNeverEndAsGood)
{
    for (const Transfer t : { SCSI, PIO, DMA }) {
        SCOPED_TRACE(t);
        setUp(t);
        ops.read_sector = [](const void *, uint8_t *, uint32_t) { return 0; };
        read10(100, 1);
        expectError(SENSE_ILLEGAL_REQUEST, ASC_ILLEGAL_MODE_FOR_THIS_TRACK);
        ops.read_sector = [](const void *, uint8_t *, uint32_t) { return -1; };
        read10(200, 1);
        EXPECT_EQ(dev->packet_status, PHASE_ERROR);
        EXPECT_NE(dev->sense[2] & 0x0f, SENSE_NONE);
    }
}

TEST_F(MediaTest, NecScsiInquiryVersion)
{
    const uint8_t cdb[12] = { 0x12, 0, 0, 0, 36 };
    const struct {
        const char *drive;
        int         version;
    } cases[] = {
        /* SCSI-1, 0 according to the -75 and -77 manuals. */
        { "nec_25", 0 },
        { "nec_75", 0 },
        { "nec_77", 0 },
        /* SCSI-2. */
        { "nec_38", 2 },
        { "nec_211", 2 },
        { "nec_464", 2 },
        { "nec_900", 2 },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.drive);
        attach(c.drive);
        scsi_devices[0][0].buffer_length = -1;
        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        EXPECT_EQ(dev->buffer[2], c.version);
    }
}

/* Sets up the raw TOC of the disc below: { session, point, start frame }. */
struct TocEntry {
    int      session;
    int      point;
    uint32_t frame;
};

std::vector<TocEntry> raw_toc;

void
discRawToc(const void *, int *num, uint8_t *rti)
{
    raw_track_info_t *out = reinterpret_cast<raw_track_info_t *>(rti);

    *num = static_cast<int>(raw_toc.size());
    for (const auto &e : raw_toc) {
        out->session = e.session;
        out->adr_ctl = 0x14;
        out->point   = e.point;
        out->pm      = e.frame / 4500;
        out->ps      = (e.frame / 75) % 60;
        out->pf      = e.frame % 75;
        out++;
    }
}

TEST_F(MediaTest, NecReadTocReportsTheLastSession)
{
    const uint8_t cdb[12] = { 0xde, 0x03, 0xb0 };
    const struct {
        const char            *what;
        std::vector<TocEntry>  toc;
        std::array<uint8_t, 4> reply; /* Bytes 14 to 17. */
    } cases[] = {
        { "one session",
          { { 1, 0xa0, 0 }, { 1, 0xa1, 0 }, { 1, 0xa2, 9150 }, { 1, 1, 150 }, { 1, 2, 4650 } },
          { 0x00, 0x00, 0x00, 0x00 } },
        /* Track 3 at LBA 108439, 24:05:64. */
        { "two sessions",
          { { 1, 0xa0, 0 }, { 1, 0xa1, 0 }, { 1, 0xa2, 97189 }, { 1, 1, 150 }, { 1, 2, 4650 },
            { 2, 0xa0, 0 }, { 2, 0xa1, 0 }, { 2, 0xa2, 162196 }, { 2, 3, 108589 }, { 2, 4, 150000 } },
          { 0xb0, 0x24, 0x05, 0x64 } },
        { "three sessions",
          { { 1, 0xa2, 9150 }, { 1, 1, 150 }, { 2, 0xa2, 30000 }, { 2, 2, 20550 },
            { 3, 0xa2, 60000 }, { 3, 3, 150 + 45074 } },
          { 0xb0, 0x10, 0x00, 0x74 } },
    };

    for (const auto &c : cases) {
        SCOPED_TRACE(c.what);
        attach("nec_900");
        drv->is_nec = 1;
        insert(kCd);
        ops.get_raw_track_info = discRawToc;
        raw_toc                = c.toc;

        /* Stale data must not get into the reply. */
        free(dev->buffer);
        dev->buffer    = static_cast<uint8_t *>(std::malloc(2048));
        dev->buffer_sz = 2048;
        std::memset(dev->buffer, 0xff, 2048);

        for (int i = 0; i < 2; i++) {
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if (dev->packet_status != PHASE_ERROR)
                break;
        }
        ASSERT_EQ(dev->packet_status, PHASE_DATA_IN_DMA);
        EXPECT_EQ(scsi_devices[0][0].buffer_length, 22);
        for (int i = 0; i < 4; i++)
            EXPECT_EQ(dev->buffer[14 + i], c.reply[i]) << "byte " << (14 + i);
        for (int i = 3; i < 14; i++)
            EXPECT_EQ(dev->buffer[i], 0) << "byte " << i;
    }
}

TEST_F(MediaTest, ProfilesFollowTheTable)
{
    const struct {
        const char      *drive;
        std::vector<int> profiles;
    } cases[] = {
        { "86cd", { 0x08 } },
        { "86dvd", { 0x08, 0x10 } },
        { "86hddvd", { 0x08, 0x10, 0x50 } },
        { "86bd", { 0x08, 0x10, 0x40 } },
        { "86ultra", { 0x08, 0x10, 0x12, 0x50, 0x40 } },
        { "hldtst_h10n", { 0x08, 0x10, 0x12, 0x40 } },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        EXPECT_EQ(profiles(), c.profiles) << c.drive;
    }
}

TEST_F(MediaTest, HdReadFeaturesFollowTheTable)
{
    attach("86bd");
    EXPECT_TRUE(hasFeature(0x40));
    EXPECT_FALSE(hasFeature(0x50));
    attach("86hddvd");
    EXPECT_FALSE(hasFeature(0x40));
    EXPECT_TRUE(hasFeature(0x50));
    attach("86ultra");
    EXPECT_TRUE(hasFeature(0x40));
    EXPECT_TRUE(hasFeature(0x50));
    attach("86dvd");
    EXPECT_FALSE(hasFeature(0x40));
    EXPECT_FALSE(hasFeature(0x50));
}

TEST_F(MediaTest, DiscTypeComesFromTheBackend)
{
    const struct {
        const Disc *disc;
        int         media;
    } cases[] = {
        { &kCd, CDROM_MEDIA_CD_ROM },   { &kCdR, CDROM_MEDIA_CD_R },       { &kCdRw, CDROM_MEDIA_CD_RW },
        { &kDvd, CDROM_MEDIA_DVD_ROM }, { &kHdDvd, CDROM_MEDIA_HDDVD_ROM }, { &kBd, CDROM_MEDIA_BD_ROM },
    };

    attach("86ultra");
    for (const auto &c : cases) {
        insert(*c.disc);
        EXPECT_EQ(drv->media_type, c.media);
        EXPECT_FALSE(rejected());
    }
}

TEST_F(MediaTest, DrivesRejectDiscTypesTheyDoNotRead)
{
    const struct {
        const char *drive;
        const Disc *disc;
        bool        rejected;
    } cases[] = {
        { "86cd", &kDvd, true },           { "86dvd", &kDvd, false },
        { "86dvd", &kHdDvd, true },        { "86hddvd", &kHdDvd, false },
        { "86hddvd", &kBd, true },         { "86bd", &kBd, false },
        { "86bd", &kHdDvd, true },         { "86ultra", &kHdDvd, false },
        { "86ultra", &kBd, false },        { "86cd", &kCdRw, false },
        { "chinon_431", &kCdRw, false },  { "86dvd", &kBigDvd, true },
        { "86ultra", &kBigBd, false },     { "86hddvd", &kBigDvd, false },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        insert(*c.disc);
        EXPECT_EQ(rejected(), c.rejected) << c.drive << " disc " << c.disc->is_dvd;

        attach(c.drive, 0);
        insert(*c.disc);
        EXPECT_FALSE(rejected()) << c.drive << " disc " << c.disc->is_dvd << " unrestricted";
    }
}

TEST_F(MediaTest, CurrentProfileFallsBackToThePressedOne)
{
    const struct {
        const char *drive;
        const Disc *disc;
        int         profile;
    } cases[] = {
        { "86cd", &kCdRw, 0x08 }, { "86cd", &kCdR, 0x08 }, { "86dvd", &kDvd, 0x10 },
        { "86ultra", &kHdDvd, 0x50 }, { "86ultra", &kBd, 0x40 },
    };

    for (const auto &c : cases) {
        attach(c.drive);
        insert(*c.disc);
        EXPECT_EQ(currentProfile(), c.profile) << c.drive << " disc " << c.disc->is_dvd;
    }
}

TEST_F(MediaTest, ReadSpeedFollowsTheDisc)
{
    attach("pioneer_110d");
    insert(kCd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 40);
    insert(kCdR);
    EXPECT_EQ(cdrom_get_active_speed(drv), 40);
    insert(kCdRw);
    EXPECT_EQ(cdrom_get_active_speed(drv), 32);
    drv->cur_speed = 4;
    EXPECT_EQ(cdrom_get_active_speed(drv), 4);

    attach("hitachi_7500");
    insert(kDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 12);

    attach("86dvd");
    insert(kDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 6);

    attach("86ultra");
    insert(kHdDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);

    /* Taken anyway, an HD DVD goes at the drive's Blu-ray speed. */
    attach("plextor_b900a", 0);
    insert(kHdDvd);
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);
}

/* A guest may ask for the 4-byte header alone; the whole structure is still built. */
TEST_F(MediaTest, ReadDvdStructureWithShortAllocation)
{
    attach("86dvd");
    insert(kDvd);

    const uint8_t cdb[12] = { 0xad, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x04, 0, 0 };

    /* The second try is past the UNIT ATTENTION of the new disc. */
    for (int i = 0; i < 2; i++) {
        scsi_devices[0][0].buffer_length = -1;
        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
        if (dev->packet_status != PHASE_ERROR)
            break;
    }
    ASSERT_NE(dev->packet_status, PHASE_ERROR);
    ASSERT_NE(dev->buffer, nullptr);
    EXPECT_GE(dev->buffer_sz, 2048u + 4u);
    EXPECT_EQ((dev->buffer[0] << 8) | dev->buffer[1], 2048 + 2);
    EXPECT_EQ(dev->buffer[4], 0x01); /* DVD-ROM, part version 1. */
}

TEST_F(MediaTest, ReadTocLengthIgnoresAllocationLength)
{
    struct {
        uint8_t format;
        uint8_t start;
        int     size;
    } static const cases[] = {
        { CD_TOC_NORMAL,  0,    4 + (3 * 8)  },
        { CD_TOC_NORMAL,  2,    4 + (2 * 8)  },
        { CD_TOC_NORMAL,  0xaa, 4 + 8        },
        { CD_TOC_SESSION, 0,    4 + 8        },
        { CD_TOC_RAW,     1,    4 + (5 * 11) }
    };

    for (const int bus : { CDROM_BUS_SCSI, CDROM_BUS_ATAPI }) {
        for (const auto &c : cases) {
            for (const int len : { 4, 7, 12, 65535 }) {
                SCOPED_TRACE(std::to_string(bus) + " " + std::to_string(c.format) + " " +
                             std::to_string(c.start) + " " + std::to_string(len));
                ide_t         ide{};
                ide_tf_t      tf{};
                const uint8_t cdb[12] = { 0x43, 0, c.format, 0, 0, 0, c.start, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len) };

                ide.tf        = &tf;
                ide_drives[0] = &ide;
                attach("86cd", 1, bus);
                insert(kCd);
                ops.get_raw_track_info = [](const void *, int *num, uint8_t *rti) {
                    static const raw_track_info_t tracks[] = {
                        { 1, 0x14, 0, 0xa0, 0, 0, 0, 0, 1,  0, 0 },
                        { 1, 0x14, 0, 0xa1, 0, 0, 0, 0, 2,  0, 0 },
                        { 1, 0x14, 0, 0xa2, 0, 0, 0, 0, 40, 0, 0 },
                        { 1, 0x14, 0, 1,    0, 0, 0, 0, 0,  2, 0 },
                        { 1, 0x14, 0, 2,    0, 0, 0, 0, 20, 0, 0 }
                    };

                    *num = 5;
                    std::memcpy(rti, tracks, sizeof(tracks));
                };

                /* The second try is past UNIT ATTENTION. */
                for (int i = 0; i < 2; i++) {
                    tf.request_length = 65534;
                    if (bus == CDROM_BUS_ATAPI)
                        ide.packet_command(ide.sc, cdb);
                    else {
                        scsi_devices[0][0].buffer_length = -1;
                        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
                    }
                    if (dev->packet_status != PHASE_ERROR)
                        break;
                }
                ide_drives[0] = nullptr;

                ASSERT_EQ(dev->packet_status, (bus == CDROM_BUS_SCSI) ? PHASE_DATA_IN_DMA : PHASE_DATA_IN);
                EXPECT_EQ((bus == CDROM_BUS_SCSI) ? scsi_devices[0][0].buffer_length : dev->packet_len, std::min(len, c.size));
                EXPECT_EQ((dev->buffer[0] << 8) | dev->buffer[1], c.size - 2);
            }
        }
    }
}

/* A DVD-RAM disc in the stand-in backend, 1000 blocks. */
std::vector<uint8_t> ram(1000 * 2048);
int                  ram_fails;

class DvdRamTest : public MediaTest {
protected:
    ide_t    ide{};
    ide_tf_t tf{};

    void insertRam(const int wp = 0)
    {
        static const Disc disc = { 1, 999, -1 };

        ram.assign(ram.size(), 0x00);
        ram_fails    = 0;
        drv->dvd_ram = 1;
        insert(disc);
        drv->dvd_ram_wp     = wp;
        drv->cdrom_capacity = 999;
        ops.write_blocks    = [](void *, const uint8_t *buffer, const uint32_t lba, const uint32_t count) {
            if (ram_fails)
                return -1;
            std::memcpy(&ram[lba * 2048], buffer, count * 2048);
            return 0;
        };
        ops.read_sector = [](const void *, uint8_t *buffer, const uint32_t lba) {
            std::memset(buffer, 0, 2448);
            buffer[15] = 1;
            std::memcpy(buffer + 16, &ram[lba * 2048], 2048);
            return 2;
        };
    }

    /* Sends a command until it gets past the UNIT ATTENTION of a new disc. */
    void command(const std::vector<uint8_t> &bytes)
    {
        uint8_t cdb[16] = { 0 };

        std::copy(bytes.begin(), bytes.end(), cdb);
        for (int i = 0; i < 2; i++) {
            scsi_devices[0][0].buffer_length = -1;
            if (ide_drives[0] != nullptr) {
                tf.request_length = 65534;
                ide.packet_command(ide.sc, cdb);
            } else
                scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if ((dev->packet_status != PHASE_ERROR) || ((dev->tf->error >> 4) != SENSE_UNIT_ATTENTION))
                break;
        }
    }

    /* And its data, for a command that takes some. */
    void commandOut(const std::vector<uint8_t> &bytes, const std::vector<uint8_t> &data)
    {
        command(bytes);
        ASSERT_TRUE((dev->packet_status == PHASE_DATA_OUT) || (dev->packet_status == PHASE_DATA_OUT_DMA));
        ASSERT_EQ(dev->packet_len ? dev->packet_len : scsi_devices[0][0].buffer_length, data.size());
        std::memcpy(dev->buffer, data.data(), data.size());
        if (ide_drives[0] != nullptr)
            ide.phase_data_out(ide.sc);
        else
            scsi_devices[0][0].phase_data_out(reinterpret_cast<scsi_common_t *>(dev));
    }

    /* Sense key and additional sense code. */
    int sense() const
    {
        return ((dev->sense[2] & 0x0f) << 8) | dev->sense[12];
    }
};

const std::vector<uint8_t> kWrite2At5 = { 0x2a, 0, 0, 0, 0, 5, 0, 0, 2, 0, 0, 0 };

TEST_F(DvdRamTest, WritesAndReadsBack)
{
    for (const int bus : { CDROM_BUS_SCSI, CDROM_BUS_ATAPI }) {
        for (const uint8_t op : { 0x2a, 0x2e, 0xaa, 0xae }) {
            SCOPED_TRACE(std::to_string(bus) + " " + std::to_string(op));
            ide.tf        = &tf;
            ide_drives[0] = (bus == CDROM_BUS_ATAPI) ? &ide : nullptr;
            attach("86dvdram", 1, bus);
            insertRam();

            std::vector<uint8_t> cdb = kWrite2At5;
            cdb[0]                   = op;
            if (op >= 0xa0) {
                cdb[8] = 0;
                cdb[9] = 2;
            }
            std::vector<uint8_t> data(4096);
            for (size_t i = 0; i < data.size(); i++)
                data[i] = static_cast<uint8_t>(i * 3 + op);

            /* A block in the read cache must not outlive the write. */
            command({ 0x28, 0, 0, 0, 0, 5, 0, 0, 1, 0, 0, 0 });
            commandOut(cdb, data);
            EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
            EXPECT_EQ(sense(), 0);
            EXPECT_TRUE(std::equal(data.begin(), data.end(), ram.begin() + 5 * 2048));
            EXPECT_EQ(ram[5 * 2048 - 1], 0);
            EXPECT_EQ(ram[7 * 2048], 0);

            command({ 0x28, 0, 0, 0, 0, 5, 0, 0, 1, 0, 0, 0 });
            ASSERT_NE(dev->buffer, nullptr);
            EXPECT_EQ(std::memcmp(dev->buffer, data.data(), 2048), 0);
            ide_drives[0] = nullptr;
        }
    }
}

/* Linux writes 128 KB at a time: over ATAPI, only the first 64 KB arrived. */
TEST_F(DvdRamTest, WritesMoreThan64KBytesAtOnce)
{
    for (const int bus : { CDROM_BUS_SCSI, CDROM_BUS_ATAPI }) {
        SCOPED_TRACE(bus);
        ide.tf        = &tf;
        ide_drives[0] = (bus == CDROM_BUS_ATAPI) ? &ide : nullptr;
        attach("86dvdram", 1, bus);
        insertRam();

        std::vector<uint8_t> data(200 * 2048);
        for (size_t i = 0; i < data.size(); i++)
            data[i] = static_cast<uint8_t>((i * 3) + (i >> 11));

        commandOut({ 0x2a, 0, 0, 0, 0, 5, 0, 0, 200, 0, 0, 0 }, data);
        EXPECT_EQ(sense(), 0);
        EXPECT_TRUE(std::equal(data.begin(), data.end(), ram.begin() + 5 * 2048));
        EXPECT_EQ(ram[205 * 2048], 0);
        ide_drives[0] = nullptr;
    }
}

TEST_F(DvdRamTest, RefusesWritesItCanNotDo)
{
    /* Write-protected: DATA PROTECT, write protected. */
    attach("86dvdram");
    insertRam(1);
    command(kWrite2At5);
    EXPECT_EQ(dev->packet_status, PHASE_ERROR);
    EXPECT_EQ(sense(), 0x727);
    command({ 0x04, 0 });
    EXPECT_EQ(sense(), 0x727);

    /* Past the end: ILLEGAL REQUEST, LBA out of range. */
    insertRam();
    command({ 0x2a, 0, 0, 0, 0x03, 0xe7, 0, 0, 2, 0 });
    EXPECT_EQ(sense(), 0x521);
    command({ 0x2f, 0, 0, 0, 0x03, 0xe7, 0, 0, 2, 0 });
    EXPECT_EQ(sense(), 0x521);
    command({ 0x2a, 0, 0xff, 0xff, 0xff, 0xff, 0, 0, 2, 0 });
    EXPECT_EQ(sense(), 0x521);

    /* No blocks at all is not an error, and a verify asks for no data. */
    command({ 0x2a, 0, 0, 0, 0, 5, 0, 0, 0, 0 });
    EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
    command({ 0x2f, 0, 0, 0, 0, 5, 0, 0, 2, 0 });
    EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
    command({ 0x2f, 2, 0, 0, 0, 5, 0, 0, 2, 0 });
    EXPECT_EQ(sense(), 0x524);

    /* The host could not write: MEDIUM ERROR, write error. */
    ram_fails = 1;
    commandOut(kWrite2At5, std::vector<uint8_t>(4096));
    EXPECT_EQ(dev->packet_status, PHASE_ERROR);
    EXPECT_EQ(sense(), 0x30c);
    EXPECT_EQ(dev->sense[6], 5);

    /* Taken out while the data came. */
    insertRam();
    command(kWrite2At5);
    ASSERT_EQ(dev->packet_status, PHASE_DATA_OUT_DMA);
    drv->dvd_ram   = 0;
    drv->ops       = nullptr;
    drv->cd_status = CD_STATUS_EMPTY;
    scsi_devices[0][0].phase_data_out(reinterpret_cast<scsi_common_t *>(dev));
    EXPECT_EQ(sense(), 0x23a);

    /* An ordinary DVD in the recorder. */
    insert(kDvd);
    command(kWrite2At5);
    EXPECT_EQ(sense(), 0x530);
}

/* Drives that only read DVD-RAM, and all others, do not know the write commands. */
TEST_F(DvdRamTest, OtherDrivesHaveNoWriteCommands)
{
    for (const char *name : { "86cd", "86dvd", "hitachi_7500", "pioneer_110d" }) {
        SCOPED_TRACE(name);
        attach(name);
        insertRam();
        for (const uint8_t op : { 0x04, 0x23, 0x2a, 0x2e, 0x2f, 0x35, 0xaa, 0xae, 0xaf }) {
            command({ op, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0 });
            EXPECT_EQ(sense(), 0x520) << static_cast<int>(op);
        }
        EXPECT_FALSE(hasFeature(0x20));
    }
}

TEST_F(DvdRamTest, FormatUnitChecksItsParameters)
{
    attach("86dvdram");
    insertRam();
    ram[0] = 0x55;

    /* What READ FORMAT CAPACITIES offers: the formatted size, and a full format to it. */
    command({ 0x23, 0, 0, 0, 0, 0, 0, 0, 252, 0 });
    ASSERT_EQ(scsi_devices[0][0].buffer_length, 20);
    EXPECT_EQ(dev->buffer[3], 16);
    EXPECT_EQ((dev->buffer[6] << 8) | dev->buffer[7], 1000);
    EXPECT_EQ(dev->buffer[8], 0x02);
    std::vector<uint8_t> list(12);
    list[1] = 0x82;
    list[3] = 8;
    std::copy(dev->buffer + 12, dev->buffer + 20, list.begin() + 4);

    commandOut({ 0x04, 0x11 }, list);
    EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
    EXPECT_EQ(ram[0], 0x55);

    list[7]++;
    commandOut({ 0x04, 0x11 }, list);
    EXPECT_EQ(sense(), 0x526);
    list[7]--;
    list[8] = 0x10 << 2; /* A CD-RW format. */
    commandOut({ 0x04, 0x11 }, list);
    EXPECT_EQ(sense(), 0x526);
}

TEST_F(DvdRamTest, SaysWhatItIs)
{
    attach("86dvdram");
    insertRam();
    EXPECT_EQ(drv->media_type, CDROM_MEDIA_DVD_RAM);
    EXPECT_FALSE(rejected());
    EXPECT_EQ(profiles(), (std::vector<int> { 0x08, 0x10, 0x12 }));
    EXPECT_EQ(currentProfile(), 0x12);
    EXPECT_TRUE(hasFeature(0x1f));
    EXPECT_TRUE(hasFeature(0x20));
    EXPECT_TRUE(hasFeature(0x23));
    EXPECT_TRUE(hasFeature(0x24));

    /* As Linux asks: from Random Writable on, room for that feature only. */
    command({ 0x46, 0, 0, 0x20, 0, 0, 0, 0, 24, 0 });
    ASSERT_EQ(scsi_devices[0][0].buffer_length, 24);
    EXPECT_EQ((dev->buffer[8] << 8) | dev->buffer[9], 0x20);
    EXPECT_EQ(dev->buffer[10] & 1, 1);
    EXPECT_EQ((dev->buffer[14] << 8) | dev->buffer[15], 999);

    /* One feature alone, there and not there. */
    command({ 0x46, 2, 0, 0x03, 0, 0, 0, 0, 255, 0 });
    EXPECT_EQ(scsi_devices[0][0].buffer_length, 16);
    EXPECT_EQ(dev->buffer[9], 0x03);
    command({ 0x46, 2, 0, 0x21, 0, 0, 0, 0, 255, 0 });
    EXPECT_EQ(scsi_devices[0][0].buffer_length, 8);

    /* Mode page 2Ah: reads and writes DVD-RAM. The write protection is in the header. */
    for (const int wp : { 0, 1 }) {
        insertRam(wp);
        command({ 0x5a, 8, 0x2a, 0, 0, 0, 0, 0, 255, 0 });
        EXPECT_EQ(dev->buffer[3], wp ? 0x80 : 0x00);
        EXPECT_EQ(dev->buffer[8 + 2] & 0x28, 0x28);
        EXPECT_EQ(dev->buffer[8 + 3] & 0x20, 0x20);
    }
}

/* Mode page 2Ah, bytes 2 and 3: which DVDs the drive reads and writes. Linux
   takes "Can read DVD" from them. */
TEST_F(DvdRamTest, CapabilitiesPageFollowsTheTable)
{
    int cd_only = 0;

    for (int type = 0; cdrom_drive_types[type].internal_name[0] != '\0'; type++) {
        const auto &entry = cdrom_drive_types[type];

        if (entry.bus_type == BUS_TYPE_NONE)
            continue;
        SCOPED_TRACE(entry.internal_name);
        attach(entry.internal_name);
        command({ 0x5a, 8, 0x2a, 0, 0, 0, 0, 0, 255, 0 });

        const uint8_t *page = &dev->buffer[8];

        ASSERT_EQ(page[0] & 0x3f, 0x2a);
        EXPECT_EQ(page[2], 0x07 | (entry.media[CDROM_MEDIA_DVD_ROM].read ? 0x08 : 0) |
                           (entry.media[CDROM_MEDIA_DVD_RAM].read ? 0x20 : 0));
        EXPECT_EQ(page[3], entry.media[CDROM_MEDIA_DVD_RAM].write ? 0x20 : 0);
        cd_only += (page[2] == 0x07);

        /* Nothing in the page can be changed. */
        command({ 0x5a, 8, 0x6a, 0, 0, 0, 0, 0, 255, 0 });
        EXPECT_EQ(dev->buffer[8 + 2], 0x00);
    }
    EXPECT_GT(cd_only, 0);
}

/* Mode page 2Ah, bytes 8-9 and 14-15: the speeds, in 1000 bytes/s, count the 1x of the disc. */
TEST_F(DvdRamTest, CapabilitiesPageSpeedsFollowTheDisc)
{
    const auto speeds = [this] {
        command({ 0x5a, 8, 0x2a, 0, 0, 0, 0, 0, 255, 0 });
        const uint8_t *page = &dev->buffer[8];
        return std::make_pair((page[8] << 8) | page[9], (page[14] << 8) | page[15]);
    };

    attach("86dvdram"); /* 24x with a CD, 6x with a DVD. */
    EXPECT_EQ(speeds(), std::make_pair(24 * 176, 24 * 176));
    drv->cur_speed = 8;
    EXPECT_EQ(speeds(), std::make_pair(24 * 176, 8 * 176));
    insertRam();
    const int dvd = cdrom_get_active_speed(drv) * 1385;
    EXPECT_GE(dvd, 1385);
    EXPECT_EQ(speeds(), std::make_pair(dvd, dvd));

    /* SET CD SPEED counts the same way: 2x with a DVD, and the CD speed stays. */
    const auto set = [this](const int kbs) {
        command({ 0xbb, 0, static_cast<uint8_t>(kbs >> 8), static_cast<uint8_t>(kbs), 0xff, 0xff, 0, 0, 0, 0, 0, 0 });
        EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
    };
    set(2 * 1385);
    EXPECT_EQ(speeds(), std::make_pair(dvd, 2 * 1385));
    EXPECT_EQ(cdrom_get_active_speed(drv), 2);
    EXPECT_EQ(drv->cur_speed, 8);
    set(176); /* less than 1x is 1x */
    EXPECT_EQ(speeds(), std::make_pair(dvd, 1385));
    set(0xffff); /* as fast as it goes */
    EXPECT_EQ(speeds(), std::make_pair(dvd, dvd));
}

/* HD DVD and Blu-ray count 4500 kB/s as 1x, and a new disc runs at full speed again. */
TEST_F(MediaTest, SetSpeedWithAnHdDisc)
{
    const uint8_t set[12]   = { 0xbb, 0, 4500 >> 8, 4500 & 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0 };
    const uint8_t ready[12] = { 0 };

    attach("86ultra"); /* 2x */
    for (const Disc *disc : { &kHdDvd, &kBd }) {
        insert(*disc);
        cdrom_insert(drv->id);
        drv->insert(drv->priv); /* the drive has taken it in */
        EXPECT_EQ(cdrom_get_active_speed(drv), 2);
        for (int i = 0; i < 4; i++) /* past the changed disc's UNIT ATTENTION */
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), ready);
        scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), set);
        EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
        EXPECT_EQ(cdrom_get_active_speed(drv), 1);
    }
}

/* A disc with timing data: a turn takes as long as the disc's own speed says, not the CD speed. */
TEST_F(MediaTest, DpmTurnsAtTheSpeedOfTheDisc)
{
    const auto period = [this](const Disc &disc) {
        insert(disc);
        ops.get_dpm = [](const void *, uint32_t, double *angle, double *density) {
            if (angle != nullptr)
                *angle = 0.0;
            *density = 0.01;
            return 1;
        };
        drv->seek_pos  = 100;
        drv->seek_diff = 0;
        return cdrom_dpm_period(drv, 1);
    };

    attach("86dvd"); /* 24x with a CD, 6x with a DVD */
    EXPECT_NEAR(period(kCd), 0.01 * 260000.0 / 24.0, 0.01);
    EXPECT_NEAR(period(kDvd), 0.01 * 104000.0 / 6.0, 0.01);
}

/* With a CD, SET CD SPEED counts in CD speeds; the most the drive does with the disc stays as it is. */
TEST_F(MediaTest, SetSpeedWithACd)
{
    attach("pioneer_110d");
    insert(kCdRw); /* 32x, a pressed CD 40x */
    const auto speeds = [this] {
        const uint8_t cdb[12] = { 0x5a, 8, 0x2a, 0, 0, 0, 0, 0, 255, 0 };

        for (int i = 0; i < 2; i++) { /* the second try is past UNIT ATTENTION */
            scsi_devices[0][0].buffer_length = -1;
            scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
            if (dev->packet_status != PHASE_ERROR)
                break;
        }
        const uint8_t *page = &dev->buffer[8];
        return std::make_pair((page[8] << 8) | page[9], (page[14] << 8) | page[15]);
    };
    const uint8_t set[12] = { 0xbb, 0, (8 * 176) >> 8, (8 * 176) & 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0 };

    EXPECT_EQ(speeds(), std::make_pair(32 * 176, 32 * 176));
    scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), set);
    EXPECT_EQ(speeds(), std::make_pair(32 * 176, 8 * 176));
    EXPECT_EQ(cdrom_get_active_speed(drv), 8);
}

TEST_F(DvdRamTest, BlocksStay2048Bytes)
{
    attach("86dvdram");
    insertRam();
    std::vector<uint8_t> list(12);
    list[3]  = 8;
    list[10] = 0x02; /* 512 */
    commandOut({ 0x15, 0x10, 0, 0, 12, 0 }, list);
    EXPECT_EQ(dev->packet_status, PHASE_ERROR);
    EXPECT_EQ(drv->sector_size, 2048u);
    list[10] = 0x08;
    commandOut({ 0x15, 0x10, 0, 0, 12, 0 }, list);
    EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);
}

TEST_F(DvdRamTest, ASwappedDiscIsGoneForAWhile)
{
    const uint64_t usec = TIMER_USEC;
    TIMER_USEC          = 100ULL << 32; /* 100 clocks a microsecond. */

    attach("86dvdram");
    insertRam();
    command({ 0x00 });
    EXPECT_EQ(dev->packet_status, PHASE_COMPLETE);

    drv->swapped = 1;
    drv->insert(drv->priv);
    const std::vector<uint8_t> event = { 0x4a, 1, 0, 0, 0x10, 0, 0, 0, 8, 0 };
    command(event);
    EXPECT_EQ(dev->buffer[4], MEC_MEDIA_REMOVAL);
    command(kWrite2At5);
    EXPECT_EQ(sense(), 0x23a);

    tsc += 100ULL * 2100000;
    command(event);
    EXPECT_EQ(dev->buffer[4], MEC_NEW_MEDIA);
    /* The first command after it is told of the new disc, and writes nothing. */
    const uint8_t cdb[12] = { 0x2a, 0, 0, 0, 0, 5, 0, 0, 2 };
    scsi_devices[0][0].buffer_length = -1;
    scsi_devices[0][0].command(reinterpret_cast<scsi_common_t *>(dev), cdb);
    EXPECT_EQ(dev->packet_status, PHASE_ERROR);
    EXPECT_EQ(dev->tf->error >> 4, SENSE_UNIT_ATTENTION);

    TIMER_USEC = usec;
    tsc        = 0;
}
} // namespace

/* What the CD-ROM and SCSI code needs from the rest of the emulator. */
extern "C" {
uint64_t      TIMER_USEC = 1;
uint64_t      tsc        = 0;
ide_t        *ide_drives[IDE_NUM];
scsi_device_t scsi_devices[SCSI_BUS_MAX][SCSI_ID_MAX];

static char nvr_name[1024];

char *
nvr_path(const char *str)
{
    /* Nowhere, so that no saved mode pages are read. */
    std::snprintf(nvr_name, sizeof(nvr_name), "86box-no-such-dir/%s", str);
    return nvr_name;
}

void ide_atapi_attach(ide_t *) {}
double ide_atapi_get_period(uint8_t) { return 1.0; }
ide_t *ide_get_drive(int channel) { return ide_drives[channel]; }
int ide_lpt_channel(int) { return 0; }
void ide_padstr(char *, const char *, int) {}
void ide_padstr8(uint8_t *, int, const char *) {}
void ide_set_callback(ide_t *, double) {}
void *image_open(void *, const char *) { return nullptr; }
void *wimage_open(void *, const char *, int) { return nullptr; }
void log_close(void *) {}
void log_fatal(void *, const char *, ...) { std::abort(); }
void *log_open(const char *) { return nullptr; }
FILE *plat_fopen(const char *path, const char *mode) { return std::fopen(path, mode); }
FILE *plat_fopen64(const char *path, const char *mode) { return std::fopen(path, mode); }
char *path_get_extension(char *s) { char *dot = std::strrchr(s, '.'); return (dot != nullptr) ? (dot + 1) : (s + std::strlen(s)); }
void ui_sb_update_icon(int, int) {}
void ui_sb_update_icon_write(int, int) {}
}
