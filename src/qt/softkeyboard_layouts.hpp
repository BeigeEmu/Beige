/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Button-grid layouts of all emulated keyboards, for the on-screen
 *          keyboard of the Qt and the native Haiku user interfaces.
 */
#ifndef SOFTKEYBOARD_LAYOUTS_HPP
#define SOFTKEYBOARD_LAYOUTS_HPP

#include <cstdint>
#include <vector>

extern "C" {
#include <beige/device.h>
#include <beige/keyboard.h>
}

enum class SoftKeyKind {
    Normal,
    Modifier,
    Lock,          /* Mechanical latching lock key (e.g. PC-98 CAPS / KANA) */
    MomentaryLock  /* Momentary lock key whose indicator reflects live LED state (AT/PS/2/XT) */
};

enum SoftLedMask : unsigned {
    SoftLedNone   = 0u,
    SoftLedNum    = 1u << 0,
    SoftLedCaps   = 1u << 1,
    SoftLedScroll = 1u << 2,
    SoftLedKana   = 1u << 3
};

/* Script used by a layout's legends, to pick a font that renders them correctly */
enum class SoftKeyScript {
    Latin,
    Japanese,
    Korean
};

struct SoftKeySpec {
    int         col;
    int         row;
    int         colSpan;
    int         rowSpan;
    uint16_t    scan;
    SoftKeyKind kind;
    bool        isDuplicateVisual;
    const char *name;
    const char *label;
};

struct SoftLayoutSpec {
    int                  totalCols    = 0;
    int                  gapRow       = -1;
    unsigned             ledMask      = SoftLedNone;
    bool                 kanaKatakana = false;
    SoftKeyScript        script       = SoftKeyScript::Latin;
    std::vector<SoftKeySpec> keys;
};

void    buildSoftKeyboardLayout(int layout, SoftLayoutSpec &out);

/* The layout's name, in English; the Qt UI translates it (context
   "SoftKeyboardWindow"). */
const char *softKeyboardLayoutText(int layout);

#endif
