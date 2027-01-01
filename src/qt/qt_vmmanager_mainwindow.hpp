/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Header for Beige VM manager main window
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#ifndef VMM_MAINWINDOW_H
#define VMM_MAINWINDOW_H

#include "qt_vmmanager_main.hpp"

#include <QObject>
#include <QMainWindow>
#include <QProcess>

namespace Ui {
class VMManagerMainWindow;
}

class VMManagerMainWindow final : public QMainWindow {
    Q_OBJECT
public:
    void startBackgroundDiscovery();
    explicit VMManagerMainWindow(QWidget *parent = nullptr);
    ~VMManagerMainWindow() override;
    void updateSettings();
signals:
    void preferencesUpdated();
    void languageUpdated();
#ifdef Q_OS_WINDOWS
    void darkModeUpdated();
#endif

private:
    Ui::VMManagerMainWindow *ui;

    VMManagerMain *vmm;
    void           saveSettings() const;
    QLabel        *statusLeft;
    QLabel        *statusRight;
    /* Beige: the Workbench toolbar and status bar */
    QLabel        *statusFolder;
    QLabel        *statusHost;
    QAction       *actionAddExisting;
    class QMenu   *machineMenu;
    QAction       *actionSearch;
    class QPushButton *newMachineButton = nullptr;
    void           buildToolBar();
    void           setToolBarTexts();
    void           styleToolBar();
    void           updateHostLoad();
    void           updateStatusFolder();
    /* Text beside the icons while they fit, icons alone when not */
    void           fitToolBar();
    bool           fittingToolBar = false;
    quint64        lastIdle  = 0;
    quint64        lastTotal = 0;
    QIcon          runIcon;
    QIcon          pauseIcon;

public slots:
    void setStatusLeft(const QString &text) const;
    void setStatusRight(const QString &text) const;
    void updateLanguage();
#ifdef Q_OS_WINDOWS
    void updateDarkMode();
#endif

private slots:
    void vmmStateChanged(const VMManagerSystem *sysconfig) const;
    void on_actionHide_tool_bar_triggered();
    void preferencesTriggered();
#ifdef UPDATE_CHECK
    void checkForUpdatesTriggered();
#endif

    void on_actionExit_triggered();
    void on_actionHomepage_triggered();
    void on_actionDiscord_triggered();
    void on_actionBug_Report_triggered();
    void on_actionAbout_Beige_triggered();
    void on_actionAbout_Qt_triggered();

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
};

#endif // VMM_MAINWINDOW_H
