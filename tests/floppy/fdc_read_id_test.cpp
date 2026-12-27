#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

// The production FDC -> FDD -> IMG/D86F path, from pcjx_floppy_engine.
#include "floppy_engine.h"

namespace {

uint16_t asserted_irqs;

// Exercise the real FDC -> FDD -> IMG/D86F path. Only host services are adapted;
// in particular, no adapter synthesizes a controller completion or media error.
class FdcReadId : public ::testing::Test {
protected:
    fdc_t      *controller = nullptr;
    uint64_t    base_flags = 0;
    bool        engine_created = false;
    std::filesystem::path directory;
    std::string path;

    void SetUp() override
    {
        tsc           = 0;
        asserted_irqs = 0;
        std::memset(drives, 0, sizeof(drives));
        for (int drive = 0; drive < FDD_NUM; ++drive) {
            drives[drive].id    = drive;
            drives[drive].empty = 1;
        }
        // A PC/XT controller, as the board adds it: fdc_init() hooks drives
        // 0-3 to it through fdd_ctrl_t and resets it.
        controller = static_cast<fdc_t *>(fdc_xt_device.init(&fdc_xt_device));
        ASSERT_NE(controller, nullptr);
        base_flags = controller->flags;
        fdd_reset();

        std::error_code error;
        const auto      root = std::filesystem::temp_directory_path(error);
        ASSERT_FALSE(error) << error.message();
        for (unsigned i = 0; i < 1024; ++i) {
            const auto candidate = root / ("beige-fdc-read-id-test-" + std::to_string(i));
            if (std::filesystem::create_directory(candidate, error)) {
                directory = candidate;
                break;
            }
            // Windows refuses a name whose folder another test is just deleting: take the next.
            ASSERT_TRUE(!error || error == std::errc::file_exists || error == std::errc::permission_denied)
                << error.message();
        }
        ASSERT_FALSE(directory.empty()) << "No available FDC Read ID test directory";
        path       = (directory / "single-sided.img").string();
        FILE *file = std::fopen(path.c_str(), "wb");
        ASSERT_NE(file, nullptr);
        const std::array<uint8_t, 512> sector {};
        bool                           written = true;
        for (unsigned i = 0; i < 40 * 9; ++i)
            written &= std::fwrite(sector.data(), 1, sector.size(), file) == sector.size();
        const int close_result = std::fclose(file);
        ASSERT_TRUE(written);
        ASSERT_EQ(close_result, 0);

        // A two-headed physical drive containing a 180 KiB, one-headed image.
        fdd_drive_t *drv = &drives[0];
        fdd_set_type(drv, fdd_get_from_internal_name(const_cast<char *>("35_2dd")));
        fdd_set_check_bpb(drv, 0);
        fdd_set_turbo(drv, 0);
        d86f_setup(drv);
        engine_created = true;
        img_load(drv, const_cast<char *>(path.c_str()));
        ASSERT_NE(drv->fmt.seek, nullptr);
        drv->empty = 0;
        fdd_do_seek(drv, 0);
        fdc_write(0x3f2, 0x1c, controller);
        for (unsigned remaining = 16; timer_is_enabled(&controller->timer); --remaining) {
            ASSERT_GT(remaining, 0u) << "Controller reset did not quiesce";
            tsc = controller->timer.ts_integer;
            timer_disable(&controller->timer);
            controller->timer.callback(controller->timer.priv);
        }
    }

    void TearDown() override
    {
        // Detach the controller first: its close stops each drive's decoder
        // (which still needs the engine) and cancels deferred seeks.
        if (controller)
            fdc_xt_device.close(controller);
        controller = nullptr;
        for (int drive = 0; drive < FDD_NUM; ++drive) {
            timer_disable(&drives[drive].poll_time);
            timer_disable(&drives[drive].seek_timer);
            timer_disable(&drives[drive].ready_timer);
        }
        img_close(&drives[0]);
        if (engine_created)
            d86f_destroy(&drives[0]);
        if (!directory.empty()) {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    }

    void command(uint8_t opcode, std::initializer_list<uint8_t> params)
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
};

TEST_F(FdcReadId, MissingHeadPreservesImmediateErrorResult)
{
    // These are distinct branches: DMA selects MSR 0x50, non-DMA selects 0x70.
    // Neither may overwrite the synchronous D86F error's result-ready status.
    for (bool non_dma : { false, true }) {
        SCOPED_TRACE(non_dma ? "non-DMA" : "DMA");
        command(0x03, { 0xef, static_cast<uint8_t>(0x02 | non_dma) });
        command(0x4a, { 0x04 });

        // No polling: d86f_readaddress must reject the absent side immediately.
        ASSERT_EQ(fdc_read(0x3f4, controller), 0xd0);
        const auto status = result();
        ASSERT_EQ(status.size(), 7u);
        EXPECT_EQ(status[0], 0x44); // Abnormal termination, head 1, drive 0.
        EXPECT_EQ(status[1], 0x01); // Missing ID address mark.
        EXPECT_EQ(status[2], 0x00);
        EXPECT_EQ(fdc_read(0x3f4, controller), 0x80);
    }
}

TEST_F(FdcReadId, PresentHeadCompletesThroughRealBitstream)
{
    for (bool non_dma : { false, true }) {
        SCOPED_TRACE(non_dma ? "non-DMA" : "DMA");
        command(0x03, { 0xef, static_cast<uint8_t>(0x02 | non_dma) });
        command(0x4a, { 0x00 });
        EXPECT_EQ(fdc_read(0x3f4, controller), non_dma ? 0x70 : 0x50);

        // Advance the real non-turbo engine until it decodes an ID field.
        for (unsigned remaining = 200000; remaining && fdc_read(0x3f4, controller) != 0xd0; --remaining) {
            tsc += 2;
            d86f_poll(&drives[0]);
        }
        ASSERT_EQ(fdc_read(0x3f4, controller), 0xd0);
        const auto status = result();
        ASSERT_EQ(status.size(), 7u);
        EXPECT_EQ(status[0], 0x00);
        EXPECT_EQ(status[1], 0x00);
        EXPECT_EQ(status[2], 0x00);
        EXPECT_EQ(status[3], 0x00); // Cylinder 0.
        EXPECT_EQ(status[4], 0x00); // Head 0.
        EXPECT_GE(status[5], 1);    // Any of the nine physical IDs is valid.
        EXPECT_LE(status[5], 9);
        EXPECT_EQ(status[6], 0x02); // 512-byte sectors.
        EXPECT_EQ(fdc_read(0x3f4, controller), 0x80);
    }
}

TEST_F(FdcReadId, NoMovementSeekInterruptIsOptInAndRespectsDorGate)
{
    for (bool enabled : { false, true }) {
        for (bool irq_gate : { false, true }) {
            SCOPED_TRACE(::testing::Message() << "option=" << enabled << " DOR IRQ gate=" << irq_gate);
            controller->flags      = base_flags | (enabled ? FDC_FLAG_IRQ_ON_NOOP_SEEK : 0);
            controller->reset_sis_mask = 0;
            fdc_write(0x3f2, irq_gate ? 0x1c : 0x14, controller);
            asserted_irqs = 0;

            command(0x0f, { 0, 0 });
            EXPECT_EQ(asserted_irqs & (1 << 6), enabled && irq_gate ? (1 << 6) : 0);
            EXPECT_EQ(fdc_read(0x3f4, controller) & 0xf0, 0x80);
            command(0x08, {});
            const auto status = result();
            ASSERT_EQ(status.size(), 2u);
            EXPECT_EQ(status[0], 0x20);
            EXPECT_EQ(status[1], 0);
            EXPECT_EQ(fdd_current_track(&drives[0]), 0);
        }
    }
}

} // namespace

// Host adapters: deterministic clock, no DMA data, no I/O bus. Read ID
// transfers only result bytes, so no emulated DMA data transport is needed.
extern "C" {
uint64_t TIMER_USEC = 1ULL << 32;
uint64_t tsc;
uint64_t timer_target;

int         machine_is_pcjx(int) { return 0; }
const char *machine_getname(int) { return "IBM PC"; }
void        timer_enable(pc_timer_t *timer) { timer->flags |= TIMER_ENABLED; }
void        timer_disable(pc_timer_t *timer) { timer->flags &= ~TIMER_ENABLED; }
void
timer_add(pc_timer_t *timer, void (*callback)(void *), void *priv, int start)
{
    timer->callback = callback;
    timer->priv     = priv;
    timer->flags    = start ? TIMER_ENABLED : 0;
}
void
picint_common(uint16_t mask, int, int set, uint8_t *)
{
    if (set)
        asserted_irqs |= mask;
}
void dma_set_drq(int, int) { }
int  dma_get_drq(int) { return 0; }
int  dma_channel_read(int) { return DMA_NODATA; }
int  dma_channel_write(int, uint16_t) { return DMA_NODATA; }
int  dma_mode(int) { return 0; }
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
