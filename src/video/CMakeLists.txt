#
# Beige    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the Beige distribution.
#
#          CMake build script.
#
# Authors: David Hrdlička, <hrdlickadavid@outlook.com>
#
#          Copyright 2020-2021 David Hrdlička.
#          Copyright 2025 starfrost
#

add_library(vid OBJECT
    hostspeed_gpu.c

    # Video Core
    agpgart.c
    video.c
    vid_table.c

    # PowerVR PCX1/PCX2 add-on
    vid_powervr_pcx.c
    vid_powervr_pcx_render.c
    vid_powervr_pcx_gpu.c

    # RAMDAC (Should this be its own library?)
    ramdac/vid_ramdac_ati68860.c
    ramdac/vid_ramdac_ati68875.c 
    ramdac/vid_ramdac_att20c49x.c
    ramdac/vid_ramdac_att2xc498.c
    ramdac/vid_ramdac_bt473.c
    ramdac/vid_ramdac_bt48x.c 
    ramdac/vid_ramdac_bt481.c 
    ramdac/vid_ramdac_ibm_rgb528.c
    ramdac/vid_ramdac_mu9c1880.c
    ramdac/vid_ramdac_sc1148x.c 
    ramdac/vid_ramdac_sc1502x.c 
    ramdac/vid_ramdac_sdac.c 
    ramdac/vid_ramdac_stg1702.c 
    ramdac/vid_ramdac_tkd8001.c 
    ramdac/vid_ramdac_tvp3020.c
    ramdac/vid_ramdac_tvp3026.c

    # Clock generator chips 
    clockgen/vid_clockgen_av9194.c 
    clockgen/vid_clockgen_ch9201.c
    clockgen/vid_clockgen_ch9204.c 
    clockgen/vid_clockgen_icd2042.c
    clockgen/vid_clockgen_icd2047.c
    clockgen/vid_clockgen_icd2061.c
    clockgen/vid_clockgen_ics1494.c 
    clockgen/vid_clockgen_ics2494.c 
    clockgen/vid_clockgen_ics2595.c
    clockgen/vid_clockgen_ics90c64a.c

    # DDC / monitor identification stuff
    vid_ddc.c
    vid_ddc_edid_custom.c

    # I2C TV decoder/encoder register stubs (Voodoo3 3500 TV)
    vid_tv_i2c.c
    vid_vinput.c
    vid_vbi.c
    vid_vpx3225.c

    # Video capture cards (Bt848/848A/849A, Fusion 878A)
    vid_capture.c
    vid_bt848.c
    vid_wintv_celebrity.c
    vid_saa7134.c
    vid_tvtuner.c
    vid_msp34xx.c
    vid_tvchan.c
    vid_tvmod.c
    vid_vinput_media.c

    # CARDS start here

    # CGA / Super CGA
    vid_cga.c
    vid_cga_comp.c
    vid_cga_compaq.c 
    vid_cga_compaq_plasma.c
    vid_cga_colorplus.c
    vid_cga_ncr.c
    vid_cga_olivetti.c
    vid_cga_quadcolor.c
    vid_cga_toshiba_t1000.c
    vid_cga_toshiba_t3100e.c
    vid_cga_v6355.c

    # IBM PC Convertible LCD display
    vid_ibm5140.c

    # PCjr/PC JX/Tandy
    vid_pcjr.c
    vid_pcjr_comp.c
    vid_pcjx.c
    vid_tandy1k.c
    vid_tandy2k.c

    # Hercules
    vid_mda.c
    vid_hercules.c
    vid_hercules_plus.c
    vid_hercules_incolor.c

    # Other early CGA-era cards
    vid_mindset.c
    vid_3270pc.c
    vid_genius.c
    vid_cyrix_gxm.c
    vid_sigma.c

    # PGC / IM1024 / WY700 high-resolution
    vid_pgc.c
    vid_im1024.c
    # NEC PC-9801 dual GDC / GRCG / EGC
    vid_upd7220.c
    vid_pc98_core.c
    vid_pc98_cg.c
    vid_egc.c
    vid_pegc.c
    vid_pc98_render.c
    vid_pc98.c
    vid_ga1280a.c
    vid_pc98_wab.c
    vid_wy700.c

    # EGA
    vid_ega.c
    vid_ega_render.c
    vid_jega.c

    # (Real IBM) VGA 
    vid_vga.c
    vid_vga_core.c
    vid_vga_ksc5601.c
    vid_ega_ibm.c
    vid_mcga.c

    # Hercules Graphics Station GB1024 (TMS34010 + 82706 VGA)
    vid_gb1024.c

    # Super VGA core
    vid_svga.c
    vid_svga_render.c

    # IBM PS/2 plasma display
    vid_ibm_plasma.c

    # 8514/A, XGA and derivatives
    vid_8514a.c
    vid_xga.c
    vid_ps55da2.c

    # ATI Technologies
    vid_ati_eeprom.c
    vid_ati18800.c
    vid_ati28800.c
    vid_ati_mach8.c
    vid_ati_mach64.c
    vid_ati_mach64_accel.c
    vid_ati_mach64_3d.c
    vid_ati_mach64_ragepro.c
    vid_ati_mach64_idct.c
    vid_ati_aiw.c
    vid_bt829.c
    vid_ati_rage128.c
    vid_ati_rage128_vga.c
    vid_ati_rage128_display.c
    vid_ati_rage128_ov0.c
    vid_ati_rage128_2d.c
    vid_ati_rage128_pm4.c
    vid_ati_rage128_3d.c
    vid_ati_rage128_mpeg.c
    vid_ati_rage128_i2c.c
    vid_ati_rage128_bm.c
    vid_ati_rage128_raster.c
    vid_ati_rage128_mem.c
    vid_ati_rage128_jit.c
    vid_ati_rage128_synctel.c
    vid_ati_rage128_census.c
    vid_ati_rage128_gpu.c
    vid_ati_rage128_maxx.c
    vid_ati_rage128_aiw.c

    # Chips & Technologies
    vid_chips_45x.c
    vid_chips_69000.c
    vid_intel_i740.c
    vid_intel_i740_3d.c
    vid_intel_i81x.c
    vid_intel_i81x_3d.c
    vid_chips_6554x.c

    # Cirrus Logic
    vid_cl54xx.c
    vid_cl_gd546x.c

    # IGS
    vid_igs_cyberpro.c

    # Compaq QVision
    vid_compaq_qvision.c

    # Tseng Labs
    vid_et3000.c
    vid_et4000.c
    vid_et4000w32.c

    # Headland
    vid_ht216.c
    vid_ncr77c22.c
    vid_oak_oti.c
    vid_oak_spitfire.c
    vid_oak_spitfire_3d.c
    vid_oak_spitfire_mm.c
    vid_oak_spitfire_video.c

    # Paradise
    vid_paradise.c
    vid_wd90c31.c
    vid_wd90c33.c
    vid_rtg310x.c
    vid_f82c425.c
    vid_ti_cf62011.c

    # Alliance Semiconductor
    vid_alliance_promotion.c
    vid_alliance_3d.c

    # Trident
    vid_tvga.c 
    vid_tgui9440.c

    # S3 Graphics
    vid_s3.c 
    vid_s3_virge.c
    vid_permedia2.c
    vid_s3_savage.c
    vid_s3_savage_gpu.c

    # Weitek
    vid_p9100.c
    vid_n9_i128.c
    vid_n9_i128_3d.c

    # Texas Instruments TMS34010 (TIGA)
    vid_tms34010.c
    vid_tms34010_ops.c

    # SiS
    vid_sis6306.c

    # Matrox
    vid_mga.c
    vid_mga_g200_3d.c
    vid_mga_gpu.c
    vid_mga_impression.c
    vid_mga_rrg.c
    vid_zr36060.c

    # NeoMagic
    vid_neomagic.c
    vid_dstn.c

    # NVidia core
    nv/nv_base.c

    # Beige: NVidia NV1 / SGS-Thomson STG2000
    nv/nv1/nv1_core.c
    nv/nv1/nv1_engine.c
    nv/nv1/nv1_saturn.c
    nv/nv1/nv1_audio.c
    nv/nv1/nv1_prm_isa.c
    nv/nv1/nv1_gpu.c
    nv/nv_rivatimer.c

    # NVidia RIVA 128 - Subsystems
    nv/nv3/nv3_core.c 
    nv/nv3/nv3_core_config.c 
    nv/nv3/nv3_core_arbiter.c  
    nv/nv3/nv3_debug_register_list.c

    nv/nv3/subsystems/nv3_pramdac.c 
    nv/nv3/subsystems/nv3_pfifo.c
    nv/nv3/subsystems/nv3_pgraph.c 
    nv/nv3/subsystems/nv3_pmc.c 
    nv/nv3/subsystems/nv3_pme.c
    nv/nv3/subsystems/nv3_pstraps.c
    nv/nv3/subsystems/nv3_pfb.c
    nv/nv3/subsystems/nv3_pbus.c 
    nv/nv3/subsystems/nv3_pbus_dma.c
    nv/nv3/subsystems/nv3_ptimer.c
    nv/nv3/subsystems/nv3_pramin.c 
    nv/nv3/subsystems/nv3_pvideo.c
    nv/nv3/subsystems/nv3_user.c
    nv/nv3/nv3_vga_core.c

    # NVidia RIVA TNT / TNT2
    nv/nv4/nv4_core.c
    nv/nv4/nv4_vga.c
    nv/nv4/nv4_vga_core.c
    nv/nv4/subsystems/nv4_pmc.c
    nv/nv4/subsystems/nv4_pbus.c
    nv/nv4/subsystems/nv4_ptimer.c
    nv/nv4/subsystems/nv4_pfb.c
    nv/nv4/subsystems/nv4_pramdac.c
    nv/nv4/subsystems/nv4_pcrtc.c
    nv/nv4/subsystems/nv4_pramin.c
    nv/nv4/subsystems/nv4_dma.c
    nv/nv4/subsystems/nv4_pfifo.c
    nv/nv4/subsystems/nv4_pgraph.c
    nv/nv4/subsystems/nv4_pgraph_2d.c
    nv/nv4/subsystems/nv4_pgraph_3d.c
    nv/nv4/subsystems/nv10_celsius.c
    nv/nv4/subsystems/nv10_xf.c
    nv/nv4/subsystems/nv4_pgraph_3d_gpu.c
    nv/nv4/subsystems/nv4_pvideo.c
    nv/nv4/subsystems/nv4_pme.c

    # NVidia RIVA 128 - Object Classes
    nv/nv3/classes/nv3_class_names.c
    nv/nv3/classes/nv3_class_shared_methods.c
    nv/nv3/classes/nv3_class_001_beta_factor.c
    nv/nv3/classes/nv3_class_002_rop.c
    nv/nv3/classes/nv3_class_003_chroma_key.c
    nv/nv3/classes/nv3_class_004_plane_mask.c
    nv/nv3/classes/nv3_class_005_clipping_rectangle.c
    nv/nv3/classes/nv3_class_006_pattern.c
    nv/nv3/classes/nv3_class_007_rectangle.c
    nv/nv3/classes/nv3_class_008_point.c
    nv/nv3/classes/nv3_class_009_line.c
    nv/nv3/classes/nv3_class_00a_lin.c
    nv/nv3/classes/nv3_class_00b_triangle.c
    nv/nv3/classes/nv3_class_00c_win95_gdi_text.c
    nv/nv3/classes/nv3_class_00d_m2mf.c
    nv/nv3/classes/nv3_class_00e_scaled_image_from_mem.c
    nv/nv3/classes/nv3_class_010_blit.c
    nv/nv3/classes/nv3_class_011_image.c
    nv/nv3/classes/nv3_class_012_bitmap.c
    nv/nv3/classes/nv3_class_014_transfer2memory.c
    nv/nv3/classes/nv3_class_015_stretched_image_from_cpu.c
    nv/nv3/classes/nv3_class_01c_image_in_memory.c

    # NVidia RIVA 128 - Render
    nv/nv3/render/nv3_render_core.c
    nv/nv3/render/nv3_render_primitives.c   
    nv/nv3/render/nv3_render_blit.c
    nv/nv3/render/nv3_render_d3d.c
    nv/nv3/render/nv3_render_d3d_gpu.c


    # Generic
    char_lcd.c
    vid_hd44780.c
    vid_tandy_vis.c
)

set_source_files_properties(vid_dstn.c PROPERTIES COMPILE_DEFINITIONS DSTN_THREADS)

if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
    target_include_directories(vid PRIVATE /usr/local/include)
endif()

if(G100)
    target_compile_definitions(vid PRIVATE USE_G100)
endif()

# PowerVR PCX: chip, revision, interrupt-ack, render-time and debug settings
# for testing against hardware; ordinary builds use the measured m3D values.
if(POWERVR_PCX_DEV)
    target_compile_definitions(vid PRIVATE USE_POWERVR_PCX_DEV)
endif()

if(XL24)
    target_compile_definitions(vid PRIVATE USE_XL24)
endif()

if(RAGE128_MAXX)
    target_compile_definitions(vid PRIVATE USE_RAGE128_MAXX)
endif()

option(ENABLE_RAGE128_LOG "Turn ATI Rage 128 logging on by default (RAGE128_LOG overrides it at run time)" OFF)
if(ENABLE_RAGE128_LOG)
    set_property(SOURCE
        vid_ati_rage128.c
        vid_ati_rage128_vga.c
        vid_ati_rage128_display.c
        vid_ati_rage128_ov0.c
        vid_ati_rage128_2d.c
        vid_ati_rage128_pm4.c
        vid_ati_rage128_3d.c
        vid_ati_rage128_mpeg.c
        vid_ati_rage128_i2c.c
        vid_ati_rage128_bm.c
        vid_ati_rage128_raster.c
        vid_ati_rage128_mem.c
        vid_ati_rage128_jit.c
        vid_ati_rage128_synctel.c
        vid_ati_rage128_census.c
        vid_ati_rage128_gpu.c
        vid_ati_rage128_maxx.c
        vid_ati_rage128_aiw.c
        APPEND PROPERTY COMPILE_DEFINITIONS ENABLE_RAGE128_LOG=1
    )
endif()

# ATI Rage 128: forbid FMA contraction so per-pixel coverage and texel/mip
# selection in the software rasterizer are bit-identical across arm64 (HW FMA,
# one rounding) and x86-64 SSE2 (mul+add, two roundings). MSVC does not
# contract by default and does not accept the flag.
if(NOT MSVC)
    set_source_files_properties(
        vid_ati_rage128.c
        vid_ati_rage128_vga.c
        vid_ati_rage128_display.c
        vid_ati_rage128_ov0.c
        vid_ati_rage128_2d.c
        vid_ati_rage128_pm4.c
        vid_ati_rage128_3d.c
        vid_ati_rage128_mpeg.c
        vid_ati_rage128_i2c.c
        vid_ati_rage128_bm.c
        vid_ati_rage128_raster.c
        vid_ati_rage128_mem.c
        vid_ati_rage128_jit.c
        vid_ati_rage128_synctel.c
        vid_ati_rage128_census.c
        vid_ati_rage128_gpu.c
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off"
    )
endif()
# The RIVA TNT's, RIVA 128's, Intel 810/815's, Intel 740's, Alliance AT3D's, Rage Pro's, SiS 6326's and S3 Savage's CPU span
# shaders must round as their GPU kernels do.
if(NOT MSVC)
    set_source_files_properties(
        nv/nv4/subsystems/nv4_pgraph_3d.c
        nv/nv3/render/nv3_render_d3d.c
        vid_intel_i81x_3d.c
        vid_intel_i740_3d.c
        vid_alliance_3d.c
        vid_ati_mach64_3d.c
        vid_sis6306.c
        vid_s3_savage.c
        vid_s3_savage_gpu.c
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off"
    )
endif()
# The Number Nine Imagine 128's 3D engine too (vid_n9_i128_gpu.comp).
if(NOT MSVC)
    set_source_files_properties(vid_n9_i128_3d.c PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# ATI Rage 128: optional GPU raster backend (vid_ati_rage128_gpu.c) needs
# Vulkan HEADERS only -- the library is dlopen'd at runtime (after the
# MoltenVK/loader environment is staged), so the binary carries no Vulkan
# link and runs unchanged on hosts without it. Without headers the
# backend compiles to stubs and the CPU renderer is untouched.
# The Matrox's CPU trapezoids must round as its GPU kernel does (vid_mga_gpu.comp), and the
# G200's triangles alike on every processor.
if(NOT MSVC)
    set_source_files_properties(vid_mga.c vid_mga_g200_3d.c PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

find_package(Vulkan QUIET)
# Gate on the header, not on Vulkan_FOUND: find_package() also demands the
# import library, which this backend never links. A static MinGW build narrows
# CMAKE_FIND_LIBRARY_SUFFIXES to ".a" (src/CMakeLists.txt), which cannot match
# MSYS2's libvulkan-1.dll.a -- so Vulkan_FOUND is false on every static Windows
# build and the backend would stub out despite perfectly usable headers.
# Vulkan_INCLUDE_DIR is still populated in that case, and is used as the hint.
find_path(R128_VULKAN_INCLUDE_DIR vulkan/vulkan.h HINTS ${Vulkan_INCLUDE_DIR})
if(R128_VULKAN_INCLUDE_DIR)
    target_compile_definitions(vid PRIVATE R128_GPU_HAVE_VULKAN)
    # the RIVA TNT's GPU lane (nv4_pgraph_3d_gpu.c) loads Vulkan the same way
    target_compile_definitions(vid PRIVATE NV4_GPU_HAVE_VULKAN)
    # and the RIVA 128's (nv3_render_d3d_gpu.c)
    target_compile_definitions(vid PRIVATE NV3_GPU_HAVE_VULKAN)
    # and the Intel 810/815's (vid_intel_i81x_3d.c)
    target_compile_definitions(vid PRIVATE I81X_GPU_HAVE_VULKAN)
    # and the NV1's (nv1_gpu.c)
    target_compile_definitions(vid PRIVATE NV1_GPU_HAVE_VULKAN)
    # and the Intel 740's (vid_intel_i740_3d.c)
    target_compile_definitions(vid PRIVATE I740_GPU_HAVE_VULKAN)
    # and the SiS 6326's (vid_sis6306.c), with its own Vulkan plumbing (vid_sis6306_vk.c,
    # kept apart from nv/nv_gpu_vk.c so the NV cards need no retest for SiS changes)
    target_compile_definitions(vid PRIVATE SIS6326_GPU_HAVE_VULKAN)
    target_sources(vid PRIVATE vid_sis6306_vk.c)
    # and the PowerVR PCX2's (vid_powervr_pcx.c)
    target_compile_definitions(vid PRIVATE PCX_GPU_HAVE_VULKAN)
    # and the S3 ViRGE's (vid_s3_virge.c)
    target_compile_definitions(vid PRIVATE VIRGE_GPU_HAVE_VULKAN)
    # and the Alliance ProMotion-AT3D's (vid_alliance_3d.c)
    target_compile_definitions(vid PRIVATE PM3D_GPU_HAVE_VULKAN)
    # and the 3Dlabs Permedia 2's (vid_permedia2.c)
    target_compile_definitions(vid PRIVATE P2_GPU_HAVE_VULKAN)
    # and the 3D Rage Pro's (vid_ati_mach64_3d.c)
    target_compile_definitions(vid PRIVATE MACH64_GPU_HAVE_VULKAN)
    # and the Number Nine Imagine 128's (vid_n9_i128_3d.c), on its own copy of
    # the plumbing (vid_n9_i128_vk.c: it shares no code with the NVIDIA lanes)
    target_compile_definitions(vid PRIVATE N9_GPU_HAVE_VULKAN)
    target_sources(vid PRIVATE vid_n9_i128_vk.c)
    # and the Cirrus Laguna3D's (vid_cl_gd546x.c), on its own copy of the
    # plumbing (vid_cl_gd546x_vk.c: it shares no code with the NVIDIA lanes)
    target_compile_definitions(vid PRIVATE LAGUNA_GPU_HAVE_VULKAN)
    target_sources(vid PRIVATE vid_cl_gd546x_vk.c)
    # and the S3 Savage3D/Savage4's (vid_s3_savage_gpu.c), on its own copy of
    # the plumbing (vid_s3_savage_vk.c: it shares no code with the NVIDIA lanes)
    target_compile_definitions(vid PRIVATE SAVAGE_GPU_HAVE_VULKAN)
    target_sources(vid PRIVATE vid_s3_savage_vk.c)
    # The NVIDIA lanes (NV1, RIVA 128, RIVA TNT/NV10) share their Vulkan plumbing,
    # nv/nv_gpu_vk.c, and no other card uses it: every other card has its own copy,
    # so a change to one needs no tests of another's cards
    target_sources(vid PRIVATE nv/nv_gpu_vk.c)
    # The host speed test (hostspeed_gpu.c) runs its batches through it too
    target_compile_definitions(vid PRIVATE HOSTSPEED_HAVE_VULKAN)
    target_sources(vid PRIVATE
        vid_alliance_vk.c
        vid_ati_mach64_vk.c
        vid_intel_i740_vk.c
        vid_intel_i81x_vk.c
        vid_permedia2_vk.c
        vid_powervr_pcx_vk.c
        vid_s3_virge_vk.c
    )
    target_include_directories(vid PRIVATE ${R128_VULKAN_INCLUDE_DIR})
    # the Matrox Mystique/G100/G200's GPU lane (vid_mga_gpu.c), with Vulkan
    # plumbing of its own (vid_mga_gpu_vk.c, nothing shared with the NV lanes)
    target_compile_definitions(vid PRIVATE MGA_GPU_HAVE_VULKAN)
    target_sources(vid PRIVATE vid_mga_gpu_vk.c)
    message(STATUS "Rage 128 GPU raster backend: Vulkan headers found (${R128_VULKAN_INCLUDE_DIR}), enabled (runtime dlopen)")
else()
    message(STATUS "Rage 128 GPU raster backend: Vulkan headers not found, stubbed out")
endif()

# 3Dfx Voodoo
add_library(voodoo OBJECT
    vid_voodoo.c
    vid_voodoo_banshee.c
    vid_voodoo_banshee_blitter.c
    vid_voodoo_blitter.c
    vid_voodoo_display.c
    vid_voodoo_fb.c
    vid_voodoo_fifo.c
    vid_voodoo_reg.c
    vid_voodoo_render.c
    vid_voodoo_rush.c
    vid_voodoo_setup.c
    vid_voodoo_texture.c
    vid_voodoo_gpu.c
    vid_voodoo_vk.c
)

# the Voodoo's GPU lane (vid_voodoo_gpu.c) with its own Vulkan plumbing (vid_voodoo_vk.c,
# kept apart from nv/nv_gpu_vk.c so the NV cards need no retest for Voodoo changes)
if(R128_VULKAN_INCLUDE_DIR)
    target_compile_definitions(voodoo PRIVATE VOODOO_GPU_HAVE_VULKAN)
    target_include_directories(voodoo PRIVATE ${R128_VULKAN_INCLUDE_DIR})
endif()

if(NOT MSVC AND (ARCH STREQUAL "i386" OR ARCH STREQUAL "x86_64"))
    target_compile_options(voodoo PRIVATE "-msse2")
endif()

# The Rendition Verite V1000: the board (vid_verite.c) and the chip's RISC and pixel
# engine (verite/verite_core.c, a C translation of rust-dos's Rust core).
target_sources(vid PRIVATE vid_verite.c verite/verite_core.c)

# Beige: TV/capture channel sources decoded by FFmpeg (vid_vinput_media.c). With
# FFMPEG_ROOT its pkg-config files are looked at first; Windows static builds want the
# minimal build of tools/build-ffmpeg-min.sh, not MSYS2's FFmpeg and its many libraries.
if(VINPUT_FFMPEG)
    find_package(PkgConfig REQUIRED)
    if(FFMPEG_ROOT)
        if(WIN32)
            set(ENV{PKG_CONFIG_PATH} "${FFMPEG_ROOT}/lib/pkgconfig;$ENV{PKG_CONFIG_PATH}")
        else()
            set(ENV{PKG_CONFIG_PATH} "${FFMPEG_ROOT}/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")
        endif()
    endif()
    pkg_check_modules(FFMPEG IMPORTED_TARGET libavdevice libavformat libavcodec libswscale libswresample libavutil)
    if(FFMPEG_FOUND)
        message(STATUS "Video input: FFmpeg ${FFMPEG_libavformat_VERSION} (${FFMPEG_libavformat_PREFIX})")
        target_compile_definitions(vid PRIVATE VINPUT_FFMPEG)
        target_include_directories(vid PRIVATE ${FFMPEG_INCLUDE_DIRS})
        if(WIN32 AND STATIC_BUILD)
            # By full path: MSYS2's own FFmpeg sits in a library folder searched first.
            set(_ffmpeg_libs "")
            foreach(_l avdevice avformat avcodec swscale swresample avutil)
                list(APPEND _ffmpeg_libs "${FFMPEG_libavformat_LIBDIR}/lib${_l}.a")
            endforeach()
            set(_ffmpeg_sys "")
            foreach(_f ${FFMPEG_STATIC_LDFLAGS})
                if(NOT _f MATCHES "^-L" AND NOT _f MATCHES "^-l(avdevice|avformat|avcodec|swscale|swresample|avutil)$")
                    list(APPEND _ffmpeg_sys "${_f}")
                endif()
            endforeach()
            target_link_libraries(Beige -static ${_ffmpeg_libs} ${_ffmpeg_sys})
        else()
            target_link_libraries(Beige PkgConfig::FFMPEG)
        endif()
    else()
        message(WARNING "Video input: FFmpeg not found; TV channels get the built-in sources only")
    endif()
endif()
