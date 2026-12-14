/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The video capture cards: one per machine, a PCI card
 *          (Settings > Other peripherals > Capture, `capture_card` in
 *          [Other peripherals]), added at the hard reset.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/vid_capture.h>

int capture_card_type = CAPTURE_CARD_NONE;

static const struct {
    const device_t *dev;
} cards[] = {
    // clang-format off
    [CAPTURE_CARD_NONE]   = { &device_none   },
    [CAPTURE_CARD_BT848]  = { &bt848_device  },
    [CAPTURE_CARD_BT848A] = { &bt848a_device },
    [CAPTURE_CARD_BT849A] = { &bt849a_device },
    [CAPTURE_CARD_CX878A] = { &cx878a_device },
    [CAPTURE_CARD_WINTV_PCI]   = { &wintv_pci_device   },
    [CAPTURE_CARD_MIRO_PCTV]   = { &miro_pctv_device   },
    [CAPTURE_CARD_PCTV_PRO]    = { &pctv_pro_device    },
    [CAPTURE_CARD_PCTV_PRO_21] = { &pctv_pro_21_device },
    [CAPTURE_CARD_PLAYTV_PRO]  = { &playtv_pro_device  },
    [CAPTURE_CARD_WINTV_CELEBRITY] = { &wintv_celebrity_device },
    [CAPTURE_CARD_FLYVIDEO3000]    = { &flyvideo3000_device },
    /* Beige: more Bt848 family boards (branch bt8xx) */
    [CAPTURE_CARD_ATI_TVWONDER] = { &ati_tvwonder_device },
    [CAPTURE_CARD_ATI_TVWONDER_VE] = { &ati_tvwonder_ve_device },
    [CAPTURE_CARD_AVERTV98] = { &avertv98_device },
    [CAPTURE_CARD_AVERTV_STEREO] = { &avertv_stereo_device },
    [CAPTURE_CARD_AVERTV_STUDIO] = { &avertv_studio_device },
    [CAPTURE_CARD_WINCAST_TV] = { &wincast_tv_device },
    [CAPTURE_CARD_FLYVIDEO_EZ] = { &flyvideo_ez_device },
    [CAPTURE_CARD_FLYVIDEO98] = { &flyvideo98_device },
    [CAPTURE_CARD_VHX] = { &vhx_device },
    [CAPTURE_CARD_PV_BT878P_4C] = { &pv_bt878p_4c_device },
    [CAPTURE_CARD_PV_BT878P_4E] = { &pv_bt878p_4e_device },
    [CAPTURE_CARD_PV_BT878P_2E] = { &pv_bt878p_2e_device },
    [CAPTURE_CARD_PV_BT848P] = { &pv_bt848p_device },
    [CAPTURE_CARD_WINTV_PRISM]     = { &wintv_prism_device },
    [CAPTURE_CARD_VHX_SAMSUNG]     = { &vhx_samsung_device },
    [CAPTURE_CARD_AVERTV_GO_FM]    = { &avertv_go_fm_device },
    [CAPTURE_CARD_AVERTV_GO]       = { &avertv_go_device },
    { NULL }
    // clang-format on
};

void
capture_card_reset(void)
{
    if ((capture_card_type <= CAPTURE_CARD_NONE) || (capture_card_type >= CAPTURE_CARD_COUNT))
        return;

    device_add(cards[capture_card_type].dev);
}

const char *
capture_card_get_internal_name(int card)
{
    return device_get_internal_name(cards[card].dev);
}

int
capture_card_get_from_internal_name(const char *str)
{
    for (int c = 0; cards[c].dev != NULL; c++) {
        if (!strcmp(cards[c].dev->internal_name, str))
            return c;
    }

    return CAPTURE_CARD_NONE;
}

const device_t *
capture_card_get_device(int card)
{
    return cards[card].dev;
}

int
capture_card_has_config(int card)
{
    if (cards[card].dev == NULL)
        return 0;

    return (cards[card].dev->config ? 1 : 0);
}
