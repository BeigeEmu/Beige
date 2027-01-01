/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige VM manager main window
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include "qt_vmmanager_mainwindow.hpp"
#include "qt_vmmanager_main.hpp"
#include "ui_qt_vmmanager_mainwindow.h"
#ifdef UPDATE_CHECK
#    include "qt_updatecheckdialog.hpp"
#endif
#include "qt_about.hpp"
#include "qt_lineicon.hpp"
#include "qt_preferences.hpp"
#include "qt_util.hpp"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QStyleHints>
#include <QTimer>
#include <QResizeEvent>
#include <QToolButton>

#include "qt_vmmanager_theme.hpp"
#include "qt_vmmanager_detailspane.hpp"

#ifdef Q_OS_WINDOWS
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#endif

extern "C" {
extern void config_load_global();
extern void config_save_global();
}

VMManagerMainWindow          *vmm_main_window = nullptr;

VMManagerMainWindow::
    VMManagerMainWindow(QWidget *parent)
    : ui(new Ui::VMManagerMainWindow)
    , vmm(new VMManagerMain(this))
    , statusLeft(new QLabel)
    , statusRight(new QLabel)
    , statusFolder(new QLabel)
    , statusHost(new QLabel)
{
    ui->setupUi(this);

    vmm_main_window = this;

    runIcon = QIcon(":/menuicons/qt/icons/run.ico");
    pauseIcon = QIcon(":/menuicons/qt/icons/pause.ico");

    // Connect signals from the VMManagerMain widget
    connect(vmm, &VMManagerMain::selectionOrStateChanged, this, &VMManagerMainWindow::vmmStateChanged);

    setWindowTitle(tr("%1 VM Manager").arg(EMU_DISPLAY_NAME));
    setCentralWidget(vmm);

    // Set up the buttons
    connect(ui->actionNew_Machine, &QAction::triggered, vmm, &VMManagerMain::newMachineWizard);
    connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
    connect(ui->actionSettings, &QAction::triggered, vmm, &VMManagerMain::settingsButtonPressed);
    connect(ui->actionHard_Reset, &QAction::triggered, vmm, &VMManagerMain::restartButtonPressed);
    connect(ui->actionForce_Shutdown, &QAction::triggered, vmm, &VMManagerMain::shutdownForceButtonPressed);
    connect(ui->actionCtrl_Alt_Del, &QAction::triggered, vmm, &VMManagerMain::cadButtonPressed);

// Set up menu actions
// (Disable this if updates are not checked for)
#ifndef UPDATE_CHECK
    ui->actionCheck_for_updates->setVisible(false);
#else
    connect(ui->actionCheck_for_updates, &QAction::triggered, this, &VMManagerMainWindow::checkForUpdatesTriggered);
#endif

    // Set up the toolbar
    ui->actionStartPause->setEnabled(false);
    ui->actionStartPause->setIcon(runIcon);
    ui->actionStartPause->setText(tr("Start"));
    ui->actionStartPause->setToolTip(tr("Start"));
    ui->actionHard_Reset->setEnabled(false);
    ui->actionForce_Shutdown->setEnabled(false);
    ui->actionCtrl_Alt_Del->setEnabled(false);
    ui->actionSettings->setEnabled(false);

    // Preferences
    connect(ui->actionPreferences, &QAction::triggered, this, &VMManagerMainWindow::preferencesTriggered);

    buildToolBar();

    /* Status bar: the machine counts, update news, where the machines are,
       and how busy the host is */
    statusRight->setTextFormat(Qt::RichText);
    statusRight->setContentsMargins(8, 0, 8, 0);
    statusLeft->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusFolder->setContentsMargins(8, 0, 8, 0);
    statusHost->setContentsMargins(8, 0, 8, 0);
    ui->statusbar->addPermanentWidget(statusRight, 0);
    ui->statusbar->addPermanentWidget(statusLeft, 1);
    ui->statusbar->addPermanentWidget(statusFolder, 0);
    ui->statusbar->addPermanentWidget(statusHost, 0);
    ui->statusbar->setSizeGripEnabled(false);
    updateStatusFolder();
#ifdef Q_OS_WINDOWS
    auto *hostTimer = new QTimer(this);
    connect(hostTimer, &QTimer::timeout, this, &VMManagerMainWindow::updateHostLoad);
    hostTimer->start(2000);
    updateHostLoad();
#else
    statusHost->hide();
#endif
    connect(vmm, &VMManagerMain::updateStatusLeft, this, &VMManagerMainWindow::setStatusLeft);
    connect(vmm, &VMManagerMain::updateStatusRight, this, &VMManagerMainWindow::setStatusRight);

    // Inform the main view when preferences are updated
    connect(this, &VMManagerMainWindow::preferencesUpdated, vmm, &VMManagerMain::onPreferencesUpdated);
    connect(this, &VMManagerMainWindow::languageUpdated, vmm, &VMManagerMain::onLanguageUpdated);
#ifdef HAS_COLOR_SCHEME_HINT
    connect(this, &VMManagerMainWindow::preferencesUpdated, []() { util::applyColorScheme(); });
#endif
    /* After the color scheme, which the default style may depend on */
    connect(this, &VMManagerMainWindow::preferencesUpdated, []() { util::applyStyle(); });
#ifdef Q_OS_WINDOWS
    connect(this, &VMManagerMainWindow::darkModeUpdated, vmm, &VMManagerMain::onDarkModeUpdated);
#    ifdef HAS_COLOR_SCHEME_HINT
    /* Queued, as the palette still is the old one when the change is signaled */
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &VMManagerMainWindow::updateDarkMode, Qt::QueuedConnection);
#    endif
#endif

    {
        auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
        ui->actionHide_tool_bar->setChecked(!!config->getStringValue("hide_tool_bar").toInt());
        if (ui->actionHide_tool_bar->isChecked())
            ui->toolBar->setVisible(false);
        if (vmm_window_remember) {
            QString coords = config->getStringValue("window_coordinates");
            if (!coords.isEmpty()) {
                QStringList list = coords.split(',');
                for (auto &cur : list) {
                    cur = cur.trimmed();
                }
                QRect geom;
                geom.setX(list[0].toInt());
                geom.setY(list[1].toInt());
                geom.setWidth(list[2].toInt());
                geom.setHeight(list[3].toInt());

                setGeometry(geom);
            }

            if (!!config->getStringValue("window_maximized").toInt()) {
                setWindowState(windowState() | Qt::WindowMaximized);
            }

            QString splitter = config->getStringValue("window_splitter");
            if (!splitter.isEmpty()) {
                QStringList list = splitter.split(',');
                for (auto &cur : list) {
                    cur = cur.trimmed();
                }
                QList<int> paneSizes;
                paneSizes.append(list[0].toInt());
                paneSizes.append(list[1].toInt());

                vmm->setPaneSizes(paneSizes);
            }
        } else {
            config->setStringValue("window_coordinates", "");
            config->setStringValue("window_maximized", "");
            config->setStringValue("window_splitter", "");
        }
        delete config;
    }
}

VMManagerMainWindow::~VMManagerMainWindow()
    = default;

void
VMManagerMainWindow::vmmStateChanged(const VMManagerSystem *sysconfig) const
{
    if (sysconfig == nullptr) {
        // This doubles both as a safety check and a way to disable
        // all machine-related buttons when no machines are present
        machineMenu->menuAction()->setEnabled(false);
        ui->actionStartPause->setEnabled(false);
        ui->actionSettings->setEnabled(false);
        ui->actionHard_Reset->setEnabled(false);
        ui->actionForce_Shutdown->setEnabled(false);
        ui->actionCtrl_Alt_Del->setEnabled(false);
        return;
    }
    const bool running = sysconfig->process->state() == QProcess::ProcessState::Running;

    if (running) {
        if (sysconfig->getProcessStatus() == VMManagerSystem::ProcessStatus::Running) {
            ui->actionStartPause->setIcon(pauseIcon);
            ui->actionStartPause->setText(tr("&Pause"));
            ui->actionStartPause->setToolTip(tr("Pause"));
            ui->actionStartPause->setIconText(tr("Pause"));
        } else {
            ui->actionStartPause->setIcon(runIcon);
            ui->actionStartPause->setText(tr("&Continue"));
            ui->actionStartPause->setToolTip(tr("Continue"));
            ui->actionStartPause->setIconText(tr("Continue"));
        }
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
        connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
    } else {
        ui->actionStartPause->setIcon(runIcon);
        ui->actionStartPause->setText(tr("&Start"));
        ui->actionStartPause->setToolTip(tr("Start"));
        ui->actionStartPause->setIconText(tr("Start"));
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::pauseButtonPressed);
        disconnect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
        connect(ui->actionStartPause, &QAction::triggered, vmm, &VMManagerMain::startButtonPressed);
    }

    ui->actionStartPause->setEnabled(!sysconfig->window_obscured);
    ui->actionSettings->setEnabled(!sysconfig->window_obscured);
    ui->actionHard_Reset->setEnabled(sysconfig->window_obscured ? false : running);
    ui->actionForce_Shutdown->setEnabled(sysconfig->window_obscured ? false : running);
    ui->actionCtrl_Alt_Del->setEnabled(sysconfig->window_obscured ? false : running);

    /* Filled again each time it opens; here so that it is never empty, which
       would hide it in the macOS menu bar */
    machineMenu->menuAction()->setEnabled(sysconfig->isValid());
    if (!machineMenu->isVisible())
        vmm->fillMachineMenu(machineMenu);
}

/* Where the machines are, in the status bar */
void
VMManagerMainWindow::updateStatusFolder()
{
    const QString exeDir = QDir(QString(exe_path)).absolutePath();
    const QString rel    = QDir(exeDir).relativeFilePath(QString(vmm_path));
    statusFolder->setText(rel.startsWith("..") || QDir::isAbsolutePath(rel)
                              ? QDir::toNativeSeparators(QString(vmm_path))
                              : tr("%1 beside %2").arg(QDir::toNativeSeparators("./" + rel), QFileInfo(QCoreApplication::applicationFilePath()).fileName()));
    statusFolder->setToolTip(QDir::toNativeSeparators(QDir(QString(vmm_path)).absolutePath()));
}

void
VMManagerMainWindow::preferencesTriggered()
{
    bool machinesRunning = (vmm->getActiveMachineCount() > 0);
    /* Another instance may have changed the preferences since they were loaded. */
    config_load_global();
    auto old_vmm_path = QString(vmm_path_cfg);
    Preferences prefs(true, machinesRunning, this);
    const bool accepted = (prefs.exec() == QDialog::Accepted);

    /* Applied even when cancelled, as they were still reloaded. */
    emit preferencesUpdated();
    updateLanguage();

    if (accepted) {
        /* Only the saved preferences are passed on to the running machines */
        vmm->sendGlobalConfigurationChanged();

        auto new_vmm_path = QString(vmm_path_cfg);
        /* The default folder comes with a trailing slash, the saved one without */
        if (!machinesRunning && (QDir::cleanPath(new_vmm_path) != QDir::cleanPath(old_vmm_path))) {
            qDebug() << "Machine path changed: old path " << old_vmm_path << ", new path " << new_vmm_path;
            strncpy(vmm_path, vmm_path_cfg, sizeof(vmm_path));
            vmm->reload();
            updateStatusFolder();
        }
    }
}

void
VMManagerMainWindow::updateSettings()
{
    config_load_global();
    emit preferencesUpdated();
    updateLanguage();
}

void
VMManagerMainWindow::saveSettings() const
{
    const auto currentSelection = vmm->getCurrentSelection();
    const auto config           = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    config->setStringValue("last_selection", currentSelection);
    config->setStringValue("hide_tool_bar", (ui->toolBar->isVisible() ? "0" : "1"));
    if (vmm_window_remember) {
        config->setStringValue("window_coordinates", QString::asprintf("%i, %i, %i, %i", this->geometry().x(), this->geometry().y(), this->geometry().width(), this->geometry().height()));
        config->setStringValue("window_maximized", this->isMaximized() ? "1" : "");
        config->setStringValue("window_splitter", QString::asprintf("%i, %i", vmm->getPaneSizes()[0], vmm->getPaneSizes()[1]));
    } else {
        config->setStringValue("window_coordinates", "");
        config->setStringValue("window_maximized", "");
        config->setStringValue("window_splitter", "");
    }
    // Sometimes required to ensure the settings save before the app exits
    config->sync();
}

void
VMManagerMainWindow::updateLanguage()
{
    Preferences::loadTranslators(QCoreApplication::instance());
    Preferences::reloadStrings();
    ui->retranslateUi(this);
    setWindowTitle(tr("%1 VM Manager").arg(EMU_DISPLAY_NAME));
    actionAddExisting->setText(tr("&Add existing…"));
    machineMenu->setTitle(tr("&Machine"));
    if (newMachineButton) {
        setToolBarTexts();
        newMachineButton->setText(tr("New machine"));
        vmm->searchField()->setPlaceholderText(tr("Search machines, CPUs, cards…"));
    }
    emit languageUpdated();
}

#ifdef Q_OS_WINDOWS
void
VMManagerMainWindow::updateDarkMode()
{
    emit darkModeUpdated();
}
#endif

void
VMManagerMainWindow::changeEvent(QEvent *event)
{
#ifdef Q_OS_WINDOWS
    if (event->type() == QEvent::LanguageChange) {
        QApplication::setFont(QFont(Preferences::getUIFont()));
    }
#endif
    QWidget::changeEvent(event);
}

void
VMManagerMainWindow::closeEvent(QCloseEvent *event)
{
    int running = vmm->getActiveMachineCount();
    if (running > 0) {
        QMessageBox warningbox(QMessageBox::Icon::Warning, tr("%1 VM Manager").arg(EMU_DISPLAY_NAME), tr("%n machine(s) are currently active. Are you sure you want to exit the VM manager anyway?", "", running), QMessageBox::Yes | QMessageBox::No, this);
        warningbox.exec();
        if (warningbox.result() == QMessageBox::No) {
            event->ignore();
            return;
        }
    }
    saveSettings();
    QMainWindow::closeEvent(event);
}

void
VMManagerMainWindow::setStatusLeft(const QString &text) const
{
    statusLeft->setText(text);
}

void
VMManagerMainWindow::setStatusRight(const QString &text) const
{
    statusRight->setText(text);
}

void
VMManagerMainWindow::on_actionHide_tool_bar_triggered()
{
    const auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    int isHidden = config->getStringValue("hide_tool_bar").toInt();
    ui->toolBar->setVisible(!!isHidden);
    config->setStringValue("hide_tool_bar", (isHidden ? "0" : "1"));
    delete config;
    fitToolBar();
}

#ifdef UPDATE_CHECK
void
VMManagerMainWindow::checkForUpdatesTriggered()
{
    const auto updateCheck = new UpdateCheckDialog(this);
    updateCheck->exec();
}
#endif

void
VMManagerMainWindow::on_actionExit_triggered()
{
    this->close();
}

void
VMManagerMainWindow::on_actionAbout_Qt_triggered()
{
    QApplication::aboutQt();
}

void
VMManagerMainWindow::on_actionAbout_Beige_triggered()
{
    const auto msgBox = new About(this);
    msgBox->exec();
}

void
VMManagerMainWindow::on_actionHomepage_triggered()
{
    QDesktopServices::openUrl(QUrl(EMU_SITE_URL));
}

void
VMManagerMainWindow::on_actionDiscord_triggered()
{
    QDesktopServices::openUrl(QUrl(EMU_DISCORD_URL));
}

void
VMManagerMainWindow::on_actionBug_Report_triggered()
{
    QDesktopServices::openUrl(QUrl(EMU_ISSUES_URL));
}

void
VMManagerMainWindow::startBackgroundDiscovery()
{
    if (vmm) {
        const auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
        const auto lastSelection = config->getStringValue("last_selection");
        delete config;
        vmm->loadFromCache(lastSelection);
        vmm->startBackgroundDiscovery();
    }
}

/* Beige: the Workbench toolbar -- New machine and Add existing, the
   search field and the preferences. What is done with a machine is beside its
   name and in the Machine menu. */
void
VMManagerMainWindow::buildToolBar()
{
    actionAddExisting = new QAction(QIcon(":/settings/qt/icons/browse.ico"), tr("&Add existing…"), this);
    actionAddExisting->setToolTip(tr("Add a machine folder from elsewhere"));
    connect(actionAddExisting, &QAction::triggered, vmm, &VMManagerMain::addExistingMachine);
    ui->menuFile->insertAction(ui->actionExit, actionAddExisting);
    ui->menuFile->insertSeparator(ui->actionExit);

    /* The selected machine's actions; the details pane has the main ones
       beside the machine's name */
    machineMenu = new QMenu(tr("&Machine"), ui->menubar);
    connect(machineMenu, &QMenu::aboutToShow, this, [this] { vmm->fillMachineMenu(machineMenu); });
    machineMenu->menuAction()->setEnabled(false);
    ui->menubar->insertMenu(ui->menuView->menuAction(), machineMenu);

    actionSearch = new QAction(this);
    actionSearch->setShortcut(QKeySequence::Find);
    connect(actionSearch, &QAction::triggered, this, [this] {
        vmm->searchField()->setFocus(Qt::ShortcutFocusReason);
        vmm->searchField()->selectAll();
    });
    addAction(actionSearch);

    /* The classic design keeps the toolbar of its .ui and the search field in the sidebar */
    if (vmmClassicDesign()) {
        newMachineButton = nullptr;
        statusFolder->setStyleSheet(QString());
        return;
    }

    auto *tb = ui->toolBar;
    tb->clear();
    tb->setIconSize(QSize(18, 18));
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    tb->setMinimumHeight(52);

    newMachineButton = new QPushButton(lineIcon(LineIcon::Plus, Workbench::ink()), tr("New machine"));
    newMachineButton->setCursor(Qt::PointingHandCursor);
    connect(newMachineButton, &QPushButton::clicked, ui->actionNew_Machine, &QAction::trigger);
    tb->addWidget(newMachineButton);
    tb->addAction(actionAddExisting);

    auto *spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);

    QLineEdit *search = vmm->searchField();
    search->setParent(nullptr);
    search->setFocusPolicy(Qt::StrongFocus);
    search->setMinimumWidth(170);
    search->setMaximumWidth(340);
    search->setMinimumHeight(30);
    search->setPlaceholderText(tr("Search machines, CPUs, cards…"));
    search->setToolTip(tr("Search (Ctrl+F)"));
    tb->addWidget(search);
    tb->addAction(ui->actionPreferences);

    ui->actionNew_Machine->setIcon(lineIcon(LineIcon::Plus));
    actionAddExisting->setIcon(lineIcon(LineIcon::Folder));
    ui->actionPreferences->setIcon(lineIcon(LineIcon::Sliders));
    setToolBarTexts();

    /* No lines between the status bar's parts */
    ui->statusbar->setStyleSheet("QStatusBar::item { border: none; }");

    styleToolBar();
    QTimer::singleShot(0, this, &VMManagerMainWindow::fitToolBar);
#ifdef HAS_COLOR_SCHEME_HINT
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] { styleToolBar(); }, Qt::QueuedConnection);
#endif
    connect(this, &VMManagerMainWindow::preferencesUpdated, this, [this] { styleToolBar(); });
}

/* Beige: on the toolbar without the accelerator, which Chinese, Japanese and
   Korean menus show in brackets after the text */
void
VMManagerMainWindow::setToolBarTexts()
{
    static const QRegularExpression accelerator(QStringLiteral("\\s*\\(&\\w\\)|\\.{3}$|…$|&(?!&)"));
    for (QAction *action : { actionAddExisting, ui->actionPreferences })
        action->setIconText(action->text().remove(accelerator));
}

void
VMManagerMainWindow::styleToolBar()
{
    if (!newMachineButton)
        return;
    const QPalette pal = QApplication::palette();
    const QColor   a   = Workbench::accent();
    newMachineButton->setStyleSheet(QString("QPushButton { background: %1; color: #15161A; border: none; border-radius: 7px;"
                                            " padding: 6px 14px; font-weight: 600; margin: 0 4px 0 6px; }"
                                            "QPushButton:hover { background: %2; } QPushButton:pressed { background: %3; }")
                                        .arg(a.name(), a.lighter(108).name(), a.darker(110).name()));
    ui->toolBar->setStyleSheet(QString("QToolBar { spacing: 2px; padding: 6px 8px; border: none; border-bottom: 1px solid %1; }"
                                       "QToolBar QToolButton { padding: 5px 8px; border-radius: 6px; border: none; }"
                                       "QToolBar QToolButton:hover { background: %2; }"
                                       "QToolBar QToolButton:disabled { color: %3; }"
                                       "QToolBar QLineEdit { border: 1px solid %1; border-radius: 7px; padding: 4px 10px; background: %4; }"
                                       "QToolBar QLineEdit:focus { border: 1px solid %5; }")
                                   .arg(Workbench::border(pal).name(), Workbench::card(pal).name(), Workbench::muted(pal).name(),
                                        pal.color(QPalette::Base).name(), a.name()));
    statusFolder->setStyleSheet(QString("color: %1;").arg(Workbench::muted(pal).name()));
    statusHost->setStyleSheet(QString("color: %1;").arg(Workbench::muted(pal).name()));
}

/* The host's processor load, from the time all its processors spent idle */
void
VMManagerMainWindow::updateHostLoad()
{
#ifdef Q_OS_WINDOWS
    FILETIME idle;
    FILETIME kernel;
    FILETIME user;
    if (!GetSystemTimes(&idle, &kernel, &user))
        return;
    const auto     q     = [](const FILETIME &f) { return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    const quint64  i     = q(idle);
    const quint64  total = q(kernel) + q(user); /* kernel time includes idle */
    if (lastTotal && (total > lastTotal)) {
        const double load = 100.0 * (1.0 - double(i - lastIdle) / double(total - lastTotal));
        statusHost->setText(tr("Host CPU %1%").arg(qBound(0, int(load + 0.5), 100)));
    }
    lastIdle  = i;
    lastTotal = total;
#endif
}

void
VMManagerMainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    fitToolBar();
}

/* Beige: the search field and Preferences must never go into the toolbar's
   overflow menu. While the buttons' text fits it is shown beside their icons;
   narrower than that, the buttons show their icons alone (their names stay
   in the tooltips). */
void
VMManagerMainWindow::fitToolBar()
{
    if (fittingToolBar || !newMachineButton || !ui->toolBar->isVisible())
        return;
    fittingToolBar = true;

    auto *tb = ui->toolBar;
    /* What the toolbar asks for with text, measured with that style on */
    if (tb->toolButtonStyle() != Qt::ToolButtonTextBesideIcon)
        tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    if (tb->sizeHint().width() > width())
        tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

    fittingToolBar = false;
}
