/* What a flood of host movement leaves waiting in mouse.c: a guest must follow
   the pointer again shortly after it, not after minutes of old movement. */
#include <gtest/gtest.h>
#include <vector>

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/keyboard.h>
#include <beige/mouse.h>
#include <beige/timer.h>
#include <beige/video.h>

int        force_constant_mouse;
int        mouse_capture;
monitor_t *video_primary_monitor;
uint64_t   TIMER_USEC;

int
guest_tools_pointer_active(void)
{
    return 0;
}

/* The table of mice and tablets, and what a reset reaches: unused here. */
extern const device_t mouse_logibus_device = {};
extern const device_t mouse_msinport_device = {};
extern const device_t mouse_mssystems_device = {};
extern const device_t mouse_mssystems_bus_device = {};
extern const device_t mouse_msserial_device = {};
extern const device_t mouse_msserial_ballpoint_device = {};
extern const device_t mouse_ltserial_device = {};
extern const device_t mouse_usb_device = {};
extern const device_t mouse_mtouch_device = {};
extern const device_t mouse_elo_device = {};
extern const device_t mouse_ibm7690_touch_device = {};
extern const device_t mouse_cga_lightpen_device = {};
extern const device_t mouse_ega_lightpen_device = {};
extern const device_t mouse_pxl_380_device = {};

void *
device_add(const device_t *)
{
    return nullptr;
}

const char *
device_get_internal_name(const device_t *)
{
    return "";
}

void
timer_add(pc_timer_t *, void (*)(void *), void *, int)
{
}

void
timer_stop(pc_timer_t *)
{
}

void
timer_on_auto(pc_timer_t *, double)
{
}
}

/* What mouse_ps2.c needs of the keyboard controller: here its bytes go to a list. */
static std::vector<uint8_t> ps2_bytes;
static atkbc_dev_t          ps2_dev;

extern "C" {
int debug_cmd_mouse;
int video_fullscreen;
int fullscreen_ui_visible;
extern const device_t mouse_upc_standalone_device = {};

int
device_get_config_int(const char *)
{
    return 4;
}

void
device_context(const device_t *)
{
}

void
device_context_restore(void)
{
}

void
kbc_at_dev_queue_reset(atkbc_dev_t *, uint8_t)
{
}

uint8_t
kbc_at_dev_queue_pos(atkbc_dev_t *, uint8_t)
{
    return 0;
}

void
kbc_at_dev_queue_add(atkbc_dev_t *, uint8_t val, uint8_t)
{
    ps2_bytes.push_back(val);
}

void
kbc_at_dev_reset(atkbc_dev_t *, int)
{
}

int
kbc_at_dev_in_reset(const atkbc_dev_t *)
{
    return 0;
}

atkbc_dev_t *
kbc_at_dev_init(uint8_t)
{
    return &ps2_dev;
}

void
kbc_at_dev_close(atkbc_dev_t *)
{
}
}

/* One report of a PS/2 mouse, as mouse_ps2.c takes it. */
static int
report_x(void)
{
    int dx, dy, ox, oy;

    mouse_subtract_coords(&dx, &dy, &ox, &oy, -256, 255, 1, 0);
    return dx;
}

/* Reports needed until nothing waits any more, and the way they carry. */
static int
drain(int *travel)
{
    int n = 0;

    *travel = 0;
    while (mouse_moved() && (n < 100000)) {
        *travel += report_x();
        n++;
    }
    return n;
}

class MouseBacklog : public ::testing::Test {
protected:
    void SetUp() override
    {
        mouse_set_raw(1);
        mouse_sensitivity = 1.0;
        mouse_clear_coords();
    }
};

TEST_F(MouseBacklog, FloodIsGoneInUnderAQuarterOfASecond)
{
    int travel;

    /* 200 requests of -2000 with a report every other one: 400000 to the
       left, of which 100 reports take 25600. */
    for (int i = 0; i < 200; i++) {
        mouse_scale(-2000, -2000);
        if (i & 1)
            report_x();
    }
    /* At 100 reports a second. */
    EXPECT_LE(drain(&travel), 25);
}

TEST_F(MouseBacklog, OneBigMovementArrivesWhole)
{
    int travel;

    mouse_scale(-3000, 0);
    drain(&travel);
    EXPECT_EQ(travel, -3000);

    mouse_scale(10000, 0);
    mouse_scale(1, 0);
    drain(&travel);
    EXPECT_GE(travel, 10000);
}

TEST_F(MouseBacklog, OrdinaryMovementAddsUp)
{
    int travel;

    for (int i = 0; i < 100; i++)
        mouse_scale(40, 0);
    drain(&travel);
    EXPECT_EQ(travel, 4000);

    mouse_scale(4000, 0);
    mouse_scale(-1500, 0);
    drain(&travel);
    EXPECT_EQ(travel, 2500);
}

/* A report that can't carry all of a movement is not one that lost some: with the
   overflow bits set Windows 2000 throws the whole movement away. */
TEST_F(MouseBacklog, Ps2ReportsOfABigMovementHaveNoOverflow)
{
    int x = 0;
    int y = 0;

    ASSERT_EQ(mouse_ps2_device.init(&mouse_ps2_device), &ps2_dev);
    debug_cmd_mouse = 1; /* the mouse is the machine's */
    mouse_scan      = 1; /* and streams */
    mouse_clear_coords();
    mouse_scale(600, -300);
    for (int i = 0; i < 4; i++) {
        ps2_bytes.clear();
        mouse_process();
        if (ps2_bytes.empty())
            break;
        ASSERT_EQ(ps2_bytes.size(), 3u);
        EXPECT_EQ(ps2_bytes[0] & 0xc0, 0) << "report " << i;
        x += ps2_bytes[1] - ((ps2_bytes[0] & 0x10) ? 256 : 0);
        y += ps2_bytes[2] - ((ps2_bytes[0] & 0x20) ? 256 : 0);
    }
    EXPECT_EQ(x, 600);
    EXPECT_EQ(y, 300); /* up is positive on the wire */
}
