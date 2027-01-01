/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Utility functions.
 *
 * Authors: Teemu Korhonen
 *
 *          Copyright 2022 Teemu Korhonen
 */
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QListWidget>
#include <QScreen>
#include <QScrollBar>
#include <QStringBuilder>
#include <QStringList>
#include <QWidget>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QImage>
#include <QImageWriter>
#include <QMimeData>
#include <QStyleHints>
#include <QUuid>
#include <QDebug>
#include <QPalette>
#include <QProxyStyle>
#include <QStyle>
#include <QStyleFactory>
#include "qt_styleoverride.hpp"
#include "qt_util.hpp"
#include "qt_vmmanager_theme.hpp"

#ifdef Q_OS_WINDOWS
#    include <windows.h>
#    include <dwmapi.h>
#    ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#        define DWMWA_WINDOW_CORNER_PREFERENCE 33
#    endif
#    ifndef DWMWCP_DEFAULT
#        define DWMWCP_DEFAULT 0
#    endif
#    ifndef DWMWCP_DONOTROUND
#        define DWMWCP_DONOTROUND 1
#    endif
#endif

extern "C" {
#include <beige/beige.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/ini.h>
#include <beige/random.h>
#include <beige/thread.h>
#include <beige/timer.h>
#include <beige/network.h>
}

namespace util {
QScreen *
screenOfWidget(QWidget *widget)
{
    return widget->screen();
}

/* Sizes a dialog around its list: as wide as the longest entry and as tall as
   all of them, capped at three quarters of the screen, past which it scrolls. */
void
resizeDialogToList(QWidget *dialog, QListWidget *list)
{
    const int width  = list->sizeHintForColumn(0) +
                       list->verticalScrollBar()->sizeHint().width() +
                       (2 * list->frameWidth());
    int       height = 2 * list->frameWidth();

    for (int i = 0; i < list->count(); i++) {
        QListWidgetItem *item = list->item(i);
        int              row  = item->sizeHint().height();

        /* A row that carries an item widget (the separators) reports the
           viewport height as its row hint, so ask the item or the widget. */
        if ((row <= 0) && (list->itemWidget(item) != nullptr))
            row = list->itemWidget(item)->sizeHint().height();
        if (row <= 0)
            row = list->sizeHintForRow(i);
        if (row <= 0)
            row = list->fontMetrics().height();

        height += row;
    }

    const QRect available = screenOfWidget(dialog)->availableGeometry();
    const QSize content(qMin(width, available.width() * 3 / 4),
                        qMin(height, available.height() * 3 / 4));

    /* Feed adjustSize() the content size, then let the user resize again. */
    list->setMinimumSize(content);
    dialog->adjustSize();
    list->setMinimumSize(QSize(0, 0));
}

int
logicalSizeForPixels(int pixels, qreal dpr)
{
    if (dpr <= 0.)
        return pixels;

    /* Qt rounds a window's size to whole device pixels, but a widget drawn into its
       parent covers the size multiplied out, so don't count on the rounding. */
    int size = static_cast<int>(pixels / dpr);
    while ((size * dpr) < (pixels - 0.001))
        size++;

    return size;
}

void
setupFormLayout(QFormLayout *layout)
{
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
}

#ifdef HAS_COLOR_SCHEME_HINT
int
managerColorScheme(void)
{
    bool      ok     = false;
    const int scheme = qEnvironmentVariableIntValue(managerColorSchemeVariable, &ok);

    return (ok && (scheme >= 0) && (scheme <= 2)) ? scheme : -1;
}

void
applyColorScheme(void)
{
    /* Beige: a machine with no choice of its own looks as its VM Manager does */
    const int scheme = color_scheme ? color_scheme : qMax(0, managerColorScheme());

    switch (scheme) {
        case 1:
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
            break;
        case 2:
            QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
            break;
        default:
            /* Follow the system */
            QGuiApplication::styleHints()->unsetColorScheme();
            break;
    }
}
#endif

bool
selectionUsesHighlightedText(const QStyle *style)
{
    const auto *proxy = qobject_cast<const QProxyStyle *>(style);
    if (proxy != nullptr)
        style = proxy->baseStyle();
    if (style == nullptr)
        return true;

#if QT_VERSION >= QT_VERSION_CHECK(6, 1, 0)
    const QString name = style->name();
#else
    const QString name = style->objectName();
#endif
    /* The native Windows styles draw a light selection behind the regular text color */
    return name.compare("windowsvista", Qt::CaseInsensitive) && name.compare("windows11", Qt::CaseInsensitive);
}

#ifdef NEUTRAL_DARK_ACCENT
bool
neutralDarkAccent(const QStyle *style)
{
    if ((style == nullptr) || (QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Dark))
        return false;

    const QString name = style->name();
    return !name.compare("fusion", Qt::CaseInsensitive) || !name.compare("windows", Qt::CaseInsensitive);
}

#endif

/* Beige: the program's accent instead of the system's, in every style and window; and
   a neutral color for alternating rows where the accent would tint them */
static void
applyPaletteOverrides(void)
{
    /* Off the system's palette, not the last one set here */
    qApp->setPalette(QPalette());

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
#    ifdef Q_OS_WINDOWS
    /* A high contrast theme reports no color scheme: its colors stay */
    if (scheme == Qt::ColorScheme::Unknown)
        return;
#    endif
    const bool dark = (scheme == Qt::ColorScheme::Unknown) ? Workbench::isDark(qApp->palette())
                                                           : (scheme == Qt::ColorScheme::Dark);
#else
    const bool dark = Workbench::isDark(qApp->palette());
#endif
    /* Only the roles set here are overridden, the rest keeps following the system */
    QPalette     palette;
    const QColor fill = Workbench::accentFill(dark);

    for (const auto group : { QPalette::Active, QPalette::Inactive }) {
        palette.setColor(group, QPalette::Highlight, fill);
        palette.setColor(group, QPalette::HighlightedText, dark ? Workbench::ink() : QColor(Qt::white));
        palette.setColor(group, QPalette::Link, fill);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        palette.setColor(group, QPalette::Accent, fill);
#endif
    }

#ifdef NEUTRAL_DARK_ACCENT
    const auto  *proxy = qobject_cast<QProxyStyle *>(qApp->style());
    const QStyle *base = (proxy != nullptr) ? proxy->baseStyle() : qApp->style();

    if (neutralDarkAccent(base))
        palette.setColor(QPalette::AlternateBase, qApp->palette().color(QPalette::Base).lighter(115));
#endif
    qApp->setPalette(palette);
}

/* Returns the style to use, empty for the default one of the platform */
static QString
effectiveStyleName(const QString &defaultName)
{
    const QString name = QString::fromUtf8(ui_style);

#if defined(Q_OS_WINDOWS) && defined(HAS_COLOR_SCHEME_HINT)
    /* The windowsvista style can't draw dark controls, so default to Fusion in dark mode */
    if (name.isEmpty() && !defaultName.compare("windowsvista", Qt::CaseInsensitive)
        && (QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark))
        return QStringLiteral("fusion");
#else
    Q_UNUSED(defaultName);
#endif

    return name;
}

void
applyStyle(void)
{
    static bool    applied = false;
    static QString defaultName;
    static QString appliedName;

    if (!applied) {
#if defined(Q_OS_WINDOWS) && defined(HAS_COLOR_SCHEME_HINT)
        /* Remember the default style of the platform before it gets replaced */
        defaultName = qApp->style()->name();
#endif
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        /* The default style and the palette may depend on the color scheme, and the
           palette still is the old one when the change is signaled */
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp,
                         [] { applyStyle(); }, Qt::QueuedConnection);
#endif
    }

    const QString name = effectiveStyleName(defaultName);

    /* Changing the style repolishes every widget, so only do it when needed */
    if (!applied || name.compare(appliedName, Qt::CaseInsensitive)) {
        QStyle *base = nullptr;
        if (!name.isEmpty()) {
            base = QStyleFactory::create(name);
            if (base == nullptr)
                qWarning() << "Qt style" << name << "is not available, using the default one";
        }

        /* Without a base style, the override goes over the default style of the platform */
        qApp->setStyle(new StyleOverride(base));

        applied     = true;
        appliedName = name;
    }

    applyPaletteOverrides();
}

#ifdef Q_OS_WINDOWS

bool
isWindowsLightTheme(void)
{
    /* Go by the palette in use, as the windowsvista style stays light even in dark mode */
    const QPalette palette = QApplication::palette();
    return palette.window().color().value() > palette.windowText().color().value();
}

void
setWin11RoundedCorners(WId hwnd, bool enable)
{
    auto cornerPreference = (enable ? DWMWCP_DEFAULT : DWMWCP_DONOTROUND);
    DwmSetWindowAttribute((HWND) hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, (LPCVOID) &cornerPreference, sizeof(cornerPreference));
}
#endif

QString
DlgFilter(QStringList extensions, bool last)
{
    QStringList temp;

    for (auto ext : extensions) {
#ifdef Q_OS_UNIX
        if (ext == "*") {
            temp.append("*");
            continue;
        }
        temp.append("*." % ext.toUpper());
#endif
        temp.append("*." % ext);
    }

#ifdef Q_OS_UNIX
    temp.removeDuplicates();
#endif
    return " (" % temp.join(' ') % ")" % (!last ? ";;" : "");
}

QString
DlgFilter(std::initializer_list<QString> extensions, bool last)
{
    QStringList temp(extensions);

    return DlgFilter(temp, last);
}

QString
currentUuid()
{
    return generateUuid(QString(cfg_path));
}

QString
generateUuid(const QString &path)
{
    auto dirPath = QFileInfo(path).dir().canonicalPath();
    if (!dirPath.endsWith("/")) {
        dirPath.append("/");
    }
    return QUuid::createUuidV5(QUuid {}, dirPath).toString(QUuid::WithoutBraces);
}

bool
compareUuid()
{
    // A uuid not set in the config file will have a zero length.
    // Any uuid that is lower than the minimum length will be considered invalid
    // and a new one will be generated
    if (const auto currentUuidLength = QString(uuid).length(); currentUuidLength < UUID_MIN_LENGTH) {
        storeCurrentUuid();
        return true;
    }
    // Do not prompt on mismatch if the system does not have any configured NICs. Just update the uuid
    if (!hasConfiguredNICs() && uuid != currentUuid()) {
        storeCurrentUuid();
        return true;
    }
    // The uuid appears to be a valid, at least by length.
    // Compare with a simple string match
    return uuid == currentUuid();
}

void
storeCurrentUuid()
{
    strncpy(uuid, currentUuid().toUtf8().constData(), sizeof(uuid) - 1);
}

void
generateNewMacAdresses()
{
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        auto net_card = net_cards_conf[i];
        if (net_card.device_num != 0) {
            const auto       network_device = network_card_getdevice(net_card.device_num);
            device_context_t device_context;
            device_set_context(&device_context, network_device, i + 1);
            auto generatedMac = QString::asprintf("%02X:%02X:%02X", random_generate(), random_generate(), random_generate()).toLower();
            config_set_string(device_context.name, "mac", generatedMac.toUtf8().constData());
        }
    }
}

bool
hasConfiguredNICs()
{
    for (int i = 0; i < NET_CARD_MAX; ++i) {
        if (const auto net_card = net_cards_conf[i]; net_card.device_num != 0) {
            return true;
        }
    }
    return false;
}

void
copyImageToClipboard(const QImage &image)
{
    /* QImage does not take ownership of externally allocated pixels and the
       clipboard only encodes the image once another application asks for it,
       so hand over a copy the caller cannot invalidate. */
    const QImage img = image.copy();

    QByteArray png;
    QBuffer    buf(&png);
    buf.open(QIODevice::WriteOnly);
    QImageWriter writer(&buf, "png");
    writer.setCompression(100); /* Qt 6 maps 0-100 onto zlib levels 0-9 */
    writer.setQuality(0);       /* Qt 5 uses quality as the compression lever */
    writer.write(img);
    buf.close();

    /* Qt offers the clipboard image in every format the image plugins can
       write, and encodes on demand. The first format offered is whichever
       one was named first, and application/x-qt-image - which Qt's Wayland
       backend serialises as an uncompressed BMP - otherwise leads the list.
       Applications that take the first format on offer then receive a bitmap
       several times the size of a PNG of the same screen. Naming image/png
       before the image data puts it at the head of the list instead, while
       still offering the image itself for the platforms and applications
       that want it. */
    auto *mime = new QMimeData;
    mime->setData(QStringLiteral("image/png"), png);
    mime->setImageData(img);
    QApplication::clipboard()->setMimeData(mime, QClipboard::Clipboard);
}

}
