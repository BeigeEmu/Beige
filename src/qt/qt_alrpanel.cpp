/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR 6X6's touch LCD front panel in a window of its own: the
 *        panel's 128 x 256 screen at twice its size in a bezel, and the
 *        mouse as a finger on its touch matrix.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#include "qt_alrpanel.hpp"

#include <QAction>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>

extern "C" {
#include <beige/alr_panel.h>
}

static const int    kScale  = 2;
static const int    kBezel  = 18;
static const QColor kBezelColor(0x2a, 0x2a, 0x2e);
/* A negative-mode panel: the set bits (the background the firmware clears to
   FFh) dark blue, the cleared ones lit. Which way round the real one is is not
   known; the screens read this way. */
static const QRgb kDark = qRgb(0x10, 0x1c, 0x5a);
static const QRgb kLit  = qRgb(0xd8, 0xe6, 0xff);

AlrPanelWindow::AlrPanelWindow(QWidget *parent)
    : QWidget(parent, Qt::Tool)
    , image(ALR_PANEL_W, ALR_PANEL_H, QImage::Format_RGB32)
{
    setWindowTitle(tr("ALR Front Panel"));
    setAttribute(Qt::WA_ShowWithoutActivating);
    image.fill(kDark);
    setFixedSize(ALR_PANEL_W * kScale + 2 * kBezel, ALR_PANEL_H * kScale + 2 * kBezel);
    setCursor(Qt::PointingHandCursor);
}

QRect
AlrPanelWindow::screenRect() const
{
    return QRect(kBezel, kBezel, ALR_PANEL_W * kScale, ALR_PANEL_H * kScale);
}

void
AlrPanelWindow::refresh()
{
    static uint8_t pix[ALR_PANEL_W * ALR_PANEL_H];

    if (alr_panel_frame(pix, &gen) != 1)
        return;
    for (int y = 0; y < ALR_PANEL_H; y++) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < ALR_PANEL_W; x++)
            line[x] = pix[y * ALR_PANEL_W + x] ? kDark : kLit;
    }
    update(screenRect());
}

void
AlrPanelWindow::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), kBezelColor);
    p.drawImage(screenRect(), image);
}

void
AlrPanelWindow::touchAt(const QPoint &pos, bool down)
{
    const QRect r = screenRect();
    alr_panel_touch((pos.x() - r.x()) / kScale, (pos.y() - r.y()) / kScale, down ? 1 : 0);
}

void
AlrPanelWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    pressed = true;
    touchAt(event->position().toPoint(), true);
}

void
AlrPanelWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (pressed)
        touchAt(event->position().toPoint(), true);
}

void
AlrPanelWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    pressed = false;
    alr_panel_touch(0, 0, 0);
}

AlrPanelManager::AlrPanelManager(QWidget *mainWindow, QMenu *toolsMenu)
    : QObject(mainWindow)
    , mainWindow(mainWindow)
{
    action = new QAction(tr("ALR &Front Panel..."), this);
    action->setVisible(false);
    connect(action, &QAction::triggered, this, &AlrPanelManager::show);
    if (toolsMenu)
        toolsMenu->addAction(action);

    timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &AlrPanelManager::poll);
    timer->start(50);
}

void
AlrPanelManager::show()
{
    if (!window) {
        window = new AlrPanelWindow(mainWindow);
        window->setAttribute(Qt::WA_DeleteOnClose);
        if (mainWindow)
            window->move(mainWindow->frameGeometry().topRight() + QPoint(8, 0));
    }
    window->show();
    window->refresh();
}

void
AlrPanelManager::poll()
{
    const bool present = alr_panel_present() != 0;

    if (present != wasPresent) {
        wasPresent = present;
        action->setVisible(present);
        if (present)
            show();
        else if (window)
            window->close();
    }
    if (present && window && window->isVisible())
        window->refresh();
}
