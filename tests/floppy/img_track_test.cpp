#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

// The production controller and drive, IMG, D86F, FIFO and CRC, compiled as C
// in pcjx_floppy_engine. Only host services (timers, DMA, I/O) are adapted below.
#include "floppy_engine.h"

namespace {

std::vector<uint8_t>        dma_input;
const std::vector<uint8_t> *dma_output;
size_t                      dma_output_pos;

class ImgTrack : public ::testing::Test {
protected:
    fdc_t      *controller = nullptr;
    fdd_drive_t *drv       = &drives[0];
    std::filesystem::path directory;
    std::string path;
    bool        engine_created = false;

    void SetUp() override
    {
        tsc = 0;
        std::memset(drives, 0, sizeof(drives));
        for (int drive = 0; drive < FDD_NUM; ++drive) {
            drives[drive].id    = drive;
            drives[drive].empty = 1;
        }
        std::error_code error;
        const auto      root = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        for (unsigned i = 0; i < 1024; ++i) {
            const auto candidate = root / ("beige-img-track-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            // Windows refuses a name whose folder another test is just deleting: take the next.
            ASSERT_TRUE(!error || error == std::errc::file_exists || error == std::errc::permission_denied)
                << error.message();
        }
        ASSERT_FALSE(directory.empty()) << "No available IMG track test directory";
        path = (directory / "disk.img").string();

        // A PC/AT controller, as the board adds it: fdc_init() hooks drives
        // 0-3 to it through fdd_ctrl_t and resets it.
        controller = static_cast<fdc_t *>(fdc_at_device.init(&fdc_at_device));
        ASSERT_NE(controller, nullptr);
        fdd_reset();
        command(0x03, { 0xef, 0x02 }); // Standard AT DMA transfers.
    }

    void TearDown() override
    {
        // Detach the controller first: its close stops each drive's decoder
        // (which still needs the engine) and cancels deferred seeks.
        if (controller)
            fdc_at_device.close(controller);
        controller = nullptr;
        for (int drive = 0; drive < FDD_NUM; ++drive) {
            timer_disable(&drives[drive].poll_time);
            timer_disable(&drives[drive].seek_timer);
            timer_disable(&drives[drive].ready_timer);
        }
        img_close(drv);
        if (engine_created)
            d86f_destroy(drv);
        if (!directory.empty()) {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    static uint8_t pattern(int cylinder, int side, int sector)
    {
        return static_cast<uint8_t>(cylinder * 3 + side * 67 + sector);
    }

    void mount(const char *type, bool turbo = true)
    {
        FILE *file = std::fopen(path.c_str(), "wb");
        ASSERT_NE(file, nullptr);
        std::array<uint8_t, 512> data;
        for (int c = 0; c < 40; ++c)
            for (int h = 0; h < 2; ++h)
                for (int r = 1; r <= 9; ++r) {
                    data.fill(pattern(c, h, r));
                    ASSERT_EQ(std::fwrite(data.data(), 1, data.size(), file), data.size());
                }
        ASSERT_EQ(std::fclose(file), 0);
        fdd_set_type(drv, fdd_get_from_internal_name(const_cast<char *>(type)));
        fdd_set_check_bpb(drv, 0);
        fdd_set_turbo(drv, turbo);
        d86f_setup(drv);
        engine_created = true;
        img_load(drv, const_cast<char *>(path.c_str()));
        ASSERT_NE(drv->fmt.seek, nullptr);
        drv->empty = 0;
        fdd_do_seek(drv, 0);
        fdc_write(0x3f2, 0x1c, controller);
        // A single-speed 1.2M drive rotates DD media at 360 RPM.
        fdc_write(0x3f7, fdd_is_525(drv) ? 1 : 2, controller);
    }

    void command(uint8_t opcode, std::initializer_list<uint8_t> params = {})
    {
        fdc_write(0x3f5, opcode, controller);
        for (uint8_t value : params)
            fdc_write(0x3f5, value, controller);
    }

    std::vector<uint8_t> result()
    {
        std::vector<uint8_t> bytes;
        for (unsigned i = 0; i < 7 && (fdc_read(0x3f4, controller) & 0xf0) == 0xd0; ++i)
            bytes.push_back(fdc_read(0x3f5, controller));
        return bytes;
    }

    std::vector<uint8_t> transfer(const std::vector<uint8_t> &output = {})
    {
        dma_input.clear();
        dma_output     = &output;
        dma_output_pos = 0;
        for (unsigned remaining = 1000000; remaining; --remaining) {
            const uint8_t status = fdc_read(0x3f4, controller) & 0xf0;
            if (status == 0xd0)
                return dma_input;
            tsc += 2;
            if (timer_is_enabled(&controller->timer) && controller->timer.ts_integer <= tsc) {
                timer_disable(&controller->timer);
                controller->timer.callback(controller->timer.priv);
            }
            d86f_poll(drv);
        }
        ADD_FAILURE() << "Controller never entered result phase";
        return dma_input;
    }

    std::vector<uint8_t> read_sector(int cylinder, int side = 0, int sector = 1)
    {
        command(0x46, { static_cast<uint8_t>(side << 2), static_cast<uint8_t>(cylinder), static_cast<uint8_t>(side), static_cast<uint8_t>(sector), 2, static_cast<uint8_t>(sector), 0x2a, 0xff });
        return transfer();
    }

    void expect_success()
    {
        const auto status = result();
        ASSERT_EQ(status.size(), 7u);
        EXPECT_EQ(status[0] & 0xc0, 0);
        EXPECT_EQ(status[1], 0);
        EXPECT_EQ(status[2], 0);
    }

    void expect_failure()
    {
        const auto status = result();
        ASSERT_EQ(status.size(), 7u);
        EXPECT_NE(status[0] & 0x40, 0);
        EXPECT_EQ(fdc_read(0x3f4, controller), 0x80);
    }

    std::vector<uint8_t> file_contents()
    {
        FILE *file = std::fopen(path.c_str(), "rb");
        if (!file) {
            ADD_FAILURE() << "Cannot reopen backing image";
            return {};
        }
        std::vector<uint8_t>      contents;
        std::array<uint8_t, 4096> buffer;
        size_t                    count;
        while ((count = std::fread(buffer.data(), 1, buffer.size(), file)))
            contents.insert(contents.end(), buffer.begin(), buffer.begin() + count);
        EXPECT_EQ(std::ferror(file), 0);
        EXPECT_EQ(std::fclose(file), 0);
        return contents;
    }
};

TEST_F(ImgTrack, OrdinaryThreeInchDrivesDoNotDoubleStepFortyCylinderImages)
{
    mount("35_2dd");
    for (const char *type : { "35_2dd", "35_2hd" }) {
        SCOPED_TRACE(type);
        fdd_set_type(drv, fdd_get_from_internal_name(const_cast<char *>(type)));
        for (bool turbo : { false, true }) {
            SCOPED_TRACE(turbo);
            fdd_set_turbo(drv, turbo);
            fdd_do_seek(drv, 1);
            EXPECT_EQ(read_sector(1), std::vector<uint8_t>(512, pattern(1, 0, 1)));
            expect_success();
        }
    }
}

TEST_F(ImgTrack, FiveInchHighDensityDriveRetainsDoubleStepping)
{
    mount("525_2hd");
    for (bool turbo : { false, true }) {
        SCOPED_TRACE(turbo);
        fdd_set_turbo(drv, turbo);
        fdd_do_seek(drv, 2);
        EXPECT_EQ(read_sector(1), std::vector<uint8_t>(512, pattern(1, 0, 1)));
        expect_success();
    }
}

TEST_F(ImgTrack, DoubleStepFormatReseeksPhysicalCylinderAndPreservesNeighbors)
{
    mount("525_2hd");
    auto expected = file_contents();
    ASSERT_EQ(expected.size(), 40u * 2 * 9 * 512);
    for (bool turbo : { false, true }) {
        SCOPED_TRACE(turbo);
        fdd_set_turbo(drv, turbo);
        fdd_do_seek(drv, 4);
        const uint8_t        fill = turbo ? 0xe5 : 0xa5;
        std::vector<uint8_t> ids;
        for (uint8_t sector = 1; sector <= 9; ++sector)
            ids.insert(ids.end(), { 2, 0, sector, 2 });
        command(0x4d, { 0, 2, 9, 0x50, fill });
        transfer(ids);
        expect_success();
        // No explicit seek: FORMAT must leave this physical cylinder selected.
        EXPECT_EQ(read_sector(2), std::vector<uint8_t>(512, fill));
        expect_success();
        std::fill_n(expected.begin() + 2 * 2 * 9 * 512, 9 * 512, fill);
        EXPECT_EQ(file_contents(), expected);
        fdd_do_seek(drv, 2);
        EXPECT_EQ(read_sector(1), std::vector<uint8_t>(512, pattern(1, 0, 1)));
        expect_success();
    }
}

TEST_F(ImgTrack, InvalidSeekRetiresFluxTurboAndSelectedSectorViews)
{
    mount("525_2hd");
    const auto original = file_contents();
    for (bool turbo : { false, true }) {
        SCOPED_TRACE(turbo);
        fdd_set_turbo(drv, turbo);
        for (int physical : { 80, 82, -1 }) {
            SCOPED_TRACE(physical);
            fdd_do_seek(drv, 2);
            EXPECT_EQ(read_sector(1), std::vector<uint8_t>(512, pattern(1, 0, 1)));
            expect_success();
            auto &backend = drv->d86f_handler;
            backend.set_sector(drv, 0, 1, 0, 1, 2);
            fdd_do_seek(drv, physical);
            EXPECT_EQ(backend.read_data(drv, 0, 0), 0xff);
            backend.write_data(drv, 0, 0, 0x5a);
            backend.writeback(drv);
            EXPECT_TRUE(read_sector(physical >= 0 ? physical / 2 : 0).empty());
            expect_failure();
            EXPECT_TRUE(read_sector(1).empty());
            expect_failure();
            command(0x4d, { 0, 2, 9, 0x50, 0x11 });
            transfer(std::vector<uint8_t>(9 * 4, 0));
            expect_failure();
            // HD-COPY's three-sector probe must not bypass track validity.
            d86f_format_id_t ids[3] = {};
            EXPECT_EQ(backend.format_track(drv, 0, ids, 3, 0x11), 0);
            EXPECT_EQ(file_contents(), original);
        }
    }
}

TEST_F(ImgTrack, MissingSectorCannotAliasFirstSectorOrModifyBackingImage)
{
    mount("35_2dd");
    fdd_do_seek(drv, 1);
    const auto original = file_contents();
    auto      &backend  = drv->d86f_handler;
    backend.set_sector(drv, 0, 1, 0, 1, 2);
    EXPECT_EQ(backend.read_data(drv, 0, 0), pattern(1, 0, 1));
    // Exercise absent R and absent H through the public backend callbacks.
    for (const auto id : {
             std::array<uint8_t, 2> { 0, 0 },
               { 2, 1 }
    }) {
        backend.set_sector(drv, 0, 1, id[0], id[1], 2);
        EXPECT_EQ(backend.read_data(drv, 0, 0), 0xff);
        backend.write_data(drv, 0, 0, 0x5a);
        backend.writeback(drv);
    }
    EXPECT_EQ(file_contents(), original);
    EXPECT_EQ(read_sector(1), std::vector<uint8_t>(512, pattern(1, 0, 1)));
    expect_success();
}

// A Super I/O chip's drive swap: the guest's drive B: is the first drive, and the
// second, which isn't there, has no say in what the first can read or format.
TEST_F(ImgTrack, SwappedDriveGoesByItsOwnTypeNotTheOtherDrives)
{
    mount("35_2dd", false);
    fdc_set_swap(controller, 1);
    fdc_write(0x3f2, 0x2d, controller);
    fdc_write(0x3f7, 2, controller);
    command(0x46, { 1, 0, 0, 3, 2, 3, 0x2a, 0xff });
    EXPECT_EQ(transfer(), std::vector<uint8_t>(512, pattern(0, 0, 3)));
    expect_success();

    std::vector<uint8_t> ids;
    for (uint8_t sector = 1; sector <= 9; ++sector)
        ids.insert(ids.end(), { 0, 0, sector, 2 });
    command(0x4d, { 1, 2, 9, 0x50, 0xa5 });
    transfer(ids);
    expect_success();
    EXPECT_EQ(file_contents()[0], 0xa5);
}

// The order in which a guest lays the sectors on the track is not the image's:
// a raw image has them by number, or it is scrambled once it is opened again.
TEST_F(ImgTrack, InterleavedFormatKeepsTheImageInSectorOrder)
{
    mount("35_2dd");
    auto expected = file_contents();
    int  cylinder = 1;
    for (int interleave : { 1, 2, 3, 4 })
        for (int skew : { 0, 1, 5 }) {
            SCOPED_TRACE(testing::Message() << "interleave " << interleave << " skew " << skew);
            const auto             c = static_cast<uint8_t>(cylinder++);
            std::array<uint8_t, 9> order {};
            int                    pos = skew;
            for (uint8_t sector = 1; sector <= 9; ++sector) {
                while (order[pos % 9])
                    ++pos;
                order[pos % 9] = sector;
                pos += interleave;
            }
            std::vector<uint8_t> ids;
            for (uint8_t sector : order)
                ids.insert(ids.end(), { c, 1, sector, 2 });
            fdd_do_seek(drv, c);
            command(0x4d, { 4, 2, 9, 0x50, 0xf6 });
            transfer(ids);
            expect_success();
            for (uint8_t sector = 1; sector <= 9; ++sector) {
                const std::vector<uint8_t> data(512, static_cast<uint8_t>(c * 16 + sector));
                command(0x45, { 4, c, 1, sector, 2, sector, 0x2a, 0xff });
                transfer(data);
                expect_success();
                EXPECT_EQ(read_sector(c, 1, sector), data);
                expect_success();
                std::copy(data.begin(), data.end(), expected.begin() + ((c * 2 + 1) * 9 + sector - 1) * 512);
            }
            // Elsewhere and back: the track is built anew from the image.
            fdd_do_seek(drv, 0);
            fdd_do_seek(drv, c);
            EXPECT_EQ(read_sector(c, 1, 4), std::vector<uint8_t>(512, static_cast<uint8_t>(c * 16 + 4)));
            expect_success();
        }
    EXPECT_EQ(file_contents(), expected);
}

// Numbers a raw image has no place for stay readable while it is mounted, as
// the PS/2 Model 25 diagnostics want.
TEST_F(ImgTrack, OddSectorNumbersKeepTheirPlaceOnTheTrack)
{
    mount("35_2dd");
    auto                         expected = file_contents();
    const std::array<uint8_t, 9> order { 20, 3, 0x41, 7, 1, 90, 5, 200, 30 };
    std::vector<uint8_t>         ids;
    for (uint8_t sector : order)
        ids.insert(ids.end(), { 1, 0, sector, 2 });
    fdd_do_seek(drv, 1);
    command(0x4d, { 0, 2, 9, 0x50, 0xf6 });
    transfer(ids);
    expect_success();
    for (size_t i = 0; i < order.size(); ++i) {
        const std::vector<uint8_t> data(512, order[i]);
        command(0x45, { 0, 1, 0, order[i], 2, order[i], 0x2a, 0xff });
        transfer(data);
        expect_success();
        std::copy(data.begin(), data.end(), expected.begin() + (2 * 9 + i) * 512);
    }
    for (uint8_t sector : order) {
        EXPECT_EQ(read_sector(1, 0, sector), std::vector<uint8_t>(512, sector));
        expect_success();
    }
    EXPECT_EQ(file_contents(), expected);
}

int gap2_unit;

// The second controller's drives are 4 to 7 here, and 0 to 3 to the controller.
TEST_F(ImgTrack, SecondControllerAsksForGapTwoByItsOwnUnitNumber)
{
    fdc_t *first = controller;
    controller   = static_cast<fdc_t *>(fdc_at_device.init(&fdc_at_device));
    drv          = &drives[4];
    drv->id      = 4;
    mount("35_2dd", false);
    const auto *ctrl = drv->ctrl;
    fdd_ctrl_t  spy  = *ctrl;
    spy.get_gap2   = [](void *, int drive) { gap2_unit = drive; return 22; };
    drv->ctrl      = &spy;
    gap2_unit      = -1;
    std::vector<uint8_t> ids;
    for (uint8_t sector = 1; sector <= 9; ++sector)
        ids.insert(ids.end(), { 0, 0, sector, 2 });
    command(0x4d, { 0, 2, 9, 0x50, 0xa5 });
    transfer(ids);
    expect_success();
    drv->ctrl = ctrl;
    EXPECT_EQ(gap2_unit, 0);
    fdc_at_device.close(first);
}

} // namespace

// Host adapters: deterministic clock, DMA from and to the test's buffers, no I/O bus.
extern "C" {
uint64_t TIMER_USEC = 1ULL << 32;
uint64_t tsc;
uint64_t timer_target;

int         machine_is_pcjx(int) { return 0; }
const char *machine_getname(int) { return "IBM PC/AT"; }
void        timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void        timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void
timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start ? TIMER_ENABLED : 0;
}
void picint_common(uint16_t, int, int, uint8_t *) { }
void dma_set_drq(int, int) { }
int  dma_get_drq(int) { return 0; }
int
dma_channel_read(int)
{
    if (!dma_output || dma_output_pos >= dma_output->size())
        return DMA_NODATA;
    const int value = (*dma_output)[dma_output_pos++];
    return value | (dma_output_pos == dma_output->size() ? DMA_OVER : 0);
}
int
dma_channel_write(int, uint16_t value)
{
    dma_input.push_back(static_cast<uint8_t>(value));
    return dma_input.size() == 512 ? DMA_OVER : 0;
}
int dma_mode(int) { return 0; }
void
io_sethandler(uint16_t, uint16_t, uint8_t (*)(uint16_t, void *),
              uint16_t (*)(uint16_t, void *), uint32_t (*)(uint16_t, void *),
              void (*)(uint16_t, uint8_t, void *), void (*)(uint16_t, uint16_t, void *),
              void (*)(uint16_t, uint32_t, void *), void *)
{
}
void
io_removehandler(uint16_t, uint16_t, uint8_t (*)(uint16_t, void *),
                 uint16_t (*)(uint16_t, void *), uint32_t (*)(uint16_t, void *),
                 void (*)(uint16_t, uint8_t, void *), void (*)(uint16_t, uint16_t, void *),
                 void (*)(uint16_t, uint32_t, void *), void *)
{
}
}
