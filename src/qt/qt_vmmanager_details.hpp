/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Header for the Beige VM manager details module: the Workbench's
 *          right side -- the machine's header and its Overview, Hardware,
 *          Notes and Log tabs.
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef QT_VMMANAGER_DETAILS_H
#define QT_VMMANAGER_DETAILS_H

#include <QWidget>
#include "qt_vmmanager_system.hpp"
#include "qt_vmmanager_detailspane.hpp"
#include "qt_vmmanager_detailsection.hpp"

class QLabel;
class QPushButton;
class QToolButton;
class QTabBar;
class QStackedWidget;
class QPlainTextEdit;
class QGridLayout;
class QVBoxLayout;
class WbScreenshot;
class WbPill;
class WbCard;

class VMManagerDetails : public VMManagerDetailsPane {
    Q_OBJECT

public:
    explicit VMManagerDetails(QWidget *parent = nullptr);

    ~VMManagerDetails() override;

    void reset() override;

    void updateData(VMManagerSystem *passed_sysconfig) override;

    void updateProcessStatus();

    void updateWindowStatus();

#ifdef Q_OS_WINDOWS
    void updateStyle() override;
#endif

#ifdef Q_OS_WINDOWS
signals:
    void styleUpdated();
#endif

private:
    VMManagerSystem *sysconfig;

    /* Header */
    QWidget     *welcome; /* shown instead of the rest while there is no machine */
    QWidget     *content;
    QLabel      *iconLabel;
    QLabel      *nameLabel;
    WbPill      *statusPill;
    QLabel      *subLabel;
    QPushButton *primaryButton;
    QPushButton *configureButton;
    QPushButton *pauseButton;
    QPushButton *resetButton;
    QPushButton *stopButton;
    QWidget     *actionRow;
    QToolButton *moreButton;

    /* Tabs */
    QTabBar        *tabBar;
    QStackedWidget *pages;

    /* Overview */
    WbScreenshot *screenshot;
    QVBoxLayout  *factsList;
    QLabel       *uptimeLabel = nullptr;
    QLabel       *drivesTitle;
    QGridLayout  *driveGrid;

    /* Hardware */
    QVBoxLayout *componentsList;
    QVBoxLayout *slotsList;
    QLabel      *slotsSummary;
    QLabel      *slotsNote;

    QPlainTextEdit *notesEdit;
    QPlainTextEdit *logView;

    QTimer *uptimeTimer;

    void            buildHeader(QVBoxLayout *layout);
    QWidget        *buildOverview();
    QWidget        *buildHardware();
    void            updateConfig(VMManagerSystem *passed_sysconfig);
    void            updateScreenshots(VMManagerSystem *passed_sysconfig);
    void            updateFacts();
    void            updateUptime();
    QString         uptimeText() const;
    void            updateDrives();
    void            fitHeader();
    void            updateHardware();
    void            updateLog();
    void            primaryClicked();
    void            applyColors();
    QString         value(VMManager::Display::Name name) const;

private slots:
    void saveNotes() const;
    void onConfigUpdated(VMManagerSystem *passed_sysconfig);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
};

#endif // QT_VMMANAGER_DETAILS_H
