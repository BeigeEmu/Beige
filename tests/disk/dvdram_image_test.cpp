/*
 * DVD-RAM disc images (cdrom_image_dvdram.c) on the real hard disk image
 * code: what is taken for one, creating them, writing and reading back, and
 * write protection.
 */
#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
extern "C" {
#include <beige/beige.h>
#include <beige/hdd.h>
#include <beige/cdrom.h>
#include <beige/cdrom_image_dvdram.h>
#include <beige/scsi_device.h>
}

namespace {
constexpr uint32_t kBlocks = 5000;

class DvdRamImage : public ::testing::TestWithParam<const char *> {
protected:
    std::filesystem::path directory;
    cdrom_t               drive{};

    void SetUp() override
    {
        std::memset(hdd, 0, sizeof(hdd));
        const auto root = std::filesystem::temp_directory_path();
        for (unsigned i = 0; (i < 1024) && directory.empty(); ++i) {
            const auto candidate = root / ("beige-dvdram-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate))
                directory = candidate;
        }
        ASSERT_FALSE(directory.empty());
        /* The last drive: its slot number does not fit in 8 bits. */
        drive.id = CDROM_NUM - 1;
        ASSERT_GT(HDD_DVDRAM_SLOT(drive.id), 255);
        ASSERT_LT(HDD_DVDRAM_SLOT(drive.id), HDD_SLOTS);
    }

    void TearDown() override
    {
        eject();
        std::error_code error;
        std::filesystem::remove_all(directory, error);
        EXPECT_FALSE(error) << error.message();
    }

    std::string name(const std::string &ext) const { return (directory / ("disc." + ext)).string(); }

    bool load(const std::string &path)
    {
        eject();
        drive.local = dvdram_image_open(&drive, path.c_str());
        return drive.local != nullptr;
    }

    void eject()
    {
        if (drive.local != nullptr)
            drive.ops->close(drive.local);
        drive.local = nullptr;
        drive.ops   = nullptr;
    }

    static std::vector<uint8_t> pattern(const uint32_t blocks, const unsigned seed)
    {
        std::vector<uint8_t> data(blocks * 2048);
        for (size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<uint8_t>(seed + i + (i / 2048) * 7);
        return data;
    }

    std::vector<uint8_t> read(const uint32_t lba, const uint32_t blocks)
    {
        std::vector<uint8_t> data;
        uint8_t              sector[2448 + 64];

        for (uint32_t i = 0; i < blocks; ++i) {
            EXPECT_EQ(drive.ops->read_sector(drive.local, sector, lba + i), 2);
            EXPECT_EQ(sector[15], 0x01);
            data.insert(data.end(), sector + 16, sector + 16 + 2048);
        }
        return data;
    }
};

TEST_F(DvdRamImage, IsKnownByItsExtension)
{
    EXPECT_TRUE(cdrom_image_is_dvdram("a.dvdram"));
    EXPECT_TRUE(cdrom_image_is_dvdram("a.VHD"));
    EXPECT_TRUE(cdrom_image_is_dvdram("wp://a.qcow2"));
    /* An ISO file is never opened for writing. */
    EXPECT_FALSE(cdrom_image_is_dvdram("a.iso"));
    EXPECT_FALSE(cdrom_image_is_dvdram("wp://a.iso"));
    EXPECT_FALSE(cdrom_image_is_dvdram("a.img"));
    EXPECT_FALSE(cdrom_image_is_dvdram(""));
    EXPECT_FALSE(cdrom_image_is_dvdram(nullptr));
}

TEST_P(DvdRamImage, KeepsWhatIsWritten)
{
    const std::string path = name(GetParam());

    ASSERT_EQ(cdrom_create_dvdram(path.c_str(), kBlocks), 0);
    ASSERT_TRUE(load(path));
    EXPECT_EQ(drive.dvd_ram, 1);
    EXPECT_EQ(drive.dvd_ram_wp, 0);
    EXPECT_EQ(drive.ops->is_dvd(drive.local), 1);
    /* No block is lost to a geometry. */
    EXPECT_EQ(drive.ops->get_last_block(drive.local), kBlocks - 1);
    EXPECT_EQ(read(1234, 1), std::vector<uint8_t>(2048));

    const auto first = pattern(16, 3);
    const auto last  = pattern(3, 99);
    EXPECT_EQ(drive.ops->write_blocks(drive.local, first.data(), 17, 16), 0);
    EXPECT_EQ(drive.ops->write_blocks(drive.local, last.data(), kBlocks - 3, 3), 0);
    EXPECT_EQ(drive.ops->flush(drive.local), 0);
    EXPECT_EQ(read(17, 16), first);

    /* Past the end nothing is written, the blocks before the end included. */
    EXPECT_LT(drive.ops->write_blocks(drive.local, first.data(), kBlocks - 1, 2), 0);
    EXPECT_LT(drive.ops->write_blocks(drive.local, first.data(), kBlocks, 1), 0);
    EXPECT_LT(drive.ops->write_blocks(drive.local, first.data(), 0xffffffff, 2), 0);
    uint8_t sector[2512];
    EXPECT_EQ(drive.ops->read_sector(drive.local, sector, kBlocks), 0);

    eject();
    EXPECT_EQ(drive.dvd_ram, 0);
    EXPECT_FALSE(hdd_image_is_loaded(HDD_DVDRAM_SLOT(drive.id)));
    EXPECT_EQ(hdd[HDD_DVDRAM_SLOT(drive.id)].fn[0], 0);

    ASSERT_TRUE(load(path));
    EXPECT_EQ(read(17, 16), first);
    EXPECT_EQ(read(kBlocks - 3, 3), last);
    EXPECT_EQ(read(16, 1), std::vector<uint8_t>(2048));
    EXPECT_EQ(read(33, 1), std::vector<uint8_t>(2048));
}

TEST_P(DvdRamImage, WriteProtected)
{
    const std::string path = name(GetParam());
    const auto        data = pattern(1, 5);

    ASSERT_EQ(cdrom_create_dvdram(path.c_str(), kBlocks), 0);
    ASSERT_TRUE(load("wp://" + path));
    EXPECT_EQ(drive.dvd_ram_wp, 1);
    EXPECT_LT(drive.ops->write_blocks(drive.local, data.data(), 0, 1), 0);
    EXPECT_EQ(read(0, 1), std::vector<uint8_t>(2048));

    uint8_t  buffer[4096] = { 0 };
    uint32_t info         = 0;
    EXPECT_EQ(drive.ops->read_dvd_structure(drive.local, 0, 0xc0, buffer, &info), 6);
    EXPECT_EQ(buffer[4], 0x04);
}

TEST_P(DvdRamImage, TwoDrivesDoNotShareOne)
{
    const std::string path = name(GetParam());

    ASSERT_EQ(cdrom_create_dvdram(path.c_str(), kBlocks), 0);
    ASSERT_TRUE(load(path));

    cdrom_t other{};
    other.id = 0;
    EXPECT_EQ(dvdram_image_open(&other, path.c_str()), nullptr);
    EXPECT_EQ(other.dvd_ram, 0);
    /* Nor is it emptied while it is in a drive. */
    EXPECT_NE(cdrom_create_dvdram(path.c_str(), kBlocks), 0);
    EXPECT_EQ(drive.ops->write_blocks(drive.local, pattern(1, 1).data(), 5, 1), 0);
    EXPECT_EQ(read(5, 1), pattern(1, 1));
}

INSTANTIATE_TEST_SUITE_P(Formats, DvdRamImage, ::testing::Values("dvdram", "vhd", "qcow2"));

TEST_F(DvdRamImage, AFullSizeDiscTakesNoRoomUntilWritten)
{
    for (const char *ext : { "vhd", "qcow2" }) {
        const std::string path = name(ext);

        ASSERT_EQ(cdrom_create_dvdram(path.c_str(), 0), 0) << ext;
        EXPECT_LT(std::filesystem::file_size(path), 1048576u) << ext;
        ASSERT_TRUE(load(path)) << ext;
        EXPECT_EQ(drive.ops->get_last_block(drive.local), DVDRAM_BLOCKS_4_7GB - 1u) << ext;
    }
}

TEST_F(DvdRamImage, RefusesWhatIsNotAnImage)
{
    const std::vector<char> junk(8192, 'x');

    /* Missing: nothing is created in its place. */
    EXPECT_FALSE(load(name("dvdram")));
    EXPECT_FALSE(std::filesystem::exists(name("dvdram")));

    /* Not a whole number of blocks. */
    std::ofstream(name("dvdram"), std::ios::binary).write(junk.data(), 2049);
    EXPECT_FALSE(load(name("dvdram")));

    /* Named .vhd or .qcow2 only: opened raw, the guest's writes would go into it. */
    for (const char *ext : { "vhd", "qcow2" }) {
        std::ofstream(name(ext), std::ios::binary).write(junk.data(), junk.size());
        EXPECT_FALSE(load(name(ext))) << ext;
        std::ifstream           in(name(ext), std::ios::binary);
        const std::vector<char> now((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(now, junk) << ext;
    }
}
} // namespace

extern "C" {
void *log_open(const char *) { return nullptr; }
void log_close(void *) {}
void warning(const char *, ...) {}
}
