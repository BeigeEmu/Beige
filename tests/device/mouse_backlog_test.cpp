/* What a flood of host movement leaves waiting in mouse.c: a guest must follow
   the pointer again shortly after it, not after minutes of old movement. */
#include <gtest/gtest.h>

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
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
extern const device_t mouse_ps2_device = {};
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
