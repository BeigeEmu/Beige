/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Define all known video cards.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/lpt.h>
#include <beige/plat.h>
#include <beige/video.h>
#include <beige/rom.h>
#include <beige/mouse.h>
#include <beige/vid_svga.h>

#include <beige/vid_cga.h>
#include <beige/vid_ega.h>
#include <beige/vid_mda.h>
#include <beige/vid_colorplus.h>
#include <beige/vid_xga_device.h>
#include <beige/vid_ps55da2.h>
#include <beige/vid_pc98_wab.h>

typedef struct video_card_t {
    const device_t *device;
    int             flags;
} VIDEO_CARD;

typedef struct video_card_migrate_t {
    const device_t *device;
    const char     *old_internal_name;
    const char     *old_name; /* the old device's config section, if its settings move over */
} video_card_migrate_t;

static video_timings_t timing_default = { .type = VIDEO_ISA, .write_b = 8, .write_w = 16, .write_l = 32, .read_b = 8, .read_w = 16, .read_l = 32 };

static int was_reset = 0;

extern const device_t verite_v1000_device;
/* Beige: Creative's V1000 board, upstream PR 9693 on Beige's Verite (2026-12-14). */
extern const device_t creative_ct6240_device;
extern const device_t verite_v2100_device;
extern const device_t verite_v2200_device;
extern const device_t verite_v2200_agp_device;

static const VIDEO_CARD
video_cards[] = {
  // clang-format off
    { .device = &device_none,                                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &device_internal,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &device_external,                               .flags = VIDEO_FLAG_TYPE_SEC       },
    /* ISA */
    { .device = &ati18800_vga88_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati28800_5_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati28800_wonder1024d_xl_plus_device,           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati28800_wonderxl24_device,                    .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &atiega800p_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati28800k_device,                              .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati18800_device,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ati18800_wonder_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &sega_device,                                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &chips_82c450_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &chips_82c451_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &compaq_cga_device,                             .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &compaq_cga_2_device,                           .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &cpqega_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &g2_gc205_device,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &genius_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &v7_vga_1024i_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &hercules_device,                               .flags = VIDEO_FLAG_TYPE_MDA       },
    { .device = &herculesplus_device,                           .flags = VIDEO_FLAG_TYPE_MDA       },
    { .device = &incolor_device,                                .flags = VIDEO_FLAG_TYPE_MDA       },
    { .device = &cga_device,                                    .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &ega_device,                                    .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mda_device,                                    .flags = VIDEO_FLAG_TYPE_MDA       },
    { .device = &pgc_device,                                    .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &vga_device,                                    .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &im1024_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &iskra_ega_device,                              .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &jega_device,                                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nga_device,                                    .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &ogc_device,                                    .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &aquarius_vga22_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &oti037c_device,                                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &paradise_pvga1a_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &paradise_wd90c11_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &paradise_wd90c30_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &colorplus_device,                              .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &cga_pravetz_device,                            .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &quadcolor_device,                              .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &realtek_rtg3105_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &realtek_rtg3106_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &sigma_device,                                  .flags = VIDEO_FLAG_TYPE_CGA       },
    { .device = &et2000_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et3000_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &wy700_device,                                  .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &v6355d_device,                                 .flags = VIDEO_FLAG_TYPE_CGA       },
    /* ISA/ISA16 */
    { .device = &mach8_vga_isa_device,                          .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &mach32_isa_device,                             .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &gd5401_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5402_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gb1024_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &oti067_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &oti077_device,                                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &jvga_device,                                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tvga8900_device,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tvga9000b_device,                              .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    /* ISA16 */
    { .device = &mach64gx_isa_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &chips_82c452_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5420_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5422_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5426_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5428_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5429_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5434_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &compaq_qvision_1024i_device,                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &v7_vram_2_ergo_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &ht216_standalone_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &inmos_isa_device,                              .flags = VIDEO_FLAG_TYPE_XGA       },
    { .device = &mga_impression_plus_isa_device,                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &oti087_isa_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &paradise_wd90c31_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &paradise_wd90c33_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c911_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c924_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c928_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c801_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c805_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000w32_isa_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000w32i_isa_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    /* EISA */
    { .device = &mach32_eisa_device,                            .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &compaq_qvision_1024e_device,                   .flags = VIDEO_FLAG_TYPE_NONE      },
    /* MCA */
    { .device = &mach32_mca_device,                             .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &gd5426_mca_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5428_mca_jp_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5428_mca_us_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &radius_svga_multiview_mca_device,              .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000_mca_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    /* VLB */
    { .device = &mach32_vlb_device,                             .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &mach64gx_vlb_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &mach64gx_xpression_vlb_device,                 .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &chips_65545_vlb_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &chips_65550_vlb_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &gd5424_vlb_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5426_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5428_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5429_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5430_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5434_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &oti087_vlb_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &ht216_32_standalone_device,                    .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &mga_impression_plus_vlb_device,                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &mga_ultima_vlb_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &paradise_wd90c33_vlb_device,                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c928_vlb_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_86c805_vlb_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio32_vlb_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio64_vlb_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio64vplus_vlb_device,                     .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision864_vlb_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision964_vlb_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision968_vlb_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tgui9400cxi_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tgui9440_vlb_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &p9000_viper_vlb_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &et4000w32_vlb_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000w32i_vlb_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &et4000w32p_vlb_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    /* PCI */
    { .device = &verite_v1000_device,                            .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &creative_ct6240_device,                         .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &verite_v2100_device,                            .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &verite_v2200_device,                            .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &verite_v2200_agp_device,                        .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &voodoo_banshee_pci_device,                     .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_1000_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_2000_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_3000_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &pm6410_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &pm6422_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &pm_at3d_pci_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &voodoo_rush_at25_pci_device,                   .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64gt_device,                               .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64rage2_device,                            .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64gtb_device,                              .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64gtc_device,                              .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64ragepro_pci_device,                      .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64aiw_device,                              .flags = VIDEO_FLAG_TYPE_SEC       }, /* Beige */
    { .device = &mach64aiwpro_device,                           .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64ragexl_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &oti64111_rv111_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &oti64317_warp5_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach32_pci_device,                             .flags = VIDEO_FLAG_TYPE_8514      },
    { .device = &mach64gx_pci_device,                           .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64ct_device,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &mach64vt_device,                               .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64vt2_device,                              .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &ati_xpert128_pci_device,                       .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &chips_65548_pci_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &chips_65550_pci_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &chips_65554_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &chips_69000_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &cyberpro2000_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &cyberpro2010_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &gd5430_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5434_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5436_pci_device,                             .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &gd5440_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5446_pci_device,                             .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &gd5480_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &gd5462_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &gd5464_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &gd5465_pci_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &millennium_device,                             .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &millennium_ii_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mystique_device,                               .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mystique_220_device,                           .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mga_impression_plus_pci_device,                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &mga_ultima_pci_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mga_ultima_plus_pci_device,                    .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &neomagic_nm2093_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &nv1_device_pci,                                .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &stg2000_device_pci,                            .flags = VIDEO_FLAG_TYPE_SPECIAL   },
    { .device = &nv3_device_pci,                                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv3t_device_pci,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv4_tnt_pci_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_tnt2_pci_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_tnt2_ultra_pci_device,                     .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_vanta_pci_device,                          .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &s3_86c928_pci_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio32_pci_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio3d2x_pci_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_savage3d_stb_nitro3200_pci_device,          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio64_pci_device,                          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_trio64vplus_pci_device,                     .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_trio64v2dx_pci_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_virge_pci_device,                           .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_virge_dx_pci_device,                        .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_virge_gx_pci_device,                        .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_virge_gx2_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_virge_mx_pci_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_virge_vx_pci_device,                        .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_vision864_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision964_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision868_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_vision968_pci_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &permedia2_stb_glyder_max2_pci_device,          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &sis6326_pci_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tgui9440_pci_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tgui9660_pci_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &tgui9680_pci_device,                           .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &et4000w32p_pci_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &p9000_viper_pci_device,                        .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &p9100_viper_se_pci_device,                     .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &p9100_papilio_pci_device,                      .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &n9_imagine128_pci_device,                      .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &n9_imagine128_2_pci_device,                    .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &n9_imagine128_2x_pci_device,                   .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &n9_revolution3d_pci_device,                    .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &n9_revolution4_pci_device,                     .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    /* AGP */
    { .device = &gd5465_agp_device,                             .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64gtc_agp_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &mach64ragepro_device,                          .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &mach64ragelt_agp_device,                       .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &n9_revolution4_agp_device,                     .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &velocity_100_agp_device,                       .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &velocity_200_agp_device,                       .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_banshee_agp_device,                     .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_1000_agp_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_2000_agp_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_3000_agp_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &voodoo_3_3500_agp_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &ati_rage128_pro_device,                        .flags = VIDEO_FLAG_TYPE_SEC       },
#ifdef USE_RAGE128_MAXX
    { .device = &ati_rage128_maxx_device,                       .flags = VIDEO_FLAG_TYPE_SEC       },
#endif /* USE_RAGE128_MAXX */
    { .device = &ati_aiw128pro_device,                          .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &millennium_ii_agp_device,                      .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &nv3_device_agp,                                .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv3t_device_agp,                               .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv4_tnt_agp_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_tnt2_agp_device,                           .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_tnt2_ultra_agp_device,                     .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &nv5_vanta_agp_device,                          .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &nv10_geforce256_agp_device,                    .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &nv10_geforce_ddr_agp_device,                   .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
#ifdef USE_G100
    { .device = &productiva_g100_device,                        .flags = VIDEO_FLAG_TYPE_SEC       },
#endif /*USE_G100 */
    { .device = &mga_g200_agp_device,                           .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = &s3_trio3d2x_agp_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_virge_gx2_agp_device,                       .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_virge_mx_agp_device,                        .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_virge_mx_plus_agp_device,                   .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &permedia2_stb_glyder_max2_agp_device,          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &intel_i740_agp_device,                         .flags = VIDEO_FLAG_TYPE_NONE      }, /* Beige */
    { .device = &s3_savage3d_stb_nitro3200_agp_device,          .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_savage4_agp_device,                         .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &s3_savage2000_agp_device,                      .flags = VIDEO_FLAG_TYPE_NONE      },
    { .device = &sis6326_agp_device,                            .flags = VIDEO_FLAG_TYPE_NONE      },
    /* LPT */
    { .device = &hd44780_device,                                .flags = VIDEO_FLAG_TYPE_SEC       },
    { .device = NULL,                                           .flags = VIDEO_FLAG_TYPE_NONE      }
  // clang-format on
};

static const video_card_migrate_t
video_cards_migrate[] = {
  // clang-format off
    /* ATi 28800-5 */
    { .device = &ati28800_5_device,                             .old_internal_name = "ati28800"                       },
    { .device = &ati28800_5_device,                             .old_internal_name = "compaq_ati28800"                },
    /* CL-GD 5422 ISA */
    { .device = &gd5422_isa_device,                             .old_internal_name = "cl_gd5422_boca_isa"             },
    { .device = &gd5422_isa_device,                             .old_internal_name = "cl_gd5422_isa"                  },
    /* CL-GD 5426 ISA */
    { .device = &gd5426_isa_device,                             .old_internal_name = "cl_gd5426_diamond_a1_isa"       },
    { .device = &gd5426_isa_device,                             .old_internal_name = "cl_gd5426_isa"                  },
    /* CL-GD 5428 VLB */
    { .device = &gd5428_vlb_device,                             .old_internal_name = "cl_gd5428_diamond_b1_vlb"       },
    { .device = &gd5428_vlb_device,                             .old_internal_name = "cl_gd5428_vlb"                  },
    /* CL-GD 5430 VLB */
    { .device = &gd5430_vlb_device,                             .old_internal_name = "cl_gd5430_vlb_diamond"          },
    { .device = &gd5430_vlb_device,                             .old_internal_name = "cl_gd5430_vlb"                  },
    /* CL-GD 5434 ISA */
    { .device = &gd5434_isa_device,                             .old_internal_name = "cl_gd5434_diamond_a3_isa"       },
    { .device = &gd5434_isa_device,                             .old_internal_name = "cl_gd5434_isa"                  },
    /* CL-GD 5446 PCI */
    { .device = &gd5446_pci_device,                             .old_internal_name = "cl_gd5446_pci"                  },
    { .device = &gd5446_pci_device,                             .old_internal_name = "cl_gd5446_stb_pci"              },
    /* S3 86c911 ISA */
    { .device = &s3_86c911_isa_device,                          .old_internal_name = "stealthvram_isa"                },
    { .device = &s3_86c911_isa_device,                          .old_internal_name = "stealthvram911_isa"             },
    { .device = &s3_86c911_isa_device,                          .old_internal_name = "orchid_s3_911"                  },
    /* S3 86c924 ISA */
    { .device = &s3_86c924_isa_device,                          .old_internal_name = "ami_s3_924"                     },
    { .device = &s3_86c924_isa_device,                          .old_internal_name = "stealthvram924_isa"             },
    /* S3 86c928 ISA */
    { .device = &s3_86c928_isa_device,                          .old_internal_name = "elsawin2k928_isa"               },
    { .device = &s3_86c928_isa_device,                          .old_internal_name = "metheus928_isa"                 },
    /* S3 86c928 VLB */
    { .device = &s3_86c928_vlb_device,                          .old_internal_name = "elsawin1k928_vlb"               },
    { .device = &s3_86c928_vlb_device,                          .old_internal_name = "metheus928_vlb"                 },
    /* S3 86c928 PCI */
    { .device = &s3_86c928_pci_device,                          .old_internal_name = "elsawin1k928_pci"               },
    { .device = &s3_86c928_pci_device,                          .old_internal_name = "spea_mercurylite_pci"           },
    /* S3 86c801 ISA */
    { .device = &s3_86c801_isa_device,                          .old_internal_name = "px_86c801_isa"                  },
    { .device = &s3_86c801_isa_device,                          .old_internal_name = "px_s3_v7_801_isa"               },
    /* S3 86c805 ISA */
    { .device = &s3_86c805_isa_device,                          .old_internal_name = "winner1000_805_isa"             },
    /* S3 86c805 VLB */
    { .device = &s3_86c805_vlb_device,                          .old_internal_name = "mirocrystal8s_vlb"              },
    { .device = &s3_86c805_vlb_device,                          .old_internal_name = "mirocrystal10sd_vlb"            },
    { .device = &s3_86c805_vlb_device,                          .old_internal_name = "px_86c805_vlb"                  },
    { .device = &s3_86c805_vlb_device,                          .old_internal_name = "px_s3_v7_805_vlb"               },
    /* S3 Vision864 VLB */
    { .device = &s3_vision864_vlb_device,                       .old_internal_name = "mirocrystal20sd_vlb"            },
    { .device = &s3_vision864_vlb_device,                       .old_internal_name = "bahamas64_vlb"                  },
    { .device = &s3_vision864_vlb_device,                       .old_internal_name = "px_vision864_vlb"               },
    /* S3 Vision864 PCI */
    { .device = &s3_vision864_pci_device,                       .old_internal_name = "bahamas64_pci"                  },
    { .device = &s3_vision864_pci_device,                       .old_internal_name = "px_vision864_pci"               },
    /* S3 Trio32 VLB */
    { .device = &s3_trio32_vlb_device,                          .old_internal_name = "stealthse_vlb"                  },
    { .device = &s3_trio32_vlb_device,                          .old_internal_name = "px_trio32_vlb"                  },
    /* S3 Trio32 PCI */
    { .device = &s3_trio32_pci_device,                          .old_internal_name = "stealthse_pci"                  },
    { .device = &s3_trio32_pci_device,                          .old_internal_name = "px_trio32_pci"                  },
    /* S3 Vision964 VLB */
    { .device = &s3_vision964_vlb_device,                       .old_internal_name = "stealth64v_vlb"                 },
    { .device = &s3_vision964_vlb_device,                       .old_internal_name = "mirocrystal20sv_vlb"            },
    /* S3 Vision964 PCI */
    { .device = &s3_vision964_pci_device,                       .old_internal_name = "stealth64v_pci"                 },
    { .device = &s3_vision964_pci_device,                       .old_internal_name = "elsawin2kprox_964_pci"          },
    { .device = &s3_vision964_pci_device,                       .old_internal_name = "mirocrystal20sv_pci"            },
    /* S3 Trio64 VLB */
    { .device = &s3_trio64_vlb_device,                          .old_internal_name = "stealth64d_vlb"                 },
    { .device = &s3_trio64_vlb_device,                          .old_internal_name = "n9_9fx_vlb"                     },
    { .device = &s3_trio64_vlb_device,                          .old_internal_name = "px_trio64_vlb"                  },
    { .device = &s3_trio64_vlb_device,                          .old_internal_name = "spea_miragep64_vlb"             },
    /* S3 Trio64 PCI */
    { .device = &s3_trio64_pci_device,                          .old_internal_name = "stealth64d_pci"                 },
    { .device = &s3_trio64_pci_device,                          .old_internal_name = "n9_9fx_pci"                     },
    { .device = &s3_trio64_pci_device,                          .old_internal_name = "px_trio64_pci"                  },
    /* S3 Vision868 PCI */
    { .device = &s3_vision868_pci_device,                       .old_internal_name = "n9_9fx_531_pci"                 },
    { .device = &s3_vision868_pci_device,                       .old_internal_name = "px_vision868_pci"               },
    /* S3 Vision968 VLB */
    { .device = &s3_vision968_vlb_device,                       .old_internal_name = "stealth64vv_vlb"                },
    /* S3 Vision968 PCI */
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "stealth64vv_pci"                },
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "elsawin2kprox_pci"              },
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "mirovideo40sv_pci"              },
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "n9_9fx_771_pci"                 },
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "px_vision968_pci"               },
    { .device = &s3_vision968_pci_device,                       .old_internal_name = "spea_mercury64p_pci"            },
    /* S3 Trio64V+ VLB */
    { .device = &s3_trio64vplus_vlb_device,                     .old_internal_name = "stb_trio64vplus_vlb"            },
    /* S3 Trio64V+ PCI */
    { .device = &s3_trio64vplus_pci_device,                     .old_internal_name = "cardex_trio64vplus_pci"         },
    { .device = &s3_trio64vplus_pci_device,                     .old_internal_name = "px_trio64vplus_pci"             },
    /* S3 Trio64V2/DX PCI */
    { .device = &s3_trio64v2dx_pci_device,                      .old_internal_name = "trio64v2dx_pci"                 },
    /* S3 ViRGE PCI */
    { .device = &s3_virge_pci_device,                           .old_internal_name = "stealth3d_2000_pci"             },
    { .device = &s3_virge_pci_device,                           .old_internal_name = "virge325_pci"                   },
    { .device = &s3_virge_pci_device,                           .old_internal_name = "mirocrystal_3d_pci"             },
    /* S3 ViRGE/VX PCI */
    { .device = &s3_virge_vx_pci_device,                        .old_internal_name = "stealth3d_3000_pci"             },
    { .device = &s3_virge_vx_pci_device,                        .old_internal_name = "stb_velocity3d_pci"             },
    /* S3 ViRGE/DX PCI */
    { .device = &s3_virge_dx_pci_device,                        .old_internal_name = "stealth3d_2000pro_pci"          },
    { .device = &s3_virge_dx_pci_device,                        .old_internal_name = "virge375_pci"                   },
    /* S3 ViRGE/GX2 AGP */
    { .device = &s3_virge_gx2_agp_device,                       .old_internal_name = "stealth3d_4000_agp"             },
    { .device = &s3_virge_gx2_agp_device,                       .old_internal_name = "virge357_agp"                   },
    /* Trident TVGA 8900 */
    { .device = &tvga8900_device,                               .old_internal_name = "tvga8900b"                      },
    { .device = &tvga8900_device,                               .old_internal_name = "tvga8900d"                      },
    { .device = &tvga8900_device,                               .old_internal_name = "tvga8900dr"                     },
    /* Trident TVGA 9000B */
    { .device = &tvga9000b_device,                              .old_internal_name = "tvga9000b"                      },
    { .device = &tvga9000b_device,                              .old_internal_name = "nec_sv9000"                     },
    /* Tseng ET4000/w32p VLB */
    { .device = &et4000w32p_vlb_device,                         .old_internal_name = "et4000w32p_videomagic_revb_vlb" },
    { .device = &et4000w32p_vlb_device,                         .old_internal_name = "et4000w32p_revc_vlb"            },
    { .device = &et4000w32p_vlb_device,                         .old_internal_name = "et4000w32p_vlb"                 },
    { .device = &et4000w32p_vlb_device,                         .old_internal_name = "stealth32_vlb"                  },
    { .device = &et4000w32p_vlb_device,                         .old_internal_name = "et4000w32p_nc_vlb"              },
    /* Tseng ET4000/w32p PCI */
    { .device = &et4000w32p_pci_device,                         .old_internal_name = "et4000w32p_revc_pci"            },
    { .device = &et4000w32p_pci_device,                         .old_internal_name = "et4000w32p_pci"                 },
    { .device = &et4000w32p_pci_device,                         .old_internal_name = "stealth32_pci"                  },
    { .device = &et4000w32p_pci_device,                         .old_internal_name = "et4000w32p_nc_pci"              },
    /* Voodoo Banshee PCI */
    { .device = &voodoo_banshee_pci_device,                     .old_internal_name = "voodoo_banshee_pci"             },
    { .device = &voodoo_banshee_pci_device,                     .old_internal_name = "ctl3d_banshee_pci"              },
    { .device = &voodoo_banshee_pci_device,                     .old_internal_name = "q3d_raven_pci"                  },
    /* Voodoo 3 3500 AGP */
    { .device = &voodoo_3_3500_agp_device,                      .old_internal_name = "voodoo3_3500_agp_ntsc"          },
    { .device = &voodoo_3_3500_agp_device,                      .old_internal_name = "voodoo3_3500_agp_pal"           },
    { .device = &voodoo_3_3500_agp_device,                      .old_internal_name = "compaq_voodoo3_3500_agp"        },
    { .device = &voodoo_3_3500_agp_device,                      .old_internal_name = "voodoo3_3500_se_agp"            },
    { .device = &voodoo_3_3500_agp_device,                      .old_internal_name = "voodoo3_3500_si_agp"            },
    /* End of table */
    /* Savage4 boards: now a "bios" choice of the one Savage4 card */
    { .device = &s3_savage4_agp_device,                         .old_internal_name = "savage4_manli_agp",             .old_name = "S3 Savage4 (Manli) AGP" },
    { .device = &s3_savage4_agp_device,                         .old_internal_name = "savage4_manli_dh_agp",          .old_name = "S3 Savage4 (Manli DH-Savage4) AGP" },
    { .device = &s3_savage4_agp_device,                         .old_internal_name = "savage4_creative_agp",          .old_name = "S3 Savage4 (Creative 3D Blaster Savage4) AGP" },
    /* RIVA TNT/TNT2 boards: now a "bios" choice of one device per chip and bus */
    { .device = &nv4_tnt_pci_device,                            .old_internal_name = "nv4_erazor2_pci",               .old_name = "ELSA ERAZOR II PCI (RIVA TNT)" },
    { .device = &nv4_tnt_agp_device,                            .old_internal_name = "nv4_erazor2_agp",               .old_name = "ELSA ERAZOR II AGP (RIVA TNT)" },
    { .device = &nv4_tnt_agp_device,                            .old_internal_name = "nv4_viper_v550",                .old_name = "Diamond Viper V550 AGP (RIVA TNT)" },
    { .device = &nv4_tnt_agp_device,                            .old_internal_name = "nv4_creative_tnt",              .old_name = "Creative Graphics Blaster RIVA TNT AGP" },
    { .device = &nv4_tnt_agp_device,                            .old_internal_name = "nv4_velocity_4400",             .old_name = "STB Velocity 4400 AGP (RIVA TNT)" },
    { .device = &nv4_tnt_agp_device,                            .old_internal_name = "nv4_asus_v3400tnt",             .old_name = "ASUS AGP-V3400TNT (RIVA TNT)" },
    { .device = &nv5_tnt2_agp_device,                           .old_internal_name = "nv5_erazor3",                   .old_name = "ELSA ERAZOR III AGP (RIVA TNT2)" },
    { .device = &nv5_tnt2_agp_device,                           .old_internal_name = "nv5_erazor3_lt",                .old_name = "ELSA ERAZOR III LT AGP (RIVA TNT2 M64)" },
    { .device = &nv5_tnt2_agp_device,                           .old_internal_name = "nv5_viper_v770",                .old_name = "Diamond Viper V770 AGP (RIVA TNT2)" },
    { .device = &nv5_tnt2_agp_device,                           .old_internal_name = "nv5_winfast_s320ii",            .old_name = "Leadtek WinFast 3D S320 II AGP (RIVA TNT2)" },
    { .device = &nv5_tnt2_ultra_agp_device,                     .old_internal_name = "nv5_erazor3_ultra",             .old_name = "ELSA ERAZOR III ULTRA AGP (RIVA TNT2 Ultra)" },
    { .device = NULL,                                           .old_internal_name = ""                               }
  // clang-format on
};

#ifdef ENABLE_VID_TABLE_LOG
int vid_table_do_log = ENABLE_VID_TABLE_LOG;

static void
vid_table_log(const char *fmt, ...)
{
    va_list ap;

    if (vid_table_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define vid_table_log(fmt, ...)
#endif

static pc_timer_t framerate_timer;

static void *override_priv = NULL;
static void (*override_callback)(void *priv, int val) = NULL;

void* lightpen_priv = NULL;

void (*lightpen_hsync_callback)(void*) = NULL;
void (*lightpen_vsync_callback)(void*) = NULL;
void (*lightpen_check_trigger_strobe)(void* priv, int x_offset, int y, int x_offset_from_hsync, int firstline, double hpix_clock, monitor_t *monitor) = NULL;

static void
video_update_monitor_framerate(monitor_t *monitor, UNUSED(void *priv))
{
    monitor->mon_actualrenderedframes = monitor->mon_renderedframes;
    monitor->mon_renderedframes = 0;
}

void
video_update_framerates(UNUSED(void *priv))
{
    video_monitor_for_each(video_update_monitor_framerate, NULL);
    timer_on_auto(&framerate_timer, 1000 * 1000);
}

void
video_reset_close(void)
{
    video_monitor_close_secondary();

    video_monitor_pending = video_primary_monitor;
    video_inform_card(NULL, &timing_default, VIDEO_FLAG_TYPE_NONE, video_primary_monitor);
    video_monitor_hide_refresh_rate(video_primary_monitor, 0);
    video_monitor_set_name(video_primary_monitor, NULL);
    override_priv     = NULL;
    override_callback = NULL;
    was_reset = 0;
}

void
video_lightpen_set_callbacks(void* priv, void (*lightpen_hsync)(void*), void (*lightpen_vsync)(void*), void (*lightpen_trigger_strobe)(void* priv, int x, int y, int x_offset_from_hsync, int firstline, double hpix_clock, monitor_t *monitor))
{
    lightpen_priv = priv;
    lightpen_hsync_callback = lightpen_hsync;
    lightpen_vsync_callback = lightpen_vsync;
    lightpen_check_trigger_strobe = lightpen_trigger_strobe;
}

/* For a primary display that is not an svga_t: a pass-through card (the
   Voodoo) owns the monitor while the override is set. */
void
video_set_override_handler(void *priv, void (*set_override)(void *priv, int val))
{
    override_priv     = priv;
    override_callback = set_override;
}

int
video_set_override(int val)
{
    if (!override_callback)
        return 0;

    override_callback(override_priv, val);
    return 1;
}

static monitor_t *
video_lightpen_monitor(void)
{
    monitor_t *monitor = mouse_get_input_monitor();
    return monitor ? monitor : video_primary_monitor;
}

void
video_lightpen_hsync(monitor_t *monitor)
{
    if (lightpen_hsync_callback && video_lightpen_monitor() == monitor)
        lightpen_hsync_callback(lightpen_priv);
}

void
video_lightpen_vsync(monitor_t *monitor)
{
    if (lightpen_vsync_callback && video_lightpen_monitor() == monitor)
        lightpen_vsync_callback(lightpen_priv);
}

void
video_lightpen_check_trigger_strobe(int x_offset, int y, int x_offset_from_hsync, int firstline, double pix_clock, monitor_t *monitor)
{
    if (lightpen_check_trigger_strobe && monitor && mouse_get_input_monitor() == monitor)
        lightpen_check_trigger_strobe(lightpen_priv, x_offset, y, x_offset_from_hsync, firstline, pix_clock, monitor);
}

static void
video_prepare(void)
{
    /* Reset (deallocate) the video font arrays. */
    if (fontdatksc5601) {
        free(fontdatksc5601);
        fontdatksc5601 = NULL;
    }

    /* Reset the blend. */
    herc_blend = 0;

    cgapal_rebuild_monitor(video_primary_monitor);
    video_inform_card(NULL, &timing_default, VIDEO_FLAG_TYPE_SPECIAL, video_primary_monitor);
    video_primary_monitor->mon_interlace = 0;
    video_primary_monitor->mon_composite = 0;
}

void
video_pre_reset(int card)
{
    if ((card == VID_NONE) || (card == VID_INTERNAL) || machine_has_flags(machine, MACHINE_VIDEO_ONLY))
        video_prepare();
}

void
video_reset(int card)
{
    /* This is needed to avoid duplicate resets. */
    if (was_reset)
        return;

    vid_table_log("VIDEO: reset (gfxcard[0]=%d, internal=%d)\n",
                  card, machine_has_flags(machine, MACHINE_VIDEO) ? 1 : 0);

    const int external_card = (card != VID_NONE) && (card != VID_INTERNAL) && (card != VID_EXTERNAL) &&
                              !machine_has_flags(machine, MACHINE_VIDEO_ONLY);

    video_monitor_pending = video_primary_monitor;
    if (external_card)
        video_prepare();

    video_load_font(FONT_IBM_MDA_437_PATH, FONT_FORMAT_MDA, LOAD_FONT_NO_OFFSET);

    int cards[GFXCARD_MAX] = { card };
    for (int i = 1; i < GFXCARD_MAX; i++) {
        if (video_card_can_select(machine, cards, i, gfxcard[i]))
            cards[i] = gfxcard[i];
        else {
            pclog("VIDEO: skipping incompatible adapter '%s' in slot %d\n",
                  video_get_internal_name(gfxcard[i]), i + 1);
            gfxcard[i] = VID_NONE;
        }
    }

    for (int i = 1; i < GFXCARD_MAX; i++) {
        /* None and Internal have no device to add here, and External is a placeholder
           for the machine's own output, so none of the three is a card for this loop. */
        if ((gfxcard[i] == VID_NONE) || (gfxcard[i] == VID_INTERNAL) || (gfxcard[i] == VID_EXTERNAL))
            continue;

        monitor_t *monitor = video_monitor_create(VIDEO_MONITOR_VIDEO);
        video_inform_card(NULL, &timing_default, VIDEO_FLAG_TYPE_SPECIAL, monitor);
        video_monitor_set_name(monitor, video_cards[gfxcard[i]].device->name);
        video_monitor_pending = monitor;
        void *device = device_add_inst(video_cards[gfxcard[i]].device, i + 1);
        video_monitor_pending = video_primary_monitor;
        if (!device)
            video_monitor_close(monitor);
    }

    /* Do not initialize internal cards here, and the external entry is never a card. */
    /* Name the primary display after what drives it, unless a device already
       named it (the machine's own video starts before this). */
    if (!video_primary_monitor->name[0]) {
        const device_t *primary = external_card ? video_cards[card].device :
                                  machine_has_flags(machine, MACHINE_VIDEO) ? machine_get_vid_device(machine) : NULL;
        if (primary)
            video_monitor_set_name(video_primary_monitor, primary->name);
    }

    if (external_card) {
        vid_table_log("VIDEO: initializing '%s'\n", video_cards[card].device->name);

        /* Beige: the BIOS tester's video BIOS goes to this card's first ROM. */
        vid_bios_override_armed = (vid_bios_override.data != NULL);
        device_add_inst(video_cards[card].device, 1);
        if (vid_bios_override_armed)
            pclog("Video BIOS override: '%s' loaded no ROM at C0000-DFFFF, override unused\n",
                  video_cards[card].device->name);
        vid_bios_override_armed = 0;
    }

    timer_add(&framerate_timer, video_update_framerates, NULL, 1);
    was_reset = 1;
}

void
video_post_reset(void)
{
    /* Reset the graphics card (or do nothing if it was already done
       by the machine's init function). */
    video_reset(gfxcard[0]);

    int ibm8514_has_vga = 0;
    if (gfxcard[0] == VID_INTERNAL)
        ibm8514_has_vga = (video_get_type_monitor(video_primary_monitor) == VIDEO_FLAG_TYPE_8514);
    else if (gfxcard[0] != VID_NONE)
        ibm8514_has_vga = (video_card_get_flags(gfxcard[0]) == VIDEO_FLAG_TYPE_8514);
    else
        ibm8514_has_vga = 0;

    if (ibm8514_has_vga)
        ibm8514_active = 1;

    if (ibm8514_standalone_enabled)
        ibm8514_device_add();

    if (xga_standalone_enabled)
        xga_device_add();

    if (da2_standalone_enabled)
        da2_device_add();

    if (pc98_wab_enabled && machine_has_bus(machine, MACHINE_BUS_CBUS))
        device_add(&pc98_wab_device);
}

void
video_voodoo_init(void)
{
    /* Enable the Voodoo if configured. */
    if (voodoo_enabled)
        device_add(&voodoo_device);

    /* Enable the PowerVR PCX1/PCX2 if configured. */
    if (powervr_enabled)
        device_add(&powervr_pcx_device);
}

int
video_card_available(int card)
{
    if (video_cards[card].device)
        return (device_available(video_cards[card].device));

    return 1;
}

int
video_card_get_flags(int card)
{
    return video_cards[card].flags;
}

const device_t *
video_card_getdevice(int card)
{
    return (video_cards[card].device);
}

int
video_card_has_config(int card)
{
    if (video_cards[card].device == NULL)
        return 0;

    return (device_has_config(video_cards[card].device) ? 1 : 0);
}

/* The built-in video is not one of the video_cards[], so its class has to come from the
   machine's own adapter: the GA-586IS's 8514/A and the PS/55 Display Adapter B-II are
   the only two that have one, and the machine's own XGA is not emulated. */
int
video_get_primary_flags(int m, int card)
{
    if (card != VID_INTERNAL)
        return video_card_get_flags(card);

    if (machine_get_vid_device(m) == &mach32_onboard_pci_device)
        return VIDEO_FLAG_TYPE_8514;

    if (machine_get_vid_device(m) == &ps55db2_device)
        return VIDEO_FLAG_TYPE_DA2;

    return VIDEO_FLAG_TYPE_NONE;
}

static int
video_cards_compatible(int m, int first, int second)
{
    const device_t *a = first == VID_INTERNAL ? machine_get_vid_device(m) : video_card_getdevice(first);
    const device_t *b = video_card_getdevice(second);
    const int a_bus = a ? a->flags : 0;
    const int b_bus = b->flags;
    const int a_type = video_get_primary_flags(m, first);
    const int b_type = video_card_get_flags(second);
    const int a_mono = a_type == VIDEO_FLAG_TYPE_MDA;
    const int b_mono = b_type == VIDEO_FLAG_TYPE_MDA;
    const int a_isa_color = (a_bus & (DEVICE_ISA | DEVICE_ISA16)) && !a_mono && a != &hd44780_device;
    const int b_isa_color = (b_bus & (DEVICE_ISA | DEVICE_ISA16)) && !b_mono && b != &hd44780_device;
    const int b_is_secondary_ega = b == &ega_device;

    /* IBM EGA's secondary switch settings require a separate MDA or CGA. */
    if (b_is_secondary_ega && a != &mda_device && a != &cga_device)
        return 0;

    /* ISA CGA, EGA and (S)VGA share legacy resources, even across different models. */
    if (!b_is_secondary_ega &&
        ((a_isa_color && b_isa_color) ||
         (a_isa_color && (b_bus & (DEVICE_PCI | DEVICE_AGP))) ||
         (b_isa_color && (a_bus & (DEVICE_PCI | DEVICE_AGP))) ||
         (a_bus & b_bus & DEVICE_AGP)))
        return 0;

    /* The Genius and WY-700 decode both monochrome and color resources. */
    if ((a_mono && b_mono) ||
        (b_mono && (a == &genius_device || a == &wy700_device)) ||
        (a_mono && (b == &genius_device || b == &wy700_device)))
        return 0;

    return b_mono || b_type == VIDEO_FLAG_TYPE_SEC ||
           ((b_type == VIDEO_FLAG_TYPE_CGA || b_isa_color) &&
            (a_mono || a == &hd44780_device));
}

int
video_card_can_select(int m, const int *cards, int slot, int card)
{
    const int primary = slot == 0 ? card : cards[0];

    if (card == VID_NONE)
        return slot != 0 || !machine_has_flags(m, MACHINE_VIDEO_ONLY);
    if (card == VID_EXTERNAL)
        return slot == 1 && primary == VID_INTERNAL && machine_has_flags(m, MACHINE_VIDEO_EXT);
    if (card == VID_INTERNAL) {
        if (slot != 0 || !machine_has_flags(m, MACHINE_VIDEO))
            return 0;
    } else if (!device_is_valid(video_card_getdevice(card), m) ||
               (machine_has_flags(m, MACHINE_VIDEO_ONLY) &&
                (slot == 0 || !machine_has_flags(m, MACHINE_VIDEO_EXT)))) {
        return 0;
    }

    if (slot > 0 && primary == VID_NONE)
        return 0;

    for (int i = 0; i < GFXCARD_MAX; i++) {
        if (i == slot || cards[i] == VID_NONE)
            continue;
        if (cards[i] == VID_EXTERNAL) {
            if (primary != VID_INTERNAL)
                return 0;
            continue;
        }
        if (!video_cards_compatible(m, i < slot ? cards[i] : card, i < slot ? card : cards[i]))
            return 0;
    }
    return 1;
}

const char *
video_get_internal_name(int card)
{
    return device_get_internal_name(video_cards[card].device);
}

int
video_get_video_from_internal_name(char *s)
{
    int c = 0;

    while (video_cards[c].device != NULL) {
        if (!strcmp(video_cards[c].device->internal_name, s))
            return c;
        c++;
    }

    return 0;
}

/* The config section an old card's settings were in, when they move to
   the new device's; NULL if none. */
const char *
video_get_old_section_name(char *s)
{
    for (int c = 0; video_cards_migrate[c].device != NULL; c++) {
        if (!strcmp(video_cards_migrate[c].old_internal_name, s))
            return video_cards_migrate[c].old_name;
    }

    return NULL;
}

const device_t *
video_get_video_from_old_internal_name(char *s)
{
    int c = 0;

    while (video_cards_migrate[c].device != NULL) {
        if (!strcmp(video_cards_migrate[c].old_internal_name, s))
            return video_cards_migrate[c].device;
        c++;
    }

    return NULL;
}

int
video_is_mda(void)
{
    return (video_get_type() == VIDEO_FLAG_TYPE_MDA);
}

int
video_is_cga(void)
{
    return (video_get_type() == VIDEO_FLAG_TYPE_CGA);
}

static unsigned
video_default_cga_wait_states(uint32_t address, uint64_t cpu_cycle)
{
    /* Existing Marty-derived IBM CGA READY-slot model.  This fallback is
     * limited to ISA CGA timing descriptors; integrated VIDEO_BUS devices
     * such as the PC1512 must publish their own model. */
    static const uint8_t waits[16] = {
        5, 5, 4, 4, 4, 3, 8, 8,
        8, 7, 7, 7, 6, 6, 6, 5
    };

    if ((address < 0xb8000u) || (address > 0xbffffu))
        return 0;

    return waits[(unsigned)((cpu_cycle * 3u + 1u) & 0x0fu)];
}

unsigned
video_get_wait_states(uint32_t address, int write, unsigned size,
                      uint64_t cpu_cycle)
{
    const video_timings_t *timings = video_get_primary_timings();

    if (timings && timings->wait_states)
        return timings->wait_states(address, write, size, cpu_cycle,
                                    timings->wait_states_priv);

    /* Preserve the previous exact-808x behavior for ordinary ISA CGA while
     * avoiding the IBM table for machine-integrated video buses. */
    if (timings && (timings->type == VIDEO_ISA) &&
        (video_get_type_monitor(video_primary_monitor) == VIDEO_FLAG_TYPE_CGA))
        return video_default_cga_wait_states(address, cpu_cycle);

    return 0;
}
