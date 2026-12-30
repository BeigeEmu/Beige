/*
 * Beige  Tests for a machine with two USB hubs (src/usb/usb_bus.c,
 *             src/usb/usb_devbridge.c, usbn_hub_reset() of
 *             src/usb/usb_hub2.c): each hub on the port it is assigned, each
 *             with four ports of its own under its own names, and one hub
 *             unplugged while the other stays.
 *
 *             No test framework: build with CTest (BUILD_TESTING=ON).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/usb.h>
#include <beige/usb_next.h>
#include "usb_test_fakes.h"

extern const device_t usb_uhci_via_device;
const device_t usb_ehci_via_device   = { .name = "unused", .internal_name = "usb_ehci_via" };
const device_t usb_ehci_intel_device = { .name = "unused", .internal_name = "usb_ehci_intel" };

#define HUB1 USBN_HUB_BASE
#define HUB2 (USBN_HUB_BASE + USBN_HUB_PORTS)

static void
request(usbn_device_t *d, uint8_t bm, uint8_t req, uint16_t wval, uint16_t widx)
{
    uint8_t setup[8] = { bm, req, wval & 0xff, wval >> 8, widx & 0xff, widx >> 8, 0, 0 };
    uint8_t buf[8];

    CHECK(d->packet(d, USB_PID_SETUP, 0, setup, 8) == 8, "SETUP %02X", req);
    CHECK(d->packet(d, USB_PID_IN, 0, buf, 0) == 0, "status stage of %02X", req);
}

/* The hub configured at addr, its port 1 powered and reset. */
static void
enumerate(usbn_device_t *d, int addr)
{
    d->reset(d);
    request(d, 0x00, 0x05, addr, 0);
    request(d, 0x00, 0x09, 1, 0);
    request(d, 0x23, 0x03, 8, 1);
    fake_frames(2);
    request(d, 0x23, 0x03, 4, 1);
    fake_frames(2);
}

int
main(void)
{
    fake_dev_t one, two;
    char       key[32];

    /* The names, and the slots they belong to. */
    CHECK(USBN_PORTS == (HUB2 + USBN_HUB_PORTS), "two hubs' ports");
    CHECK(!strcmp(usbn_port_key(HUB1, key, sizeof(key)), "hub_1"), "the first hub keeps its ports' names (%s)", key);
    CHECK(!strcmp(usbn_port_key(HUB2 + 3, key, sizeof(key)), "hub2_4"), "the second hub's port 4 (%s)", key);
    for (int p = 0; p < USBN_PORTS; p++)
        CHECK(usbn_port_from_key(usbn_port_key(p, key, sizeof(key))) == p, "%s is slot %d", key, p);
    CHECK((usbn_port_hub(0) == -1) && (usbn_port_hub(HUB2 - 1) == 0) && (usbn_port_hub(HUB2) == 1), "whose port it is");

    /* The second hub alone (the first was taken away), then both. */
    void *card = usb_uhci_via_device.init(&usb_uhci_via_device);
    snprintf(usbn_port_cfg[0], sizeof(usbn_port_cfg[0]), "hub");
    snprintf(usbn_port_cfg[1], sizeof(usbn_port_cfg[1]), "hub2");
    usbn_hub_type[1] = 1;
    usbn_hub_reset();
    CHECK(!usbn_port_exists(HUB1) && usbn_port_exists(HUB2), "only the second hub's ports");
    CHECK(!usbn_port_busy(0) && usbn_port_busy(1), "the second hub is on its own port");
    usbn_hub_type[0] = 2;
    usbn_hub_type[1] = 0;
    usbn_hub_reset();
    CHECK(usbn_port_exists(HUB1) && usbn_port_exists(HUB2 + 3), "both hubs' ports");
    fake_frames(1);
    usbn_device_t *h1 = usbn_port_device(0);
    usbn_device_t *h2 = usbn_port_device(1);
    CHECK(h1 && h2 && h1->route && h2->route, "a hub on each of the card's ports");
    if (!h1 || !h2)
        return 1;

    /* A device behind each, found through its own hub only. */
    fake_dev_init(&one, "one", USBN_SPEED_FULL);
    fake_dev_init(&two, "two", USBN_SPEED_FULL);
    CHECK(usbn_attach(HUB1, &one.dev) && usbn_attach(HUB2, &two.dev), "a device on port 1 of each hub");
    fake_frames(1);
    enumerate(h1, 1);
    enumerate(h2, 2);
    one.dev.addr = 5;
    two.dev.addr = 6;
    CHECK((usbn_route(h1, 5, 0) == &one.dev) && (usbn_route(h1, 6, 0) == NULL), "the first hub has the first device");
    CHECK((usbn_route(h2, 6, 0) == &two.dev) && (usbn_route(h2, 5, 0) == NULL), "the second hub has the second device");

    /* The first device unplugged: the second one stays. */
    usbn_detach(HUB1);
    fake_frames(1);
    CHECK((one.destroyed == 1) && (two.destroyed == 0), "one device released");
    CHECK((usbn_route(h1, 5, 0) == NULL) && (usbn_route(h2, 6, 0) == &two.dev), "and the other still answers");

    /* The first hub unplugged: the second one keeps its ports. */
    usbn_detach(0);
    fake_frames(1);
    CHECK(!usbn_port_exists(HUB1) && usbn_port_exists(HUB2), "the first hub's ports are gone, the second's are not");
    CHECK(usbn_route(h2, 6, 0) == &two.dev, "the second hub's device is still there");

    /* The controller gone: everything with it. */
    usb_uhci_via_device.close(card);
    CHECK(!usbn_port_exists(HUB2) && (two.destroyed == 1), "nothing left without a controller");

    /* An older config's hub, keyboard and mouse go to the first hub. */
    memset(usbn_port_cfg, 0, sizeof(usbn_port_cfg));
    usbn_layout = 0;
    card        = usb_uhci_via_device.init(&usb_uhci_via_device);
    usbn_migrate(1, 1, 1);
    CHECK((usbn_assigned("hub") >= 0) && (usbn_assigned("hub2") < 0), "one hub in an older config");
    CHECK(usbn_port_hub(usbn_assigned("mouse")) <= 0, "nothing on the second hub");

    printf("USB hubs: %d checks, %d failed\n", fake_checks, fake_failures);
    return fake_failures ? 1 : 0;
}
