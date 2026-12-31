if(BUILD_TESTING)
    add_executable(dstn_tests vid_dstn_test.c ../../src/video/vid_dstn.c)
    target_include_directories(dstn_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/video)
    if(NOT MSVC)
        target_link_libraries(dstn_tests PRIVATE m)
    endif()
    add_test(NAME Video.DSTN COMMAND dstn_tests)

    add_subdirectory(pc98)

    add_executable(vid_upd7220_tests vid_upd7220_test.c ../../src/video/vid_upd7220.c)
    target_include_directories(vid_upd7220_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include)
    add_test(NAME Upd7220 COMMAND vid_upd7220_tests)

    add_executable(mindset_overscan_tests mindset_overscan_test.c)
    add_test(NAME Mindset.Overscan COMMAND mindset_overscan_tests)

    add_executable(mindset_tv_mode_tests mindset_tv_mode_test.c)
    add_test(NAME Mindset.TV COMMAND mindset_tv_mode_tests)

    # Beige: the Plantronics card gets its monitor.
    add_executable(colorplus_init_tests vid_colorplus_init_test.c)
    beige_test_cpu_shim(colorplus_init_tests)
    add_test(NAME Video.ColorplusInit COMMAND colorplus_init_tests)

    # Beige: the VGA/EGA core, compiled into the test with its own stand-ins.
    add_executable(vga_core_tests vga_core_test.c)
    target_include_directories(vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(vga_core_tests)
    if(NOT MSVC)
        target_link_libraries(vga_core_tests PRIVATE m)
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(vga_core_tests PRIVATE Threads::Threads)
    add_test(NAME Video.VgaCore COMMAND vga_core_tests)

    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_executable(neomagic_panel_tests vid_neomagic_panel_test.c ../../src/video/vid_dstn.c)
        add_executable(neomagic_timing_tests vid_neomagic_timing_test.c)
        # Beige: the C&T 65545/65548 BitBLT engine, built the same way.
        add_executable(chips6554x_blt_tests vid_chips_6554x_blt_test.c)
        foreach(target neomagic_panel_tests neomagic_timing_tests chips6554x_blt_tests)
            target_include_directories(${target} PRIVATE
                ${PROJECT_SOURCE_DIR}/src/include
                ${PROJECT_SOURCE_DIR}/src/cpu
                ${PROJECT_BINARY_DIR}/src/include
            )
            # Eliminate unrelated devices from the included NeoMagic implementation.
            target_compile_options(${target} PRIVATE -O2 -flto -fwhole-program)
            target_link_options(${target} PRIVATE -flto -fwhole-program)
            target_link_libraries(${target} PRIVATE m)
        endforeach()
        add_test(NAME Video.NeoMagicTiming COMMAND neomagic_timing_tests)
        add_test(NAME Video.NeoMagicPanel COMMAND neomagic_panel_tests)
        add_test(NAME Video.Chips6554xBlt COMMAND chips6554x_blt_tests)

        add_executable(ega_secondary_tests vid_ega_secondary_test.c)
        target_include_directories(ega_secondary_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        # Eliminate unrelated devices from the included EGA implementation.
        target_compile_options(ega_secondary_tests PRIVATE -O2 -flto -fwhole-program)
        target_link_options(ega_secondary_tests PRIVATE -flto -fwhole-program)
        add_test(NAME EGA.Secondary COMMAND ega_secondary_tests)
    endif()

    add_executable(s3_display_tests
        vid_s3_display_test.c
        vid_s3_test_stubs.c
        ../../src/video/vid_svga_render.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_av9194.c
    )
    target_include_directories(s3_display_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_display_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_display_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    beige_test_cpu_shim(s3_display_tests)
    add_test(NAME S3.Display COMMAND s3_display_tests)

    add_executable(s3_accel_tests
        vid_s3_accel_test.c
        vid_s3_test_stubs.c
        ../../src/video/vid_svga_render.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_av9194.c
    )
    target_include_directories(s3_accel_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_accel_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_accel_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(NOT MSVC)
        target_link_libraries(s3_accel_tests PRIVATE m)
    endif()
    beige_test_cpu_shim(s3_accel_tests)
    add_test(NAME S3.Accel COMMAND s3_accel_tests)

    # Beige: the engine's other references from the GPU test's link stubs
    add_executable(s3_virge_tests
        vid_s3_virge_test.c
        vid_s3_virge_gpu_test_link.c
    )
    target_compile_definitions(s3_virge_tests PRIVATE VIRGE_PLAIN_TEST)
    target_include_directories(s3_virge_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(s3_virge_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
    )
    target_link_options(s3_virge_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
    )
    if(NOT MSVC)
        target_link_libraries(s3_virge_tests PRIVATE m)
    endif()
    add_test(NAME S3.Virge COMMAND s3_virge_tests)

    add_executable(wd90c31_tests
        wd90c31_test.cpp
        ../../src/video/vid_wd90c31.c
    )
    target_include_directories(wd90c31_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(wd90c31_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(wd90c31_tests)

    # The Mach64 tests include the sources they test.
    # The Verite V1000 core: the test includes the source it tests.
    add_executable(verite_core_tests verite_core_test.c)
    target_include_directories(verite_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(verite_core_tests PRIVATE m)
    endif()
    add_test(NAME Verite.Core COMMAND verite_core_tests)

    # The Permedia 2 GPU lane's texture coordinates against the CPU's doubles
    add_executable(permedia2_gpu_coord_tests permedia2_gpu_coord_test.c)
    target_compile_options(permedia2_gpu_coord_tests PRIVATE -O2)
    if(NOT MSVC)
        target_link_libraries(permedia2_gpu_coord_tests PRIVATE m)
    endif()
    add_test(NAME Permedia2.GpuCoord COMMAND permedia2_gpu_coord_tests)

    add_executable(mach64_accel_tests vid_ati_mach64_accel_test.c)
    target_include_directories(mach64_accel_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.Accel COMMAND mach64_accel_tests)

    add_executable(mach64_3d_tests vid_ati_mach64_3d_test.c mach64_3d_test_stubs.c)
    target_include_directories(mach64_3d_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.3D COMMAND mach64_3d_tests)
    add_test(NAME Mach64.Palette COMMAND mach64_3d_tests --palette)
    add_test(NAME Mach64.VQ COMMAND mach64_3d_tests --vq)
    add_test(NAME Mach64.Mip COMMAND mach64_3d_tests --mip)
    add_test(NAME Mach64.Dither COMMAND mach64_3d_tests --dither)
    add_test(NAME Mach64.Composite COMMAND mach64_3d_tests --composite)
    add_test(NAME Mach64.Bilinear COMMAND mach64_3d_tests --bilinear)
    add_test(NAME Mach64.Modulate COMMAND mach64_3d_tests --modulate)
    add_test(NAME Mach64.Rage2 COMMAND mach64_3d_tests --rage2)

    add_executable(nv3_3d_state_tests nv3_3d_state_test.c)
    target_include_directories(nv3_3d_state_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(nv3_3d_state_tests PRIVATE m)
    endif()
    add_test(NAME NV3.State3D COMMAND nv3_3d_state_tests)

    add_executable(nv3_image_tests
        nv3_image_test.c
        ../../src/video/nv/nv3/render/nv3_render_core.c
        ../../src/video/nv/nv3/render/nv3_render_blit.c
    )
    target_include_directories(nv3_image_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV3.Image COMMAND nv3_image_tests)

    # The PFIFO test includes the source it tests.
    add_executable(nv3_pfifo_tests nv3_pfifo_test.c)
    target_include_directories(nv3_pfifo_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV3.Pfifo COMMAND nv3_pfifo_tests)

    add_executable(nv4_2d_upload_tests nv4_2d_upload_test.c)
    target_include_directories(nv4_2d_upload_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV4.Upload2D COMMAND nv4_2d_upload_tests)

    add_executable(nv4_2d_sync_tests nv4_2d_sync_test.c)
    target_include_directories(nv4_2d_sync_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV4.Sync2D COMMAND nv4_2d_sync_tests)

    # The RIVA TNT 3D test includes the source it tests.
    add_executable(nv4_3d_swizzle_tests nv4_3d_swizzle_test.c)
    target_include_directories(nv4_3d_swizzle_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nv4_3d_swizzle_tests PRIVATE m)
    add_test(NAME NV4.Swizzle3D COMMAND nv4_3d_swizzle_tests)

    add_executable(nv4_3d_ropfill_tests nv4_3d_ropfill_test.c)
    target_include_directories(nv4_3d_ropfill_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nv4_3d_ropfill_tests PRIVATE m)
    add_test(NAME NV4.RopFill3D COMMAND nv4_3d_ropfill_tests)

    add_executable(nv10_tex_tests nv10_tex_test.c)
    target_include_directories(nv10_tex_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nv10_tex_tests PRIVATE m)
    add_test(NAME NV10.Textures COMMAND nv10_tex_tests)

    add_executable(nv10_raster_tests nv10_raster_test.c
        ${PROJECT_SOURCE_DIR}/src/video/nv/nv4/subsystems/nv10_celsius.c
        ${PROJECT_SOURCE_DIR}/src/video/nv/nv4/subsystems/nv10_xf.c
    )
    target_include_directories(nv10_raster_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nv10_raster_tests PRIVATE m)
    add_test(NAME NV10.Raster COMMAND nv10_raster_tests)

    # The reference counter (PFIFO) waits for work that reads system memory.
    add_executable(nv10_ref_tests nv10_ref_test.c)
    target_include_directories(nv10_ref_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV10.ReferenceCounter COMMAND nv10_ref_tests)

    # The exact T&L engine against its frozen pre-speed-work copy
    add_executable(nv10_xf_tests nv10_xf_test.c nv10_xf_test_ref.c nv10_xf_test_new.c)
    target_include_directories(nv10_xf_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(nv10_xf_tests PRIVATE m)
    add_test(NAME NV10.TransformLighting COMMAND nv10_xf_tests)

    # the same with the SSE2 paths compiled out (the scalar code other hosts run)
    add_executable(nv10_xf_scalar_tests nv10_xf_test.c nv10_xf_test_ref.c nv10_xf_test_new.c)
    target_include_directories(nv10_xf_scalar_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_definitions(nv10_xf_scalar_tests PRIVATE NV10_XF_SCALAR)
    target_link_libraries(nv10_xf_scalar_tests PRIVATE m)
    add_test(NAME NV10.TransformLightingScalar COMMAND nv10_xf_scalar_tests 5000 40 0 500000)

    # The GPU lane against the CPU (skips itself without a Vulkan device)
    get_filename_component(NV4_TEST_CC_DIR ${CMAKE_C_COMPILER} DIRECTORY)
    find_path(NV4_TEST_VK_INCLUDE_DIR vulkan/vulkan.h HINTS ${NV4_TEST_CC_DIR}/../include NO_DEFAULT_PATH)
    if(NV4_TEST_VK_INCLUDE_DIR)
        add_executable(nv3_3d_snapshot_tests nv3_3d_snapshot_test.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c)
        target_compile_definitions(nv3_3d_snapshot_tests PRIVATE NV3_GPU_HAVE_VULKAN)
        target_include_directories(nv3_3d_snapshot_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(nv3_3d_snapshot_tests PRIVATE m)
        add_test(NAME NV3.SealedTextures COMMAND nv3_3d_snapshot_tests)

        add_executable(nv3_3d_gpu_tests nv3_3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv3/render/nv3_render_d3d_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c)
        target_compile_definitions(nv3_3d_gpu_tests PRIVATE NV3_GPU_HAVE_VULKAN)
        target_include_directories(nv3_3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(nv3_3d_gpu_tests PRIVATE m)
        add_test(NAME NV3.Gpu3D COMMAND nv3_3d_gpu_tests)

        add_executable(nv4_3d_gpu_tests nv4_3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv4/subsystems/nv4_pgraph_3d_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c)
        target_compile_definitions(nv4_3d_gpu_tests PRIVATE NV4_GPU_HAVE_VULKAN)
        target_include_directories(nv4_3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(nv4_3d_gpu_tests PRIVATE m)
        add_test(NAME NV4.Gpu3D COMMAND nv4_3d_gpu_tests)

        # Every lane closed while a thread of NVIDIA's driver has not run yet (skips itself without that driver)
        if(WIN32)
            add_executable(gpu_vk_late_thread_tests gpu_vk_late_thread_test.c
                ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_alliance_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_ati_mach64_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_cl_gd546x_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_intel_i740_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_intel_i81x_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_mga_gpu_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_n9_i128_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_permedia2_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_powervr_pcx_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_s3_savage_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_s3_virge_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_sis6306_vk.c
                ${PROJECT_SOURCE_DIR}/src/video/vid_voodoo_vk.c)
            target_include_directories(gpu_vk_late_thread_tests PRIVATE
                ${PROJECT_SOURCE_DIR}/src/include
                ${PROJECT_BINARY_DIR}/src/include
                ${NV4_TEST_VK_INCLUDE_DIR}
            )
            target_link_libraries(gpu_vk_late_thread_tests PRIVATE m)
            add_test(NAME Gpu.VkLateThread COMMAND gpu_vk_late_thread_tests)
            set_tests_properties(Gpu.VkLateThread PROPERTIES SKIP_RETURN_CODE 77)
        endif()

        # The NV1's GPU lane against its CPU renderer (skips itself without a Vulkan device)
        add_executable(nv1_gpu_tests nv1_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv1/nv1_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c)
        target_compile_definitions(nv1_gpu_tests PRIVATE NV1_GPU_HAVE_VULKAN)
        target_include_directories(nv1_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv1
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(nv1_gpu_tests PRIVATE m)
        add_test(NAME NV1.Gpu COMMAND nv1_gpu_tests)

        # The Intel 740's GPU lane against its CPU rasteriser
        add_executable(i740_3d_gpu_tests i740_3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_intel_i740_vk.c)
        target_compile_definitions(i740_3d_gpu_tests PRIVATE I740_GPU_HAVE_VULKAN)
        target_compile_options(i740_3d_gpu_tests PRIVATE -ffp-contract=off)
        target_include_directories(i740_3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(i740_3d_gpu_tests PRIVATE m)
        add_test(NAME I740.Gpu3D COMMAND i740_3d_gpu_tests)

        # The Alliance ProMotion-AT3D's GPU lane against its CPU renderer
        add_executable(at3d_gpu_tests at3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_alliance_vk.c)
        target_compile_definitions(at3d_gpu_tests PRIVATE PM3D_GPU_HAVE_VULKAN)
        target_compile_options(at3d_gpu_tests PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
        target_include_directories(at3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(at3d_gpu_tests PRIVATE m)
        add_test(NAME AT3D.Gpu3D COMMAND at3d_gpu_tests)

        # Recorded batches (NV4_3D_REPLAY_DIR) through the CPU and the lane
        add_executable(nv4_3d_replay_tests nv4_3d_replay_test.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv4/subsystems/nv4_pgraph_3d_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/nv/nv_gpu_vk.c)
        target_compile_definitions(nv4_3d_replay_tests PRIVATE NV4_GPU_HAVE_VULKAN)
        target_include_directories(nv4_3d_replay_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(nv4_3d_replay_tests PRIVATE m)
        add_test(NAME NV4.Replay3D COMMAND nv4_3d_replay_tests)

        # The PowerVR PCX2's lane against its CPU renderer, on captured
        # frames (PCX_GPU_REPLAY_DIR; skips itself without them)
        add_executable(powervr_pcx_gpu_tests powervr_pcx_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_powervr_pcx_render.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_powervr_pcx_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_powervr_pcx_vk.c)
        target_compile_definitions(powervr_pcx_gpu_tests PRIVATE PCX_GPU_HAVE_VULKAN)
        target_include_directories(powervr_pcx_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/video
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(powervr_pcx_gpu_tests PRIVATE m)
        add_test(NAME PowerVR.Gpu3D COMMAND powervr_pcx_gpu_tests)

        # The S3 ViRGE's GPU lane against its CPU renderer (77: no Vulkan device)
        add_executable(s3_virge_gpu_tests vid_s3_virge_gpu_test.c vid_s3_virge_gpu_test_stubs.c
            vid_s3_virge_gpu_test_link.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_s3_virge_vk.c)
        target_compile_definitions(s3_virge_gpu_tests PRIVATE VIRGE_GPU_HAVE_VULKAN)
        target_include_directories(s3_virge_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_compile_options(s3_virge_gpu_tests PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        )
        target_link_options(s3_virge_gpu_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        target_link_libraries(s3_virge_gpu_tests PRIVATE m)
        add_test(NAME S3.VirgeGpu COMMAND s3_virge_gpu_tests)
        set_tests_properties(S3.VirgeGpu PROPERTIES SKIP_RETURN_CODE 77)

        # The Imagine 128's GPU lane against its CPU renderer
        add_executable(n9_i128_3d_gpu_tests n9_i128_3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_n9_i128_vk.c)
        target_compile_definitions(n9_i128_3d_gpu_tests PRIVATE N9_GPU_HAVE_VULKAN)
        target_compile_options(n9_i128_3d_gpu_tests PRIVATE -ffp-contract=off)
        target_include_directories(n9_i128_3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(n9_i128_3d_gpu_tests PRIVATE m)
        add_test(NAME N9.Gpu3D COMMAND n9_i128_3d_gpu_tests)

        # The Laguna3D's GPU lane against its CPU renderer
        add_executable(laguna_3d_gpu_tests laguna_3d_gpu_test.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_cl_gd546x_vk.c)
        target_compile_definitions(laguna_3d_gpu_tests PRIVATE LAGUNA_GPU_HAVE_VULKAN)
        target_include_directories(laguna_3d_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(laguna_3d_gpu_tests PRIVATE m)
        add_test(NAME Laguna.Gpu3D COMMAND laguna_3d_gpu_tests)
    endif()

    # The Matrox Mystique/G100's GPU lane against blit_trap()/blit_texture_trap()
    # (its own Vulkan plumbing, vid_mga_gpu_vk.c; skips itself without a device)
    if(NV4_TEST_VK_INCLUDE_DIR)
        add_executable(mga_gpu_tests mga_gpu_test.c mga_gpu_test_stubs.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_mga_g200_3d.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_mga_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_mga_gpu_vk.c)
        target_compile_definitions(mga_gpu_tests PRIVATE MGA_GPU_HAVE_VULKAN)
        target_compile_options(mga_gpu_tests PRIVATE -ffp-contract=off)
        target_include_directories(mga_gpu_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
            ${NV4_TEST_VK_INCLUDE_DIR}
        )
        target_link_libraries(mga_gpu_tests PRIVATE m)
        add_test(NAME MGA.Gpu3D COMMAND mga_gpu_tests)
    endif()

    # S3 Savage GPU lane: the kernel's software binary64, log2 series and x86
    # conversions (vid_s3_savage_gpu_math.h, built as C) against the host's
    add_executable(savage_gpu_math_tests savage_gpu_math_test.c savage_gpu_math_soft.c)
    target_compile_options(savage_gpu_math_tests PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
    target_link_libraries(savage_gpu_math_tests PRIVATE m)
    add_test(NAME Savage.GpuMath COMMAND savage_gpu_math_tests 2000000 997)

    add_executable(mach64_busmaster_tests vid_ati_mach64_busmaster_test.c mach64_busmaster_test_stubs.c)
    target_include_directories(mach64_busmaster_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.BusMaster COMMAND mach64_busmaster_tests)

    add_executable(mach64_idct_tests vid_ati_mach64_idct_test.c)
    target_include_directories(mach64_idct_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.IDCT COMMAND mach64_idct_tests)
    if(UNIX)
        target_link_libraries(mach64_idct_tests PRIVATE m)
    endif()

    foreach(target mach64_accel_tests mach64_3d_tests mach64_busmaster_tests)
        target_sources(${target} PRIVATE ../../src/video/vid_ati_mach64_idct.c)
    endforeach()

    add_executable(mach64_display_tests vid_ati_mach64_display_test.c)
    target_include_directories(mach64_display_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Mach64.Display COMMAND mach64_display_tests)


    add_executable(ogc_deb_tests vid_ogc_deb_test.c)
    target_include_directories(ogc_deb_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(ogc_deb_tests)
    add_test(NAME OGC.DEB COMMAND ogc_deb_tests)

    # The Voodoo LOD test includes the renderer it tests.
    add_executable(voodoo_lod_log2_tests vid_voodoo_lod_log2_test.c)
    target_include_directories(voodoo_lod_log2_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC AND (ARCH STREQUAL "i386" OR ARCH STREQUAL "x86_64"))
        target_compile_options(voodoo_lod_log2_tests PRIVATE "-msse2")
    endif()
    if(NOT MSVC)
        target_link_libraries(voodoo_lod_log2_tests PRIVATE m)
    endif()
    add_test(NAME Voodoo.LodLog2 COMMAND voodoo_lod_log2_tests)

    # Voodoo triangles through the interpreter, the recompiler and, with a Vulkan device, the GPU lane.
    add_executable(voodoo_draw_tests vid_voodoo_draw_test.c)
    if(NV4_TEST_VK_INCLUDE_DIR)
        target_sources(voodoo_draw_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/video/vid_voodoo_gpu.c
            ${PROJECT_SOURCE_DIR}/src/video/vid_voodoo_vk.c)
        target_compile_definitions(voodoo_draw_tests PRIVATE VOODOO_GPU_HAVE_VULKAN)
        target_include_directories(voodoo_draw_tests PRIVATE ${NV4_TEST_VK_INCLUDE_DIR})
    endif()
    target_include_directories(voodoo_draw_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC AND (ARCH STREQUAL "i386" OR ARCH STREQUAL "x86_64"))
        target_compile_options(voodoo_draw_tests PRIVATE "-msse2")
    endif()
    if(NOT MSVC)
        target_link_libraries(voodoo_draw_tests PRIVATE m)
    endif()
    add_test(NAME Voodoo.Draw COMMAND voodoo_draw_tests)
    set_tests_properties(Voodoo.Draw PROPERTIES TIMEOUT 300)

    # TMS34010 core: known-answer rows, coverage gate, and a boot test that
    # runs when TMS34010_TIGAGM names a TIGA graphics manager file.
    add_executable(tms34010_tests
        vid_tms34010_test.c
        ../../src/video/vid_tms34010.c
        ../../src/video/vid_tms34010_ops.c
    )
    target_include_directories(tms34010_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME TMS34010 COMMAND tms34010_tests)

    # The GB1024 test includes the board and RAMDAC sources it tests and
    # links the svga, VGA, VGA core and TMS34010 code they use.
    add_executable(gb1024_tests
        vid_gb1024_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
        ../../src/video/vid_tms34010.c
        ../../src/video/vid_tms34010_ops.c
    )
    target_include_directories(gb1024_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(gb1024_tests PRIVATE m)
    endif()
    add_test(NAME GB1024 COMMAND gb1024_tests)
    add_test(NAME GB1024.PlainVGA COMMAND gb1024_tests --plain-vga)
    # Row 9 hangs if the line callback never returns.
    set_tests_properties(GB1024 GB1024.PlainVGA PROPERTIES TIMEOUT 60)

    # The ET4000/W32 test includes the card and draws against a renderer of
    # its own, on the VGA core and on the old code.
    add_executable(et4000w32_tests
        vid_et4000w32_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
        ../../src/video/ramdac/vid_ramdac_att20c49x.c
        ../../src/video/ramdac/vid_ramdac_sdac.c
        ../../src/video/ramdac/vid_ramdac_stg1702.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
    )
    target_include_directories(et4000w32_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(et4000w32_tests PRIVATE m)
    endif()
    add_test(NAME ET4000W32 COMMAND et4000w32_tests)
    add_test(NAME ET4000W32.OldCore COMMAND et4000w32_tests legacy)
    set_tests_properties(ET4000W32 ET4000W32.OldCore PROPERTIES TIMEOUT 120)

    # The width of 24-bit pictures on the old core, card by card.
    add_executable(width24_tests
        vid_width24_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
        ../../src/video/vid_vga_ksc5601.c
        ../../src/video/vid_p9100.c
        ../../src/video/ramdac/vid_ramdac_bt481.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/ramdac/vid_ramdac_ibm_rgb528.c
        ../../src/video/ramdac/vid_ramdac_sc1148x.c
        ../../src/video/ramdac/vid_ramdac_sc1502x.c
        ../../src/video/ramdac/vid_ramdac_tkd8001.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
    )
    target_compile_definitions(width24_tests PRIVATE USE_XL24)
    target_include_directories(width24_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(width24_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Width24 COMMAND width24_tests)
    add_test(NAME Svga.Width24.OldCore COMMAND width24_tests legacy)
    set_tests_properties(Svga.Width24 Svga.Width24.OldCore PROPERTIES TIMEOUT 120)

    # The shared SVGA core against reference copies of itself.
    add_executable(svga_core_tests
        vid_svga_core_test.c
        vid_svga_core_stubs.c
        svga_ref/vid_svga_render_ref.c
        svga_ref/vid_svga_mem_ref.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(svga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(svga_core_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Core.Render COMMAND svga_core_tests --render)
    add_test(NAME Svga.Core.Memory COMMAND svga_core_tests --memory)
    add_test(NAME Svga.Core.IBM COMMAND svga_core_tests --ibm-vga)
    set_tests_properties(Svga.Core.Render Svga.Core.Memory PROPERTIES TIMEOUT 120)

    # The Compaq QVision's blitter in the planar mode 29h, against a model. Includes its source.
    add_executable(qvision_tests
        vid_compaq_qvision_test.c
        vid_svga_core_stubs.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(qvision_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(qvision_tests PRIVATE m)
    endif()
    add_test(NAME QVision.PlanarBlt COMMAND qvision_tests)

    # The renderers of the IBM RGB528, in the same way. Includes its source.
    add_executable(rgb528_tests
        vid_ramdac_ibm_rgb528_test.c
        vid_svga_core_stubs.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(rgb528_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(rgb528_tests PRIVATE m)
    endif()
    add_test(NAME Svga.Rgb528 COMMAND rgb528_tests)
    set_tests_properties(Svga.Rgb528 PROPERTIES TIMEOUT 120)


    # The Chips & Technologies 82C450, 82C451 and 82C452 on both VGA cores: the CPU's packed
    # chain 4 and the picture, which it leaves alone.
    add_executable(chips45x_tests
        vid_chips_45x_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(chips45x_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(chips45x_tests PRIVATE m)
    endif()
    add_test(NAME Chips45x COMMAND chips45x_tests)
    add_test(NAME Chips45x.OldCore COMMAND chips45x_tests legacy)
    set_tests_properties(Chips45x Chips45x.OldCore PROPERTIES TIMEOUT 120)

    # The C&T 65545/65548 on the old core: the picture's width, the interlaced pointer. Includes its source.
    add_executable(chips6554x_display_tests
        vid_chips_6554x_display_test.c
        vid_svga_core_stubs.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(chips6554x_display_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(chips6554x_display_tests PRIVATE m)
    endif()
    add_test(NAME Video.Chips6554xDisplay COMMAND chips6554x_display_tests)
    set_tests_properties(Video.Chips6554xDisplay PROPERTIES TIMEOUT 60)

    # The same for the Chips & Technologies 65550, 65554, 69000 and 69030.
    add_executable(chips69000_tests
        vid_chips_69000_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(chips69000_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(chips69000_tests PRIVATE m)
    endif()
    add_test(NAME Chips69000 COMMAND chips69000_tests)
    add_test(NAME Chips69000.OldCore COMMAND chips69000_tests legacy)
    set_tests_properties(Chips69000 Chips69000.OldCore PROPERTIES TIMEOUT 120)

    # The Cirrus Logic GD54xx cards on both VGA cores: every pixel format, the cursors, the video
    # window, GR0B's write modes against the manuals' data path, the blitter on one core and the other.
    add_executable(cl54xx_tests
        vid_cl54xx_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(cl54xx_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(cl54xx_tests PRIVATE m)
    endif()
    add_test(NAME CL54xx COMMAND cl54xx_tests)
    add_test(NAME CL54xx.OldCore COMMAND cl54xx_tests legacy)
    set_tests_properties(CL54xx CL54xx.OldCore PROPERTIES TIMEOUT 120)

    # The Trident TGUI cards on both VGA cores: every pixel format, the 9400CXi's paging mode and
    # DAC, the clocks, the cursor, the 9680's video window, the banks, the linear aperture, the blitter.
    add_executable(tgui_tests
        vid_tgui_test.c
        ../../src/video/ramdac/vid_ramdac_tkd8001.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(tgui_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(tgui_tests PRIVATE m)
    endif()
    add_test(NAME TGUI COMMAND tgui_tests)
    add_test(NAME TGUI.OldCore COMMAND tgui_tests legacy)
    set_tests_properties(TGUI TGUI.OldCore PROPERTIES TIMEOUT 120)

    # The S3 cards (86C911 to Trio64V2) on both VGA cores: 256 colours, every board's pixel
    # formats against the old code's raster, banks, the linear aperture, the engine's writes, the
    # pointers (S3's and the DACs'), CR33/CR42/CR5D/CR5E/CR43, the interrupt, the streams.
    add_executable(s3_core_tests
        vid_s3_core_test.c
        ../../src/video/ramdac/vid_ramdac_att20c49x.c
        ../../src/video/ramdac/vid_ramdac_att2xc498.c
        ../../src/video/ramdac/vid_ramdac_bt481.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/ramdac/vid_ramdac_ibm_rgb528.c
        ../../src/video/ramdac/vid_ramdac_mu9c1880.c
        ../../src/video/ramdac/vid_ramdac_sc1148x.c
        ../../src/video/ramdac/vid_ramdac_sc1502x.c
        ../../src/video/ramdac/vid_ramdac_sdac.c
        ../../src/video/ramdac/vid_ramdac_stg1702.c
        ../../src/video/ramdac/vid_ramdac_tvp3026.c
        ../../src/video/clockgen/vid_clockgen_av9194.c
        ../../src/video/clockgen/vid_clockgen_ch9204.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(s3_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(s3_core_tests PRIVATE m)
    endif()
    add_test(NAME S3.Core COMMAND s3_core_tests)
    add_test(NAME S3.Core.OldCore COMMAND s3_core_tests legacy)
    set_tests_properties(S3.Core S3.Core.OldCore PROPERTIES TIMEOUT 120)

    # The ATI Mach64 cards (GX to Rage XL) on the new VGA core: the accelerator CRTC's pixel
    # widths, offset and pitch, interlace and double scan, the border, the pointer, the writes the
    # picture must show, the counter, the palette and CRTC ports, the VGA side's ATI registers.
    add_executable(mach64_core_tests
        vid_ati_mach64_core_test.c
        ../../src/video/vid_ati_mach64_accel.c
        ../../src/video/vid_ati_mach64_3d.c
        ../../src/video/vid_ati_mach64_ragepro.c
        ../../src/video/vid_ati_mach64_idct.c
        ../../src/video/vid_ati_eeprom.c
        ../../src/video/ramdac/vid_ramdac_ati68860.c
        ../../src/video/ramdac/vid_ramdac_ati68875.c
        ../../src/video/clockgen/vid_clockgen_ics2595.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(mach64_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(mach64_core_tests PRIVATE m)
    endif()
    add_test(NAME Mach64.Core COMMAND mach64_core_tests)
    add_test(NAME Mach64.Core.OldCore COMMAND mach64_core_tests legacy)
    set_tests_properties(Mach64.Core Mach64.Core.OldCore PROPERTIES TIMEOUT 120)

    # The ATI Rage 128's display on the new VGA core: the extended CRTC's pixel widths, offset and
    # flips, tiled scanout, borders, blanking and the DAC, the pointer, interlace and double scan,
    # the raster registers, the engines' change marks, the palette and VGA mode. The rest of the
    # chip is stubbed in the test.
    if(RAGE128_TESTS)
        add_executable(rage128_core_tests
            vid_ati_rage128_core_test.c
            ../../src/video/vid_ati_rage128_display.c
            ../../src/video/vid_ati_rage128_vga.c
            ../../src/video/vid_ati_rage128_ov0.c
            ../../src/video/vid_svga.c
            ../../src/video/vid_svga_render.c
            ../../src/video/vid_vga_core.c
        )
        target_include_directories(rage128_core_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_SOURCE_DIR}/src/video
            ${PROJECT_BINARY_DIR}/src/include
        )
        if(NOT MSVC)
            target_link_libraries(rage128_core_tests PRIVATE m)
        endif()
        add_test(NAME Rage128.Core COMMAND rage128_core_tests)
        add_test(NAME Rage128.Core.OldCore COMMAND rage128_core_tests legacy)
        set_tests_properties(Rage128.Core Rage128.Core.OldCore PROPERTIES TIMEOUT 120)
    endif()

    # The ATI Mach8 and Mach32 cards on the new VGA core: banks, the 128 KB window, MEM_BNDRY, the
    # write protects, the line counter, the timing hook, the accelerator CRTC's timing, the interrupt.
    add_executable(mach32_core_tests
        vid_ati_mach8_core_test.c
        ../../src/video/vid_8514a.c
        ../../src/video/vid_ati_eeprom.c
        ../../src/video/ramdac/vid_ramdac_ati68860.c
        ../../src/video/ramdac/vid_ramdac_ati68875.c
        ../../src/video/clockgen/vid_clockgen_ics2494.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(mach32_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(mach32_core_tests PRIVATE m)
    endif()
    add_test(NAME Mach32.Core COMMAND mach32_core_tests)
    add_test(NAME Mach32.Core.OldCore COMMAND mach32_core_tests legacy)
    set_tests_properties(Mach32.Core Mach32.Core.OldCore PROPERTIES TIMEOUT 120)

    # The S3 ViRGE cards (ViRGE to Trio3D/2X) on the new VGA core: the pixel formats, CR43 bit 7,
    # the start and offset extensions, the streams processor and the video window, the pointer,
    # the banks and the linear aperture, the interrupt, the DACs, reset.
    add_executable(s3_virge_core_tests
        vid_s3_virge_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(s3_virge_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(s3_virge_core_tests PRIVATE m)
    endif()
    add_test(NAME S3.VirgeCore COMMAND s3_virge_core_tests)
    add_test(NAME S3.VirgeCore.OldCore COMMAND s3_virge_core_tests legacy)
    set_tests_properties(S3.VirgeCore S3.VirgeCore.OldCore PROPERTIES TIMEOUT 300)

    # The S3 Savage3D and Savage4 on the new VGA core: the BIOS's enhanced modes against the old
    # code, the Savage3D's two clocks a pixel, CR31/CR51/CR69 start bits, CR51 5:4, CR5D-CR5F, the
    # PLL (SR29 bit 4), the primary stream (MM81C0-81C8 linear and tiled, PBS), the pointer, the
    # secondary stream, the engines' marks, the retrace interrupt, status word 2, the mono ports,
    # the window and the linear aperture with their bus time.
    add_executable(savage_core_tests
        vid_s3_savage_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(savage_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(savage_core_tests PRIVATE m)
    endif()
    add_test(NAME S3.SavageCore COMMAND savage_core_tests)
    add_test(NAME S3.SavageCore.OldCore COMMAND savage_core_tests legacy)
    set_tests_properties(S3.SavageCore S3.SavageCore.OldCore PROPERTIES TIMEOUT 300)

    # The Matrox cards on the new VGA core: the Millennium, Mystique, Mystique 220, Millennium II, G100 and
    # G200 (Power Graphic modes against the old code and the memory, start and offset, CRTCEXT, vertical and
    # horizontal zoom, interlace, gamma, both kinds of pointer, the G200's scaler, STATUS and INTA, the
    # registers' ports, mode 13h) and the Atlas and Athena boards (also the auxiliary registers, HR256, the
    # line compare, the VRAM window, the Bt485's and TVP3020's cursors).
    add_executable(mga_core_tests
        vid_mga_core_test.c
        ../../src/video/vid_mga_g200_3d.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/ramdac/vid_ramdac_tvp3020.c
        ../../src/video/ramdac/vid_ramdac_tvp3026.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(mga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(mga_core_tests PRIVATE m)
    endif()
    add_test(NAME MGA.VgaCore COMMAND mga_core_tests)
    add_test(NAME MGA.VgaCore.OldCore COMMAND mga_core_tests legacy)
    set_tests_properties(MGA.VgaCore MGA.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Impression Plus and NEC's PC-9821A-E11: the same file's Athena tests on vid_mga_impression.c.
    add_executable(mga_impression_core_tests
        vid_mga_impression_core_test.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/ramdac/vid_ramdac_tvp3026.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(mga_impression_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(mga_impression_core_tests PRIVATE m)
    endif()
    add_test(NAME MGA.ImpressionCore COMMAND mga_impression_core_tests)
    add_test(NAME MGA.ImpressionCore.OldCore COMMAND mga_impression_core_tests legacy)
    set_tests_properties(MGA.ImpressionCore MGA.ImpressionCore.OldCore PROPERTIES TIMEOUT 300)

    # The Alliance ProMotion cards (6410, 6422, AT3D, the Voodoo Rush's AT25) on the new VGA core:
    # the extended modes against the old code and the memory, CR1A-CR1D, the clocks, the pointer,
    # banks and sizing, the marks (the Rush's 3D chip included), the interrupt, the 20C498.
    add_executable(alliance_core_tests
        vid_alliance_core_test.c
        ../../src/video/ramdac/vid_ramdac_att2xc498.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(alliance_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(alliance_core_tests PRIVATE m)
    endif()
    add_test(NAME Alliance.Core COMMAND alliance_core_tests)
    add_test(NAME Alliance.Core.OldCore COMMAND alliance_core_tests legacy)
    set_tests_properties(Alliance.Core Alliance.Core.OldCore PROPERTIES TIMEOUT 300)

    # The Rendition Verite boards' display (V1000 with its Bt485, V2200) on the VGA core against
    # a twin on the old code and a model of the memory: VGA modes, the native CRTC at every depth,
    # the V2x00's PLL, the cursors, CRTCStatus, VRAM writes. The RISC is a stand-in in the test.
    add_executable(verite_vga_core_tests
        vid_verite_core_test.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(verite_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(verite_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME Verite.VgaCore COMMAND verite_vga_core_tests)
    add_test(NAME Verite.VgaCore.OldCore COMMAND verite_vga_core_tests legacy)
    set_tests_properties(Verite.VgaCore Verite.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Oak Spitfire's video windows and their colour keys (vid_oak_spitfire_video.c).
    add_executable(spitfire_video_tests
        vid_oak_spitfire_video_test.c
        vid_oak_spitfire_video_stubs.c
    )
    target_include_directories(spitfire_video_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME OakSpitfire.VideoWindows COMMAND spitfire_video_tests)

    # The Oak Warp 5's 3D engine (vid_oak_spitfire_3d.c), with an edge list of its driver's.
    add_executable(spitfire_3d_tests
        vid_oak_spitfire_3d_test.c
        ${PROJECT_SOURCE_DIR}/src/video/vid_oak_spitfire_3d.c
    )
    target_include_directories(spitfire_3d_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME OakSpitfire.Engine3D COMMAND spitfire_3d_tests)

    # The IGS CyberPro 2000/2010 on the new VGA core (vid_igs_cyberpro.c's core path); "legacy" puts them on the old.
    add_executable(cyberpro_vga_core_tests
        vid_igs_cyberpro_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(cyberpro_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(cyberpro_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME CyberPro.VgaCore COMMAND cyberpro_vga_core_tests)
    add_test(NAME CyberPro.VgaCore.OldCore COMMAND cyberpro_vga_core_tests legacy)
    set_tests_properties(CyberPro.VgaCore CyberPro.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Intel i740 on the new VGA core (vid_intel_i740.c's core path); "legacy" puts it on the old.
    add_executable(i740_vga_core_tests
        vid_intel_i740_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(i740_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(i740_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME I740.VgaCore COMMAND i740_vga_core_tests)
    add_test(NAME I740.VgaCore.OldCore COMMAND i740_vga_core_tests legacy)
    set_tests_properties(I740.VgaCore I740.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Number Nine Imagine 128 family on the new VGA core (vid_n9_i128.c's core path); "legacy" puts it on the old.
    add_executable(n9_i128_vga_core_tests
        vid_n9_i128_core_test.c
        ../../src/video/vid_n9_i128_3d.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
        ../../src/video/ramdac/vid_ramdac_ibm_rgb528.c
        ../../src/video/ramdac/vid_ramdac_tvp3020.c
    )
    target_include_directories(n9_i128_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(n9_i128_vga_core_tests PRIVATE m)
        target_compile_options(n9_i128_vga_core_tests PRIVATE -ffp-contract=off)
    endif()
    add_test(NAME N9I128.VgaCore COMMAND n9_i128_vga_core_tests)
    add_test(NAME N9I128.VgaCore.OldCore COMMAND n9_i128_vga_core_tests legacy)
    set_tests_properties(N9I128.VgaCore N9I128.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The 3Dlabs Permedia 2 on the new VGA core (vid_permedia2.c's core path); "legacy" puts it on the old.
    add_executable(permedia2_vga_core_tests
        vid_permedia2_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(permedia2_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(permedia2_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME Permedia2.VgaCore COMMAND permedia2_vga_core_tests)
    add_test(NAME Permedia2.VgaCore.OldCore COMMAND permedia2_vga_core_tests legacy)
    set_tests_properties(Permedia2.VgaCore Permedia2.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The 3dfx Voodoo Banshee and Voodoo3 on the new VGA core (vid_voodoo_banshee.c's core path); "legacy" the old.
    add_executable(banshee_vga_core_tests
        vid_voodoo_banshee_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(banshee_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(banshee_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME Banshee.VgaCore COMMAND banshee_vga_core_tests)
    add_test(NAME Banshee.VgaCore.OldCore COMMAND banshee_vga_core_tests legacy)
    set_tests_properties(Banshee.VgaCore Banshee.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The TV tuner module's frequencies (vid_tvtuner.c).
    add_executable(tvtuner_tests vid_tvtuner_test.c)
    target_include_directories(tvtuner_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME TvTuner.Frequencies COMMAND tvtuner_tests)

    # The SAA7110A decoder and an empty channel's snow (vid_tv_i2c.c).
    add_executable(saa7110_tests vid_saa7110_test.c)
    target_include_directories(saa7110_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT WIN32)
        target_link_libraries(saa7110_tests PRIVATE m)
    endif()
    add_test(NAME Saa7110.Decoder COMMAND saa7110_tests)

    # The TV cards' channel plans and channel list (vid_tvchan.c).
    add_executable(tvchan_tests vid_tvchan_test.c)
    target_include_directories(tvchan_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME TvChan.Plans COMMAND tvchan_tests)

    # The Bt848 family's field timing (vid_bt848.c).
    add_executable(bt848_tests vid_bt848_test.c)
    target_include_directories(bt848_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(bt848_tests PRIVATE m)
    endif()
    add_test(NAME Bt848.FieldTiming COMMAND bt848_tests)

    # The VPX 3225D's output lines (vid_vpx3225.c).
    add_executable(vpx3225_tests vid_vpx3225_test.c)
    target_include_directories(vpx3225_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Vpx3225.Lines COMMAND vpx3225_tests)

    # The IBM XGA with the new VGA core (vid_xga.c's INMOS card and its core path); "legacy" the old.
    add_executable(xga_vga_core_tests
        vid_xga_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(xga_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(xga_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME XGA.VgaCore COMMAND xga_vga_core_tests)
    add_test(NAME XGA.VgaCore.OldCore COMMAND xga_vga_core_tests legacy)
    set_tests_properties(XGA.VgaCore XGA.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Cirrus Logic Laguna on the new VGA core (vid_cl_gd546x.c's core path); "legacy" puts it on the old.
    add_executable(laguna_vga_core_tests
        vid_cirrus_laguna_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(laguna_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(laguna_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME Laguna.VgaCore COMMAND laguna_vga_core_tests)
    add_test(NAME Laguna.VgaCore.OldCore COMMAND laguna_vga_core_tests legacy)
    set_tests_properties(Laguna.VgaCore Laguna.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The NVIDIA RIVA TNT/TNT2/GeForce 256 on the new VGA core (nv4_vga_core.c); "legacy" puts them on the old.
    add_executable(nv_vga_core_tests
        vid_nv_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(nv_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(nv_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME NV.VgaCore COMMAND nv_vga_core_tests)
    add_test(NAME NV.VgaCore.OldCore COMMAND nv_vga_core_tests legacy)
    set_tests_properties(NV.VgaCore NV.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The NVIDIA RIVA 128 / 128 ZX on the new VGA core (nv3_vga_core.c).
    add_executable(nv3_vga_core_tests
        vid_nv3_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(nv3_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(nv3_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME NV3.VgaCore COMMAND nv3_vga_core_tests)
    set_tests_properties(NV3.VgaCore PROPERTIES TIMEOUT 300)

    # The NVIDIA NV1 / STG2000 on the new VGA core (nv1_core.c).
    add_executable(nv1_vga_core_tests
        vid_nv1_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(nv1_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(nv1_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME NV1.VgaCore COMMAND nv1_vga_core_tests)
    set_tests_properties(NV1.VgaCore PROPERTIES TIMEOUT 300)

    # The NV1's DMA against the bus master bit of its PCI command (nv1_engine.c, nv1_audio.c).
    add_executable(nv1_busmaster_tests nv1_busmaster_test.c)
    target_include_directories(nv1_busmaster_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video/nv/nv1
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(nv1_busmaster_tests PRIVATE m)
    endif()
    add_test(NAME NV1.BusMaster COMMAND nv1_busmaster_tests)

    # The NV1's Saturn controller ports (nv1_saturn.c): the hat as the pad's directions.
    add_executable(nv1_saturn_tests nv1_saturn_test.c)
    target_include_directories(nv1_saturn_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME NV1.Saturn COMMAND nv1_saturn_tests)

    # The Intel 810/815 graphics on the new VGA core (vid_intel_i81x.c's core path); "legacy" puts it on the old.
    add_executable(i81x_vga_core_tests
        vid_intel_i81x_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(i81x_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(i81x_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME I81x.VgaCore COMMAND i81x_vga_core_tests)
    add_test(NAME I81x.VgaCore.OldCore COMMAND i81x_vga_core_tests legacy)
    set_tests_properties(I81x.VgaCore I81x.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Banshee/Voodoo3 2D engine's stretch, linear and tiled.
    add_executable(banshee_blitter_tests vid_voodoo_banshee_blitter_test.c)
    target_include_directories(banshee_blitter_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Banshee.Blitter COMMAND banshee_blitter_tests)

    # The Intel 810/815 3D engine's key instruction and mip levels.
    add_executable(i81x_3d_tests vid_intel_i81x_3d_test.c)
    target_include_directories(i81x_3d_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/include ${PROJECT_BINARY_DIR}/src/include)
    if(NOT MSVC)
        target_link_libraries(i81x_3d_tests PRIVATE m)
    endif()
    add_test(NAME I81x.3D COMMAND i81x_3d_tests)

    # The SiS 6326, 530 and 5597 VGA on the new core.
    add_executable(sis6326_vga_core_tests
        vid_sis6326_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
    )
    target_include_directories(sis6326_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(sis6326_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME SiS6326.VgaCore COMMAND sis6326_vga_core_tests)
    add_test(NAME SiS6326.VgaCore.OldCore COMMAND sis6326_vga_core_tests legacy)
    set_tests_properties(SiS6326.VgaCore SiS6326.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Weitek Power 9100 cards on the new core.
    add_executable(p9100_vga_core_tests
        vid_p9100_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
        ../../src/video/ramdac/vid_ramdac_ibm_rgb528.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
    )
    target_include_directories(p9100_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(p9100_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME P9100.VgaCore COMMAND p9100_vga_core_tests)
    add_test(NAME P9100.VgaCore.OldCore COMMAND p9100_vga_core_tests legacy)
    set_tests_properties(P9100.VgaCore P9100.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The NeoMagic MagicGraph 128ZV on the new core.
    add_executable(neomagic_vga_core_tests
        vid_neomagic_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
        ../../src/video/vid_dstn.c
    )
    target_include_directories(neomagic_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(neomagic_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME NeoMagic.VgaCore COMMAND neomagic_vga_core_tests)
    add_test(NAME NeoMagic.VgaCore.OldCore COMMAND neomagic_vga_core_tests legacy)
    set_tests_properties(NeoMagic.VgaCore NeoMagic.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Western Digital WD90C31A and WD90C33 on the new core.
    add_executable(wd90c3x_vga_core_tests
        vid_wd90c3x_core_test.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
        ../../src/video/ramdac/vid_ramdac_att20c49x.c
        ../../src/video/ramdac/vid_ramdac_mu9c1880.c
        ../../src/video/ramdac/vid_ramdac_sc1148x.c
        ../../src/video/ramdac/vid_ramdac_sc1502x.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
        ../../src/video/clockgen/vid_clockgen_ics90c64a.c
    )
    target_include_directories(wd90c3x_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(wd90c3x_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME WD90C3x.VgaCore COMMAND wd90c3x_vga_core_tests)
    add_test(NAME WD90C3x.VgaCore.OldCore COMMAND wd90c3x_vga_core_tests legacy)
    set_tests_properties(WD90C3x.VgaCore WD90C3x.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # The Weitek Power 9000 (Diamond Viper VLB) on the new core.
    add_executable(p9000_vga_core_tests
        vid_p9000_core_test.c
        ../../src/video/vid_p9100.c
        ../../src/video/vid_svga.c
        ../../src/video/vid_svga_render.c
        ../../src/video/vid_vga.c
        ../../src/video/vid_vga_core.c
        ../../src/video/ramdac/vid_ramdac_bt48x.c
        ../../src/video/ramdac/vid_ramdac_sc1148x.c
        ../../src/video/ramdac/vid_ramdac_sc1502x.c
        ../../src/video/ramdac/vid_ramdac_ibm_rgb528.c
        ../../src/video/clockgen/vid_clockgen_icd2061.c
    )
    target_include_directories(p9000_vga_core_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_SOURCE_DIR}/src/video
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT MSVC)
        target_link_libraries(p9000_vga_core_tests PRIVATE m)
    endif()
    add_test(NAME P9000.VgaCore COMMAND p9000_vga_core_tests)
    add_test(NAME P9000.VgaCore.OldCore COMMAND p9000_vga_core_tests legacy)
    set_tests_properties(P9000.VgaCore P9000.VgaCore.OldCore PROPERTIES TIMEOUT 300)

    # Off by default: Rage128.JitHost runs for 20 minutes, and Rage128.GpuKernels
    # takes all the memory of a host whose Vulkan driver is a software one.
    if(RAGE128_TESTS)
        add_subdirectory(rage128)
    endif()
endif()

# It needs no benchmark library, so a test build can make it too, on request.
add_executable(svga_render_benchmark EXCLUDE_FROM_ALL
    vid_svga_render_benchmark.c
    vid_svga_core_stubs.c
    svga_ref/vid_svga_render_ref.c
    svga_ref/vid_svga_mem_ref.c
    ../../src/video/vid_svga.c
    ../../src/video/vid_svga_render.c
    ../../src/video/vid_vga_core.c
)
target_include_directories(svga_render_benchmark PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
# Equal code must take equal time, wherever the linker puts it.
target_compile_options(svga_render_benchmark PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-falign-functions=64;-falign-loops=64>
)
if(NOT MSVC)
    target_link_libraries(svga_render_benchmark PRIVATE m)
endif()
if(BUILD_BENCHMARKS)
    set_target_properties(svga_render_benchmark PROPERTIES EXCLUDE_FROM_ALL OFF)
endif()
