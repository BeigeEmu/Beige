/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige VM manager main module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QDirIterator>
#include <QLabel>
#include <QAbstractListModel>
#include <QCompleter>
#include <QDebug>
#include <QDesktopServices>
#include <QMenu>
#include <QMessageBox>
#include <QStringBuilder>
#include <QStringListModel>
#include <QTimer>
#include <QProgressDialog>
#include <QShortcut>

#include <thread>
#include <atomic>

#include "qt_vmmanager_main.hpp"
#include "qt_vmmanager_mainwindow.hpp"
#include "ui_qt_vmmanager_main.h"
#include "qt_vmmanager_model.hpp"
#include "qt_vmmanager_addmachine.hpp"
#include "qt_vmmanager_theme.hpp"
#include "qt_vmmanager_workbench.hpp"
#include "qt_vmmanager_classicdetails.hpp"
#include "qt_vmmanager_classicdelegate.hpp"

#include <QFileDialog>

extern VMManagerMainWindow *vmm_main_window;

/* Beige: the design is read once, so a window never mixes the two */
bool
vmmClassicDesign()
{
    static const bool classic = !!vmm_classic_design;
    return classic;
}

static VMManagerDetailsPane *
newDetailsPane(VMManagerMain *vmm, QWidget *parent = nullptr)
{
    VMManagerDetailsPane *pane;

    if (vmmClassicDesign())
        pane = new VMManagerClassicDetails(parent);
    else
        pane = new VMManagerDetails(parent);
    /* The welcome screen's links */
    QObject::connect(pane, &VMManagerDetailsPane::newMachineRequested, vmm, &VMManagerMain::newMachineWizard);
    QObject::connect(pane, &VMManagerDetailsPane::addExistingRequested, vmm, &VMManagerMain::addExistingMachine);
    return pane;
}

// https://stackoverflow.com/a/36460740
bool
copyPath(QString sourceDir, QString destinationDir, bool overWriteDirectory)
{
    QDir originDirectory(sourceDir);

    if (!originDirectory.exists())
        return false;

    QDir destinationDirectory(destinationDir);

    if (destinationDirectory.exists() && !overWriteDirectory)
        return false;
    else if (destinationDirectory.exists() && overWriteDirectory)
        destinationDirectory.removeRecursively();

    originDirectory.mkpath(destinationDir);

    foreach (QString directoryName, originDirectory.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QString destinationPath = destinationDir + "/" + directoryName;
        originDirectory.mkpath(destinationPath);
        copyPath(sourceDir + "/" + directoryName, destinationPath, overWriteDirectory);
    }

    foreach (QString fileName, originDirectory.entryList(QDir::Files)) {
        QFile::copy(sourceDir + "/" + fileName, destinationDir + "/" + fileName);
    }

    /*! Possible race-condition mitigation? */
    QDir finalDestination(destinationDir);
    finalDestination.refresh();

    if (finalDestination.exists())
        return true;

    return false;
}

VMManagerMain::VMManagerMain(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::VMManagerMain)
    , selected_sysconfig(new VMManagerSystem)
{
    ui->setupUi(this);

    // Set up the main listView
    if (vmmClassicDesign())
        ui->listView->setItemDelegate(new VMManagerClassicListViewDelegate);
    else
        ui->listView->setItemDelegate(new VMManagerListViewDelegate(ui->listView));
    if (!vmmClassicDesign()) {
    /* Beige: the Workbench sidebar -- rows with hover, no frame, no focus box */
    ui->listView->setFrameShape(QFrame::NoFrame);
    ui->listView->setMouseTracking(true);
    ui->listView->viewport()->setAttribute(Qt::WA_Hover);
    ui->listView->setAttribute(Qt::WA_MacShowFocusRect, false);
    ui->listView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    ui->listView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui->listView->setSpacing(0);
    ui->listView->setStyleSheet("QListView { background: transparent; }");
    ui->listView->viewport()->setAutoFillBackground(false);
    ui->widget->setMinimumWidth(280);
    {
        auto *v = qobject_cast<QVBoxLayout *>(ui->widget->layout());
        v->setContentsMargins(6, 12, 2, 6);
        v->setSpacing(10);
        /* The search field goes to the window's toolbar */
        v->removeWidget(ui->searchBar);
        chipBox = new QWidget(ui->widget);
        auto *flow = new WbFlowLayout(chipBox, 6, 6);
        flow->setContentsMargins(8, 0, 8, 0);
        QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Maximum);
        sp.setHeightForWidth(true);
        chipBox->setSizePolicy(sp);
        v->insertWidget(0, chipBox, 0);
        v->setStretchFactor(ui->listView, 1);
    }
    }
    /* The uptimes in the rows */
    auto *rowTimer = new QTimer(this);
    connect(rowTimer, &QTimer::timeout, ui->listView->viewport(), QOverload<>::of(&QWidget::update));
    rowTimer->start(30 * 1000);
    vm_model    = new VMManagerModel;
    proxy_model = new StringListProxyModel(this);
    proxy_model->setSourceModel(vm_model);
    ui->listView->setModel(proxy_model);
    proxy_model->setSortCaseSensitivity(Qt::CaseInsensitive);
    ui->listView->model()->sort(0, Qt::AscendingOrder);

    // Connect the model signal
    connect(vm_model, &VMManagerModel::systemDataChanged, this, &VMManagerMain::modelDataChange);
    /* Beige: the chips and counts follow machines coming and going */
    connect(vm_model, &QAbstractItemModel::rowsInserted, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &QAbstractItemModel::rowsRemoved, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &QAbstractItemModel::modelReset, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &VMManagerModel::selectionRestored, this, [this](const QModelIndex &idx) {
        if (idx.isValid()) {
            const auto mapped = proxy_model->mapFromSource(idx);
            ui->listView->setCurrentIndex(mapped);
            ui->listView->scrollTo(mapped, QAbstractItemView::PositionAtCenter);
        }
    });

#ifdef DISCORD
    discord = new VMManagerDiscord(this);
    discord->setModel(vm_model);
#endif

    // Set up the context menu for the list view
    ui->listView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(ui->listView, &QListView::customContextMenuRequested, [this, parent](const QPoint &pos) {
        const auto indexAt = ui->listView->indexAt(pos);
        if (indexAt.isValid()) {
            QMenu contextMenu("", ui->listView);

            QAction startAction(tr("&Start"));
            contextMenu.addAction(&startAction);
            connect(&startAction, &QAction::triggered, [this] {
                selected_sysconfig->startButtonPressed();
            });
            startAction.setEnabled(selected_sysconfig->process->state() == QProcess::NotRunning);
            startAction.setVisible(selected_sysconfig->process->state() == QProcess::NotRunning);

            QAction pauseAction(tr("&Pause"));
            contextMenu.addAction(&pauseAction);
            connect(&pauseAction, &QAction::triggered, [this] {
                selected_sysconfig->pauseButtonPressed();
            });
            pauseAction.setEnabled(selected_sysconfig->process->state() == QProcess::Running);
            pauseAction.setVisible(selected_sysconfig->process->state() == QProcess::Running);
            if (selected_sysconfig->getProcessStatus() != VMManagerSystem::ProcessStatus::Running)
                pauseAction.setText(tr("Re&sume"));

            QAction resetAction(tr("&Hard reset"));
            contextMenu.addAction(&resetAction);
            connect(&resetAction, &QAction::triggered, [this] {
                selected_sysconfig->restartButtonPressed();
            });
            resetAction.setEnabled(selected_sysconfig->process->state() == QProcess::Running);

            QAction forceShutdownAction(tr("&Force shutdown"));
            contextMenu.addAction(&forceShutdownAction);
            connect(&forceShutdownAction, &QAction::triggered, [this] {
                selected_sysconfig->shutdownForceButtonPressed();
            });
            forceShutdownAction.setEnabled(selected_sysconfig->process->state() == QProcess::Running);

            QAction cadAction(tr("&Ctrl+Alt+Del"));
            contextMenu.addAction(&cadAction);
            connect(&cadAction, &QAction::triggered, [this] {
                selected_sysconfig->cadButtonPressed();
            });
            cadAction.setEnabled(selected_sysconfig->process->state() == QProcess::Running);

            QAction shotAction(tr("Take s&creenshot"));
            contextMenu.addAction(&shotAction);
            connect(&shotAction, &QAction::triggered, [this] {
                selected_sysconfig->screenshotButtonPressed();
            });
            shotAction.setEnabled(selected_sysconfig->process->state() == QProcess::Running);

            contextMenu.addSeparator();

            QAction settingsAction(tr("&Settings…"));
            contextMenu.addAction(&settingsAction);
            connect(&settingsAction, &QAction::triggered, [this] {
                selected_sysconfig->launchSettings();
            });

            QAction nameChangeAction(tr("Change &display name…"));
            contextMenu.addAction(&nameChangeAction);
            // Use a lambda to call a function so indexAt can be passed
            connect(&nameChangeAction, &QAction::triggered, ui->listView, [this, indexAt] {
                updateDisplayName(indexAt);
            });
            nameChangeAction.setEnabled(!selected_sysconfig->window_obscured);

            QAction setSystemIcon(tr("Set &icon…"));
            contextMenu.addAction(&setSystemIcon);
            connect(&setSystemIcon, &QAction::triggered, [this] {
                IconSelectionDialog dialog(":/systemicons/", nullptr, selected_sysconfig->icon);
                if (dialog.exec() == QDialog::Accepted) {
                    const QString iconName = dialog.getSelectedIconName(this, selected_sysconfig->icon);
                    // A Blank iconName will cause setIcon to reset to the default
                    selected_sysconfig->setIcon(iconName);
                }
            });
            setSystemIcon.setEnabled(!selected_sysconfig->window_obscured);

            contextMenu.addSeparator();

            QAction cloneMachine(tr("C&lone…"));
            contextMenu.addAction(&cloneMachine);
            connect(&cloneMachine, &QAction::triggered, [this] {
                QDialog dialog = QDialog(this);
                auto    layout = new QVBoxLayout(&dialog);
                layout->setSizeConstraint(QLayout::SetFixedSize);
                layout->addWidget(new QLabel(tr("Virtual machine \"%1\" (%2) will be cloned into:").arg(selected_sysconfig->displayName, selected_sysconfig->config_dir)));
                QLineEdit *edit = new QLineEdit(&dialog);
                layout->addWidget(edit);
                QLabel *errLabel = new QLabel(&dialog);
                layout->addWidget(errLabel);
                errLabel->setVisible(false);
                QDialogButtonBox *buttonBox = new QDialogButtonBox(&dialog);
                buttonBox->setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
                buttonBox->button(QDialogButtonBox::Ok)->setDisabled(true);
                connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
                connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
                layout->addWidget(buttonBox);
                connect(edit, &QLineEdit::textChanged, this, [errLabel, buttonBox](const QString &text) {
                    bool isSpaceOnly = true;
#ifdef Q_OS_WINDOWS
                    const char illegalChars[] = "<>:\"|?*\\/";
#else
                    const char illegalChars[] = "\\/";
#endif
                    for (const auto &curChar : text) {
                        for (size_t i = 0; i < sizeof(illegalChars) - 1; i++) {
                            if (illegalChars[i] == curChar) {
                                goto illegal_chars;
                            }
                            if (!curChar.isSpace()) {
                                isSpaceOnly = false;
                            }
                        }
                    }
                    errLabel->setVisible(false);
                    buttonBox->button(QDialogButtonBox::Ok)->setDisabled(isSpaceOnly || text.isEmpty());
                    if (QDir((QString(vmm_path) + "/") + text).exists() && buttonBox->button(QDialogButtonBox::Ok)->isEnabled()) {
                        goto dir_already_exists;
                    }
                    return;
dir_already_exists:
                    errLabel->setText(tr("Directory %1 already exists").arg(QDir((QString(vmm_path) + "/") + text).canonicalPath()));
                    errLabel->setVisible(true);
                    buttonBox->button(QDialogButtonBox::Ok)->setDisabled(true);
                    return;
illegal_chars:
                    QString illegalCharsDisplay;
                    for (size_t i = 0; i < sizeof(illegalChars) - 1; i++) {
                        illegalCharsDisplay.push_back(illegalChars[i]);
                        illegalCharsDisplay.push_back(' ');
                    }
                    illegalCharsDisplay.chop(1);
                    errLabel->setText(tr("You cannot use the following characters in the name: %1").arg(illegalCharsDisplay));
                    errLabel->setVisible(true);
                    buttonBox->button(QDialogButtonBox::Ok)->setDisabled(true);
                    return;
                });

                if (dialog.exec() > 0) {
                    std::atomic_bool finished { false };
                    std::atomic_bool errCode;
                    auto             vmDir = QDir(vmm_path).canonicalPath();
                    vmDir.append("/");
                    vmDir.append(edit->text());
                    vmDir.append("/");

                    if (!QDir(vmDir).mkpath(".")) {
                        QMessageBox::critical(this, tr("Clone"), tr("Failed to create directory for cloned VM"), QMessageBox::Ok);
                        return;
                    }

                    QProgressDialog *progDialog = new QProgressDialog(this);
                    progDialog->setMaximum(0);
                    progDialog->setMinimum(0);
                    progDialog->setWindowFlags(progDialog->windowFlags() & ~Qt::WindowCloseButtonHint);
                    progDialog->setMinimumSize(progDialog->sizeHint());
                    progDialog->setMaximumSize(progDialog->sizeHint());
                    progDialog->setMinimumDuration(0);
                    progDialog->setCancelButton(nullptr);
                    progDialog->setAutoClose(false);
                    progDialog->setAutoReset(false);
                    progDialog->setAttribute(Qt::WA_DeleteOnClose, true);
                    progDialog->setValue(0);
                    progDialog->setWindowTitle(tr("Clone"));
                    progDialog->show();
                    QString srcPath = selected_sysconfig->config_dir;
                    QString dstPath = vmDir;

                    std::thread copyThread([&finished, srcPath, dstPath, &errCode] {
                        errCode  = copyPath(srcPath, dstPath, true);
                        finished = true;
                    });
                    while (!finished) {
                        QApplication::processEvents();
                    }
                    copyThread.join();
                    progDialog->close();
                    if (!errCode) {
                        QDir(dstPath).removeRecursively();
                        QMessageBox::critical(this, tr("Clone"), tr("Failed to clone VM."), QMessageBox::Ok);
                        return;
                    }

                    QFileInfo configFileInfo(vmDir + CONFIG_FILE);
                    if (configFileInfo.exists()) {
                        auto *added = new VMManagerSystem(configFileInfo.absoluteFilePath());
                        if (added->isValid()) {
                            added->setDisplayName(edit->text());
                            vm_model->addConfigToModel(added);
                            const QModelIndex srcIndex = vm_model->getIndexForConfigFile(added->config_file);
                            if (srcIndex.isValid()) {
                                const QModelIndex mapped = proxy_model->mapFromSource(srcIndex);
                                ui->listView->setCurrentIndex(mapped);
                                ui->listView->scrollTo(mapped, QAbstractItemView::PositionAtCenter);
                            }
                        } else {
                            delete added;
                        }
                        // Background verification for any other filesystem changes
                        startBackgroundDiscovery();
                    } else {
                        QDir(dstPath).removeRecursively();
                        QMessageBox::critical(this, tr("Clone"), tr("Failed to clone VM."), QMessageBox::Ok);
                        return;
                    }
                }
            });

            QAction killIcon(tr("&Kill"));
            contextMenu.addAction(&killIcon);
            connect(&killIcon, &QAction::triggered, [this, parent] {
                QMessageBox msgbox(QMessageBox::Warning, tr("Warning"), tr("Killing a virtual machine can cause data loss. Only do this if the Beige process gets stuck.\n\nDo you really wish to kill the virtual machine \"%1\"?").arg(selected_sysconfig->displayName), QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No, parent);
                msgbox.exec();
                if (msgbox.result() == QMessageBox::Yes) {
                    disconnect(selected_sysconfig->process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), nullptr, nullptr);
                    selected_sysconfig->process->kill();
                }
            });
            killIcon.setEnabled(selected_sysconfig->process->state() == QProcess::Running);

            QAction clrNvram(tr("&Wipe NVRAM"));
            contextMenu.addAction(&clrNvram);
            connect(&clrNvram, &QAction::triggered, [this, parent] {
                QMessageBox msgbox(QMessageBox::Warning, tr("Warning"), tr("This will delete all NVRAM (and related) files of the virtual machine located in the \"nvr\" subdirectory. You'll have to reconfigure the BIOS (and possibly other devices inside the VM) settings again if applicable.\n\nAre you sure you want to wipe all NVRAM contents of the virtual machine \"%1\"?").arg(selected_sysconfig->displayName), QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No, parent);
                msgbox.exec();
                if (msgbox.result() == QMessageBox::Yes) {
                    if (QDir(selected_sysconfig->config_dir + "/nvr/").removeRecursively())
                        QMessageBox::information(this, tr("Success"), tr("Successfully wiped the NVRAM contents of the virtual machine \"%1\"").arg(selected_sysconfig->displayName));
                    else {
                        QMessageBox::critical(this, tr("Error"), tr("An error occurred trying to wipe the NVRAM contents of the virtual machine \"%1\"").arg(selected_sysconfig->displayName));
                    }
                }
            });
            clrNvram.setEnabled(selected_sysconfig->process->state() == QProcess::NotRunning);

            QAction deleteAction(tr("&Delete"));
            contextMenu.addAction(&deleteAction);
            connect(&deleteAction, &QAction::triggered, [this] {
                deleteSystem(selected_sysconfig);
            });
            deleteAction.setEnabled(selected_sysconfig->process->state() == QProcess::NotRunning);

            contextMenu.addSeparator();

            QAction openSystemFolderAction(tr("&Open folder…"));
            contextMenu.addAction(&openSystemFolderAction);
            connect(&openSystemFolderAction, &QAction::triggered, [indexAt] {
                if (const auto configDir = indexAt.data(VMManagerModel::Roles::ConfigDir).toString(); !configDir.isEmpty()) {
                    QDir dir(configDir);
                    if (!dir.exists())
                        dir.mkpath(".");

                    QDesktopServices::openUrl(QUrl(QString("file:///") + dir.canonicalPath()));
                }
            });

            QAction openPrinterFolderAction(tr("Open p&rinter tray…"));
            contextMenu.addAction(&openPrinterFolderAction);
            connect(&openPrinterFolderAction, &QAction::triggered, [indexAt] {
                if (const auto printerDir = indexAt.data(VMManagerModel::Roles::ConfigDir).toString() + QString("/printer/"); !printerDir.isEmpty()) {
                    QDir dir(printerDir);
                    if (!dir.exists())
                        dir.mkpath(".");

                    QDesktopServices::openUrl(QUrl(QString("file:///") + dir.canonicalPath()));
                }
            });

            QAction openScreenshotsFolderAction(tr("Open screenshots &folder…"));
            contextMenu.addAction(&openScreenshotsFolderAction);
            connect(&openScreenshotsFolderAction, &QAction::triggered, [indexAt] {
                if (const auto screenshotsDir = indexAt.data(VMManagerModel::Roles::ConfigDir).toString() + QString("/screenshots/"); !screenshotsDir.isEmpty()) {
                    QDir dir(screenshotsDir);
                    if (!dir.exists())
                        dir.mkpath(".");

                    QDesktopServices::openUrl(QUrl(QString("file:///") + dir.canonicalPath()));
                }
            });

            QAction showRawConfigFile(tr("Show &config file"));
            contextMenu.addAction(&showRawConfigFile);
            connect(&showRawConfigFile, &QAction::triggered, [this, indexAt] {
                if (const auto configFile = indexAt.data(VMManagerModel::Roles::ConfigFile).toString(); !configFile.isEmpty()) {
                    showTextFileContents(indexAt.data(Qt::DisplayRole).toString(), configFile);
                }
            });

            contextMenu.exec(ui->listView->viewport()->mapToGlobal(pos));
        } else {
            QMenu contextMenu("", ui->listView);

            QAction newMachineAction(tr("&New machine…"));
            contextMenu.addAction(&newMachineAction);
            connect(&newMachineAction, &QAction::triggered, this, &VMManagerMain::newMachineWizard);

            QAction addExistingAction(tr("&Add existing…"));
            contextMenu.addAction(&addExistingAction);
            connect(&addExistingAction, &QAction::triggered, this, &VMManagerMain::addExistingMachine);

            contextMenu.exec(ui->listView->viewport()->mapToGlobal(pos));
        }
    });

    connect(vm_model, &VMManagerModel::globalConfigurationChanged, this, &VMManagerMain::onGlobalConfigurationChanged);

    // Initial default details view
    vm_details = newDetailsPane(this, ui->detailsArea);
    ui->detailsArea->layout()->addWidget(vm_details);
    const QItemSelectionModel *selection_model = ui->listView->selectionModel();

    connect(selection_model, &QItemSelectionModel::currentChanged, this, &VMManagerMain::currentSelectionChanged);
    // If there are items in the model, make sure to select the first item by default.
    // When settings are loaded, the last selected item will be selected (if available)
    if (proxy_model->rowCount(QModelIndex()) > 0) {
        const QModelIndex first_index = proxy_model->index(0, 0);
        ui->listView->setCurrentIndex(first_index);
    }

    // Connect double-click to start VM
    connect(ui->listView, &QListView::doubleClicked, this, &VMManagerMain::startButtonPressed);

    // Connect Enter key to start VM
    auto enterShortcut = new QShortcut(QKeySequence(Qt::Key_Return), ui->listView);
    connect(enterShortcut, &QShortcut::activated, this, &VMManagerMain::startButtonPressed);

    // Load and apply settings
    loadSettings();
    if (vmmClassicDesign()) {
        ui->splitter->setSizes({ ui->detailsArea->width(), (ui->listView->minimumWidth() * 2) });
    } else {
        /* Beige: the sidebar keeps its width, the details take the rest */
        ui->splitter->setStretchFactor(0, 0);
        ui->splitter->setStretchFactor(1, 1);
        ui->splitter->setSizes({ 320, 1000 });
    }

    // Set up search bar
    connect(ui->searchBar, &QLineEdit::textChanged, this, &VMManagerMain::searchSystems);
    // Create the completer
    auto *completer = new QCompleter(this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    // Get the completer list
    const auto allStrings = getSearchCompletionList();
    // Set up the completer
    auto *completerModel = new QStringListModel(allStrings, completer);
    completer->setModel(completerModel);
    ui->searchBar->setCompleter(completer);

    QTimer::singleShot(0, this, [this] {
        // Set initial status bar after the event loop starts
        emit updateStatusRight(machineCountString());
        // Tell the mainwindow to enable the toolbar buttons if needed
        emit selectionOrStateChanged((this->proxy_model->rowCount(QModelIndex()) > 0) ? selected_sysconfig : nullptr);
    });

#ifdef UPDATE_CHECK
    // Start update check after a slight delay
    QTimer::singleShot(1000, this, [this] {
        if (vmm_update_check)
            backgroundUpdateCheckStart();
    });
#endif
}

VMManagerMain::~VMManagerMain()
{
    delete ui;
    delete vm_model;
}

void
VMManagerMain::reload()
{
    // Disconnect and save the old selection mdoel to be deleted later
    QItemSelectionModel *old_selection_model = ui->listView->selectionModel();
    disconnect(old_selection_model, &QItemSelectionModel::currentChanged, this, &VMManagerMain::currentSelectionChanged);
    // Disconnect and delete the model and proxy model 
    disconnect(vm_model, &VMManagerModel::systemDataChanged, this, &VMManagerMain::modelDataChange);
    disconnect(vm_model, nullptr, this, nullptr);
    disconnect(vm_model, &VMManagerModel::globalConfigurationChanged, this, nullptr);

    /* Reset the details view and toolbar to initial state. Before the model
       goes, as it deletes its machines and the details view still has one. */
    selected_sysconfig = new VMManagerSystem();
    vm_details->reset();
    emit selectionOrStateChanged(nullptr);

    delete proxy_model;
    delete vm_model;

    /* The chips filter the old proxy: make them anew */
    qDeleteAll(chips);
    chips.clear();

    // Create the new model and proxy model
    vm_model = new VMManagerModel;
    proxy_model = new StringListProxyModel(this);
    proxy_model->setSourceModel(vm_model);
    ui->listView->setModel(proxy_model);
    // Delete the old selection model
    delete old_selection_model;

    // Set up the new models
    proxy_model->setSortCaseSensitivity(Qt::CaseInsensitive);
    ui->listView->model()->sort(0, Qt::AscendingOrder);
    connect(vm_model, &VMManagerModel::systemDataChanged, this, &VMManagerMain::modelDataChange);
    /* Beige: the chips and counts follow machines coming and going */
    connect(vm_model, &QAbstractItemModel::rowsInserted, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &QAbstractItemModel::rowsRemoved, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &QAbstractItemModel::modelReset, this, &VMManagerMain::modelDataChange, Qt::QueuedConnection);
    connect(vm_model, &VMManagerModel::globalConfigurationChanged, this, &VMManagerMain::onGlobalConfigurationChanged);
#ifdef DISCORD
    discord->setModel(vm_model);
#endif
    const QItemSelectionModel *selection_model = ui->listView->selectionModel();
    connect(selection_model, &QItemSelectionModel::currentChanged, this, &VMManagerMain::currentSelectionChanged);

    // Update the search completer
    auto *completerModel = new QStringListModel(getSearchCompletionList(), ui->searchBar->completer());
    ui->searchBar->completer()->setModel(completerModel);

    // Load the cache for the (possibly new) path and start background discovery
    const auto config = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    const auto lastSelection = config->getStringValue("last_selection");
    delete config;
    vm_model->loadFromCache(lastSelection);
    startBackgroundDiscovery();

    // Notify the status bar (and rebuild the chips)
    modelDataChange();
}

void
VMManagerMain::updateGlobalSettings()
{
    vmm_main_window->updateSettings();
}

void
VMManagerMain::currentSelectionChanged(const QModelIndex &current,
                                       const QModelIndex &previous)
{
    if (!current.isValid())
        return;

    disconnect(selected_sysconfig->process, &QProcess::stateChanged, this, &VMManagerMain::vmStateChange);
    disconnect(selected_sysconfig, &VMManagerSystem::windowStatusChanged, this, &VMManagerMain::vmStateChange);
    disconnect(selected_sysconfig, &VMManagerSystem::clientProcessStatusChanged, this, &VMManagerMain::vmStateChange);

    const auto mapped_index = proxy_model->mapToSource(current);
    selected_sysconfig      = vm_model->getConfigObjectForIndex(mapped_index);
    vm_details->updateData(selected_sysconfig);

    // Emit that the selection changed, include with the process state
    emit selectionOrStateChanged(selected_sysconfig);

    connect(selected_sysconfig->process, &QProcess::stateChanged, this, &VMManagerMain::vmStateChange);
    connect(selected_sysconfig, &VMManagerSystem::windowStatusChanged, this, &VMManagerMain::vmStateChange);
    connect(selected_sysconfig, &VMManagerSystem::clientProcessStatusChanged, this, &VMManagerMain::vmStateChange);

}

void
VMManagerMain::settingsButtonPressed()
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->launchSettings();
}

void
VMManagerMain::startButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->startButtonPressed();
}

void
VMManagerMain::restartButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->restartButtonPressed();
}

void
VMManagerMain::pauseButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->pauseButtonPressed();
}

void
VMManagerMain::shutdownRequestButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->shutdownRequestButtonPressed();
}

void
VMManagerMain::shutdownForceButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->shutdownForceButtonPressed();
}

void
VMManagerMain::cadButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->cadButtonPressed();
}

void
VMManagerMain::screenshotButtonPressed() const
{
    if (!currentSelectionIsValid())
        return;

    selected_sysconfig->screenshotButtonPressed();
}

QLineEdit *
VMManagerMain::searchField() const
{
    return ui->searchBar;
}

/* Beige: one chip per processor family the machines have, with its count;
   rebuilt when the families change, otherwise only counted again. */
void
VMManagerMain::rebuildChips()
{
    if (!chipBox)
        return;
    QMap<QString, int> families;
    const int          total = vm_model->rowCount(QModelIndex());
    for (int row = 0; row < total; row++)
        families[vm_model->data(vm_model->index(row), VMManagerModel::Roles::CpuFamily).toString()]++;

    QStringList wanted = { QString() };
    wanted << families.keys();
    QStringList have;
    for (const auto *chip : chips)
        have << chip->property("family").toString();

    auto *proxy = static_cast<StringListProxyModel *>(proxy_model);
    if (wanted != have) {
        QString current = proxy->getCpuFamily();
        if (!current.isEmpty() && !families.contains(current)) {
            current.clear();
            proxy->setCpuFamily(QString());
        }
        qDeleteAll(chips);
        chips.clear();
        for (const auto &family : wanted) {
            auto *chip = new WbChip(family.isEmpty() ? tr("All") : family, family.isEmpty() ? total : families[family], chipBox);
            chip->setProperty("family", family);
            chip->setChecked(family == current);
            chip->setToolTip(family.isEmpty() ? tr("Show every machine") : tr("Show only machines with this processor family"));
            connect(chip, &QAbstractButton::clicked, this, [this, chip] {
                const QString family = chip->property("family").toString();
                for (auto *c : chips)
                    c->setChecked(c == chip);
                static_cast<StringListProxyModel *>(proxy_model)->setCpuFamily(family);
                if (ui->listView->currentIndex().isValid())
                    ui->listView->scrollTo(ui->listView->currentIndex());
            });
            chipBox->layout()->addWidget(chip);
            chips << chip;
        }
        chipBox->layout()->invalidate();
        chipBox->updateGeometry();
        chipBox->layout()->activate();
    } else {
        for (auto *chip : chips) {
            const QString family = chip->property("family").toString();
            chip->setCount(family.isEmpty() ? total : families[family]);
        }
    }
}

void
VMManagerMain::addExistingMachine()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Add an existing machine: choose its folder"), QString(vmm_path));
    if (dir.isEmpty())
        return;
    const QFileInfo cfg(QDir(dir).filePath(CONFIG_FILE));
    if (!cfg.exists()) {
        QMessageBox::warning(this, tr("Add existing"), tr("There is no %1 in %2: that folder is not a machine.").arg(CONFIG_FILE, QDir::toNativeSeparators(dir)));
        return;
    }
    if (vm_model->getIndexForConfigFile(cfg).isValid()) {
        QMessageBox::information(this, tr("Add existing"), tr("That machine is already in the list."));
        return;
    }

    QString target = cfg.absoluteFilePath();
    const QString machines = QDir(vmm_path).canonicalPath();
    if (!cfg.canonicalFilePath().startsWith(machines + "/", Qt::CaseInsensitive)) {
        /* Machines live in the machines folder: copy it there, so the whole
           set stays together and moves with Beige */
        QString name = QFileInfo(dir).fileName();
        QString dest = QDir(machines).filePath(name);
        for (int n = 2; QDir(dest).exists(); n++)
            dest = QDir(machines).filePath(QString("%1 (%2)").arg(name).arg(n));
        if (QMessageBox::question(this, tr("Add existing"),
                                  tr("The machine will be copied into the machines folder:\n%1\n\nThe original stays where it is.").arg(QDir::toNativeSeparators(dest)))
            != QMessageBox::Yes)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = copyPath(dir, dest, false);
        QApplication::restoreOverrideCursor();
        if (!ok) {
            QDir(dest).removeRecursively();
            QMessageBox::critical(this, tr("Add existing"), tr("The machine could not be copied."));
            return;
        }
        target = QDir(dest).filePath(CONFIG_FILE);
    }

    auto *added = new VMManagerSystem(target);
    if (!added->isValid()) {
        delete added;
        return;
    }
    vm_model->addConfigToModel(added);
    const QModelIndex srcIndex = vm_model->getIndexForConfigFile(added->config_file);
    if (srcIndex.isValid()) {
        const QModelIndex mapped = proxy_model->mapFromSource(srcIndex);
        ui->listView->setCurrentIndex(mapped);
        ui->listView->scrollTo(mapped, QAbstractItemView::PositionAtCenter);
    }
}

void
VMManagerMain::updateDisplayName(const QModelIndex &index)
{
    QDialog dialog;
    dialog.setMinimumWidth(400);
    dialog.setWindowTitle(tr("Set display name"));
    const auto layout = new QVBoxLayout(&dialog);
    const auto label  = new QLabel(tr("Enter the new display name (blank to reset)"));
    label->setAlignment(Qt::AlignHCenter);
    label->setContentsMargins(QMargins(0, 0, 0, 5));
    layout->addWidget(label);
    const auto lineEdit = new QLineEdit(index.data().toString(), &dialog);
    layout->addWidget(lineEdit);
    lineEdit->selectAll();

    const auto buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttonBox);

    connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (const bool accepted = dialog.exec() == QDialog::Accepted; accepted) {
        const auto mapped_index = proxy_model->mapToSource(index);
        vm_model->updateDisplayName(mapped_index, lineEdit->text());
        selected_sysconfig = vm_model->getConfigObjectForIndex(mapped_index);
        vm_details->updateData(selected_sysconfig);
        ui->listView->scrollTo(ui->listView->currentIndex(), QAbstractItemView::PositionAtCenter);
    }
}

void
VMManagerMain::loadSettings()
{
    const auto config        = new VMManagerConfig(VMManagerConfig::ConfigType::General);
    const auto lastSelection = config->getStringValue("last_selection");
    regexSearch = vmm_regex_search;

    const auto matches = ui->listView->model()->match(vm_model->index(0, 0), VMManagerModel::Roles::ConfigName, QVariant::fromValue(lastSelection));
    if (!matches.empty()) {
        ui->listView->setCurrentIndex(matches.first());
        ui->listView->scrollTo(ui->listView->currentIndex(), QAbstractItemView::PositionAtCenter);
    }
}
bool
VMManagerMain::currentSelectionIsValid() const
{
    return ui->listView->currentIndex().isValid() && selected_sysconfig->isValid();
}

// Used from MainWindow during app exit to obtain and persist the current selection
QString
VMManagerMain::getCurrentSelection() const
{
    return ui->listView->currentIndex().data(VMManagerModel::Roles::ConfigName).toString();
}

void
VMManagerMain::searchSystems(const QString &text) const
{
    // Escape the search text string unless regular expression searching is enabled.
    // When escaped, the search string functions as a plain text match.
    const auto               searchText = regexSearch ? text : QRegularExpression::escape(text);
    const QRegularExpression regex(searchText, QRegularExpression::CaseInsensitiveOption);
    if (!regex.isValid()) {
        qDebug() << "Skipping, invalid regex";
        return;
    }
    proxy_model->setFilterRegularExpression(regex);
    // Searching (filtering) can cause the list view to change. If there is still a valid selection,
    // make sure to scroll to it
    if (ui->listView->currentIndex().isValid()) {
        ui->listView->scrollTo(ui->listView->currentIndex(), QAbstractItemView::PositionAtCenter);
    }
}

void
VMManagerMain::newMachineWizard()
{
    const auto wizard = new VMManagerAddMachine(this);
    if (wizard->exec() == QDialog::Accepted) {
        const auto newName = wizard->field("systemName").toString();
#ifdef CUSTOM_SYSTEM_LOCATION
        const auto systemDir = wizard->field("systemLocation").toString();
#else
        const auto systemDir = QDir(vmm_path).path();
#endif
        const auto existingConfiguration = wizard->field("existingConfiguration").toString();
        const auto displayName           = wizard->field("displayName").toString();
        addNewSystem(newName, systemDir, displayName, existingConfiguration);
    }
}

void
VMManagerMain::addNewSystem(const QString &name, const QString &dir, const QString &displayName, const QString &configFile)
{
    const auto newSystemDirectory = QDir(QDir::cleanPath(dir + "/" + name));

    // qt replaces `/` with native separators
    const auto newSystemConfigFile = QFileInfo(newSystemDirectory.path() + "/" + CONFIG_FILE);
    if (newSystemConfigFile.exists() || newSystemDirectory.exists()) {
        QMessageBox::critical(this, tr("Directory in use"), tr("The selected directory is already in use. Please select a different directory."));
        return;
    }
    // Create the directory
    const QDir qmkdir;
    if (const bool mkdirResult = qmkdir.mkpath(newSystemDirectory.path()); !mkdirResult) {
        QMessageBox::critical(this, tr("Create directory failed"), tr("Unable to create the directory for the new system"));
        return;
    }
    // If specified, write the contents of the configuration file before starting
    if (!configFile.isEmpty()) {
        const auto configPath = newSystemConfigFile.absoluteFilePath();
        const auto file       = new QFile(configPath);
        if (!file->open(QIODevice::WriteOnly)) {
            qWarning() << "Unable to open file " << configPath;
            QMessageBox::critical(this, tr("Configuration write failed"), tr("Unable to open the configuration file at %1 for writing").arg(configPath));
            return;
        }
        file->write(configFile.toUtf8());
        file->flush();
        file->close();
    }

    const auto new_system = new VMManagerSystem(newSystemConfigFile.absoluteFilePath());
    new_system->launchSettings();
    // Handle this in a closure so we can capture the temporary new_system object
    disconnect(new_system->process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), nullptr, nullptr);
    connect(new_system->process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            [=](const int exitCode, const QProcess::ExitStatus exitStatus) {
                bool fail = false;
                if (exitCode != 0 || exitStatus != QProcess::NormalExit) {
                    qInfo().nospace().noquote() << "Abnormal program termination while creating new system: exit code " << exitCode << ", exit status " << exitStatus;
                    qInfo() << "Not adding system due to errors";
                    QString errMsg = tr("The virtual machine \"%1\"'s process has unexpectedly terminated with exit code %2.").arg((!displayName.isEmpty() ? displayName : name), QString("%1 (0x%2)").arg(QString::number(exitCode), QString::number(static_cast<uint>(exitCode), 16)));
                    QMessageBox::critical(this, tr("Error adding system"),
                                          QString("%1\n\n%2").arg(errMsg, tr("The system will not be added.")));
                    fail = true;
                }
                // Create a new QFileInfo because the info from the old one may be cached
                if (const auto fi = QFileInfo(new_system->config_file.absoluteFilePath()); !fi.exists()) {
                    // No config file which means the cancel button was pressed in the settings dialog
                    // Attempt to clean up the directory that was created
                    const QDir qrmdir;
                    if (const bool result = qrmdir.rmdir(newSystemDirectory.path()); !result) {
                        qWarning() << "Error cleaning up the old directory for canceled operation. Continuing anyway.";
                    }
                    fail = true;
                }
                if (fail) {
                    // Cancel (or failure): leave the previous selection unchanged
                    delete new_system;
                    return;
                }

                // Success: add the new VM immediately so it appears without waiting for a scan
                const auto newPath = new_system->config_file.absoluteFilePath();
                delete new_system;

                auto *added = new VMManagerSystem(newPath);
                if (added->isValid()) {
                    if (!displayName.isEmpty())
                        added->setDisplayName(displayName);
                    vm_model->addConfigToModel(added);

                    const QModelIndex srcIndex = vm_model->getIndexForConfigFile(added->config_file);
                    if (srcIndex.isValid()) {
                        const QModelIndex mapped = proxy_model->mapFromSource(srcIndex);
                        ui->listView->setCurrentIndex(mapped);
                        ui->listView->scrollTo(mapped, QAbstractItemView::PositionAtCenter);
                    }
                } else {
                    delete added;
                }

                // Verify the rest of the filesystem in the background (no blocking dialog)
                startBackgroundDiscovery();
            });
}

void
VMManagerMain::deleteSystem(VMManagerSystem *sysconfig)
{
    const VMManagerConfig config(VMManagerConfig::ConfigType::General);
    int trash = vmm_delete_to_trash;
    QString msgboxText = tr("Do you really want to delete the virtual machine \"%1\" and all its files?").arg(sysconfig->displayName);
    if (!trash)
        msgboxText.append(QStringLiteral(" ") % tr("This action cannot be undone!"));
    QMessageBox msgbox(QMessageBox::Icon::Warning, tr("Warning"), msgboxText, QMessageBox::StandardButton::Yes | QMessageBox::StandardButton::No, qobject_cast<QWidget *>(this->parent()));
    msgbox.exec();
    if (msgbox.result() == QMessageBox::Yes) {
        bool rmdirResult;
        if (trash) {
            auto qrmdir = new QFile(sysconfig->config_dir);
            rmdirResult = qrmdir->moveToTrash();
        } else
        {
            auto qrmdir = new QDir(sysconfig->config_dir);
            rmdirResult = qrmdir->removeRecursively();
        }

        if (!rmdirResult) {
            QMessageBox::critical(this, tr("Remove directory failed"), tr("Some files in the machine's directory were unable to be deleted. Please delete them manually."));
            return;
        }
        // Remove every cache section that points at this config
        // (older vmm.ini files can contain the same machine under multiple UUIDs)
        QString target = sysconfig->config_file.canonicalFilePath();
        if (target.isEmpty())
            target = sysconfig->config_file.absoluteFilePath();
#ifdef Q_OS_WIN
        target = target.toLower();
#endif
        const auto groups = config.settings->childGroups();
        for (const auto &uuid : groups) {
            if (uuid.isEmpty() || uuid == "General")
                continue;
            config.settings->beginGroup(uuid);
            QString cfg = config.settings->value("config_file").toString();
            config.settings->endGroup();
            if (cfg.isEmpty())
                continue;
            QString key = QFileInfo(cfg).canonicalFilePath();
            if (key.isEmpty())
                key = QFileInfo(cfg).absoluteFilePath();
#ifdef Q_OS_WIN
            key = key.toLower();
#endif
            if (key == target || uuid == sysconfig->uuid)
                config.settings->remove(uuid);
        }
        vm_model->removeConfigFromModel(sysconfig);

        if (selected_sysconfig == sysconfig) {
            /* No other machine took the selection (none left, or none shown):
               get rid of this one's leftovers while it still exists */
            selected_sysconfig = new VMManagerSystem();
            vm_details->reset();
            /* tell the mainwindow to disable the toolbar buttons */
            emit selectionOrStateChanged(nullptr);
        }
        delete sysconfig;
    }
}

QStringList
VMManagerMain::getSearchCompletionList() const
{
    QSet<QString> uniqueStrings;
    for (int row = 0; row < vm_model->rowCount(QModelIndex()); ++row) {
        QModelIndex index    = vm_model->index(row, 0);
        auto        fullList = vm_model->data(index, VMManagerModel::Roles::SearchList).toStringList();
        QSet        uniqueSet(fullList.begin(), fullList.end());
        uniqueStrings.unite(uniqueSet);
    }
    // Convert the set back to a QStringList
    QStringList allStrings = uniqueStrings.values();
    return allStrings;
}

QString
VMManagerMain::machineCountString(QString states) const
{
    const auto count = vm_model->rowCount(QModelIndex());
    QString    text  = (count == 1) ? tr("1 machine") : tr("%1 machines").arg(count);
    if (!states.isEmpty())
        text.append(QString::fromUtf8("  ·  ")).append(states);
    return text;
}

QList<int>
VMManagerMain::getPaneSizes() const
{
    return ui->splitter->sizes();
}

void
VMManagerMain::setPaneSizes(const QList<int> &sizes)
{
    ui->splitter->setSizes(sizes);
}

void
VMManagerMain::modelDataChange()
{
    // Model data has changed. This includes process status.
    // Update the counts / totals accordingly
    auto        modelStats = vm_model->getProcessStats();
    QStringList stats;
    const auto  dot = [](const QColor &c, const QString &text) {
        return QString("<span style=\"color:%1\">●</span> %2").arg(c.name(), text.toHtmlEscaped());
    };
    const int running = modelStats.value(VMManagerSystem::ProcessStatus::Running);
    const int paused  = modelStats.value(VMManagerSystem::ProcessStatus::Paused);
    const int waiting = modelStats.value(VMManagerSystem::ProcessStatus::PausedWaiting) + modelStats.value(VMManagerSystem::ProcessStatus::RunningWaiting);
    if (running)
        stats.append(dot(Workbench::running(), tr("%1 running").arg(running)));
    if (paused)
        stats.append(dot(Workbench::paused(), tr("%1 paused").arg(paused)));
    if (waiting)
        stats.append(dot(Workbench::paused(), tr("%1 waiting").arg(waiting)));
    auto states = stats.join(QString::fromUtf8("  ·  "));
    emit updateStatusRight(machineCountString(states));
    rebuildChips();

    /* Beige: show a machine rather than an empty page */
    if (!ui->listView->currentIndex().isValid() && (proxy_model->rowCount(QModelIndex()) > 0))
        ui->listView->setCurrentIndex(proxy_model->index(0, 0));
}

void
VMManagerMain::vmStateChange()
{
    if (!currentSelectionIsValid())
        return;

    emit selectionOrStateChanged(selected_sysconfig);
}

void
VMManagerMain::onPreferencesUpdated()
{
    // Only reload values that we care about
    const auto oldRegexSearch = regexSearch;
    regexSearch               = vmm_regex_search;
    if (oldRegexSearch != regexSearch)
        ui->searchBar->clear();

#ifdef DISCORD
    discord->loadSettings();
#endif
}

void
VMManagerMain::sendGlobalConfigurationChanged(const VMManagerSystem *except) const
{
    if (vm_model)
        vm_model->sendGlobalConfigurationChanged(except);
}

void
VMManagerMain::onGlobalConfigurationChanged(const VMManagerSystem *sender) const
{
    /* Apply the changes here, then pass them on to the other running machines */
    vmm_main_window->updateSettings();
    sendGlobalConfigurationChanged(sender);
}

void
VMManagerMain::onLanguageUpdated()
{
    vm_model->refreshConfigs();
    modelDataChange();
#ifdef DISCORD
    // Retranslate the activity
    discord->loadSettings();
#endif
    ui->searchBar->setPlaceholderText(vmmClassicDesign() ? tr("Search") : tr("Search machines, CPUs, cards…"));
    /* Hack to work around details widgets not being re-translatable
       without going through layers of abstraction */
    ui->detailsArea->layout()->removeWidget(vm_details);
    delete vm_details;
    vm_details = newDetailsPane(this);
    ui->detailsArea->layout()->addWidget(vm_details);
    if (vm_model->rowCount(QModelIndex()) > 0)
        vm_details->updateData(selected_sysconfig);
    /* Retranslating the main window brought back the default texts of the toolbar */
    vmStateChange();
}

#ifdef Q_OS_WINDOWS
void
VMManagerMain::onDarkModeUpdated()
{
    vm_details->updateStyle();
}
#endif

int
VMManagerMain::getActiveMachineCount()
{
    return vm_model->getActiveMachineCount();
}

#ifdef UPDATE_CHECK
void
VMManagerMain::backgroundUpdateCheckStart() const
{
    auto updateChannel = UpdateCheck::UpdateChannel::CI;
#    ifdef RELEASE_BUILD
    updateChannel = UpdateCheck::UpdateChannel::Stable;
#    endif
    const auto updateCheck = new UpdateCheck(updateChannel);
    connect(updateCheck, &UpdateCheck::updateCheckComplete, this, &VMManagerMain::backgroundUpdateCheckComplete);
    connect(updateCheck, &UpdateCheck::updateCheckError, this, &VMManagerMain::backgroundUpdateCheckError);
    updateCheck->checkForUpdates();
}

void
VMManagerMain::backgroundUpdateCheckComplete(const UpdateCheck::UpdateResult &result)
{
    qDebug() << "Check complete: update available?" << result.updateAvailable;
    if (result.updateAvailable) {
        auto       type          = result.channel == UpdateCheck::UpdateChannel::CI ? tr("build") : tr("version");
        const auto updateMessage = tr("An update to Beige is available: %1 %2").arg(type, result.latestVersion);
        emit       updateStatusLeft(updateMessage);
    }
}

void
VMManagerMain::backgroundUpdateCheckError(const QString &errorMsg)
{
    qDebug() << "Update check failed with the following error:" << errorMsg;
    emit updateStatusLeft(tr("An error has occurred while checking for updates: %1").arg(errorMsg));
}
#endif

void
VMManagerMain::showTextFileContents(const QString &title, const QString &path)
{
    // Make sure we can open the file
    const auto fi = QFileInfo(path);
    if (!fi.exists()) {
        qWarning("Requested file does not exist: %s", path.toUtf8().constData());
        return;
    }
    // Read the file
    QFile displayFile(path);
    if (!displayFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning("Couldn't open the file: error %d", displayFile.error());
        return;
    }
    const QString configFileContents = displayFile.readAll();
    displayFile.close();

    const auto textDisplayDialog = new QDialog(this);
    textDisplayDialog->setMinimumSize(QSize(540, 360));
    textDisplayDialog->setWindowTitle(QString("%1 - %2").arg(title, fi.fileName()));

    const auto textEdit      = new QPlainTextEdit();
    const auto monospaceFont = new QFont();
#ifdef Q_OS_WINDOWS
    monospaceFont->setFamily("Consolas");
#elif defined(Q_OS_MACOS)
    monospaceFont->setFamily("Menlo");
#else
    monospaceFont->setFamily("Monospace");
#endif
    monospaceFont->setStyleHint(QFont::Monospace);
    monospaceFont->setFixedPitch(true);
    textEdit->setFont(*monospaceFont);
    textEdit->setReadOnly(true);
    textEdit->setPlainText(configFileContents);
    const auto buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok);
    connect(buttonBox, &QDialogButtonBox::accepted, textDisplayDialog, &QDialog::accept);
    const auto layout = new QVBoxLayout();
    textDisplayDialog->setLayout(layout);
    textDisplayDialog->layout()->addWidget(textEdit);
    textDisplayDialog->layout()->addWidget(buttonBox);
    textDisplayDialog->exec();
}


void
VMManagerMain::loadFromCache(const QString &selectName)
{
    if (vm_model)
        vm_model->loadFromCache(selectName);
}

void
VMManagerMain::startBackgroundDiscovery()
{
    if (vm_model)
        vm_model->startBackgroundDiscovery();
}
