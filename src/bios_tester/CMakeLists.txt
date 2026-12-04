#
# Beige    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the Beige distribution.
#
#          CMake build script: BeigeBIOS.exe, the BIOS tester's window.
#          Added from src/qt/CMakeLists.txt, so Qt's imported targets are
#          visible here. It links bios_id and starts Beige.exe (beside it)
#          for each boot.
#

add_executable(BeigeBIOS WIN32
    main.cpp
    bt_batch.cpp
    bt_batch.h
    bt_hardware.cpp
    bt_hardware.h
    bt_mainwindow.cpp
    bt_mainwindow.h
    bt_runner.cpp
    bt_runner.h
)
set_target_properties(BeigeBIOS PROPERTIES AUTOMOC ON WIN32_EXECUTABLE ON)
target_link_libraries(BeigeBIOS PRIVATE bios_id Qt${QT_MAJOR}::Widgets Qt${QT_MAJOR}::Gui Qt${QT_MAJOR}::Network)

if(WIN32 AND STATIC_BUILD)
    target_link_options(BeigeBIOS PRIVATE -static)
    if(TARGET Qt${QT_MAJOR}::QModernWindowsStylePlugin)
        set(BT_STYLE_PLUGIN Qt${QT_MAJOR}::QModernWindowsStylePlugin)
    else()
        set(BT_STYLE_PLUGIN Qt${QT_MAJOR}::QWindowsVistaStylePlugin)
    endif()
    qt_import_plugins(BeigeBIOS INCLUDE Qt${QT_MAJOR}::QWindowsIntegrationPlugin ${BT_STYLE_PLUGIN}
                      EXCLUDE_BY_TYPE imageformats)
    if(MINGW)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(BT_STATIC_IMAGE_LIBS QUIET libtiff-4 libwebpdemux libwebpmux libwebp)
        if(BT_STATIC_IMAGE_LIBS_FOUND)
            target_link_libraries(BeigeBIOS PRIVATE ${BT_STATIC_IMAGE_LIBS_STATIC_LDFLAGS})
        endif()
        # The static Qt's freetype and harfbuzz: Qt's harfbuzz target names
        # libharfbuzz-0.dll, so put freetype's static libraries (harfbuzz,
        # bzip2, graphite2, brotli...) on the line first, as Beige's own
        # libraries do for Beige.exe.
        pkg_check_modules(BT_FREETYPE REQUIRED freetype2)
        target_link_libraries(BeigeBIOS PRIVATE ${BT_FREETYPE_STATIC_LDFLAGS})
    endif()
endif()
