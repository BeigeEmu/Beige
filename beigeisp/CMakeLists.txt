#
# Beige ISP: the virtual ISP -- a PPP server and a
# libslirp NAT per call, with a status and control page in the browser --
# and the telephone exchange that Beige's modems dial over their TCP
# line.  The `isp` library (the core) and `isp_web` (the page) stand alone,
# so the tests link them on their own; the exchange speaks the modems' voice
# frames (voice/modem_voice.c, a copy of Beige's src/char/modem_voice.c:
# keep the two in step).
#
# On Windows it is a window, not a console: a log that minimizes to the
# notification area (isp_ui_win.c).  Elsewhere it logs to the terminal
# (isp_ui_term.c).
#
# libslirp by plain link flags rather than an imported target, so that a
# project including this one (Beige, whose beigeisp/ it is) and
# its tests see them too.
#
# On its own:  cmake -S . -B build && cmake --build build
#
# Beige ISP's own version (not the emulator's): beigeisp_version.h has it
# for the program, its log and its Windows version resource.  Keep
# beigeisp.manifest's assemblyIdentity version in step by hand.
set(BEIGEISP_VERSION 0.3.1)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.16)
    project(beigeisp VERSION ${BEIGEISP_VERSION} LANGUAGES C)
    set(CMAKE_C_STANDARD 11)
    option(STATIC_BUILD "Link libslirp, glib and zlib statically" OFF)
    option(BUILD_TESTING "Build the tests" OFF)
    if(BUILD_TESTING)
        enable_testing()
    endif()
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
    if(NOT MSVC)
        add_compile_options(-Wall)
    endif()
    include(GNUInstallDirs)
    set(ISP_STANDALONE 1)
endif()
set(ISP_ROOT ${CMAKE_CURRENT_SOURCE_DIR})

string(REPLACE "." ";" BEIGEISP_VERSION_PARTS ${BEIGEISP_VERSION})
list(GET BEIGEISP_VERSION_PARTS 0 BEIGEISP_VERSION_MAJOR)
list(GET BEIGEISP_VERSION_PARTS 1 BEIGEISP_VERSION_MINOR)
list(LENGTH BEIGEISP_VERSION_PARTS _isp_version_len)
if(_isp_version_len GREATER 2)
    list(GET BEIGEISP_VERSION_PARTS 2 BEIGEISP_VERSION_PATCH)
else()
    set(BEIGEISP_VERSION_PATCH 0)
endif()
configure_file(beigeisp_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/beigeisp_version.h @ONLY)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ISP_SLIRP REQUIRED slirp)

add_library(isp STATIC
    isp.c
    isp_config.c
    isp_crypto.c
    isp_plat.c
    isp_nat_slirp.c
    ppp_auth.c
    ppp_comp.c
    ppp_framing.c
    ppp_mp.c
    ppp_session.c
    isp_users.c
)
target_include_directories(isp
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${ISP_SLIRP_INCLUDE_DIRS}
)
target_compile_options(isp PRIVATE ${ISP_SLIRP_CFLAGS_OTHER})

# zlib, for CCP's Deflate.
pkg_check_modules(ISP_ZLIB REQUIRED zlib)
target_include_directories(isp PRIVATE ${ISP_ZLIB_INCLUDE_DIRS})
if(STATIC_BUILD)
    target_link_directories(isp PUBLIC ${ISP_ZLIB_STATIC_LIBRARY_DIRS})
    target_link_libraries(isp PUBLIC ${ISP_ZLIB_STATIC_LIBRARIES})
else()
    target_link_directories(isp PUBLIC ${ISP_ZLIB_LIBRARY_DIRS})
    target_link_libraries(isp PUBLIC ${ISP_ZLIB_LIBRARIES})
endif()

if(STATIC_BUILD)
    target_compile_definitions(isp PRIVATE LIBSLIRP_STATIC)
    target_link_directories(isp PUBLIC ${ISP_SLIRP_STATIC_LIBRARY_DIRS})
    target_link_libraries(isp PUBLIC ${ISP_SLIRP_STATIC_LIBRARIES})
else()
    target_link_directories(isp PUBLIC ${ISP_SLIRP_LIBRARY_DIRS})
    target_link_libraries(isp PUBLIC ${ISP_SLIRP_LIBRARIES})
endif()

if(WIN32)
    target_link_libraries(isp PUBLIC ws2_32 iphlpapi bcrypt)
    if(NOT MSVC)
        # glib and intl need it after them; pkg-config lists it before.
        target_link_libraries(isp PUBLIC iconv)
    endif()
    if(MINGW AND STATIC_BUILD)
        # Whatever links this links libslirp and glib statically -- Beige ISP
        # and the tests alike.  And a static glib cleans up after each thread
        # from a TLS callback, which is only called if the image has a TLS
        # directory: MinGW only links one in when something refers to it.
        target_link_options(isp INTERFACE "-static" "-Wl,-u,_tls_used")
    endif()
else()
    find_package(Threads REQUIRED)
    target_link_libraries(isp PUBLIC Threads::Threads m)
endif()

# The page, isp_web_page.html, goes into the program as a C string.
add_custom_command(
    OUTPUT  ${CMAKE_CURRENT_BINARY_DIR}/isp_web_page.h
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/isp_web_page.html
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/isp_web_page.h -P ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/isp_web_page.html ${CMAKE_CURRENT_SOURCE_DIR}/embed.cmake
    VERBATIM
)
add_library(isp_web OBJECT
    isp_web.c
    ${CMAKE_CURRENT_BINARY_DIR}/isp_web_page.h
)
target_include_directories(isp_web PUBLIC ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(isp_web PUBLIC isp)

# The server: listeners, ISP calls, the telephone exchange, the .ini -- and
# the status page's phone, which speaks the modems' voice frames
# (voice/modem_voice.c).
add_library(isp_srv OBJECT isp_srv.c isp_phone.c voice/modem_voice.c)
target_include_directories(isp_srv PRIVATE ${ISP_ROOT}/include ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(isp_srv PUBLIC isp_web isp)

if(WIN32)
    enable_language(RC)
    add_executable(beigeisp WIN32 beigeisp.c isp_ui_win.c beigeisp.rc)
    target_link_libraries(beigeisp PRIVATE shell32)
    if(MSVC)
        # main(), not WinMain(), in a window program.
        target_link_options(beigeisp PRIVATE "/ENTRY:mainCRTStartup")
    endif()
else()
    add_executable(beigeisp beigeisp.c isp_ui_term.c)
endif()
target_include_directories(beigeisp PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(beigeisp PRIVATE isp_srv isp_web isp)
if(STATIC_BUILD AND UNIX)
    target_link_options(beigeisp PRIVATE "-static")
endif()

if(ISP_STANDALONE)
    install(TARGETS beigeisp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
