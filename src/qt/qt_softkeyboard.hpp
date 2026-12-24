#ifndef QT_SOFTKEYBOARD_HPP
#define QT_SOFTKEYBOARD_HPP

#include <QPushButton>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

#include <cstdint>

extern "C" {
#include <beige/device.h>
#include <beige/keyboard.h>
#include <beige/m_pc98.h>
}

#include "softkeyboard_layouts.hpp"

class QComboBox;
class QGridLayout;
class QLabel;

QString softKeyboardLayoutName(int layout);

class SoftKeyboardWindow;

class SoftKeyButton : public QPushButton {
    Q_OBJECT

public:
    SoftKeyButton(int keyIndex, SoftKeyboardWindow *owner, QWidget *parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void  fitFont(int basePixelSize, bool bold);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QRect labelRect() const;

    int                 index;
    SoftKeyboardWindow *window;
    int                 lastBasePx = 11;
    bool                lastBold   = false;
};

class SoftKeyboardWindow : public QWidget {
    Q_OBJECT

public:
    explicit SoftKeyboardWindow(QWidget *parent = nullptr);
    ~SoftKeyboardWindow() override;

    void saveSettings();
    void releaseAllKeys();
    void syncMachine();

signals:
    void visibilityChanged(bool visible);

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    friend class SoftKeyButton;

    void onKeyMousePress(int index, QMouseEvent *event);
    void onKeyMouseRelease(int index, QMouseEvent *event);
    void onKeyDoubleClick(int index, QMouseEvent *event);
    void showContextMenu(const QPoint &globalPos, int keyIndex);

    void poll();
    bool isPc98Machine() const;
    int  effectiveLayout() const;
    void populateLayoutCombo();
    void rebuildButtons();
    int  computeBaseFontPx() const;
    int  keyCount() const { return static_cast<int>(spec.keys.size()); }
    void updateButtonFonts();
    void updateButtonStates();
    void updateLedLabels();
    void setOnTop(bool enable);
    void setLayoutSelection(int layout);
    void sendKeyDown(int index);
    void sendKeyUp(int index);
    void releaseStickyModifiers();
    void toggleKeyLock(int index);

    QTimer                   timer;
    QComboBox               *layoutCombo   = nullptr;
    QPushButton             *releaseAllBtn = nullptr;
    QLabel                  *ledNum        = nullptr;
    QLabel                  *ledCaps       = nullptr;
    QLabel                  *ledScroll     = nullptr;
    QLabel                  *ledKana       = nullptr;
    QWidget                 *gridHost      = nullptr;
    QGridLayout             *gridLayout    = nullptr;
    QVector<SoftKeyButton *> buttons;
    SoftLayoutSpec           spec;

    pc98_kbd_state_t      pc98State = {};
    keyboard_soft_state_t kbdState  = {};
    bool                  pc98Mode  = false;
    int                   selectedLayout = KBD_SOFT_AUTO;
    int                   builtLayout    = KBD_SOFT_AUTO;
    bool                  onTop          = false;
    int                   pressedKey     = -1;
    int                   keyRowCount    = 6;
    bool                  hasSavedSize   = false;
    QSet<int>             stickyKeys;
    QSet<int>             lockedKeys;
};

#endif // QT_SOFTKEYBOARD_HPP
