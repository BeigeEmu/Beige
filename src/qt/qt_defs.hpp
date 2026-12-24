#ifndef QT_DEFS_HPP
#define QT_DEFS_HPP

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
#    define IMG_FLIPPED flipped(Qt::Vertical)
#else
#    define IMG_FLIPPED mirrored(false, true)
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
#    define CHECK_STATE_CHANGED checkStateChanged
#else
#    define CHECK_STATE_CHANGED stateChanged
#endif

#ifdef RELEASE_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/Beige-green.ico"
#elif defined ALPHA_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/Beige-red.ico"
#elif defined BETA_BUILD
#    define EMU_ICON_PATH ":/settings/qt/icons/Beige-yellow.ico"
#else
#    define EMU_ICON_PATH ":/settings/qt/icons/Beige-gray.ico"
#endif

#define SETTINGS_CHANGED            1
#define SETTINGS_REQUIRE_HARD_RESET 2
/* Applied to the running machine without re-opening any of its other devices. */
#define SETTINGS_LIVE               4

#endif // QT_DEFS_HPP
