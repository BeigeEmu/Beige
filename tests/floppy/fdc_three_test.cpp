#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

// More floppy controllers than the drive table has room for: a board's, a card
// with two and a SCSI card's, say. The controllers and the drives are the real
// ones (pcjx_floppy_engine).
#include "floppy_engine.h"

namespace {

class FdcThree : public ::testing::Test {
protected:
    fdc_t *fdc[4] = {};

    void SetUp() override
    {
        std::memset(drives, 0, sizeof(drives));
        fdd_reset();
    }

    void TearDown() override
    {
        for (int i = 3; i >= 0; --i)
            close(i);
    }

    void add(int i) { fdc[i] = static_cast<fdc_t *>(fdc_at_device.init(&fdc_at_device)); }

    void close(int i)
    {
        if (fdc[i])
            fdc_at_device.close(fdc[i]);
        fdc[i] = nullptr;
    }

    // The controller carries a command out when its timer runs.
    void runTimer(int i)
    {
        for (int n = 0; (n < 100) && timer_is_enabled(&fdc[i]->timer); ++n) {
            timer_disable(&fdc[i]->timer);
            fdc[i]->timer.callback(fdc[i]->timer.priv);
        }
    }

    // Whether the controller's four drives are the table's, starting at first.
    bool has(int i, int first) const
    {
        for (int d = 0; d < 4; ++d)
            if (fdc[i]->fdd[d] != &drives[first + d])
                return false;
        return true;
    }

    bool outsideTable(int i) const
    {
        for (int d = 0; d < 4; ++d) {
            const auto p = reinterpret_cast<uintptr_t>(fdc[i]->fdd[d]);
            // The bytes right behind the table are other variables'.
            if (p < reinterpret_cast<uintptr_t>(&drives[FDD_NUM + 4]) &&
                p + sizeof(fdd_drive_t) > reinterpret_cast<uintptr_t>(&drives[0]))
                return false;
        }
        return true;
    }
};

TEST_F(FdcThree, TwoControllersShareTheTable)
{
    add(0);
    add(1);
    EXPECT_TRUE(has(0, 0));
    EXPECT_TRUE(has(1, 4));
}

TEST_F(FdcThree, ThirdAndFourthStayOutOfTheTable)
{
    for (int i = 0; i < 4; ++i)
        add(i);
    EXPECT_TRUE(has(0, 0));
    EXPECT_TRUE(has(1, 4));
    const bool outside = outsideTable(2) && outsideTable(3);
    if (!outside)
        fdc[2] = fdc[3] = nullptr; // Closing them would follow what lies behind the table.
    ASSERT_TRUE(outside) << "the third controller's drives lie past the end of drives[]";
}

TEST_F(FdcThree, ThirdAnswersAsOneWithoutDrives)
{
    for (int i = 0; i < 3; ++i)
        add(i);
    if (!outsideTable(2)) {
        fdc[2] = nullptr;
        FAIL() << "the third controller's drives lie past the end of drives[]";
    }
    static fdd_drive_t before[FDD_NUM];
    std::memcpy(before, drives, sizeof(before));

    fdc_write(0x3f2, 0x00, fdc[2]);
    fdc_write(0x3f2, 0x1c, fdc[2]); // Out of reset, motor 0 on.
    fdc_write(0x3f7, 0x00, fdc[2]); // Sets the drives' density lines too.
    EXPECT_EQ(fdc_read(0x3f4, fdc[2]) & 0xc0, 0x80);
    fdc_write(0x3f5, 0x04, fdc[2]); // Sense drive status: no track 0 signal.
    fdc_write(0x3f5, 0x00, fdc[2]);
    runTimer(2);
    ASSERT_EQ(fdc_read(0x3f4, fdc[2]) & 0xd0, 0xd0);
    EXPECT_EQ(fdc_read(0x3f5, fdc[2]) & 0x10, 0x00);
    fdc_write(0x3f5, 0x07, fdc[2]); // Recalibrate.
    fdc_write(0x3f5, 0x00, fdc[2]);
    runTimer(2);
    auto *drv = static_cast<fdd_drive_t *>(fdc[2]->fdd[0]);
    ASSERT_NE(drv->poll_time.callback, nullptr);
    drv->poll_time.callback(drv->poll_time.priv);
    fdc_at_device.reset(fdc[2]);

    EXPECT_EQ(std::memcmp(before, drives, sizeof(before)), 0) << "it changed another controller's drives";
}

TEST_F(FdcThree, ClosingOneFreesOnlyItsDrives)
{
    add(0);
    add(1);
    close(1);
    add(1);
    EXPECT_TRUE(has(0, 0));
    EXPECT_TRUE(has(1, 4)) << "the new controller took the first one's drives";
    EXPECT_EQ(drives[0].ctrl_priv, fdc[0]);
    close(0);
    add(0);
    EXPECT_TRUE(has(0, 0));
}

} // namespace

// Host adapters: a clock that stands still, no DMA and no I/O bus.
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
int  dma_channel_read(int) { return DMA_NODATA; }
int  dma_channel_write(int, uint16_t) { return DMA_NODATA; }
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
