/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The video capture card a machine can have fitted (Settings >
 *          Other peripherals > Capture): one per machine, PCI.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef EMU_VID_CAPTURE_H
#define EMU_VID_CAPTURE_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CAPTURE_CARD_NONE = 0,
    CAPTURE_CARD_BT848,  /* Brooktree Bt848 */
    CAPTURE_CARD_BT848A, /* Brooktree Bt848A */
    CAPTURE_CARD_BT849A, /* Brooktree Bt849A */
    CAPTURE_CARD_CX878A, /* Conexant Fusion 878A */
    CAPTURE_CARD_WINTV_PCI,   /* Hauppauge WinTV-PCI 60124 (Bt848) */
    CAPTURE_CARD_MIRO_PCTV,   /* miro PCTV (Bt848) */
    CAPTURE_CARD_PCTV_PRO,    /* Pinnacle PCTV Pro, board 4.0 (878A) */
    CAPTURE_CARD_PCTV_PRO_21, /* Pinnacle PCTV Pro, board 2.1 (878A) */
    CAPTURE_CARD_PLAYTV_PRO,  /* Prolink PixelView PlayTV Pro, PV-BT878P+ 9B-9D (878A) */
    CAPTURE_CARD_WINTV_CELEBRITY, /* Hauppauge WinTV-Celebrity (ISA, VxP500) */
    CAPTURE_CARD_FLYVIDEO3000,    /* LifeView FlyVideo 3000 (SAA7134) */
    /* Beige: more Bt848 family boards (vid_bt848.c's bt_boards[]) */
    CAPTURE_CARD_ATI_TVWONDER,
    CAPTURE_CARD_ATI_TVWONDER_VE,
    CAPTURE_CARD_AVERTV98,
    CAPTURE_CARD_AVERTV_STEREO,
    CAPTURE_CARD_AVERTV_STUDIO,
    CAPTURE_CARD_WINCAST_TV,
    CAPTURE_CARD_FLYVIDEO_EZ,
    CAPTURE_CARD_FLYVIDEO98,
    CAPTURE_CARD_VHX,
    CAPTURE_CARD_PV_BT878P_4C,
    CAPTURE_CARD_PV_BT878P_4E,
    CAPTURE_CARD_PV_BT878P_2E,
    CAPTURE_CARD_PV_BT848P,
    CAPTURE_CARD_WINTV_PRISM,     /* Hauppauge WinTV-Prism (ISA, VxP202) */
    CAPTURE_CARD_VHX_SAMSUNG,     /* the VHX with a Samsung tuner (GPIO 12 low) */
    CAPTURE_CARD_AVERTV_GO_FM,    /* AVerMedia AVerTV GO with FM (878A, 1461:0007) */
    CAPTURE_CARD_AVERTV_GO,       /* AVerMedia AVerTV GO (878A, 1461:0008) */
    CAPTURE_CARD_COUNT
};

extern int capture_card_type; /* (C) the fitted video capture card */

extern void        capture_card_reset(void);
extern const char *capture_card_get_internal_name(int card);
extern int         capture_card_get_from_internal_name(const char *str);
extern int         capture_card_has_config(int card);
#ifdef EMU_DEVICE_H
extern const device_t *capture_card_get_device(int card);

extern const device_t bt848_device;
extern const device_t bt848a_device;
extern const device_t bt849a_device;
extern const device_t cx878a_device;
extern const device_t wintv_pci_device;
extern const device_t miro_pctv_device;
extern const device_t pctv_pro_device;
extern const device_t pctv_pro_21_device;
extern const device_t playtv_pro_device;
extern const device_t wintv_celebrity_device;
extern const device_t wintv_prism_device;
extern const device_t flyvideo3000_device;
extern const device_t ati_tvwonder_device;
extern const device_t ati_tvwonder_ve_device;
extern const device_t avertv98_device;
extern const device_t avertv_stereo_device;
extern const device_t avertv_studio_device;
extern const device_t avertv_go_fm_device;
extern const device_t avertv_go_device;
extern const device_t wincast_tv_device;
extern const device_t flyvideo_ez_device;
extern const device_t flyvideo98_device;
extern const device_t vhx_device;
extern const device_t vhx_samsung_device;
extern const device_t pv_bt878p_4c_device;
extern const device_t pv_bt878p_4e_device;
extern const device_t pv_bt878p_2e_device;
extern const device_t pv_bt848p_device;
#endif

#ifdef __cplusplus
}
#endif

#endif /*EMU_VID_CAPTURE_H*/
