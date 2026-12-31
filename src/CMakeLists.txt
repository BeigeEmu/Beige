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
#          dob205
#
#          Copyright 2020-2022 David Hrdlička.
#          Copyright 2021      dob205.
#          Copyright 2024-2026 Jasmine Iwanek.
#

if(NOT CMAKE_TOP_LEVEL_PROCESSED)
    message(FATAL_ERROR "Incorrect source directory specified. Delete your build directory and retry with the top-level directory instead")
endif()

if(APPLE)
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()

add_executable(Beige
    beige.c
    runctl.c
    debug_cmd.c
    config.c
    timer.c
    io.c
    acpi.c
    apm.c
    dma.c
    ddma.c
    nmi.c
    pci_dummy.c
    pic.c
    pit.c
    pit_exact.c
    pit_fast.c
    port_6x.c
    port_92.c
    ppi.c
    pci.c
    hwreport.c
    hostspeed.c
    hostspeed_estimate.c
    eisa.c
    mca.c
    # Beige: of upstream's USB stack only the device core and the hub
    # (usb_dev.c, usb_hub.c, on our bus through src/usb/usb_devbridge.c); its
    # controllers and other devices (usb.c, usb_hid.c ...) are removed, and
    # sync-upstream.yml keeps them so.  usb_device and the rest of usb.h are
    # src/usb/usb_chipset.c over our controllers.
    usb_legacy.c
    usb_dev.c
    usb_hub.c
    device.c
    upi42.c
    nvr.c
    nvr_at.c
    nvr_ps2.c
    indicator.c
    media.c
)

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    add_compile_definitions(_FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE=1 _LARGEFILE64_SOURCE=1)
endif()

if(CPPTHREADS)
    target_sources(Beige PRIVATE thread.cpp)
endif()

if(GDBSTUB)
    add_compile_definitions(USE_GDBSTUB)
    target_sources(Beige PRIVATE gdbstub.c)
endif()

if(AUTOMATION)
    add_compile_definitions(USE_AUTOMATION)
    target_sources(Beige PRIVATE automation.c)
    if(WIN32)
        target_link_libraries(Beige ws2_32)
    endif()
endif()

if(RELEASE)
    add_compile_definitions(RELEASE_BUILD)
endif()

if(DYNAREC)
    add_compile_definitions(USE_DYNAREC)
endif()

if(DISCORD)
    add_compile_definitions(DISCORD)
endif()

if(SCREENSHOT_MODE)
    add_compile_definitions(SCREENSHOT_MODE)
endif()

if(VNC)
    find_package(LibVNCServer)
    if(LibVNCServer_FOUND)
        add_compile_definitions(USE_VNC)
        add_library(vnc OBJECT
            vnc.c
            vnc_keymap.c
        )
        target_link_libraries(Beige vnc LibVNCServer::vncserver)
        if(WIN32)
            target_link_libraries(Beige ws2_32)
        endif()
    endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    if(VFIO)
        include(CheckIncludeFile)
        check_include_file("linux/vfio.h" VFIO_AVAILABLE)
        if(VFIO_AVAILABLE)
            add_compile_definitions(USE_VFIO)
        endif()
    endif()
endif()

if(INSTRUMENT)
    add_compile_definitions(USE_INSTRUMENT)
endif()

set_target_properties(Beige PROPERTIES OUTPUT_NAME "Beige")

# Beige: a build number that goes up with every successful build
# (cmake/NextBuildNumber.cmake), counted in .build-number at the repository
# root and shown in the title bar with the commit (or, in a release, the
# version).
set(NEXT_BUILD_FILE   ${PROJECT_SOURCE_DIR}/.build-number)
set(NEXT_BUILD_HEADER ${PROJECT_BINARY_DIR}/src/include/beige/next_build.h)
add_custom_target(next_build_number
    COMMAND ${CMAKE_COMMAND} -DMODE=pre -DFILE=${NEXT_BUILD_FILE} -DOUT=${NEXT_BUILD_HEADER}
            -DSRC=${PROJECT_SOURCE_DIR} -DVERSION=${CMAKE_PROJECT_VERSION}
            -P ${PROJECT_SOURCE_DIR}/cmake/NextBuildNumber.cmake
    BYPRODUCTS ${NEXT_BUILD_HEADER}
    VERBATIM
)
add_dependencies(Beige next_build_number)
target_sources(Beige PRIVATE next_build.c)
add_custom_command(TARGET Beige POST_BUILD
    COMMAND ${CMAKE_COMMAND} -DMODE=post -DFILE=${NEXT_BUILD_FILE} -DOUT=${NEXT_BUILD_HEADER}
            -P ${PROJECT_SOURCE_DIR}/cmake/NextBuildNumber.cmake
    VERBATIM
)

target_link_libraries(Beige
    cpu
    char
    chipset
    mch
    dev
    mem
    fdd
    game
    cdrom
    rdisk
    mo
    md
    hdd
    net
    print
    scsi
    sio
    snd
    mdsx_dll
    utils
    vid
    voodoo
    plat
    plat_common
    ui
)

if(HAIKU)
    target_link_libraries(Beige be)
endif()

if(STATIC_BUILD)
    if(MINGW OR UNIX)
        target_link_options(Beige PRIVATE "-static")
        set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
    endif()

    if(MINGW AND NOT $ENV{MSYSTEM} MATCHES "MINGW")
        target_link_libraries(Beige ucrt)
    endif()
endif()

if(APPLE)
    # Force using the newest library if it's installed by homebrew
    set(CMAKE_FIND_FRAMEWORK LAST)

    # setting our compilation target to macOS 10.15 Catalina (Qt 6)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15")
endif()

find_package(Freetype REQUIRED)
include_directories(${FREETYPE_INCLUDE_DIRS})
if(FREETYPE_INCLUDE_DIR_ft2build)
    include_directories(${FREETYPE_INCLUDE_DIR_ft2build})
endif()
if(APPLE)
    # Freetype is dynamically loaded by the emulator, however, we link it
    # on macOS so it gets copied to the bundle by the installation process
    target_link_libraries(Beige Freetype::Freetype)
endif()

find_package(PNG REQUIRED)
include_directories(${PNG_INCLUDE_DIRS})
target_link_libraries(Beige PNG::PNG)

configure_file(include/beige/version.h.in include/beige/version.h @ONLY)
include_directories(${CMAKE_CURRENT_BINARY_DIR}/include)

include_directories(include)
if(DYNAREC)
    include_directories(cpu codegen)
else()
    include_directories(cpu)
endif()

# Ninja starts equally deep objects in directory order. Keep the directories with
# the slowest files first, so that none of those hold up the end of the build.
add_subdirectory(cpu)
if(DYNAREC)
    add_subdirectory(codegen)
endif()

if(MINITRACE)
    add_compile_definitions(MTR_ENABLED)
    add_library(minitrace OBJECT minitrace/minitrace.c)
    target_link_libraries(Beige minitrace)
endif()

add_subdirectory(video)
add_subdirectory(osd)
add_subdirectory(sound)

if((WIN32 AND WINDOWS_PORTABLE_INSTALL) OR (APPLE AND CMAKE_MACOSX_BUNDLE))
    # Copy the binary to the root of the install prefix on Windows and macOS
    install(TARGETS Beige DESTINATION ".")
else()
    # Copy the binary to the `bin` folder.
    install(TARGETS Beige)
endif()

if(APPLE AND CMAKE_MACOSX_BUNDLE)
    # Ghostscript is dynamically loaded by the emulator. MacPorts and Homebrew
    # both build it with --disable-compile-inits, so libgs looks for its
    # PostScript resources at an absolute path from the build machine. Copy the
    # resources to the bundle; prt_ps.c points Ghostscript at them at runtime.
    find_library(GHOSTSCRIPT_LIBRARY NAMES gs)
    if(GHOSTSCRIPT_LIBRARY)
        # Resolve symlinks (Homebrew links into the Cellar), then go from lib/ to the prefix
        get_filename_component(GHOSTSCRIPT_REALPATH "${GHOSTSCRIPT_LIBRARY}" REALPATH)
        get_filename_component(GHOSTSCRIPT_PREFIX "${GHOSTSCRIPT_REALPATH}/../.." ABSOLUTE)

        # The data directory is versioned or unversioned depending on the package
        file(GLOB GHOSTSCRIPT_INIT
            "${GHOSTSCRIPT_PREFIX}/share/ghostscript/*/Resource/Init/gs_init.ps"
            "${GHOSTSCRIPT_PREFIX}/share/ghostscript/Resource/Init/gs_init.ps")

        if(GHOSTSCRIPT_INIT)
            list(GET GHOSTSCRIPT_INIT 0 GHOSTSCRIPT_INIT)
            get_filename_component(GHOSTSCRIPT_DATA_DIR "${GHOSTSCRIPT_INIT}/../../.." ABSOLUTE)
            message(STATUS "Ghostscript resources: ${GHOSTSCRIPT_DATA_DIR}")

            foreach(GHOSTSCRIPT_SUBDIR Resource lib iccprofiles)
                if(EXISTS "${GHOSTSCRIPT_DATA_DIR}/${GHOSTSCRIPT_SUBDIR}")
                    install(DIRECTORY "${GHOSTSCRIPT_DATA_DIR}/${GHOSTSCRIPT_SUBDIR}"
                        DESTINATION "Beige.app/Contents/Resources/ghostscript"
                        COMPONENT Runtime)
                endif()
            endforeach()
        else()
            message(WARNING "Ghostscript resources not found under ${GHOSTSCRIPT_PREFIX}; "
                            "PostScript to PDF conversion will not work in the app bundle")
        endif()
    endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES "Linux")
    include(GNUInstallDirs)

    set(ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/unix/assets")

    # Icons
    foreach(ICON_SIZE 16 20 24 32 40 48 64 72 128 256)
        install(FILES "${ASSETS_DIR}/${ICON_SIZE}x${ICON_SIZE}/net.beige.Beige.png"
            DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${ICON_SIZE}x${ICON_SIZE}/apps")
    endforeach()

    # Desktop entry
    install(FILES "${ASSETS_DIR}/net.beige.Beige.desktop"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/applications")

    # AppStream metadata
    install(FILES "${ASSETS_DIR}/net.beige.Beige.metainfo.xml"
        DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/metainfo")

    # Beige: the udev rule that lets the desktop user open USB devices
    # for host passthrough (udev reads lib/udev/rules.d, never lib64; under
    # the /usr prefix packages use -- udev ignores /usr/local).
    install(FILES "${ASSETS_DIR}/70-beige-usb-passthrough.rules"
        DESTINATION "lib/udev/rules.d")

    # VFIO device preparation helper, and its polkit policy translated from the UI's .po files
    if(VFIO AND VFIO_AVAILABLE)
        install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/device/vfio-setup.sh"
            DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/beige" RENAME vfio-setup)

        set(VFIO_POLICY "${CMAKE_CURRENT_BINARY_DIR}/net.beige.Beige.vfio-setup.policy")
        file(GLOB VFIO_POLICY_PO "${CMAKE_CURRENT_SOURCE_DIR}/qt/languages/*.po")
        add_custom_command(OUTPUT "${VFIO_POLICY}"
            COMMAND "${CMAKE_COMMAND}" "-DIN=${ASSETS_DIR}/net.beige.Beige.vfio-setup.policy.in"
                    "-DOUT=${VFIO_POLICY}" "-DPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}/qt/languages"
                    "-DHELPER=${CMAKE_INSTALL_FULL_LIBEXECDIR}/beige/vfio-setup"
                    -P "${PROJECT_SOURCE_DIR}/cmake/PolkitPolicy.cmake"
            DEPENDS "${ASSETS_DIR}/net.beige.Beige.vfio-setup.policy.in" ${VFIO_POLICY_PO}
                    "${PROJECT_SOURCE_DIR}/cmake/PolkitPolicy.cmake"
            COMMENT "Generating the VFIO polkit policy")
        add_custom_target(vfio-policy ALL DEPENDS "${VFIO_POLICY}")
        # polkit only reads policies from its own directory, usually under /usr.
        install(FILES "${VFIO_POLICY}" DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/polkit-1/actions")
    endif()
endif()


# Install our dependencies if using vcpkg
if(VCPKG_TOOLCHAIN AND (NOT WIN32 OR WINDOWS_PORTABLE_INSTALL))
    x_vcpkg_install_local_dependencies(TARGETS Beige DESTINATION ".")
endif()


# Install other dependencies
if(WIN32 AND WINDOWS_PORTABLE_INSTALL)
    install(CODE "
        include(BundleUtilities)
        get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
        fixup_bundle(\"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/$<TARGET_FILE_NAME:Beige>\" \"\" \"\")"
    COMPONENT Runtime)
elseif(APPLE AND NOT QT)
    install(CODE "
        include(BundleUtilities)
        get_filename_component(CMAKE_INSTALL_PREFIX_ABSOLUTE \${CMAKE_INSTALL_PREFIX} ABSOLUTE)
        fixup_bundle(\"\${CMAKE_INSTALL_PREFIX_ABSOLUTE}/Beige.app\" \"\" \"\")"
    COMPONENT Runtime)
endif()

# Install the PDB file on Windows builds
if(WINDOWS_PORTABLE_INSTALL)
    set(PDB_INSTALL_DESTINATION ".")
else()
    set(PDB_INSTALL_DESTINATION "bin")
endif()
if(MSVC)
    # CMake fully supports PDB files on MSVC-compatible compilers
    install(FILES $<TARGET_PDB_FILE:Beige>
        CONFIGURATIONS Debug RelWithDebInfo
        DESTINATION "${PDB_INSTALL_DESTINATION}")
elseif(WIN32)
    # Other compilers/linkers (such as Clang in GCC-compatible mode) also
    # emit PDB files when targeting Windows, however, CMake only supports
    # the relevant properties with MSVC and clones. Try to install
    # the PDB file assuming it's in the same path as the EXE.
    install(FILES "$<TARGET_FILE_DIR:Beige>/$<TARGET_FILE_BASE_NAME:Beige>.pdb"
        CONFIGURATIONS Debug RelWithDebInfo
        DESTINATION "${PDB_INSTALL_DESTINATION}"
        OPTIONAL)
endif()


add_subdirectory(cdrom)
add_subdirectory(char)
add_subdirectory(chipset)
add_subdirectory(device)
add_subdirectory(disk)
add_subdirectory(floppy)
add_subdirectory(game)
add_subdirectory(machine)
add_subdirectory(mem)
add_subdirectory(network)
add_subdirectory(printer)
add_subdirectory(sio)
add_subdirectory(scsi)
add_subdirectory(utils)

if (APPLE)
    add_subdirectory(mac)
endif()

add_subdirectory(plat)

# Beige: BIOS identification and beigebios-scan (the BIOS tester's scanner).
if(BEIGE_BUILD_BIOS_TESTER)
    add_subdirectory(bios_id)
endif()

if (HAIKU_NATIVE)
    # Unlike the SDL UI, the native Haiku UI has the VM manager and the
    # settings-only mode, so it does not define USE_SDL_UI.
    add_subdirectory(haiku)
elseif (QT)
    add_subdirectory(qt)
else()
    add_compile_definitions(USE_SDL_UI)
    add_subdirectory(sdl)
endif()

if(HAIKU)
    # The application's resources, for every UI: its signature and the
    # Beige icon as a vector icon (haiku/Beige.rdef, made from the 32x32 PNG
    # by haiku/png2hvif.py). rc compiles them, xres adds them to the binary
    # and mimeset updates its attributes, so Tracker and the Deskbar show
    # the icon. Each UI has its own signature, so both can be installed.
    if(HAIKU_NATIVE)
        set(HAIKU_SIGNATURE application/x-vnd.Beige)
    elseif(QT)
        set(HAIKU_SIGNATURE application/x-vnd.Beige-Qt)
    else()
        set(HAIKU_SIGNATURE application/x-vnd.Beige-SDL)
    endif()
    find_program(HAIKU_RC rc REQUIRED)
    find_program(HAIKU_XRES xres REQUIRED)
    find_program(HAIKU_MIMESET mimeset REQUIRED)
    set(HAIKU_SIGNATURE_RDEF ${CMAKE_CURRENT_BINARY_DIR}/Beige-signature.rdef)
    set(HAIKU_RSRC ${CMAKE_CURRENT_BINARY_DIR}/Beige.rsrc)
    file(GENERATE OUTPUT ${HAIKU_SIGNATURE_RDEF}
        CONTENT "resource app_signature \"${HAIKU_SIGNATURE}\";
")
    add_custom_command(OUTPUT ${HAIKU_RSRC}
        COMMAND ${HAIKU_RC} -o ${HAIKU_RSRC} ${HAIKU_SIGNATURE_RDEF} ${CMAKE_CURRENT_SOURCE_DIR}/haiku/Beige.rdef
        DEPENDS ${HAIKU_SIGNATURE_RDEF} ${CMAKE_CURRENT_SOURCE_DIR}/haiku/Beige.rdef
        COMMENT "Compiling the Haiku resources")
    add_custom_target(haiku_resources DEPENDS ${HAIKU_RSRC})
    add_dependencies(Beige haiku_resources)
    add_custom_command(TARGET Beige POST_BUILD
        COMMAND ${HAIKU_XRES} -o $<TARGET_FILE:Beige> ${HAIKU_RSRC}
        COMMAND ${HAIKU_MIMESET} -f $<TARGET_FILE:Beige>
        COMMENT "Adding the icon to Beige")
endif()

if(CMAKE_SYSTEM_NAME MATCHES "NetBSD")
    add_custom_command(TARGET Beige POST_BUILD COMMAND paxctl ARGS +m $<TARGET_FILE:Beige> COMMENT "Disable PaX MPROTECT")
endif()

if(AUTOMATION)
    # Frames sent over the automation connection are zstd-compressed. libchdr
    # (CD images) already needs the system zstd, found by the same module.
    if(NOT TARGET zstd::zstd)
        list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cdrom/libchdr/cmake")
        find_package(zstd MODULE REQUIRED)
    endif()
    target_link_libraries(Beige zstd::zstd)
endif()
