/*
 * Beige  A fork of 86Box with extra features.
 *
 *             What counts as plugged in or pulled (src/usb/usb_watch.c).
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <beige/usb_next.h>

static int checks, failures;

#define CHECK(cond, ...)                  \
    do {                                  \
        checks++;                         \
        if (!(cond)) {                    \
            failures++;                   \
            printf("FAIL %d: ", __LINE__); \
            printf(__VA_ARGS__);          \
            printf("\n");                 \
        }                                 \
    } while (0)

static usbn_watch_t     w;
static usbn_host_info_t arrived[USBN_WATCH_MAX];

static usbn_host_info_t
device(int i)
{
    usbn_host_info_t d;

    memset(&d, 0, sizeof(d));
    d.vid          = 0x1000 + i;
    d.pid          = 0x2000 + i;
    d.bus          = 1;
    d.port_depth   = 1;
    d.port_path[0] = (uint8_t) (i + 1);
    return d;
}

/* A listing with the devices whose bits are set; < 0: one that fails. */
static int
listing(int mask)
{
    usbn_host_info_t l[16] = { 0 };
    int              n = 0;

    if (mask < 0)
        return usbn_watch_update(&w, l, -1, arrived);
    for (int i = 0; i < 16; i++)
        if (mask & (1 << i))
            l[n++] = device(i);
    return usbn_watch_update(&w, l, n, arrived);
}

static void
settle(int mask)
{
    usbn_watch_start(&w);
    for (int i = 0; i < 20; i++)
        CHECK(listing(mask) == 0, "what is there at the start is not new");
    CHECK(w.settled, "the start is over");
}

int
main(void)
{
    /* The reported case: the first listing fails, or is empty or short. */
    static const int first[] = { -1, 0x00, 0x01, 0x7f };
    for (int f = 0; f < 4; f++) {
        int asked = 0;
        usbn_watch_start(&w);
        asked += listing(first[f]);
        for (int i = 0; i < 20; i++)
            asked += listing(0xff);
        CHECK(asked == 0, "first listing %d: asked about %d devices", first[f], asked);
        CHECK(w.settled && (w.count == 8), "and knows all 8 (%d)", w.count);
    }

    /* Failures alone never end the start. */
    usbn_watch_start(&w);
    for (int i = 0; i < 100; i++)
        listing(-1);
    CHECK(!w.settled, "failed listings settle nothing");

    /* Failed and short listings later on: nothing is gone, nothing is new. */
    settle(0xff);
    for (int i = 0; i < 100; i++)
        CHECK(listing((i % 4 == 0) ? 0xff : ((i % 4 == 1) ? -1 : 0x03)) == 0, "a bad listing makes nothing new");
    CHECK(w.count == 8, "nor takes anything away (%d)", w.count);

    /* A device plugged in is new once, even when it comes in a short listing. */
    settle(0x0f);
    CHECK((listing(0x1f) == 1) && (arrived[0].vid == 0x1004), "a new device is new");
    CHECK(listing(0x1f) == 0, "once");
    CHECK(listing(0x21) == 1, "also in a listing that lacks others");
    CHECK(listing(0x3f) == 0, "which are not new when they are back");

    /* Pulled, and plugged in again. */
    for (int i = 0; i < USBN_WATCH_GONE - 1; i++) {
        listing(0x1f);
        CHECK(w.missing && (w.count == 6), "not gone yet");
    }
    listing(0x1f);
    CHECK(!w.missing && (w.count == 5), "gone");
    CHECK(listing(0x3f) == 1, "and new when plugged in again");

    /* Every device pulled. */
    for (int i = 0; i < USBN_WATCH_GONE; i++)
        listing(0);
    CHECK(w.count == 0, "all gone");

    /* A host with nothing plugged in at the start. */
    settle(0);
    CHECK(listing(1) == 1, "its first device is new");

    /* The same kind of device on another port is another device. */
    usbn_host_info_t two[2] = { device(0), device(0) };
    two[1].port_path[0] = 9;
    CHECK(usbn_watch_update(&w, two, 2, arrived) == 1, "a twin on another port is new");

    /* More devices than fit. */
    usbn_host_info_t many[USBN_WATCH_MAX + 4];
    for (int i = 0; i < USBN_WATCH_MAX + 4; i++)
        many[i] = device(i);
    usbn_watch_start(&w);
    for (int i = 0; i < 20; i++)
        usbn_watch_update(&w, many, USBN_WATCH_MAX + 4, arrived);
    CHECK(w.settled && (w.count == USBN_WATCH_MAX), "a full table settles (%d)", w.count);

    printf("watch: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
