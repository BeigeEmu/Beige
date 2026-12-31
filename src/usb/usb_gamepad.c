/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          USB joysticks, game pads and wheels: upstream 86Box's (its
 *          usb_hid.c, PR 10112), on our USB bus through usb_devbridge.c.
 *          Each pad goes on the port it is assigned in Settings > Ports >
 *          USB ("gamepad1" to "gamepad4"). The joystick side is
 *          src/game/joystick_usb.c.
 *
 * Authors: skiretic, <skiretic@proton.me>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *
 *          Copyright 2026 skiretic.
 *          Copyright 2026 Jasmine Iwanek.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/timer.h>
#include <beige/usb_dev.h>
#include <beige/gameport.h>
#include <beige/plat_unused.h>

#define HID_GET_REPORT   0x01
#define HID_GET_IDLE     0x02
#define HID_SET_IDLE     0x0a

/* Idle rate state for SET_IDLE and GET_IDLE (HID 1.11 s7.2.4, p. 53 / PDF 63). */
typedef struct hid_idle_t {
    uint8_t  rate;    /* in 4 ms units; 0 = report only on a change */
    uint8_t  next;    /* a rate that takes effect after the current period's report */
    uint8_t  pending; /* next is waiting */
    uint64_t last_us; /* time of the last report on the interrupt pipe */
} hid_idle_t;

/* Emulated time in microseconds. TIMER_USEC is the number of tsc ticks per
   microsecond, scaled by 2^32. */
static uint64_t
hid_now_us(void)
{
    return (uint64_t) ((double) tsc * 4294967296.0 / (double) TIMER_USEC);
}

/* A new idle rate acts as if it had been set right after the last report,
   unless it arrives within 4 ms of the end of the running period; then it
   waits until that period's report has gone out (HID 1.11 s7.2.4, Latency,
   p. 53 / PDF 63). With rate 0 no period is running. If the time already
   past the last report exceeds a new, shorter rate, hid_idle_due() is true
   at the next poll, which gives the immediate report the spec asks for. */
static void
hid_idle_set(hid_idle_t *idle, uint8_t rate)
{
    if ((idle->rate != 0) && ((hid_now_us() + 4000ULL) > (idle->last_us + (uint64_t) idle->rate * 4000ULL))) {
        idle->next    = rate;
        idle->pending = 1;
    } else {
        idle->rate    = rate;
        idle->pending = 0;
    }
}

static void
hid_idle_reported(hid_idle_t *idle)
{
    idle->last_us = hid_now_us();
    if (idle->pending) {
        idle->rate    = idle->next;
        idle->pending = 0;
    }
}

/* True when a full idle period has passed since the last report: the device
   sends its current report again even though nothing changed (HID 1.11
   s7.2.4, p. 53 / PDF 63). */
static int
hid_idle_due(const hid_idle_t *idle)
{
    return (idle->rate != 0) && ((hid_now_us() - idle->last_us) >= ((uint64_t) idle->rate * 4000ULL));
}

/* USB game pads. Each model is a plain HID device, built at init from one row
   of the table below, so its descriptors and reports always agree. A report
   holds the fields in table order, whatever their kind, so a hat or an axis
   can sit between or after the buttons, then padding to a byte.

   The Cobra 2 and the Windows 98 SE entries use their real names and IDs, from
   Creative's and Microsoft's INFs, but no real device was available to dump,
   so the bit order of a report and the speed are this driver's choice. The
   SideWinder collections, usages, report ID and field widths come from
   Windows XP's gckernel.sys and DirectInput maps, and the Game Pad, which they
   leave out, follows its successor. The later Logitech models take their
   controls from those maps and Linux's adi driver, and their field widths are
   estimates, except the WingMan Extreme Digital 3D, Formula (Yellow),
   Gamepad Extreme and Gamepad: their reports are laid out as Logitech's own
   WingMan drivers take the real units' reports apart (see their rows). So
   are the ThrustMaster Rage 3D and Top Gun reports and the NEC PK-GP201 and
   PK-GP301 ones, from ThrustMaster's own USB driver, which also serves those
   NEC units. The others are estimates from reviews, or from similar products
   where nothing could be found.

   The Beige pads copy no product. Most are the usual low-speed class devices
   of their time, named for their axes and buttons. The 6-axis pad has the
   controls of a twin-stick pad like the Xbox 360 controller. That controller is
   a vendor-class device with its own driver, and this is a HID class pad. Its
   report does not fit in a low-speed packet, so it is full speed. */
#define HID_USAGE_POINTER  0x01
#define HID_USAGE_JOYSTICK 0x04
#define HID_USAGE_GAME_PAD 0x05
#define HID_USAGE_X        0x30
#define HID_USAGE_Y        0x31
#define HID_USAGE_Z        0x32
#define HID_USAGE_RX       0x33
#define HID_USAGE_RY       0x34
#define HID_USAGE_RZ       0x35
#define HID_USAGE_SLIDER   0x36
#define HID_USAGE_HAT      0x39

#define HID_PAD_MAX_FIELDS 8
#define HID_PAD_REPORT_MAX 16
#define HID_PAD_CFG_LEN    (9 + 9 + 9 + 7)

/* The report descriptor is built at init, so its buffer is sized for the
   worst case any row could produce: 16 bytes that every descriptor may carry
   (Usage Page, Usage and Collection, the Report ID, closing the Physical
   collection, the padding item and End Collection), plus 27 bytes a field,
   which is opening the Physical collection (4) and a hat, the longest field
   (23). The HID descriptor gives the report descriptor's length in two bytes,
   but this file fills in only the low one, so the descriptor must stay under
   256 bytes. */
#define HID_PAD_DESC_MAX   (16 + (HID_PAD_MAX_FIELDS * 27))
_Static_assert(HID_PAD_DESC_MAX < 256, "a pad report descriptor must fit wDescriptorLength's low byte");

enum {
    HID_FIELD_ANALOG,         /* unsigned */
    HID_FIELD_SIGNED,
    HID_FIELD_DIGITAL,        /* unsigned, three positions */
    HID_FIELD_DIGITAL_SIGNED, /* signed, three positions */
    HID_FIELD_HAT,            /* bits holds the directions, 4 or 8 */
    HID_FIELD_HAT_FROM_1,     /* the same, counted from 1, 0 when released */
    HID_FIELD_BUTTONS,        /* bits holds the number of buttons */
    HID_FIELD_CONSTANT,       /* unused bits inside the report; usage holds their value */
    HID_FIELD_HALF_LOW,       /* the previous axis's travel below its center, 0 at rest */
    HID_FIELD_HALF_HIGH       /* the same above its center */
};

typedef struct hid_pad_field_t {
    uint8_t kind;
    uint8_t usage;
    uint8_t bits;
    uint8_t pointer; /* in the Physical collection */
    uint8_t range;   /* axes: bits the value spans, when fewer than the field; else 0 */
} hid_pad_field_t;

/* A low-speed model's report, with its ID, must fit in 8 bytes: that is the
   largest interrupt payload a low-speed endpoint may have (USB 1.1 s5.7.3,
   p. 43 / PDF 59). hid_pad_build_descs() checks this. */
typedef struct hid_pad_model_t {
    uint16_t        vid;
    uint16_t        pid;
    const char     *manufacturer;
    const char     *product;
    uint8_t         usage;
    uint8_t         low_speed;
    uint8_t         interval;
    uint8_t         report_id; /* 0 for none */
    uint8_t         physical;  /* axes state Physical extents, see hid_pad_desc_axis() */
    uint8_t         num_fields;
    hid_pad_field_t fields[HID_PAD_MAX_FIELDS];
    /* A report descriptor written out byte for byte, used instead of the one
       built from the fields, for a model whose vendor driver patches the
       descriptor at fixed offsets. It must describe the fields' report. */
    const uint8_t  *report_desc;
    uint8_t         report_desc_len;
} hid_pad_model_t;

enum {
    HID_PAD_COBRA2,
    HID_PAD_GAMEPAD,
    HID_PAD_6AXIS,
    HID_PAD_SIDEWINDER_PAD,
    HID_PAD_SIDEWINDER_PRECISION_PRO,
    HID_PAD_SIDEWINDER_FREESTYLE_PRO,
    HID_PAD_TM_RAGE3D,
    HID_PAD_TM_TOP_GUN,
    HID_PAD_TM_TOP_GUN_REV2,
    HID_PAD_NEC_PK_GP201,
    HID_PAD_NEC_PK_GP301,
    HID_PAD_LOGITECH_WINGMAN_EXTREME,
    HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE,
    HID_PAD_GENIUS_JOYSTICK,
    HID_PAD_GENIUS_GAMEPAD,
    HID_PAD_GUILLEMOT_JET_LEADER,
    HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW,
    HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D,
    HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME,
    HID_PAD_LOGITECH_WINGMAN_GAMEPAD,
    HID_PAD_USB_2AXIS_8BUTTON,
    HID_PAD_USB_3AXIS_8BUTTON,
    HID_PAD_USB_4AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON,
    HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON,
};

/* The WingMan Formula (Yellow) report descriptor. Logitech's lower filter
   driver for this pad edits it on the way to the host: it sets the HID
   descriptor's wDescriptorLength to 65, and when the report descriptor
   comes back at 65 bytes or more it drops the last byte and writes Usage
   Z, Input, Usage Rz, Input and End Collection over bytes 38h-40h, which
   turns the two pedal bytes into axes. So the descriptor is 66 bytes, the
   host gets the 65 it was told, and bytes 38h-40h hold, for a host
   without that driver, the same two bytes as vendor-defined data, with
   Report Size 8, Report Count 1 and Logical 0..255 still in effect from
   the Y axis for the driver's items to use. The layout is modeled from
   the driver's edits, not copied from a real unit. */
static const uint8_t hid_pad_formula_yellow_desc[] = {
    0x05, 0x01,       /* Usage Page (Generic Desktop) */
    0x09, 0x04,       /* Usage (Joystick) */
    0xa1, 0x01,       /* Collection (Application) */
    0x09, 0x01,       /*   Usage (Pointer) */
    0xa1, 0x00,       /*   Collection (Physical) */
    0x09, 0x30,       /*     Usage (X) */
    0x16, 0x00, 0x00, /*     Logical Minimum (0) */
    0x26, 0xff, 0x03, /*     Logical Maximum (1023) */
    0x75, 0x0a,       /*     Report Size (10) */
    0x95, 0x01,       /*     Report Count (1) */
    0x81, 0x02,       /*     Input (Data, Variable, Absolute) */
    0xc0,             /*   End Collection */
    0x05, 0x09,       /*   Usage Page (Button) */
    0x19, 0x01,       /*   Usage Minimum (1) */
    0x29, 0x06,       /*   Usage Maximum (6) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x25, 0x01,       /*   Logical Maximum (1) */
    0x75, 0x01,       /*   Report Size (1) */
    0x95, 0x06,       /*   Report Count (6) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0x05, 0x01,       /*   Usage Page (Generic Desktop) */
    0x09, 0x31,       /*   Usage (Y) */
    0x15, 0x00,       /*   Logical Minimum (0) */
    0x26, 0xff, 0x00, /*   Logical Maximum (255) */
    0x75, 0x08,       /*   Report Size (8) */
    0x95, 0x01,       /*   Report Count (1) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    /* 38h: the bytes the driver rewrites */
    0x06, 0x00, 0xff, /*   Usage Page (vendor-defined FF00h) */
    0x09, 0x01,       /*   Usage (1) */
    0x95, 0x02,       /*   Report Count (2) */
    0x81, 0x02,       /*   Input (Data, Variable, Absolute) */
    0xc0              /* End Collection */
};
_Static_assert(sizeof(hid_pad_formula_yellow_desc) == 0x42, "the WingMan driver patches this descriptor at fixed offsets");

/* The named models carry their real vendor and product IDs. The eight
   generic Beige models share one product ID, 86B0h:0003h (the keyboard is
   0001h and the mouse 0002h), and differ only in their report descriptors. A host reads the axes,
   hat and buttons from the report descriptor, which it asks for each time
   the pad is plugged in (HID 1.11 s7.1, p. 48-49 / PDF 58-59), so
   switching between generic models gives the guest the new layout.
   Windows does keep a game controller's display name and flags per vendor
   and product ID, with no revision in the key, so after a switch the
   Game Controllers list may still name the previous model; a different
   bcdDevice would not change that. */
static const hid_pad_model_t hid_pad_models[] = {
    [HID_PAD_COBRA2] = {
        .vid          = 0x041e,
        .pid          = 0x1003,
        .manufacturer = "Creative Labs",
        .product      = "Creative USB Game Pad II",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 12, 0 }
        }
    },
    [HID_PAD_GAMEPAD] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB Gamepad",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 10, 0 }
        }
    },
    [HID_PAD_6AXIS] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB Gamepad (6-axis)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 0,
        .interval     = 4,
        .report_id    = 0,
        .num_fields   = 8,
        .fields       = {
            /* Unsigned, 0..65535 with the stick centered at 32768.
               Windows 98's HID joystick driver sets up its default
               calibration from 0 to Logical Maximum, so a stick with a
               negative Logical Minimum reads as fully left/up at rest and
               never reaches the left/up half; Windows 2000 reads both
               forms. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RX, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RY, 16, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 11, 0 }
        }
    },
    [HID_PAD_SIDEWINDER_PAD] = {
        .vid          = 0x045e,
        .pid          = 0x0007,
        .manufacturer = "Microsoft",
        .product      = "SideWinder Game Pad USB version 1.0",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        /* Microsoft's SideWinder software sets up each axis's range from
           its Physical extents, and divides by Physical Maximum, so the
           SideWinder rows state them (see hid_pad_desc_axis()). */
        .physical     = 1,
        .num_fields   = 3,
        .fields       = {
            /* Modeled unsigned, since no descriptor from a real unit is
               at hand. Each value sits in a field
               one bit wider than it needs. A field whose Logical Minimum
               is 0 holds an unsigned value (HID 1.11 s5.8, p. 19 /
               PDF 29), but the scaled-value read of the Windows 98 HID
               parser, which the SideWinder software reads every axis
               through, takes every value field as signed at its Report
               Size and drops a value whose top bit is set: an 8-bit
               0..255 axis would read 0 from the center on. Only that read
               does this: the parser's plain value read returns the bits
               unchanged, and an unsigned field read that way keeps its
               full range. With the top bit always clear both readings
               agree. */
            { HID_FIELD_DIGITAL, HID_USAGE_X, 9, 1, 8 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 9, 1, 8 },
            { HID_FIELD_BUTTONS, 0, 10, 0 }
        }
    },
    [HID_PAD_SIDEWINDER_PRECISION_PRO] = {
        .vid          = 0x045e,
        .pid          = 0x0008,
        .manufacturer = "Microsoft",
        .product      = "Microsoft SideWinder Precision Pro (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        .physical     = 1,
        .num_fields   = 7,
        .fields       = {
            /* Modeled unsigned with a clear top bit, as for the Game Pad
               above; the report is then 8 bytes with its ID, the most a
               low-speed packet holds. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 7, 1, 6 },
            { HID_FIELD_HAT, 0, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 4, 1 },
            { HID_FIELD_BUTTONS, 0, 5, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0, 7 }
        }
    },
    [HID_PAD_SIDEWINDER_FREESTYLE_PRO] = {
        .vid          = 0x045e,
        .pid          = 0x000e,
        .manufacturer = "Microsoft",
        .product      = "Microsoft SideWinder Freestyle Pro (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 1,
        /* Here the SideWinder software scales the tilt by the X and Y
           Physical Maximum from the first poll on; without Physical
           extents Windows 98 stops with a divide error at boot. */
        .physical     = 1,
        .num_fields   = 6,
        .fields       = {
            /* Modeled unsigned with a clear top bit, as for the Game Pad
               above. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 11, 1, 10 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 11, 1, 10 },
            { HID_FIELD_HAT, 0, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 4, 1 },
            { HID_FIELD_BUTTONS, 0, 6, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 7, 0, 6 }
        }
    },
    [HID_PAD_TM_RAGE3D] = {
        .vid          = 0x044f,
        .pid          = 0xa003,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Rage 3D USB Game Pad",
        .usage        = HID_USAGE_GAME_PAD,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            /* ThrustMaster's USB driver for its pads does not parse the
               report descriptor. It reads a fixed number of bytes from
               the interrupt pipe for each product ID, 4 for this pad,
               and refuses a shorter packet, then takes the bytes apart
               at fixed places: X and Y as signed bytes centered on 0,
               and eleven buttons from bit 0 of byte 2. So the report is
               laid out that way, padded to 4 bytes, and the descriptor
               says the same to a host that does read it, with the
               Physical extents hid_pad_desc_axis() explains. Modeled from
               that driver, as no descriptor from a real unit is at
               hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 11, 0 }
        }
    },
    [HID_PAD_TM_TOP_GUN] = {
        .vid          = 0x044f,
        .pid          = 0xa0a0,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Top Gun USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            /* The ThrustMaster driver reads 4 bytes from this stick: X
               and Y as signed bytes centered on 0, the hat in the low
               nibble of byte 2 and four buttons in its high nibble. It
               does not look at byte 3, which is sent as 0. Modeled from
               that driver, as no descriptor from a real unit is at
               hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_TM_TOP_GUN_REV2] = {
        .vid          = 0x044f,
        .pid          = 0xa0a1,
        .manufacturer = "ThrustMaster",
        .product      = "ThrustMaster Top Gun USB Joystick (rev2)",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The same bytes as the first Top Gun, but the ThrustMaster
               driver reads 8 bytes from this revision. It does not look
               past byte 2, so bytes 3-7 are sent as 0. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_NEC_PK_GP201] = {
        .vid          = 0x044f,
        .pid          = 0xa201,
        .manufacturer = "NEC",
        .product      = "NEC PK-GP201 PlayStick",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* This pad's driver is ThrustMaster's, which reads it the
               same way as the second Top Gun: 8 bytes, X and Y as signed
               bytes centered on 0, the hat in the low nibble of byte 2,
               four buttons in its high nibble, and nothing past byte 2,
               so bytes 3-7 are sent as 0. X and Y carry Physical extents
               for Windows 98's HID driver, see hid_pad_desc_axis().
               Modeled from that driver, as no descriptor from a real unit
               is at hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT_FROM_1, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 16, 0 },
            { HID_FIELD_CONSTANT, 0, 8, 0 }
        }
    },
    [HID_PAD_NEC_PK_GP301] = {
        .vid          = 0x044f,
        .pid          = 0xa01b,
        .manufacturer = "NEC",
        .product      = "NEC PK-GP301 Driving Wheel",
        .usage        = HID_USAGE_JOYSTICK,
        .physical     = 1,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            /* This wheel's driver is ThrustMaster's, which reads 3 bytes
               from it: the wheel as X and the pedals as Y, both signed
               bytes centered on 0, and four buttons from bit 0 of byte 2.
               X and Y carry Physical extents for Windows 98's HID driver,
               see hid_pad_desc_axis(). Modeled from that driver, as no
               descriptor from a real unit is at hand. */
            { HID_FIELD_SIGNED, HID_USAGE_X, 8, 1 },
            { HID_FIELD_SIGNED, HID_USAGE_Y, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME] = {
        .vid          = 0x046d,
        .pid          = 0x0200,
        .manufacturer = "Logitech",
        .product      = "Logitech USB WingMan Extreme Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE] = {
        .vid          = 0x046d,
        .pid          = 0xc201,
        .manufacturer = "Logitech",
        .product      = "Logitech USB WingMan Extreme Joystick with Throttle",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 6,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 }
        }
    },
    [HID_PAD_GENIUS_JOYSTICK] = {
        .vid          = 0x0458,
        .pid          = 0x1001,
        .manufacturer = "Genius",
        .product      = "Genius USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_GENIUS_GAMEPAD] = {
        .vid          = 0x0458,
        .pid          = 0x1002,
        .manufacturer = "Genius",
        .product      = "Genius USB Game Pad",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_GUILLEMOT_JET_LEADER] = {
        .vid          = 0x06f8,
        .pid          = 0x0002,
        .manufacturer = "Guillemot",
        .product      = "Guillemot Jet Leader USB Joystick",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 6,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 6, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW] = {
        .vid          = 0x046d,
        .pid          = 0xc202,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Formula (Yellow)(USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            /* The 5-byte report Logitech's WingMan driver takes apart at
               fixed bit positions: the wheel in 10 bits, six buttons, the
               two pedals combined on one axis, then each pedal on its own
               (the gas below the combined axis's center, the brake
               above it, 0 when released). Modeled from that driver, as no
               descriptor from a real unit is at hand. */
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_BUTTONS, 0, 6, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 0 },
            { HID_FIELD_HALF_LOW, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_HALF_HIGH, HID_USAGE_RZ, 8, 0 }
        },
        .report_desc     = hid_pad_formula_yellow_desc,
        .report_desc_len = sizeof(hid_pad_formula_yellow_desc)
    },
    [HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D] = {
        .vid          = 0x046d,
        .pid          = 0xc207,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Extreme Digital 3D (USB)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The 6-byte report of the real stick, as Logitech's own
               WingMan drivers take it apart at fixed bit positions
               without reading the report descriptor: X and Y 10 bits
               each, the hat in the high nibble of byte 2, the twist in
               byte 3, seven buttons and an unused bit in byte 4, the
               throttle in byte 5. Any other order makes those drivers
               read one control as another. The twist and throttle sit
               outside the Pointer collection on purpose, as they follow
               the hat in the report; a collection groups usages for the
               host and does not move a field (HID 1.11 s6.2.2.6,
               p. 33 / PDF 43). */
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME] = {
        .vid          = 0x046d,
        .pid          = 0xc208,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Gamepad Extreme (USB)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* The 5-byte report Logitech's WingMan drivers take apart at
               fixed bit positions: the D-pad in the low nibble of byte 0
               and the first four buttons above it, X and Y in 10 bits
               each, four unused bits, then up to eight more buttons in
               byte 4. Modeled from that driver, as no descriptor from a
               real unit is at hand. */
            { HID_FIELD_HAT, 0, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_X, 10, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_CONSTANT, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 }
        }
    },
    [HID_PAD_LOGITECH_WINGMAN_GAMEPAD] = {
        .vid          = 0x046d,
        .pid          = 0xc209,
        .manufacturer = "Logitech",
        .product      = "Logitech WingMan Gamepad (USB)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 7,
        .fields       = {
            /* Logitech's WingMan drivers read this pad's report at the
               same fixed bit positions as the Gamepad Extreme's above.
               This pad has no hat, its D-pad being the X and Y axes, so
               the hat nibble holds 8, the value those drivers read as
               centered, and the host skips it as a constant field. */
            { HID_FIELD_CONSTANT, 8, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 4, 0 },
            { HID_FIELD_DIGITAL, HID_USAGE_X, 10, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 10, 1 },
            { HID_FIELD_CONSTANT, 0, 4, 0 },
            { HID_FIELD_BUTTONS, 0, 7, 0 },
            { HID_FIELD_CONSTANT, 0, 1, 0 }
        }
    },
    [HID_PAD_USB_2AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB gamepad (2-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_3AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB gamepad (3-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_DIGITAL, HID_USAGE_X, 8, 1 },
            { HID_FIELD_DIGITAL, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_4AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB gamepad (4-axis, 8-button)",
        .usage        = HID_USAGE_GAME_PAD,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Z, 8, 0 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB joystick (2-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 3,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB joystick (3-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 4,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    },
    [HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON] = {
        .vid          = 0x86b0,
        .pid          = 0x0003,
        .manufacturer = "Beige",
        .product      = "USB joystick (4-axis, 8-button)",
        .usage        = HID_USAGE_JOYSTICK,
        .low_speed    = 1,
        .interval     = 10,
        .report_id    = 0,
        .num_fields   = 5,
        .fields       = {
            { HID_FIELD_ANALOG, HID_USAGE_X, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_Y, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_RZ, 8, 1 },
            { HID_FIELD_ANALOG, HID_USAGE_SLIDER, 8, 0 },
            { HID_FIELD_BUTTONS, 0, 8, 0 }
        }
    }
};

/* device_t.local: the model in the high byte, the pad in the low byte. */
#define HID_PAD_LOCAL(model, pad) (((model) << 8) | (pad))

typedef struct hid_pad_t {
    usb_dev_t              usb;
    const hid_pad_model_t *model;
    int                    slot; /* which pad in joystick_state */
    int                    report_len;
    int                    report_desc_len;
    const char            *strings[2];
    uint8_t                dev_desc[18];
    uint8_t                cfg_desc[HID_PAD_CFG_LEN];
    uint8_t                report_desc[HID_PAD_DESC_MAX];
    hid_idle_t             idle;
    uint8_t                sent[HID_PAD_REPORT_MAX];
    uint8_t                sent_valid;
} hid_pad_t;

static int
hid_pad_field_bits(const hid_pad_field_t *field)
{
    return ((field->kind == HID_FIELD_HAT) || (field->kind == HID_FIELD_HAT_FROM_1)) ? 4 : field->bits;
}

/* An axis value spans the whole field unless the row says otherwise. */
static int
hid_pad_value_bits(const hid_pad_field_t *field)
{
    return field->range ? field->range : field->bits;
}

static int
hid_pad_report_bits(const hid_pad_model_t *model)
{
    int bits = 0;

    for (int i = 0; i < model->num_fields; i++)
        bits += hid_pad_field_bits(&model->fields[i]);

    return bits;
}

/* Logical range, Report Size, Report Count 1, and an Input item. */
static int
hid_pad_desc_axis(uint8_t *d, const hid_pad_field_t *field, int physical)
{
    int len    = 0;
    int is_sgn = (field->kind == HID_FIELD_SIGNED) || (field->kind == HID_FIELD_DIGITAL_SIGNED);
    int vbits  = hid_pad_value_bits(field);
    int min    = is_sgn ? -(1 << (vbits - 1)) : 0;
    int max    = is_sgn ? ((1 << (vbits - 1)) - 1) : ((1 << vbits) - 1);

    d[len++] = 0x16; /* Logical Minimum */
    d[len++] = min & 0xff;
    d[len++] = (min >> 8) & 0xff;
    /* The extents are themselves signed numbers (HID 1.11 s6.2.2.7,
       p. 38 / PDF 48), so a maximum past 7FFFh, such as 65535 for an
       unsigned 16-bit axis, would read as negative in two bytes and goes
       in the 4-byte form. */
    if (max > 0x7fff) {
        d[len++] = 0x27; /* Logical Maximum, 4 bytes */
        d[len++] = max & 0xff;
        d[len++] = (max >> 8) & 0xff;
        d[len++] = (max >> 16) & 0xff;
        d[len++] = (max >> 24) & 0xff;
    } else {
        d[len++] = 0x26; /* Logical Maximum */
        d[len++] = max & 0xff;
        d[len++] = (max >> 8) & 0xff;
    }
    /* Physical extents are a linear mapping of the Logical ones (HID 1.11
       s6.2.2.7, p. 38 / PDF 48); with none, a host takes the Logical
       extents. The models that set .physical state them for one of two
       reasons:
       - Some vendor drivers read Physical Maximum straight from the parsed
         value caps and divide by it, and Windows 98 hands them 0 when the
         descriptor gives no Physical extents.
       - Windows 98's own HID joystick driver reads each axis scaled to its
         Physical extents when it has them, and gives the joystick layer
         the Physical range, else the Logical one. A signed axis with no
         Physical extents thus arrives as -128..127 (8 bits), and the
         joystick layer's calibration loses the negative half. Physical
         extents 0..255 over Logical -128..127 are the same travel counted
         from 0, so the scaled value runs 0..255 with the center in the
         middle, as from an unsigned axis. The bytes on the wire stay
         signed, for vendor drivers that read them raw.
       So the Physical Minimum is 0 and the Physical Maximum is the width of
       the Logical range, which for an unsigned axis is its Logical Maximum.
       hid_pad_build_descs() allows this only on axes of up to 15 bits, so
       the maximum fits the 2-byte form. */
    if (physical) {
        int pmax = max - min;

        d[len++] = 0x35; /* Physical Minimum (0) */
        d[len++] = 0x00;
        d[len++] = 0x46; /* Physical Maximum */
        d[len++] = pmax & 0xff;
        d[len++] = (pmax >> 8) & 0xff;
    }
    d[len++] = 0x75; /* Report Size */
    d[len++] = field->bits;
    d[len++] = 0x95; /* Report Count (1) */
    d[len++] = 0x01;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute) */
    d[len++] = 0x02;
    /* Physical extents are global items and would carry on into the
       fields after this one; Maximum 0 with Minimum 0 sends the parser
       back to the Logical extents. */
    if (physical) {
        d[len++] = 0x45; /* Physical Maximum (0) */
        d[len++] = 0x00;
    }

    return len;
}

static int
hid_pad_desc_hat(uint8_t *d, const hid_pad_field_t *field)
{
    /* A hat counted from 1 counts in eighths of a turn even when it has
       only four directions, see hid_pad_hat_from_1(). */
    int len     = 0;
    int from_1  = (field->kind == HID_FIELD_HAT_FROM_1);
    int steps   = from_1 ? 8 : field->bits;
    int degrees = 360 - (360 / steps);

    d[len++] = 0x09; /* Usage (Hat Switch) */
    d[len++] = HID_USAGE_HAT;
    d[len++] = 0x15; /* Logical Minimum */
    d[len++] = from_1;
    d[len++] = 0x25; /* Logical Maximum */
    d[len++] = from_1 ? steps : (steps - 1);
    d[len++] = 0x35; /* Physical Minimum (0) */
    d[len++] = 0x00;
    d[len++] = 0x46; /* Physical Maximum */
    d[len++] = degrees & 0xff;
    d[len++] = degrees >> 8;
    d[len++] = 0x65; /* Unit (Degrees) */
    d[len++] = 0x14;
    d[len++] = 0x75; /* Report Size (4) */
    d[len++] = 0x04;
    d[len++] = 0x95; /* Report Count (1) */
    d[len++] = 0x01;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute, Null State) */
    d[len++] = 0x42;
    /* Physical extents and Unit are global items, so they would carry on
       into every field after the hat. With Physical Minimum and Maximum
       both 0 the parser goes back to using the Logical extents (HID 1.11
       s6.2.2.7, p. 38 / PDF 48), and Unit None drops the degrees. */
    d[len++] = 0x45; /* Physical Maximum (0) */
    d[len++] = 0x00;
    d[len++] = 0x65; /* Unit (None) */
    d[len++] = 0x00;

    return len;
}

/* The buttons of a model number on from each other across their fields. */
static int
hid_pad_desc_buttons(uint8_t *d, const hid_pad_field_t *field, int first)
{
    int len = 0;

    d[len++] = 0x05; /* Usage Page (Button) */
    d[len++] = 0x09;
    d[len++] = 0x19; /* Usage Minimum */
    d[len++] = first;
    d[len++] = 0x29; /* Usage Maximum */
    d[len++] = first + field->bits - 1;
    d[len++] = 0x15; /* Logical Minimum (0) */
    d[len++] = 0x00;
    d[len++] = 0x25; /* Logical Maximum (1) */
    d[len++] = 0x01;
    d[len++] = 0x75; /* Report Size (1) */
    d[len++] = 0x01;
    d[len++] = 0x95; /* Report Count */
    d[len++] = field->bits;
    d[len++] = 0x81; /* Input (Data, Variable, Absolute) */
    d[len++] = 0x02;
    d[len++] = 0x05; /* Usage Page (Generic Desktop) */
    d[len++] = 0x01;

    return len;
}

static int
hid_pad_build_report_desc(const hid_pad_model_t *model, uint8_t *d)
{
    int len     = 0;
    int padding = -hid_pad_report_bits(model) & 7;
    int button  = 1;
    int pointer = 0;

    d[len++] = 0x05; /* Usage Page (Generic Desktop) */
    d[len++] = 0x01;
    d[len++] = 0x09; /* Usage */
    d[len++] = model->usage;
    d[len++] = 0xa1; /* Collection (Application) */
    d[len++] = 0x01;

    if (model->report_id) {
        d[len++] = 0x85; /* Report ID */
        d[len++] = model->report_id;
    }

    for (int i = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];

        if (field->pointer != pointer) {
            if (field->pointer) {
                d[len++] = 0x09; /* Usage (Pointer) */
                d[len++] = HID_USAGE_POINTER;
                d[len++] = 0xa1; /* Collection (Physical) */
                d[len++] = 0x00;
            } else
                d[len++] = 0xc0; /* End Collection */

            pointer = field->pointer;
        }

        switch (field->kind) {
            case HID_FIELD_HAT:
            case HID_FIELD_HAT_FROM_1:
                len += hid_pad_desc_hat(&d[len], field);
                break;
            case HID_FIELD_BUTTONS:
                len += hid_pad_desc_buttons(&d[len], field, button);
                button += field->bits;
                break;
            case HID_FIELD_CONSTANT:
                /* An Input item with the Constant bit set declares bits
                   the host skips (HID 1.11 s6.2.2.5, p. 30 / PDF 40), so
                   a later field can sit at the byte the real device puts
                   it in. */
                d[len++] = 0x75; /* Report Size */
                d[len++] = field->bits;
                d[len++] = 0x95; /* Report Count (1) */
                d[len++] = 0x01;
                d[len++] = 0x81; /* Input (Constant) */
                d[len++] = 0x01;
                break;
            default:
                d[len++] = 0x09; /* Usage */
                d[len++] = field->usage;
                len += hid_pad_desc_axis(&d[len], field, model->physical);
                break;
        }
    }

    if (pointer)
        d[len++] = 0xc0; /* End Collection */

    if (padding) {
        d[len++] = 0x75; /* Report Size */
        d[len++] = padding;
        d[len++] = 0x95; /* Report Count (1) */
        d[len++] = 0x01;
        d[len++] = 0x81; /* Input (Constant) */
        d[len++] = 0x01;
    }

    d[len++] = 0xc0; /* End Collection */

    return len;
}

/* The number of Input bits a written-out report descriptor declares, or -1
   if it is not made of whole short items. Each short item is a prefix byte
   whose low two bits give 0, 1, 2 or 4 data bytes (HID 1.11 s6.2.2.2, p. 26
   / PDF 36); an Input item adds Report Size times Report Count, the global
   values in effect at that point (HID 1.11 s6.2.2.7, p. 35-36 / PDF 45-46).
   Long items and Push/Pop are not handled: no fixed descriptor uses them. */
static int
hid_pad_desc_input_bits(const uint8_t *d, int len)
{
    int bits  = 0;
    int size  = 0;
    int count = 0;
    int pos   = 0;

    while (pos < len) {
        int      prefix = d[pos++];
        int      dlen   = ((prefix & 3) == 3) ? 4 : (prefix & 3);
        uint32_t data   = 0;

        if ((prefix == 0xfe) || ((pos + dlen) > len))
            return -1;
        for (int i = 0; i < dlen; i++)
            data |= (uint32_t) d[pos++] << (i * 8);

        switch (prefix & 0xfc) {
            case 0x74: /* Report Size */
                size = data;
                break;
            case 0x94: /* Report Count */
                count = data;
                break;
            case 0x80: /* Input */
                bits += size * count;
                break;
            default:
                break;
        }
    }

    return bits;
}

static void
hid_pad_build_descs(hid_pad_t *dev)
{
    const hid_pad_model_t *model = dev->model;

    static const uint8_t dev_template[18] = {
        18, 0x01,   /* bLength, DEVICE */
        0x10, 0x01, /* bcdUSB 1.10 */
        0x00, 0x00, 0x00,
        0,          /* bMaxPacketSize0 */
        0x00, 0x00, /* idVendor */
        0x00, 0x00, /* idProduct */
        0x00, 0x01, /* bcdDevice */
        1, 2, 0,    /* iManufacturer, iProduct, iSerialNumber */
        1           /* bNumConfigurations */
    };
    static const uint8_t cfg_template[HID_PAD_CFG_LEN] = {
        /* Configuration */
        9, 0x02, HID_PAD_CFG_LEN, 0x00, 1, 1, 0,
        0x80, /* bus powered, no remote wakeup */
        50,   /* 100 mA, in 2 mA units */
        /* Interface 0: HID, no subclass, no protocol (HID 1.11 s4.2-4.3, p. 8-9 / PDF 18-19) */
        9, 0x04, 0, 0, 1, 0x03, 0x00, 0x00, 0,
        /* HID descriptor, between interface and endpoint (HID 1.11 s7.1, p. 48 / PDF 58) */
        9, 0x21, 0x11, 0x01, 0, 1, 0x22, 0x00, 0x00,
        /* Endpoint 1 IN, interrupt. 10 ms is the shortest period a low-speed
           endpoint may ask for (USB 1.1 s5.7.4, p. 45 / PDF 61). */
        7, 0x05, 0x81, 0x03, 0x00, 0x00, 0
    };

    dev->report_len = ((hid_pad_report_bits(model) + 7) / 8) + !!model->report_id;
    /* A row too large for the report buffer, or for a low-speed packet, is a
       bug in the table, so stop here rather than overrun or send it. */
    if (dev->report_len > HID_PAD_REPORT_MAX)
        fatal("USB pad %s: %d-byte report is over %d bytes\n", model->product, dev->report_len, HID_PAD_REPORT_MAX);
    if (model->low_speed && (dev->report_len > 8))
        fatal("USB pad %s: %d-byte report does not fit a low-speed packet\n", model->product, dev->report_len);
    for (int i = 0, axes = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];

        switch (field->kind) {
            case HID_FIELD_ANALOG:
            case HID_FIELD_SIGNED:
            case HID_FIELD_DIGITAL:
            case HID_FIELD_DIGITAL_SIGNED:
                axes++;
                break;
            case HID_FIELD_HALF_LOW:
            case HID_FIELD_HALF_HIGH:
                /* It reads the axis before it, so there must be one. */
                if (!axes)
                    fatal("USB pad %s: a half-axis field comes before any axis\n", model->product);
                break;
            case HID_FIELD_CONSTANT:
                if ((field->bits < 8) && (field->usage >= (1 << field->bits)))
                    fatal("USB pad %s: a constant value is wider than its field\n", model->product);
                break;
            default:
                break;
        }
        if (field->range > field->bits)
            fatal("USB pad %s: an axis value is wider than its field\n", model->product);
        if (!model->physical)
            continue;
        if (((field->kind == HID_FIELD_ANALOG) || (field->kind == HID_FIELD_DIGITAL) || (field->kind == HID_FIELD_SIGNED) || (field->kind == HID_FIELD_DIGITAL_SIGNED))
            && (hid_pad_value_bits(field) > 15))
            fatal("USB pad %s: Physical extents need an axis of 15 bits or fewer\n", model->product);
    }
    if (model->report_desc) {
        /* The host lays the report out from the descriptor, so a written-out
           one must declare exactly the bits the fields fill (any padding is
           a Constant field), and must fit the buffer. */
        if (model->report_desc_len > HID_PAD_DESC_MAX)
            fatal("USB pad %s: %d-byte report descriptor is over %d bytes\n", model->product, model->report_desc_len, HID_PAD_DESC_MAX);
        if (hid_pad_desc_input_bits(model->report_desc, model->report_desc_len) != hid_pad_report_bits(model))
            fatal("USB pad %s: report descriptor does not match the fields\n", model->product);
        memcpy(dev->report_desc, model->report_desc, model->report_desc_len);
        dev->report_desc_len = model->report_desc_len;
    } else
        dev->report_desc_len = hid_pad_build_report_desc(model, dev->report_desc);

    memcpy(dev->dev_desc, dev_template, sizeof(dev_template));
    /* 8 is the only size allowed at low speed (USB 1.1 s5.5.3, p. 37 / PDF 53). */
    dev->dev_desc[7]  = model->low_speed ? 8 : 64;
    dev->dev_desc[8]  = model->vid & 0xff;
    dev->dev_desc[9]  = model->vid >> 8;
    dev->dev_desc[10] = model->pid & 0xff;
    dev->dev_desc[11] = model->pid >> 8;

    memcpy(dev->cfg_desc, cfg_template, sizeof(cfg_template));
    dev->cfg_desc[25] = dev->report_desc_len;
    dev->cfg_desc[31] = dev->report_len;
    dev->cfg_desc[33] = model->interval;

    dev->strings[0] = model->manufacturer;
    dev->strings[1] = model->product;
}

/* An axis as an unsigned field of the given width. */
static int
hid_pad_axis_unsigned(int value, int bits)
{
    int ret = (value + 32768) >> (16 - bits);
    int max = (1 << bits) - 1;

    return (ret < 0) ? 0 : ((ret > max) ? max : ret);
}

/* Host axes are not always in range, so this keeps a stick in its field. */
static int
hid_pad_axis_signed(int value, int bits)
{
    int ret = value >> (16 - bits);
    int max = (1 << (bits - 1)) - 1;

    return (ret < (-max - 1)) ? (-max - 1) : ((ret > max) ? max : ret);
}

/* The travel of an axis to one side of its center, 0 at the center and the
   field's maximum at that end. */
static int
hid_pad_axis_half(int value, int bits)
{
    int ret = value >> (15 - bits);
    int max = (1 << bits) - 1;

    return (ret < 0) ? 0 : ((ret > max) ? max : ret);
}

/* A digital axis has only its ends and a centre. */
static int
hid_pad_axis_digital(int value, int low, int centre, int high)
{
    if (value < -16384)
        return low;

    return (value > 16384) ? high : centre;
}

/* The hat counts in steps from up. Released sends 8, outside the Logical
   range: the hat is a Null State field, which reports a value outside its
   Logical Minimum and Maximum when it has nothing to say (HID 1.11 s6.2.2.5,
   p. 31 / PDF 41). */
static int
hid_pad_hat(int angle, int directions)
{
    int step = 360 / directions;

    if (angle < 0)
        return 8;

    return ((angle + (step / 2)) % 360) / step;
}

/* The ThrustMaster pads' hat, modeled from how ThrustMaster's USB driver
   decodes it: a count of eighths of a turn from up, plus one, so 1, 3, 5
   and 7 are up, right, down and left. The driver reads 0, and any other
   value, as centered, so a four-way hat sends only those four codes. The
   0 sent when the hat is released is below the descriptor's Logical
   Minimum of 1, so a HID host reads it as the Null State (HID 1.11
   s6.2.2.5, p. 31 / PDF 41). */
static int
hid_pad_hat_from_1(int angle, int directions)
{
    if (angle < 0)
        return 0;

    return 1 + (hid_pad_hat(angle, directions) * (8 / directions));
}

static void
hid_pad_put_bits(uint8_t *rep, int *pos, int value, int bits)
{
    for (int i = 0; i < bits; i++, (*pos)++)
        if (value & (1 << i))
            rep[*pos >> 3] |= 1 << (*pos & 7);
}

static int
hid_pad_report(const hid_pad_t *dev, uint8_t *rep)
{
    const hid_pad_model_t  *model  = dev->model;
    const joystick_state_t *state  = &joystick_state[0][dev->slot];
    int                     pos    = 0;
    int                     axis   = 0;
    int                     button = 0;

    memset(rep, 0x00, dev->report_len);

    if (model->report_id)
        hid_pad_put_bits(rep, &pos, model->report_id, 8);

    for (int i = 0; i < model->num_fields; i++) {
        const hid_pad_field_t *field = &model->fields[i];
        int                    bits  = field->bits;
        int                    vbits = hid_pad_value_bits(field);
        int                    half  = 1 << (vbits - 1);

        switch (field->kind) {
            case HID_FIELD_HAT:
                hid_pad_put_bits(rep, &pos, hid_pad_hat(state->pov[0], field->bits), 4);
                break;
            case HID_FIELD_HAT_FROM_1:
                hid_pad_put_bits(rep, &pos, hid_pad_hat_from_1(state->pov[0], field->bits), 4);
                break;
            case HID_FIELD_BUTTONS:
                for (int j = 0; j < field->bits; j++)
                    hid_pad_put_bits(rep, &pos, !!state->button[button++], 1);
                break;
            case HID_FIELD_CONSTANT:
                hid_pad_put_bits(rep, &pos, field->usage, bits);
                break;
            case HID_FIELD_HALF_LOW:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_half(-state->axis[axis - 1], vbits), bits);
                break;
            case HID_FIELD_HALF_HIGH:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_half(state->axis[axis - 1], vbits), bits);
                break;
            case HID_FIELD_SIGNED:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_signed(state->axis[axis++], vbits), bits);
                break;
            case HID_FIELD_DIGITAL:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_digital(state->axis[axis++], 0, half, (half * 2) - 1), bits);
                break;
            case HID_FIELD_DIGITAL_SIGNED:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_digital(state->axis[axis++], -half, 0, half - 1), bits);
                break;
            default:
                hid_pad_put_bits(rep, &pos, hid_pad_axis_unsigned(state->axis[axis++], vbits), bits);
                break;
        }
    }

    return dev->report_len;
}

static int
hid_pad_control(usb_dev_t *usb, const uint8_t *setup, uint8_t *data)
{
    hid_pad_t *dev    = (hid_pad_t *) usb->priv;
    uint16_t   wvalue = setup[2] | (setup[3] << 8);
    uint16_t   windex = setup[4] | (setup[5] << 8);

    /* Every request here is addressed to interface 0, the only one. */
    if (windex != 0)
        return USB_DATA_STALL;

    /* GET_DESCRIPTOR for a HID class descriptor, addressed to the interface
       (HID 1.11 s7.1.1, p. 49 / PDF 59). There is one HID and one Report
       descriptor, so any index but 0 STALLs. The HID descriptor is the copy
       inside the configuration descriptor, at offset 18. */
    if ((setup[0] == 0x81) && (setup[1] == 0x06)) {
        if ((wvalue & 0xff) != 0)
            return USB_DATA_STALL;
        switch (wvalue >> 8) {
            case 0x21:
                memcpy(data, &dev->cfg_desc[18], 9);
                return 9;
            case 0x22:
                memcpy(data, dev->report_desc, dev->report_desc_len);
                return dev->report_desc_len;
            default:
                return USB_DATA_STALL;
        }
    }

    /* GET_PROTOCOL and SET_PROTOCOL are for boot-subclass devices only (HID
       1.11 s7.2.5-7.2.6, p. 54 / PDF 64), so they STALL here. */
    if (setup[0] == 0xa1) {
        switch (setup[1]) {
            case HID_GET_REPORT:
                /* wValue is report type (high) and report ID (low), and the
                   only report is Input, type 1 (HID 1.11 s7.2.1, p. 51 / PDF 61). */
                if (wvalue != (0x0100 | dev->model->report_id))
                    return USB_DATA_STALL;
                return hid_pad_report(dev, data);
            case HID_GET_IDLE:
                /* ID 0 is every report, and there is only the one
                   (HID 1.11 s7.2.3, p. 52 / PDF 62). */
                if (((wvalue & 0xff) != 0) && ((wvalue & 0xff) != dev->model->report_id))
                    return USB_DATA_STALL;
                data[0] = dev->idle.rate;
                return 1;
            default:
                return USB_DATA_STALL;
        }
    }

    if (setup[0] == 0x21) {
        switch (setup[1]) {
            case HID_SET_IDLE:
                /* As for GET_IDLE; the high byte is the duration
                   (HID 1.11 s7.2.4, p. 52-53 / PDF 62-63). */
                if (((wvalue & 0xff) != 0) && ((wvalue & 0xff) != dev->model->report_id))
                    return USB_DATA_STALL;
                hid_idle_set(&dev->idle, wvalue >> 8);
                return 0;
            default:
                /* SET_REPORT included: the pad has no Output or Feature report. */
                return USB_DATA_STALL;
        }
    }

    return USB_DATA_STALL;
}

/* Interrupt IN: a report when the state changed, when none was sent yet in
   this configuration, or when the idle period has run out, otherwise NAK
   (HID 1.11 s7.2.4, p. 53 / PDF 63). */
static int
hid_pad_data_in(usb_dev_t *usb, UNUSED(int ep), uint8_t *buf, UNUSED(int maxlen))
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;
    uint8_t    rep[HID_PAD_REPORT_MAX];
    int        len = hid_pad_report(dev, rep);

    if (!dev->sent_valid || memcmp(rep, dev->sent, len) || hid_idle_due(&dev->idle)) {
        memcpy(dev->sent, rep, len);
        dev->sent_valid = 1;
        memcpy(buf, rep, len);
        hid_idle_reported(&dev->idle);
        return len;
    }

    return USB_DATA_NAK;
}

static void
hid_pad_configured(usb_dev_t *usb, UNUSED(int config))
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;

    dev->sent_valid = 0;
}

static void
hid_pad_reset(usb_dev_t *usb)
{
    hid_pad_t *dev = (hid_pad_t *) usb->priv;

    /* The recommended default idle rate for joysticks is infinite, rate 0
       (HID 1.11 s7.2.4, p. 53 / PDF 63). */
    dev->idle.rate    = 0;
    dev->idle.pending = 0;
    dev->sent_valid   = 0;
}

static const usb_dev_ops_t hid_pad_ops = {
    .control    = hid_pad_control,
    .data_in    = hid_pad_data_in,
    .data_out   = NULL,
    .reset      = hid_pad_reset,
    .configured = hid_pad_configured
};

static void *
hid_pad_init(const device_t *info)
{
    hid_pad_t *dev = (hid_pad_t *) calloc(1, sizeof(hid_pad_t));

    dev->model = &hid_pad_models[info->local >> 8];
    dev->slot  = info->local & 0xff;
    hid_pad_build_descs(dev);

    dev->usb.name      = info->name;
    dev->usb.low_speed = dev->model->low_speed;
    dev->usb.dev_desc  = dev->dev_desc;
    dev->usb.cfg_desc  = dev->cfg_desc;
    dev->usb.cfg_len   = HID_PAD_CFG_LEN;
    dev->usb.strings   = dev->strings;
    dev->usb.n_strings = 2;
    dev->usb.ops       = &hid_pad_ops;
    dev->usb.priv      = dev;
    usb_dev_init(&dev->usb);
    hid_pad_reset(&dev->usb);

    usb_dev_add(&dev->usb, info);

    return dev;
}

static void
hid_pad_close(void *priv)
{
    hid_pad_t *dev = (hid_pad_t *) priv;

    usb_dev_remove(&dev->usb);
    free(dev);
}

/* Each model has two devices, one for the first pad and one for the second,
   so that a second pad gets its own hot-plug slot. Only one joystick type is
   in use at a time, so all models share the two slots. */
#define HID_PAD_DEVICES(var, model, pad_name)                  \
    const device_t var##_device = {                            \
        .name          = pad_name,                             \
        .internal_name = "usb_gamepad",                        \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 0),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_2_device = {                          \
        .name          = pad_name " (second pad)",             \
        .internal_name = "usb_gamepad_2",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 1),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_3_device = {                          \
        .name          = pad_name " (third pad)",              \
        .internal_name = "usb_gamepad_3",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 2),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    };                                                         \
    const device_t var##_4_device = {                          \
        .name          = pad_name " (fourth pad)",             \
        .internal_name = "usb_gamepad_4",                      \
        .flags         = DEVICE_USB,                           \
        .local         = HID_PAD_LOCAL(model, 3),              \
        .init          = hid_pad_init,                         \
        .close         = hid_pad_close,                        \
        .reset         = NULL,                                 \
        .available     = NULL,                                 \
        .speed_changed = NULL,                                 \
        .force_redraw  = NULL,                                 \
        .config        = NULL                                  \
    }

HID_PAD_DEVICES(gamepad_cobra2_usb, HID_PAD_COBRA2, "Creative USB Game Pad II");
HID_PAD_DEVICES(gamepad_usb, HID_PAD_GAMEPAD, "USB Gamepad");
HID_PAD_DEVICES(gamepad_usb_6axis, HID_PAD_6AXIS, "USB Gamepad (6-axis)");
HID_PAD_DEVICES(gamepad_sidewinder_pad, HID_PAD_SIDEWINDER_PAD, "SideWinder Game Pad USB version 1.0");
HID_PAD_DEVICES(gamepad_sidewinder_precision_pro, HID_PAD_SIDEWINDER_PRECISION_PRO, "Microsoft SideWinder Precision Pro (USB)");
HID_PAD_DEVICES(gamepad_sidewinder_freestyle_pro, HID_PAD_SIDEWINDER_FREESTYLE_PRO, "Microsoft SideWinder Freestyle Pro (USB)");
HID_PAD_DEVICES(gamepad_tm_rage3d, HID_PAD_TM_RAGE3D, "ThrustMaster Rage 3D USB Game Pad");
HID_PAD_DEVICES(gamepad_tm_top_gun, HID_PAD_TM_TOP_GUN, "ThrustMaster Top Gun USB Joystick");
HID_PAD_DEVICES(gamepad_tm_top_gun_rev2, HID_PAD_TM_TOP_GUN_REV2, "ThrustMaster Top Gun USB Joystick (rev2)");
HID_PAD_DEVICES(gamepad_nec_pk_gp201, HID_PAD_NEC_PK_GP201, "NEC PK-GP201 PlayStick");
HID_PAD_DEVICES(gamepad_nec_pk_gp301, HID_PAD_NEC_PK_GP301, "NEC PK-GP301 Driving Wheel");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme, HID_PAD_LOGITECH_WINGMAN_EXTREME, "Logitech USB WingMan Extreme Joystick");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme_throttle, HID_PAD_LOGITECH_WINGMAN_EXTREME_THROTTLE, "Logitech USB WingMan Extreme Joystick with Throttle");
HID_PAD_DEVICES(gamepad_genius_joystick, HID_PAD_GENIUS_JOYSTICK, "Genius USB Joystick");
HID_PAD_DEVICES(gamepad_genius_gamepad, HID_PAD_GENIUS_GAMEPAD, "Genius USB Game Pad");
HID_PAD_DEVICES(gamepad_guillemot_jet_leader, HID_PAD_GUILLEMOT_JET_LEADER, "Guillemot Jet Leader USB Joystick");
HID_PAD_DEVICES(gamepad_logitech_wingman_formula_yellow, HID_PAD_LOGITECH_WINGMAN_FORMULA_YELLOW, "Logitech WingMan Formula (Yellow)(USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_extreme_digital_3d, HID_PAD_LOGITECH_WINGMAN_EXTREME_DIGITAL_3D, "Logitech WingMan Extreme Digital 3D (USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_gamepad_extreme, HID_PAD_LOGITECH_WINGMAN_GAMEPAD_EXTREME, "Logitech WingMan Gamepad Extreme (USB)");
HID_PAD_DEVICES(gamepad_logitech_wingman_gamepad, HID_PAD_LOGITECH_WINGMAN_GAMEPAD, "Logitech WingMan Gamepad (USB)");
HID_PAD_DEVICES(gamepad_usb_2axis_8button, HID_PAD_USB_2AXIS_8BUTTON, "USB gamepad (2-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_3axis_8button, HID_PAD_USB_3AXIS_8BUTTON, "USB gamepad (3-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_4axis_8button, HID_PAD_USB_4AXIS_8BUTTON, "USB gamepad (4-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_2axis_8button, HID_PAD_USB_JOYSTICK_2AXIS_8BUTTON, "USB joystick (2-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_3axis_8button, HID_PAD_USB_JOYSTICK_3AXIS_8BUTTON, "USB joystick (3-axis, 8-button)");
HID_PAD_DEVICES(gamepad_usb_joystick_4axis_8button, HID_PAD_USB_JOYSTICK_4AXIS_8BUTTON, "USB joystick (4-axis, 8-button)");
