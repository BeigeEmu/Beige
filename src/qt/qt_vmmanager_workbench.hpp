/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VM Manager's Workbench widgets: a wrapping layout, the
 *          sidebar's filter chips, cards, the screenshot view, the slot
 *          pills, and the hardware report reader.
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors
 */
#ifndef QT_VMMANAGER_WORKBENCH_HPP
#define QT_VMMANAGER_WORKBENCH_HPP

#include <QAbstractButton>
#include <QDateTime>
#include <QFrame>
#include <QLabel>
#include <QLayout>
#include <QImage>
#include <QPixmap>
#include <QPushButton>
#include <QStyle>

/* Lays its items out left to right, wrapping to new lines (Qt's flow
   layout example) */
class WbFlowLayout : public QLayout {
public:
    explicit WbFlowLayout(QWidget *parent = nullptr, int hSpacing = 6, int vSpacing = 6);
    ~WbFlowLayout() override;

    void                    addItem(QLayoutItem *item) override;
    [[nodiscard]] int       count() const override;
    [[nodiscard]] QLayoutItem *itemAt(int index) const override;
    QLayoutItem            *takeAt(int index) override;
    [[nodiscard]] Qt::Orientations expandingDirections() const override;
    [[nodiscard]] bool      hasHeightForWidth() const override;
    [[nodiscard]] int       heightForWidth(int width) const override;
    void                    setGeometry(const QRect &rect) override;
    [[nodiscard]] QSize     sizeHint() const override;
    [[nodiscard]] QSize     minimumSize() const override;

private:
    int doLayout(const QRect &rect, bool testOnly) const;

    QList<QLayoutItem *> items;
    int                  hSpace;
    int                  vSpace;
};

/* A processor family in the sidebar: its name and how many machines */
class WbChip : public QAbstractButton {
    Q_OBJECT
public:
    WbChip(const QString &label, int count, QWidget *parent = nullptr);
    [[nodiscard]] QString label() const { return chipLabel; }
    void                  setCount(int count);
    [[nodiscard]] QSize   sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString chipLabel;
    int     chipCount;
    bool    hover = false;
};

/* A rounded face with a thin border */
class WbCard : public QFrame {
    Q_OBJECT
public:
    explicit WbCard(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
};

/* Small coloured text with a rounded background: slot and status pills */
class WbPill : public QLabel {
    Q_OBJECT
public:
    explicit WbPill(QWidget *parent = nullptr);
    void                setColors(const QColor &bg, const QColor &fg);
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }
    void                setFixedPillWidth(int w) { fixedWidth = w; updateGeometry(); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QColor bg;
    QColor fg;
    int    fixedWidth = 0;
};

/* A running machine's screen, refreshed by the manager every 30 s: nothing
   while it is off, dimmed with a pause sign while it is paused */
class WbScreenshot : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Off, Live, Paused };
    explicit WbScreenshot(QWidget *parent = nullptr);
    /* A null image while live shows that the first screen is on its way */
    void setScreen(const QImage &image, Mode mode, const QDateTime &taken);
    [[nodiscard]] QSize sizeHint() const override { return { 540, 338 }; }
    [[nodiscard]] bool  hasHeightForWidth() const override { return true; }
    [[nodiscard]] int   heightForWidth(int w) const override { return w * 5 / 8; }
    QPushButton *startButton;

signals:
    void startClicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QImage    source;
    QPixmap   shot;
    Mode      mode = Mode::Off;
    QDateTime taken;
};

/* hwreport.txt, which the machine writes at each hard reset (hwreport.c) */
struct WbHwReport {
    struct Slot {
        int     bus;
        int     dev;
        int     type;     /* PCI_CARD_* */
        int     number;   /* add-in slot number, 0 on board */
        bool    occupied;
        QString name;
    };
    struct Device {
        quint32 flags;
        QString internalName;
        QString name;
    };
    bool          valid = false;
    QString       machine;
    QDateTime     written;
    QList<Slot>   slotList;
    QList<Device> devices;

    static WbHwReport read(const QString &path);
};

/* A machine's badge: its own icon when it has one, else its processor family
   ("286", "P II") in the family's colour */
void wbPaintBadge(QPainter *painter, const QRectF &rect, const QString &iconFile, const QString &family, const QPalette &palette,
                  const QFont &font);

#endif
