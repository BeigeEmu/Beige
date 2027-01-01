/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige VM manager system module
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QString>
#include <QDirIterator>
#include <QDebug>
#include <QTimer>
#include <QSettings>
#include <QApplication>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QtNetwork>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QWindow>
#include "qt_util.hpp"
#include "qt_vmmanager_system.hpp"
// #include "qt_vmmanager_details_section.hpp"
#include "qt_vmmanager_detailsection.hpp"

#ifdef Q_OS_WINDOWS
#    include <windows.h>
#endif

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/video.h>
#include <beige/vid_pc98_wab.h>
#include <beige/vid_capture.h>
// #include <beige/vid_xga_device.h>
#include <beige/machine.h>
#include <beige/plat.h>
#include <beige/sound.h>
#include <cpu_table.h>
#include <beige/thread.h> // required for network.h
#include <beige/timer.h>  // required for network.h and fdd.h
#include <beige/cdrom.h>
#include <beige/cdrom_interface.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h> // required for rdisk.h and mo.h
#include <beige/rdisk.h>
#include <beige/mo.h>
#include <beige/scsi_tape.h>
#include <beige/md.h>
#include <beige/fdd.h>
#include <beige/fdc_ext.h>
#include <beige/hdc.h>
#include <beige/hdd.h>
#include <beige/gameport.h>
#include <beige/isartc.h>
#include <beige/isamem.h>
#include <beige/isarom.h>
#include <beige/pcmcia.h>
#include <beige/lpt.h>
#include <beige/midi.h>
#include <beige/network.h>
#include <beige/keyboard.h>
#include <beige/mouse.h>
#include <beige/char.h>
}

using namespace VMManager;

VMManagerSystem::VMManagerSystem(const QString &sysconfig_file)
{

    // The Beige configuration file
    config_file = QFileInfo(sysconfig_file);
    // The default name of the system. This is the name of the directory
    // that contains the beige configuration file
    config_name = config_file.dir().dirName();
    // The full path of the directory that contains the beige configuration file
    config_dir = shortened_dir = config_file.dir().absolutePath();
    process_status             = ProcessStatus::Stopped;
    // In the configuration file the UUID is used as a unique value
    uuid = util::generateUuid(sysconfig_file);
    // That unique value is used to map the information to each individual system.
    config_settings = new VMManagerConfig(VMManagerConfig::ConfigType::System, uuid);

    // On non-windows platforms, shortened_dir will replace the home directory path with ~
    // and be used as the tool tip in the list view
#if not defined(Q_OS_WINDOWS)
    if (config_dir.startsWith(QDir::homePath())) {
        shortened_dir.replace(QDir::homePath(), "~");
    }
#endif
    loadSettings();
    setupPaths();
    // Paths must be setup before vars!
    setupVars();

    serverIsRunning = false;
    settingsOnly    = false;
    window_obscured = false;

    findBeigeBinary();
    platform = QApplication::platformName();
    process  = new QProcess();
    process->setInputChannelMode(QProcess::ForwardedInputChannel);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    connect(process, &QProcess::stateChanged, this, &VMManagerSystem::processStatusChanged);
    previewTimer = new QTimer(this);
    previewTimer->setInterval(30000);
    connect(previewTimer, &QTimer::timeout, this, &VMManagerSystem::requestPreview);

    // Server type for this instance (Standard should always be used instead of Legacy)
    socket_server_type = VMManagerServerSocket::ServerType::Standard;
    socket_server      = new VMManagerServerSocket(config_file, socket_server_type);
    connect(socket_server, &VMManagerServerSocket::dataReceived, this, &VMManagerSystem::dataReceived);
    connect(socket_server, &VMManagerServerSocket::windowStatusChanged, this, &VMManagerSystem::windowStatusChangeReceived);
    connect(socket_server, &VMManagerServerSocket::runningStatusChanged, this, &VMManagerSystem::runningStatusChangeReceived);
    connect(socket_server, &VMManagerServerSocket::configurationChanged, this, &VMManagerSystem::configurationChangeReceived);
    connect(socket_server, &VMManagerServerSocket::globalConfigurationChanged, this, &VMManagerSystem::globalConfigurationChanged);
    connect(socket_server, &VMManagerServerSocket::winIdReceived, this, [this](WId id) { this->id = id; });
    connect(socket_server, &VMManagerServerSocket::windowActivated, this, &VMManagerSystem::windowActivated);

    // NOTE: When unique names or UUIDs are written to the individual VM config file, use that
    // here instead of the auto-generated unique_name
    // Save settings once everything is initialized
    saveSettings();
}

VMManagerSystem::~VMManagerSystem()
{
    delete socket_server;
}

QVector<VMManagerSystem *>
VMManagerSystem::scanForConfigs(QWidget *parent, const QString &searchPath)
{
    Q_UNUSED(parent);
    QElapsedTimer scanTimer;
    scanTimer.start();
    QVector<VMManagerSystem *> system_configs;

    const auto        config_file_name = QString(CONFIG_FILE);
    const QStringList filters          = { config_file_name };
    QStringList       matches;
    QString           search_directory;

    search_directory = searchPath.isEmpty() ? vmm_path : searchPath;

    if (!QDir(search_directory).exists()) {
        // qWarning() << "Path" << search_directory << "does not exist. Cannot continue";
        QDir(search_directory).mkpath(".");
        // return {};
    }

    QDirIterator dir_iterator(search_directory, filters, QDir::Files, QDirIterator::Subdirectories);

    qInfo("Searching %s for %s", qPrintable(search_directory), qPrintable(config_file_name));

    QElapsedTimer timer;
    timer.start();
    while (dir_iterator.hasNext()) {
        QString filename = dir_iterator.next();
        QString root_cfg;
        if ((search_directory[search_directory.size() - 1] == '/') || (search_directory[search_directory.size() - 1] == '\\'))
            root_cfg = QString("%1%2").arg(search_directory, config_file_name);
        else
            root_cfg = QString("%1/%2").arg(search_directory, config_file_name);
        if (filename.compare(root_cfg, Qt::CaseInsensitive) != 0)
            matches.append(filename);
    }

    const auto scanElapsed = timer.elapsed();
    qDebug().noquote().nospace() << "Found " << matches.size() << " configs in " << search_directory << ". Scan took " << scanElapsed << " ms";

    timer.restart();
    // foreach (QFileInfo hit, matches) {
    //     system_configs.append(new VMManagerSystem(hit));
    // }

    for (const auto &filename : matches)
        system_configs.append(new VMManagerSystem(filename));

    if (matches.size()) {
        auto elapsed = timer.elapsed();
        qDebug() << "Load loop took" << elapsed << "ms for" << matches.size() << "loads";
        qDebug() << "Overall scan time was" << scanTimer.elapsed() << "ms, average" << elapsed / matches.size() << "ms / load";
    }
    return system_configs;
}

/* A section's keys in order, so that the first card is listed first: the hash
   has them in another order at each start */
static QStringList
sortedKeys(const QHash<QString, QString> &config)
{
    QStringList keys = config.keys();
    keys.sort();
    return keys;
}

/* The size in bytes of hard disk <key> ("hdd_NN") of a machine in <dir>.
   hdd_NN_parameters = sectors, heads, cylinders, write protection, bus. Only a
   SASI disk can have other than 512-byte sectors; as on the settings page, its
   image says so, or else its format. */
static qint64
hardDiskBytes(const QHash<QString, QString> &config, const QString &key, const QString &dir, uint32_t *sector_size)
{
    const QStringList pieces = config[key + "_parameters"].split(",");

    *sector_size = 512;
    if (pieces.last().trimmed() == "sasi") {
        /* As the machine reads it: relative to its folder or the emulator's, or absolute. */
        QString name = config[key + "_fn"];
        if (name.startsWith("<exe_path>/"))
            name = QDir(QString::fromUtf8(exe_path)).filePath(name.mid(11));
        const QByteArray fn   = QDir(dir).filePath(name).toUtf8();
        hdd_image_info_t info = {};
        if ((hdd_image_probe(fn.constData(), &info) == HDD_IMAGE_OK) && info.sector_size)
            *sector_size = info.sector_size;
        else if (image_is_hdi(fn.constData()) || image_is_nhd(fn.constData(), 0) || image_is_thd(fn.constData()))
            *sector_size = 256;
    }
    return pieces.value(0).trimmed().toLongLong() * pieces.value(1).trimmed().toLongLong()
        * pieces.value(2).trimmed().toLongLong() * *sector_size;
}

/* The model of hard disk <key>: the one typed for a generic drive, or the name
   of its speed preset without the interface in front ("[ATA-7] "). */
static QString
hardDiskModel(const QHash<QString, QString> &config, const QString &key, const QString &bus)
{
    static const QRegularExpression tag("^\\[[^\\]]*\\]\\s*");

    /* As load_hard_disks() has it. */
    const bool    slow  = (bus == "ide") || (bus == "esdi") || (bus == "atapi") || (bus == "scsi") || (bus == "lpt");
    QString       speed = config.value(key + "_speed", slow ? "1997_5400rpm" : "ramdisk");
    if (speed == "HDD2616")
        speed = "MK2101MAN";
    const int     preset = hdd_preset_get_from_internal_name(speed.toUtf8().data());
    const QString name   = QString::fromUtf8(hdd_preset_getname(preset));
    if (!hdd_preset_is_generic(preset))
        return QString(name).remove(tag);
    const QString typed = (config.value(key + "_vendor") + " " + config.value(key + "_model")).simplified();
    return typed.isEmpty() ? QString(name).replace("[Generic]", "Generic") : typed;
}

// Case-folded canonical path for deduplication (Windows paths are case-insensitive)
static QString normalizedConfigKey(const QString &path)
{
    const QFileInfo fi(path);
    QString key = fi.canonicalFilePath();
    if (key.isEmpty())
        key = fi.absoluteFilePath();
#ifdef Q_OS_WIN
    key = key.toLower();
#endif
    return key;
}

QVector<VMManagerSystem *>
VMManagerSystem::loadFromCache()
{
    QVector<VMManagerSystem *> cached;
    char buf[1024] = {};
    plat_get_global_config_dir(buf, sizeof(buf));
    const auto vmmIni = QDir(QString::fromUtf8(buf)).filePath("vmm.ini");
    if (!QFile::exists(vmmIni))
        return cached;

    QSettings settings(vmmIni, QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    settings.setIniCodec("UTF-8");
#endif
    const auto groups = settings.childGroups();
    for (const auto &uuid : groups) {
        if (uuid.isEmpty() || uuid == "General")
            continue;
        settings.beginGroup(uuid);
        const auto cfgPath = settings.value("config_file").toString();
        settings.endGroup();
        if (cfgPath.isEmpty())
            continue;
        const QFileInfo fi(cfgPath);
        if (!fi.exists() || !fi.isFile())
            continue;
        // Skip the root config if it somehow got stored
        if (fi.fileName().compare(QString(CONFIG_FILE), Qt::CaseInsensitive) != 0)
            continue;
        auto *sys = new VMManagerSystem(cfgPath);
        if (sys->isValid())
            cached.append(sys);
        else
            delete sys;
    }
    qDebug() << "Loaded" << cached.size() << "VMs from vmm.ini cache";
    return cached;
}

QStringList
VMManagerSystem::cachedConfigPaths()
{
    QStringList paths;
    char buf[1024] = {};
    plat_get_global_config_dir(buf, sizeof(buf));
    const auto vmmIni = QDir(QString::fromUtf8(buf)).filePath("vmm.ini");
    if (!QFile::exists(vmmIni))
        return paths;

    QSettings settings(vmmIni, QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    settings.setIniCodec("UTF-8");
#endif
    const auto groups = settings.childGroups();
    for (const auto &uuid : groups) {
        if (uuid.isEmpty() || uuid == "General")
            continue;
        settings.beginGroup(uuid);
        const auto cfgPath = settings.value("config_file").toString();
        settings.endGroup();
        if (cfgPath.isEmpty())
            continue;
        const QFileInfo fi(cfgPath);
        if (!fi.exists() || !fi.isFile())
            continue;
        if (fi.fileName().compare(QString(CONFIG_FILE), Qt::CaseInsensitive) != 0)
            continue;
        // The section key must be the UUID derived from the config path
        // (the same value stored in 86box.cfg). Anything else is a stale duplicate.
        const QString expected = util::generateUuid(cfgPath);
        if (uuid.compare(expected, Qt::CaseInsensitive) != 0)
            continue;
        const QString key = normalizedConfigKey(cfgPath);
        if (key.isEmpty())
            continue;
        bool already = false;
        for (const auto &existing : paths) {
            if (normalizedConfigKey(existing) == key) {
                already = true;
                break;
            }
        }
        if (!already)
            paths.append(cfgPath);
    }
    return paths;
}

QString
VMManagerSystem::generateTemporaryFilename()
{
    QTemporaryFile tempFile;
    // File will be closed once the QTemporaryFile object goes out of scope
    tempFile.setAutoRemove(true);
    if (tempFile.open() == false)
        qDebug() << "Error opening temporary file";
    return tempFile.fileName();
}

QFileInfoList
VMManagerSystem::getScreenshots()
{

    // Don't bother unless the directory exists
    if (!screenshot_directory.exists()) {
        return {};
    }

    auto screen_scan_dir  = QDir(screenshot_directory.path(), "Monitor_1*", QDir::SortFlag::LocaleAware | QDir::SortFlag::IgnoreCase, QDir::Files);
    auto screenshot_files = screen_scan_dir.entryInfoList();
    return screenshot_files;
}

void
VMManagerSystem::loadSettings()
{
    // First, load the information from the beige.cfg
    QSettings settings(config_file.filePath(), QSettings::IniFormat);
    if (settings.status() != QSettings::NoError)
        qWarning() << "Error loading" << config_file.path() << " status:" << settings.status();

    // qInfo() << "Loaded "<< config_file.filePath() << "status:" << settings.status();

    // Clear out the config hash in case the config is reloaded
    for (const auto &outer_key : config_hash.keys()) {
        config_hash[outer_key].clear();
    }

    // General
    for (const auto &key_name : settings.childKeys()) {
        config_hash["General"][key_name] = settings.value(key_name).toString();
    }

    for (auto &group_name : settings.childGroups()) {
        settings.beginGroup(group_name);
        for (const auto &key_name : settings.allKeys()) {
            QString setting_value;
            // QSettings will interpret lines with commas as QStringList.
            // Check for it and join them back to a string.
            if (settings.value(key_name).typeId() == QMetaType::QStringList)
                setting_value = settings.value(key_name).toStringList().join(", ");
            else
                setting_value = settings.value(key_name).toString();

            config_hash[group_name][key_name] = setting_value;
        }
        settings.endGroup();
    }

    // Next, load the information from the vmm config for this system
    // Display name
    auto loadedDisplayName = config_settings->getStringValue("display_name");
    if (!loadedDisplayName.isEmpty())
        displayName = loadedDisplayName;
    else
        displayName = config_name;

    // Notes
    auto loadedNotes = config_settings->getStringValue("notes");
    if (!loadedNotes.isEmpty())
        notes = loadedNotes;

    // Timestamp
    auto loadedTimestamp = config_settings->getStringValue("timestamp");
    if (!loadedTimestamp.isEmpty()) {
        // Make sure it is valid
        if (auto newTimestamp = QDateTime::fromString(loadedTimestamp, Qt::ISODate); newTimestamp.isValid())
            lastUsedTimestamp = newTimestamp;
    }
    // Icon
    auto loadedIcon = config_settings->getStringValue("icon");
    if (!loadedIcon.isEmpty())
        icon = loadedIcon;
}
void
VMManagerSystem::saveSettings()
{
    if (!isValid())
        return;

    config_settings->setStringValue("system_name", config_name);
    config_settings->setStringValue("config_file", config_file.canonicalFilePath());
    config_settings->setStringValue("config_dir", config_file.canonicalPath());
    if (displayName != config_name)
        config_settings->setStringValue("display_name", displayName);
    else
        config_settings->remove("display_name");

    config_settings->setStringValue("notes", notes);
    if (lastUsedTimestamp.isValid())
        config_settings->setStringValue("timestamp", lastUsedTimestamp.toString(Qt::ISODate));

    config_settings->setStringValue("icon", icon);

    // Drop any other vmm.ini section that points at this config under a
    // different UUID (stale duplicates from older path casings).
    // Operate on a separate QSettings so we do not disturb the current group.
    const QString mine = normalizedConfigKey(config_file.absoluteFilePath());
    if (!mine.isEmpty()) {
        QSettings cleanup(config_settings->settings->fileName(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        cleanup.setIniCodec("UTF-8");
#endif
        const auto groups = cleanup.childGroups();
        for (const auto &other : groups) {
            if (other.isEmpty() || other == "General" || other.compare(uuid, Qt::CaseInsensitive) == 0)
                continue;
            cleanup.beginGroup(other);
            const QString otherPath = cleanup.value("config_file").toString();
            cleanup.endGroup();
            if (otherPath.isEmpty())
                continue;
            if (normalizedConfigKey(otherPath) == mine)
                cleanup.remove(other);
        }
        cleanup.sync();
    }

    generateSearchTerms();
}
void
VMManagerSystem::generateSearchTerms()
{
    searchTerms.clear();
    for (const auto &value : display_table.values())
        if (value.contains(";"))
            searchTerms.append(value.split(';'));
        else
            searchTerms.append(value);
    searchTerms.append(displayName);
    searchTerms.append(config_name);
    QRegularExpression whitespaceRegex("\\s+");
    searchTerms.append(notes.split(whitespaceRegex));
    searchTerms << cpuFamilyGroup << cpuShort << machineName << chipsetName;
    for (const auto &card : hwCards)
        searchTerms << card.name;
}
void
VMManagerSystem::updateTimestamp()
{
    lastUsedTimestamp = QDateTime::currentDateTimeUtc();
    saveSettings();
}

QString
VMManagerSystem::getAll(const QString &category) const
{
    auto value = config_hash[category].keys().join(", ");
    return value;
}

QHash<QString, QHash<QString, QString>>
VMManagerSystem::getConfigHash() const
{
    return config_hash;
}

void
VMManagerSystem::setDisplayName(const QString &newDisplayName)
{
    // If blank, reset to the default
    if (newDisplayName.isEmpty())
        displayName = config_name;
    else
        displayName = newDisplayName;

    saveSettings();
}
void
VMManagerSystem::setNotes(const QString &newNotes)
{
    notes = newNotes;
    saveSettings();
}
bool
VMManagerSystem::isValid() const
{
    return config_file.exists() && config_file.isFile() && config_file.size() != 0;
}

bool
VMManagerSystem::isProcessRunning() const
{
    return process->processId() != 0;
}

qint64
VMManagerSystem::processId() const
{
    return process->processId();
}

bool
VMManagerSystem::isSettingsOnly() const
{
    return settingsOnly;
}

QHash<QString, QString>
VMManagerSystem::getCategory(const QString &category) const
{
    return config_hash[category];
}

void
VMManagerSystem::findBeigeBinary()
{
    // We'll use our own self to launch the VMs
    main_binary = QFileInfo(QCoreApplication::applicationFilePath());
}

bool
VMManagerSystem::hasBeigeBinary()
{
    return main_binary.exists();
}

void
VMManagerSystem::launchBeige(bool settings)
{
    if (!hasBeigeBinary()) {
        qWarning("No binary found! returning");
        return;
    }

    // start the server first to get the socket name
    if (!serverIsRunning) {
        if (!startServer()) {
            // FIXME: Better error handling
            qInfo("Failed to start VM Manager server");
            return;
        }
    }
    // If the system is already running, bring it to front or instruct it to show settings
    if (process->processId() != 0) {
#ifdef Q_OS_WINDOWS
        if (this->id) {
            SetForegroundWindow((HWND) this->id);
        }
#endif
        if (settings)
            socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ShowSettings);
        else if (!settingsOnly)
            socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ShowWindow);
        return;
    }

    // Otherwise, launch the system
    setProcessEnvVars();
    window_obscured     = settings;
    settingsOnly        = settings;
    QString     program = main_binary.filePath();
    QStringList args;
    args << "--vmpath" << config_dir;
    args << "--vmname" << displayName;
    if (settings)
        args << "--settings";
    if (rom_path[0] != '\0')
        args << "--rompath" << QString(rom_path);
    if (asset_path[0] != '\0')
        args << "--assetpath" << QString(asset_path);
    if (global_cfg_overridden)
        args << "--global" << QString(global_cfg_path);
    if (!hook_enabled)
        args << "--nohook";
    if (start_in_fullscreen)
        args << "--fullscreen";
    if (start_fast_forward)
        args << "--fast-forward";
    if (start_paused)
        args << "--paused";
    if (!confirm_exit_cmdl)
        args << "--noconfirm";
#ifdef Q_OS_WINDOWS
    if (force_debug)
        args << "--debug";
#endif
    process->setProgram(program);
    process->setArguments(args);
    startTime = QDateTime::currentDateTime();
    logEvent(settings ? tr("Settings opened") : tr("Machine started"));
    qDebug() << Q_FUNC_INFO << " Full Command:" << process->program() << " " << process->arguments();
    process->start();
    if (!settings) /* Beige: Configure is not a run */
        updateTimestamp();
    clearPreview();
    if (!settings) {
        /* First screen once the machine has had time to connect and draw */
        QTimer::singleShot(4000, this, &VMManagerSystem::requestPreview);
        previewTimer->start();
    }

    disconnect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), nullptr, nullptr);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            [=](const int exitCode, const QProcess::ExitStatus exitStatus) {
                if (exitCode != 0 || exitStatus != QProcess::NormalExit) {
                    logEvent(tr("The process ended with exit code %1").arg(exitCode));
                    qInfo().nospace().noquote() << "Abnormal program termination while launching system: exit code " << exitCode << ", exit status " << exitStatus;
                    QMessageBox::critical(this, tr("Virtual machine crash"),
                                          tr("The virtual machine \"%1\"'s process has unexpectedly terminated with exit code %2.").arg(displayName, QString("%1 (0x%2)").arg(QString::number(exitCode), QString::number(static_cast<uint>(exitCode), 16))));
                    return;
                }

                configurationChangeReceived();
            });
}

void
VMManagerSystem::startButtonPressed()
{
    launchBeige(false);
}

void
VMManagerSystem::launchSettings()
{
    launchBeige(true);
}

void
VMManagerSystem::setupPaths()
{
    // application_temp_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    // standard_temp_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    // QString temp_subdir = QApplication::applicationName();
    // if (!application_temp_directory.exists(temp_subdir)) {
    //     // FIXME: error checking
    //     application_temp_directory.mkdir(temp_subdir);
    // }
    // // QT always replaces `/` with native separators, so it is safe to use here for all platforms
    // application_temp_directory.setPath(application_temp_directory.path() + "/" + temp_subdir);
    // app_data_directory.setPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    // // TODO: come back here and update with the new plat_get_global_*
    // if (!app_data_directory.exists()) {
    //     // FIXME: Error checking
    //     app_data_directory.mkpath(app_data_directory.path());
    // }
    screenshot_directory.setPath(config_dir + "/" + "screenshots");
}

void
VMManagerSystem::setupVars()
{
    unique_name = QCryptographicHash::hash(config_file.path().toUtf8().constData(), QCryptographicHash::Algorithm::Sha256).toHex().right(9);
    // unique_name = "aaaaaa";
    // Set up the display vars
    // This will likely get moved out to its own class
    // This will likely get moved out to its own class
    auto machine_config      = getCategory("Machine");
    auto video_config        = getCategory("Video");
    auto disk_config         = getCategory("Hard disks");
    auto audio_config        = getCategory("Sound");
    auto network_config      = getCategory("Network");
    auto input_config        = getCategory("Input devices");
    auto floppy_cdrom_config = getCategory("Floppy and CD-ROM drives");
    auto removable_config    = getCategory("Other removable devices");
    auto storage_config      = getCategory("Storage controllers");
    auto ports_config        = getCategory("Ports (COM & LPT)");
    auto other_config        = getCategory("Other peripherals");
    auto pcmcia_config       = getCategory("PCMCIA");
    // auto general_config = getCategory("General");
    // auto config_uuid = QString("Not set");
    // if(!general_config["uuid"].isEmpty()) {
    //     config_uuid = general_config["uuid"];
    //     qDebug() << "btw config dir:" << config_dir;
    // }
    // qDebug() << "Generated UUID:" << uuid;
    // qDebug() << "Config file UUID:" << config_uuid;
    hwCards.clear();
    auto machine_name    = QString();
    int  i               = 0;
    int  ram_granularity = 0;
    int  ci              = machine_get_machine_from_internal_name(machine_config["machine"].toUtf8());
    // Machine
    if (ci != -1 && machine_available(ci)) {
        machine_name    = machines[ci].name;
        ram_granularity = machines[ci].ram.step;
    }
    display_table[VMManager::Display::Name::Machine] = machine_name;

    // CPU: Combine name with speed and FPU
    QString cpu_name = "Unknown";
    while (cpu_families[i].package != 0) {
        if (cpu_families[i].internal_name == machine_config["cpu_family"]) {
            int j    = 0;
            cpu_name = QString("%1 %2").arg(cpu_families[i].manufacturer, cpu_families[i].name);
            while (cpu_families[i].cpus[j].cpu_type != 0) {
                if (cpu_families[i].cpus[j].rspeed == machine_config["cpu_speed"].toUInt()) {
                    auto cpu_speed = QString(cpu_families[i].cpus[j].name).split("/").at(0).split(" (").at(0);
                    cpu_name.append(QCoreApplication::translate("", "%1 MHz").arg(cpu_speed).prepend(" / "));
                    if (machine_config.contains("fpu_type") && (machine_config["fpu_type"] != QString("none")) && (machine_config["fpu_type"] != QString("internal"))) {
                        int k = 0;
                        while (cpu_families[i].cpus[j].fpus[k].internal_name != nullptr) {
                            if (QString(cpu_families[i].cpus[j].fpus[k].internal_name) == machine_config["fpu_type"]) {
                                cpu_name.append(QCoreApplication::translate("", "%1 FPU").arg(cpu_families[i].cpus[j].fpus[k].name).prepend(", "));
                                break;
                            }
                            k++;
                        }
                    }
                    break;
                }
                j++;
            }
            break;
        }
        i++;
    }
    //    int speed_display = machine_config["cpu_speed"].toInt() / 1000000;
    //    cpu_name.append(QString::number(speed_display).prepend(" / "));
    //    cpu_name.append(QCoreApplication::translate("", "MHz").prepend(' '));
    display_table[VMManager::Display::Name::CPU] = cpu_name;

    // Memory
    int     divisor      = (ram_granularity < 1024) ? 1 : 1024;
    QString display_unit = (divisor == 1) ? "KB" : "MB";
    auto    mem_display  = QString::number(machine_config["mem_size"].toInt() / divisor);
    mem_display.append(QCoreApplication::translate("", display_unit.toUtf8().constData()).prepend(' '));
    display_table[VMManager::Display::Name::Memory] = mem_display;

    // Video card
    const device_t *video_dev = video_get_video_from_old_internal_name(video_config["gfxcard"].toUtf8().data()); // Check for migrations first
    const char *video_internal_name;
    int         video_int;
    if (video_dev == nullptr) {
        video_int           = video_get_video_from_internal_name(video_config["gfxcard"].toUtf8().data()); 
        video_dev           = video_card_getdevice(video_int);
        video_internal_name = video_get_internal_name(video_int);
    } else {
        video_internal_name = video_dev->internal_name;
        video_int           = video_get_video_from_internal_name((char *) video_internal_name);
    }

    display_table[VMManager::Display::Name::Video] = DeviceConfig::DeviceName(video_dev, video_internal_name, 1);
    addHwCard(tr("Video"), video_dev, video_internal_name, (ci != -1) ? machine_get_vid_device(ci) : nullptr);

    if ((ci != -1) && (video_int == VID_INTERNAL)) {
        auto internal_device = machine_get_vid_device(ci);
        if (internal_device && device_available(internal_device))
            display_table[VMManager::Display::Name::Video].append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
    }

    for (int slot = 1; slot < GFXCARD_MAX; slot++) {
        QByteArray name = video_config.value(QStringLiteral("gfxcard_%1").arg(slot + 1)).toUtf8();
        if (name.isEmpty() || name == "none")
            continue;

        const device_t *device = video_get_video_from_old_internal_name(name.data());
        if (!device)
            device = video_card_getdevice(video_get_video_from_internal_name(name.data()));
        display_table[VMManager::Display::Name::Video].append(
            DeviceConfig::DeviceName(device, device->internal_name, 1).prepend(VMManagerDetailSection::sectionSeparator));
        addHwCard(tr("Video"), device, device->internal_name, nullptr);
    }

    // Add-on video that's not Voodoo
    if (video_config.contains("8514a") && (video_config["8514a"].toInt() != 0))
        display_table[VMManager::Display::Name::Video].append(tr("IBM 8514/A Graphics").prepend(VMManagerDetailSection::sectionSeparator));
    if (video_config.contains("xga") && (video_config["xga"].toInt() != 0))
        display_table[VMManager::Display::Name::Video].append(tr("XGA Graphics").prepend(VMManagerDetailSection::sectionSeparator));
    if (video_config.contains("da2") && (video_config["da2"].toInt() != 0))
        display_table[VMManager::Display::Name::Video].append(tr("IBM PS/55 Display Adapter Graphics").prepend(VMManagerDetailSection::sectionSeparator));
    if (video_config.contains("powervr") && (video_config["powervr"].toInt() != 0))
        display_table[VMManager::Display::Name::Video].append(tr("PowerVR PCX1/PCX2 Graphics").prepend(VMManagerDetailSection::sectionSeparator));

    // PC-98 WAB
    if (video_config.contains("pc98_wab") && (video_config["pc98_wab"].toInt() != 0)) {
        char temp[512];
        device_get_name(&pc98_wab_device, 0, temp);
        const auto wab_config = getCategory(QString(temp));
        const auto *model = pc98_wab_get_model(wab_config["model"].toUtf8().constData());
        display_table[VMManager::Display::Name::Video].append(tr(model->description).prepend(VMManagerDetailSection::sectionSeparator));
    }

    // Video capture
    display_table[VMManager::Display::Name::VideoCapture] = QString();
    if (other_config.contains("capture_card") && (!other_config["capture_card"].isEmpty())) {
        int             capture_card_int           = capture_card_get_from_internal_name(other_config["capture_card"].toUtf8().data());
        const device_t *capture_card_dev           = capture_card_get_device(capture_card_int);
        const char     *capture_card_internal_name = capture_card_get_internal_name(capture_card_int);

        display_table[VMManager::Display::Name::VideoCapture] = DeviceConfig::DeviceName(capture_card_dev, capture_card_internal_name, 1);
        addHwCard(tr("Video capture"), capture_card_dev, capture_card_internal_name, nullptr);
    }

    // Voodoo
    QString voodoo_name = "";
    if (video_config.contains("voodoo") && (video_config["voodoo"].toInt() != 0)) {
        char temp[512];
        device_get_name(&voodoo_device, 0, temp);
        auto    voodoo_config = getCategory(QString(temp));
        QString voodoo_type   = voodoo_config["type"];
        if ((voodoo_type.isEmpty()) || (voodoo_type == "0"))
            voodoo_type = "voodoo";
        else if (voodoo_type == "1")
            voodoo_type = "obsidian_sb50";
        else if (voodoo_type == "2")
            voodoo_type = "voodoo_2";

        voodoo_name = tr(device_get_bios_name(&voodoo_device, voodoo_type.toUtf8().constData()));

        if (voodoo_config["sli"].toInt() == 1)
            voodoo_name.append(" (SLI)");
        hwCards.append({ tr("3D"), voodoo_name, (uint32_t) voodoo_device.flags, false });
    }
    display_table[VMManager::Display::Name::Voodoo] = voodoo_name;

    // Drives
    // First the number of disks
    QMap<QString, int> disks;
    for (const auto &key : sortedKeys(disk_config)) {
        // Assuming the format hdd_NN_*
        QStringList pieces = key.split('_');
        QString     disk   = QString("%1_%2").arg(pieces.at(0), pieces.at(1));
        if (!disk.isEmpty()) {
            disks[disk] = 1;
        }
    }
    // Next, the types
    QHash<QString, int> bus_types;
    for (const auto &key : disks.keys()) {
        auto        disk_parameter_key = QString("%1_parameters").arg(key);
        QStringList pieces             = disk_config[disk_parameter_key].split(",");
        QString     bus_type           = pieces.value(pieces.length() - 1).trimmed();
        bus_types[bus_type]            = 1;
    }
    QString disks_display = tr("%n disk(s)", "", disks.count());
    if (disks.count()) {
        disks_display.append(" / ").append(bus_types.keys().join(", ").toUpper());
    }
    //    display_table[VMManager::Display::Name::Disks] = disks_display;

    // Drives
    QString new_disk_display;
    diskModels.clear();
    for (const auto &key : disks.keys()) {
        auto disk_parameter_key = QString("%1_parameters").arg(key);
        // Converting a string to an int back to a string to remove the zero (e.g. 01 to 1)
        auto        disk_number = QString::number(key.split("_").last().toInt());
        QStringList pieces      = disk_config[disk_parameter_key].split(",");
        QString     bus_type    = pieces.value(pieces.length() - 1).trimmed();
        // Add separator for each subsequent value, skipping the first
        if (!new_disk_display.isEmpty()) {
            new_disk_display.append(QString("%1").arg(VMManagerDetailSection::sectionSeparator));
        }
        /* 256-byte geometries are just below their nominal size, so round up. */
        uint32_t     sector_size = 512;
        const qint64 bytes       = hardDiskBytes(disk_config, key, config_dir, &sector_size);
        const qint64 diskSizeRaw = ((sector_size == 256) ? (bytes + 0xfffff) : bytes) >> 20;
        QString diskSizeFinal;
        QString unit = tr("MiB");
        if (diskSizeRaw >= 1024) {
            unit          = tr("GiB");
            diskSizeFinal = QString::number(diskSizeRaw / 1024.0, 'f', 1);
        } else {
            diskSizeFinal = QString::number(diskSizeRaw);
        }
        // Only prefix each disk when there are multiple disks
        QString diskNumberDisplay = disks.count() > 1 ? tr("Disk %1:").arg(disk_number).append(" ") : "";
        new_disk_display.append(QString("%1%2 %3 (%4)").arg(diskNumberDisplay, diskSizeFinal, unit, bus_type.toUpper()));
        diskModels.append(hardDiskModel(disk_config, key, bus_type));
    }
    if (new_disk_display.isEmpty()) {
        new_disk_display = tr("No disks");
    }
    display_table[VMManager::Display::Name::Disks] = new_disk_display;

    // Floppy & CD-ROM
    QStringList floppyDevices;
    QStringList cdromDevices;
    // Special case: first two 5.25" 360k FDDs which don't get saved to the .cfg
    for (int i = 0; i < 2; i++) {
        if (!floppy_cdrom_config.contains(QString("fdd_0%1_type").arg(i + 1)))
            floppyDevices.append(QString(fdd_getname(fdd_get_from_internal_name((char *) "525_2dd"))));
    }

    static auto floppy_match = QRegularExpression("fdd_\\d\\d_type", QRegularExpression::CaseInsensitiveOption);
    static auto cdrom_match  = QRegularExpression("cdrom_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(floppy_cdrom_config)) {
        if (key.contains(floppy_match)) {
            // auto device_number = key.split("_").at(1);
            auto floppy_internal_name = QString(floppy_cdrom_config[key]);
            // Not interested in the nones
            if (floppy_internal_name == "none")
                continue;

            auto floppy_type = fdd_get_from_internal_name(floppy_internal_name.toUtf8().data());
            if (auto fddName = QString(fdd_getname(floppy_type)); !fddName.isEmpty())
                floppyDevices.append(fddName);
        }
        if (key.contains(cdrom_match)) {
            auto device_number    = key.split("_").at(1);
            auto cdrom_parameters = QString(floppy_cdrom_config[key]);
            auto cdrom_bus        = cdrom_parameters.split(",").at(1).trimmed().toUpper();

            auto cdrom_type_key      = QString("cdrom_%1_type").arg(device_number);
            auto cdrom_internal_name = QString(floppy_cdrom_config[cdrom_type_key]);
            if (cdrom_internal_name.isEmpty())
                cdrom_internal_name = "86cd";
            auto cdrom_type = cdrom_get_from_internal_name(cdrom_internal_name.toUtf8().data());

            auto cdrom_speed_key = QString("cdrom_%1_speed").arg(device_number);
            auto cdrom_speed     = QString(floppy_cdrom_config[cdrom_speed_key]);
            if (cdrom_bus == "MITSUMI") {
                if (cdrom_type < 0 || cdrom_drive_types[cdrom_type].bus_type != BUS_TYPE_MITSUMI)
                    cdrom_type = cdrom_get_from_internal_name(CDROM_MITSUMI_DEFAULT);
                cdrom_speed = QString::number(cdrom_get_speed(cdrom_type));
            } else if (cdrom_speed.isEmpty())
                cdrom_speed = "8";

            if ((cdrom_bus != "NONE") && (cdrom_type != -1)) {
                if (cdrom_speed.toInt() > 72)
                    cdrom_speed = QString("%1 ").arg(tr("Turbo"));
                else
                    cdrom_speed = QString("%1x ").arg(cdrom_speed);
                cdrom_bus   = QString(" (%1)").arg(cdrom_bus);
                cdromDevices.append(QString("%1%2 %3 %4%5").arg(cdrom_speed, cdrom_drive_types[cdrom_type].vendor, cdrom_drive_types[cdrom_type].model, cdrom_drive_types[cdrom_type].revision, cdrom_bus));
            }
        }
    }

    display_table[VMManager::Display::Name::Floppy] = floppyDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::CD]     = cdromDevices.join(VMManagerDetailSection::sectionSeparator);

    // Other removable devices
    QStringList rdiskDevices;
    QStringList moDevices;
    QStringList tapeDevices;
    QStringList mdDevices;
    static auto rdisk_match = QRegularExpression("rdisk_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto zip_match   = QRegularExpression("zip_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption); // Legacy ZIP drive entries
    static auto mo_match    = QRegularExpression("mo_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto tape_match  = QRegularExpression("tape_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    static auto md_match    = QRegularExpression("md_\\d\\d_parameters", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(removable_config)) {
        if (key.contains(rdisk_match) || key.contains(zip_match)) {
            auto device_number    = key.split("_").at(1);
            auto rdisk_parameters = QString(removable_config[key]);
            auto rdisk_config_id  = rdisk_parameters.split(",").at(0).toInt();
            if (key.contains(zip_match))
                rdisk_config_id++;
            auto rdisk_bus = rdisk_parameters.split(",").at(1).trimmed().toUpper();

            /* The file has the number of rdisk_type_config_ids[], not an index of rdisk_drive_types[]. */
            const uint32_t rdisk_type = rdisk_type_from_config(rdisk_config_id);
            if ((rdisk_type != RDISK_TYPE_GENERIC) || (rdisk_config_id == 0)) {
                if (!rdisk_bus.isEmpty())
                    rdisk_bus = QString(" (%1)").arg(rdisk_bus);
                rdiskDevices.append(QString("%1 %2%3").arg(rdisk_drive_types[rdisk_type].vendor, rdisk_drive_types[rdisk_type].model, rdisk_bus));
            }
        }
        if (key.contains(mo_match)) {
            auto device_number = key.split("_").at(1);
            auto mo_parameters = QString(removable_config[key]);
            auto mo_type       = mo_parameters.split(",").at(0).toInt();
            auto mo_bus        = mo_parameters.split(",").at(1).trimmed().toUpper();

            if ((mo_type >= 0) && (mo_type < KNOWN_MO_DRIVE_TYPES)) {
                if (!mo_bus.isEmpty())
                    mo_bus = QString(" (%1)").arg(mo_bus);
                moDevices.append(QString("%1 %2%3").arg(mo_drive_types[mo_type].vendor, mo_drive_types[mo_type].model, mo_bus));
            }
        }
        if (key.contains(tape_match)) {
            auto device_number = key.split("_").at(1);
            auto tape_parameters = QString(removable_config[key]);
            auto tape_type       = tape_parameters.split(",").at(0).toInt();
            auto tape_bus        = tape_parameters.split(",").at(1).trimmed().toUpper();

            if ((tape_type >= 0) && (tape_type < KNOWN_TAPE_DRIVE_TYPES)) {
                if (!tape_bus.isEmpty())
                    tape_bus = QString(" (%1)").arg(tape_bus);
                tapeDevices.append(QString("%1 %2%3").arg(tape_drive_types[tape_type].vendor, tape_drive_types[tape_type].model, tape_bus));
            }
        }
        if (key.contains(md_match)) {
            auto md_parameters = QString(removable_config[key]).split(",");
            auto md_type       = md_parameters.at(0).toInt();
            auto md_bus        = md_parameters.value(1).trimmed().toUpper();

            if ((md_type >= 0) && (md_type < KNOWN_MD_DRIVE_TYPES)) {
                if (!md_bus.isEmpty())
                    md_bus = QString(" (%1)").arg(md_bus);
                mdDevices.append(QString("%1 %2%3").arg(md_drive_types[md_type].vendor, md_drive_types[md_type].model, md_bus));
            }
        }
    }

    display_table[VMManager::Display::Name::RDisk] = rdiskDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::MO]    = moDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::Tape]  = tapeDevices.join(VMManagerDetailSection::sectionSeparator);
    display_table[VMManager::Display::Name::MD]    = mdDevices.join(VMManagerDetailSection::sectionSeparator);

    // SCSI controllers
    QStringList scsiControllers;
    static auto scsi_match = QRegularExpression("scsicard_\\d", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(storage_config)) {
        if (key.contains(scsi_match)) {
            auto device_number      = key.split("_").at(1);
            auto scsi_internal_name = QString(storage_config[key]);
            auto scsi_id            = scsi_card_get_from_internal_name(scsi_internal_name.toUtf8().data());
            auto scsi_device        = scsi_card_getdevice(scsi_id);
            auto scsi_name          = DeviceConfig::DeviceName(scsi_device, scsi_card_get_internal_name(scsi_id), 1);
            if ((ci != -1) && (scsi_id == SCSI_CARD_INTERNAL)) {
                auto internal_device = machine_get_scsi_device(ci);
                if (internal_device)
                    scsi_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            if (!scsi_name.isEmpty() && (scsi_internal_name != "none")) {
                addHwCard(tr("Storage"), scsi_device, scsi_card_get_internal_name(scsi_id), (ci != -1) ? machine_get_scsi_device(ci) : nullptr);
            }
            if (!scsi_name.isEmpty()) {
                scsiControllers.append(scsi_name);
            }
        }
    }
    display_table[VMManager::Display::Name::SCSIController] = scsiControllers.join(VMManagerDetailSection::sectionSeparator);

    // Hard and floppy disk controllers
    QStringList storageControllers;
    static auto fdc_match = QRegularExpression("fdc(_\\d)?", QRegularExpression::CaseInsensitiveOption); // futureproofing
    static auto hdc_match = QRegularExpression("hdc(_\\d)?", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(storage_config)) {
        if (key.contains(fdc_match)) {
            QString device_number;
            if (!key.contains('_'))
                device_number = "1";
            else // futureproofing
                device_number = key.split("_").at(1);
            auto fdc_internal_name = QString(storage_config[key]);
            if (!fdc_internal_name.isEmpty()) {
                auto fdc_id = fdc_card_get_from_internal_name(fdc_internal_name.toUtf8().data());
                if ((fdc_id != FDC_NONE) && (fdc_id != FDC_INTERNAL)) {
                    auto fdc_device = fdc_card_getdevice(fdc_id);
                    auto fdc_name   = DeviceConfig::DeviceName(fdc_device, fdc_card_get_internal_name(fdc_id), 1);
                    if (!fdc_name.isEmpty())
                        storageControllers.append(fdc_name);
                    addHwCard(tr("Storage"), fdc_device, fdc_card_get_internal_name(fdc_id), nullptr);
                }
            }
        }
        if (key.contains(hdc_match)) {
            QString device_number;
            if (!key.contains('_')) // legacy hdc entry
                device_number = "1";
            else
                device_number = key.split("_").at(1);
            auto hdc_internal_name = QString(storage_config[key]);
            if (!hdc_internal_name.isEmpty()) {
                auto hdc_id = hdc_get_from_internal_name(hdc_internal_name.toUtf8().data());
                if ((hdc_id != HDC_NONE) && (hdc_id != HDC_INTERNAL)) {
                    auto hdc_device = hdc_get_device(hdc_id);
                    auto hdc_name   = DeviceConfig::DeviceName(hdc_device, hdc_get_internal_name(hdc_id), 1);
                    if (!hdc_name.isEmpty())
                        storageControllers.append(hdc_name);
                    addHwCard(tr("Storage"), hdc_device, hdc_get_internal_name(hdc_id), nullptr);
                }
            }
        }
    }

    // CD-ROM controller
    if (storage_config.contains("cdrom_interface")) {
        auto cdrom_intf_internal_name = storage_config["cdrom_interface"];
        if (!cdrom_intf_internal_name.isEmpty()) {
            auto cdrom_intf_dev = cdrom_interface_get_from_internal_name(cdrom_intf_internal_name.toUtf8().data());
            if (cdrom_intf_dev != CDROM_INTERFACE_NONE) {
                auto cdrom_intf_dev_name = DeviceConfig::DeviceName(cdrom_interface_get_device(cdrom_intf_dev), cdrom_interface_get_internal_name(cdrom_intf_dev), 1);
                storageControllers.append(cdrom_intf_dev_name);
            }
        }
    }

    // Legacy tertiary/quaternary IDE
    QString ide_ter_internal_name = "ide_ter";
    QString ide_qua_internal_name = "ide_qua";
    if (storage_config.contains(ide_ter_internal_name) && (storage_config[ide_ter_internal_name].toInt() != 0))
        storageControllers.append(DeviceConfig::DeviceName(hdc_get_device(hdc_get_from_internal_name(ide_ter_internal_name.toUtf8().data())), ide_ter_internal_name.toUtf8().constData(), 1));
    if (storage_config.contains(ide_qua_internal_name) && (storage_config[ide_qua_internal_name].toInt() != 0))
        storageControllers.append(DeviceConfig::DeviceName(hdc_get_device(hdc_get_from_internal_name(ide_qua_internal_name.toUtf8().data())), ide_qua_internal_name.toUtf8().constData(), 1));

    display_table[VMManager::Display::Name::StorageController] = storageControllers.join(VMManagerDetailSection::sectionSeparator);

    // Audio
    QStringList sndCards;
    static auto sndcard_match = QRegularExpression("sndcard\\d?", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(audio_config)) {
        if (key.contains(sndcard_match)) {
            auto device_number = key.right(1);
            if (device_number == "d") // card #1 has no number
                device_number = "1";
            auto audio_internal_name = QString(audio_config[key]);
            auto audio_id            = sound_card_get_from_internal_name(audio_internal_name.toUtf8().data());
            auto audio_device        = sound_card_getdevice(audio_id);
            auto audio_name          = DeviceConfig::DeviceName(audio_device, sound_card_get_internal_name(audio_id), 1);
            if ((ci != -1) && (audio_id == SOUND_INTERNAL)) {
                auto internal_device = machine_get_snd_device(ci);
                if (internal_device)
                    audio_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            if (!audio_name.isEmpty())
                sndCards.append(audio_name);
            addHwCard(tr("Sound"), audio_device, sound_card_get_internal_name(audio_id), (ci != -1) ? machine_get_snd_device(ci) : nullptr);
        }
    }
    if (audio_config.contains("mpu401_standalone")) {
        sndCards.append(tr("Standalone MPU-401"));
    }
    if (sndCards.isEmpty())
        sndCards.append(tr("None"));

    display_table[VMManager::Display::Name::Audio] = sndCards.join(VMManagerDetailSection::sectionSeparator);

    // MIDI
    QString midiOutDev;
    if (audio_config.contains("midi_device")) {
        auto midi_out_device = QString(audio_config["midi_device"]);
        auto midi_device_int = midi_out_device_get_from_internal_name(midi_out_device.toUtf8().data());
        auto midi_out        = midi_out_device_getdevice(midi_device_int);
        if (auto midiDevName = QString(midi_out->name); !midiDevName.isEmpty())
            midiOutDev = midiDevName;
    }
    display_table[VMManager::Display::Name::MidiOut] = midiOutDev;

    // midi_device (output)
    // mpu401_standalone = 1
    // midi_in_device (input)

    // Network
    QStringList nicList;
    static auto nic_match = QRegularExpression("net_\\d\\d_card", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(network_config)) {
        if (key.contains(nic_match)) {
            auto device_number     = key.split("_").at(1);
            auto nic_internal_name = QString(network_config[key]);
            auto nic_id            = network_card_get_from_internal_name(nic_internal_name.toUtf8().data());
            auto nic               = network_card_getdevice(nic_id);
            auto nic_name          = DeviceConfig::DeviceName(nic, network_card_get_internal_name(nic_id), 1);
            if ((ci != -1) && (nic_id == NET_INTERNAL)) {
                auto internal_device = machine_get_net_device(ci);
                if (internal_device)
                    nic_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
            }
            addHwCard(tr("Network"), nic, network_card_get_internal_name(nic_id), (ci != -1) ? machine_get_net_device(ci) : nullptr);
            auto net_type_key      = QString("net_%1_net_type").arg(device_number);
            auto net_type          = network_config[net_type_key];
            if (!net_type.isEmpty()) {
                if (net_type == "slirp")
                    net_type = "SLiRP";
                else if (net_type == "pcap")
                    net_type = "PCap";
                else if ((net_type == "nlswitch") || (net_type == "nmswitch"))
                    net_type = tr("Local Switch");
                else if (net_type == "nrswitch")
                    net_type = tr("Remote Switch");
                else
                    net_type = net_type.toUpper();
                nicList.append(nic_name + " (" + net_type + ")");
            } else
                nicList.append(nic_name);
        }
    }
    if (nicList.isEmpty())
        nicList.append(tr("None"));

    display_table[VMManager::Display::Name::NIC] = nicList.join(VMManagerDetailSection::sectionSeparator);

    // Input (Keyboard)
    if (input_config.contains("keyboard_type")) {
        auto keyboard_internal_name                       = input_config["keyboard_type"];
        auto keyboard_dev                                 = keyboard_get_from_internal_name(keyboard_internal_name.toUtf8().data());
        auto keyboard_dev_name                            = DeviceConfig::DeviceName(keyboard_get_device(keyboard_dev), keyboard_get_internal_name(keyboard_dev), 0);
        display_table[VMManager::Display::Name::Keyboard] = keyboard_dev_name;
    }

    // Input (Mouse)
    auto mouse_internal_name                       = input_config["mouse_type"];
    auto mouse_dev                                 = mouse_get_from_internal_name(mouse_internal_name.toUtf8().data());
    auto mouse_dev_name                            = DeviceConfig::MouseName(mouse_dev, ci);
    display_table[VMManager::Display::Name::Mouse] = mouse_dev_name;

    // Input (Tablet)
    if (input_config.contains("tablet_type")) {
        auto tablet_internal_name = input_config["tablet_type"];
        auto tablet_dev           = tablet_get_from_internal_name(tablet_internal_name.toUtf8().data());
        auto tablet_dev_name      = DeviceConfig::DeviceName(tablet_get_device(tablet_dev), tablet_get_internal_name(tablet_dev), 0);

        if ((ci != -1) && (tablet_dev == TABLET_TYPE_INTERNAL)) {
            auto internal_device = machine_get_tablet_device(ci);
            if (internal_device)
                tablet_dev_name.append(QString(" (%1)").arg(DeviceConfig::DeviceName(internal_device, internal_device->internal_name, 0)));
        }
        if (tablet_dev != MOUSE_TYPE_NONE)
            display_table[VMManager::Display::Name::Tablet] = tablet_dev_name;
    }

    // Input (joystick)
    QString joystickDevice;
    if (input_config.contains("joystick_type")) {
        auto joystick_internal = QString(input_config["joystick_type"]);
        auto joystick_dev      = joystick_get_from_internal_name(joystick_internal.toUtf8().data());
        if (auto joystickName = tr(joystick_get_name(joystick_dev)); !joystickName.isEmpty())
            joystickDevice = joystickName;
    }
    display_table[VMManager::Display::Name::Joystick] = joystickDevice;

    // # Ports
    // Serial
    // By default serial 1 and 2 are enabled unless otherwise specified
    static auto serial_match   = QRegularExpression("serial\\d_enabled", QRegularExpression::CaseInsensitiveOption);
    QList<bool> serial_enabled = { true, true, false, false, false, false, false, false };
    // Parallel
    // By default lpt 1 is enabled unless otherwise specified
    static auto lpt_match   = QRegularExpression("lpt\\d_enabled", QRegularExpression::CaseInsensitiveOption);
    QList<bool> lpt_enabled = { true, false, false, false };
    for (const auto &key : sortedKeys(ports_config)) {
        if (key.contains(serial_match)) {
            if (auto serial_dev = key.split("_").at(0); !serial_dev.isEmpty()) {
                auto serial_num = serial_dev.at(serial_dev.size() - 1);
                // qDebug() << "serial is set" << key << ":" << ports_config[key];
                if (serial_num.isDigit() && serial_num.digitValue() >= 1 && serial_num.digitValue() <= SERIAL_MAX) {
                    // Already verified that it is a digit with isDigit()
                    serial_enabled[serial_num.digitValue() - 1] = ports_config[key].toInt() == 1;
                }
            }
        }
        if (key.contains(lpt_match)) {
            if (auto lpt_dev = key.split("_").at(0); !lpt_dev.isEmpty()) {
                auto lpt_num = lpt_dev.at(lpt_dev.size() - 1);
                // qDebug() << "lpt is set" << key << ":" << ports_config[key];
                if (lpt_num.isDigit() && lpt_num.digitValue() >= 1 && lpt_num.digitValue() <= PARALLEL_MAX)
                    lpt_enabled[lpt_num.digitValue() - 1] = ports_config[key].toInt() == 1;
            }
        }
    }
    // qDebug() << "ports final" << serial_enabled << lpt_enabled;
    QStringList serialFinal;
    QStringList lptFinal;
    int         portIndex = 0;
    bool        hasSerialDevices = false;
    while (true) {
        if (serial_enabled[portIndex]) {
            auto    serial_device_key  = QString("serial%1_device").arg(portIndex + 1);
            QString serial_device_name = "";
            if (ports_config.contains(serial_device_key)) {
                auto serial_internal_name = QString(ports_config[serial_device_key]);
                auto serial_id            = char_get_from_internal_name(serial_internal_name.toUtf8().data(), DEVICE_COM);
                if (serial_id) {
                    auto serial_device = char_get_device(serial_id);
                    serial_device_name = " (" + DeviceConfig::DeviceName(serial_device, serial_device ? serial_device->internal_name : nullptr, -1) + ")";
                    hasSerialDevices   = true;
                }
            }
            serialFinal.append(QString("COM%1%2").arg(portIndex + 1).arg(serial_device_name));
        }
        ++portIndex;
        if (portIndex == SERIAL_MAX)
            break;
    }
    portIndex          = 0;
    bool hasLptDevices = false;
    while (true) {
        if (lpt_enabled[portIndex]) {
            auto    lpt_device_key  = QString("lpt%1_device").arg(portIndex + 1);
            QString lpt_device_name = "";
            if (ports_config.contains(lpt_device_key)) {
                auto lpt_internal_name = QString(ports_config[lpt_device_key]);
                auto lpt_id            = char_get_from_internal_name(lpt_internal_name.toUtf8().data(), DEVICE_LPT);
                if (lpt_id) {
                    auto lpt_device = char_get_device(lpt_id);
                    lpt_device_name = " (" + DeviceConfig::DeviceName(lpt_device, lpt_device ? lpt_device->internal_name : nullptr, -1) + ")";
                    hasLptDevices   = true;
                }
            }
            lptFinal.append(QString("LPT%1%2").arg(portIndex + 1).arg(lpt_device_name));
        }
        ++portIndex;
        if (portIndex == PARALLEL_MAX)
            break;
    }
    display_table[VMManager::Display::Name::Serial]   = (serialFinal.empty() ? tr("None") : serialFinal.join((hasSerialDevices ? VMManagerDetailSection::sectionSeparator : ", ")));
    display_table[VMManager::Display::Name::Parallel] = (lptFinal.empty() ? tr("None") : lptFinal.join((hasLptDevices ? VMManagerDetailSection::sectionSeparator : ", ")));

    // ISA RTC
    QString isartc_dev_name = "";
    if (other_config.contains("isartc_type")) {
        auto isartc_internal_name = other_config["isartc_type"];
        auto isartc_dev           = isartc_get_from_internal_name(isartc_internal_name.toUtf8().data());
        isartc_dev_name           = DeviceConfig::DeviceName(isartc_get_device(isartc_dev), isartc_get_internal_name(isartc_dev), 0);
    }
    display_table[VMManager::Display::Name::IsaRtc] = isartc_dev_name;

    // ISA RAM
    QStringList IsaMemCards;
    static auto isamem_match = QRegularExpression("isamem\\d_type", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(other_config)) {
        if (key.contains(isamem_match)) {
            auto device_number        = QString("%1").arg(key.split("_").at(0).right(1).toInt() + 1);
            auto isamem_internal_name = QString(other_config[key]);
            auto isamem_id            = isamem_get_from_internal_name(isamem_internal_name.toUtf8().data());
            auto isamem_device        = isamem_get_device(isamem_id);
            auto isamem_name          = DeviceConfig::DeviceName(isamem_device, isamem_get_internal_name(isamem_id), 0);
            if (!isamem_name.isEmpty())
                IsaMemCards.append(isamem_name);
        }
    }
    display_table[VMManager::Display::Name::IsaMem] = IsaMemCards.join(VMManagerDetailSection::sectionSeparator);

    // ISA ROM
    QStringList IsaRomCards;
    static auto isarom_match = QRegularExpression("isarom\\d_type", QRegularExpression::CaseInsensitiveOption);
    for (const auto &key : sortedKeys(other_config)) {
        if (key.contains(isarom_match)) {
            auto device_number        = QString("%1").arg(key.split("_").at(0).right(1).toInt() + 1);
            auto isarom_internal_name = QString(other_config[key]);
            auto isarom_id            = isarom_get_from_internal_name(isarom_internal_name.toUtf8().data());
            auto isarom_device        = isarom_get_device(isarom_id);
            auto isarom_name          = DeviceConfig::DeviceName(isarom_device, isarom_get_internal_name(isarom_id), 0);
            if (!isarom_name.isEmpty())
                IsaRomCards.append(isarom_name);
        }
    }
    display_table[VMManager::Display::Name::IsaRom] = IsaRomCards.join(VMManagerDetailSection::sectionSeparator);

    display_table[VMManager::Display::Name::PCMCIA] = QString();
    // PC Cards. The controller key says whether one is fitted, controller_type which;
    // a machine with its own has that one unless the key says otherwise (config.c).
    const device_t *pcmcia_own    = (ci != -1) ? machine_get_pcmcia_device(ci) : nullptr;
    const int       pcmcia_fitted = pcmcia_config.value("controller", "-1").toInt();
    int             pcmcia_type   = PCMCIA_CONTROLLER_NONE;
    if (pcmcia_fitted > 0)
        pcmcia_type = pcmcia_controller_get_from_internal_name(pcmcia_config.value("controller_type", "pcic_pd6722").toUtf8().data());
    else if ((pcmcia_fitted < 0) && (pcmcia_own != nullptr))
        pcmcia_type = PCMCIA_CONTROLLER_INTERNAL;
    if ((pcmcia_type == PCMCIA_CONTROLLER_INTERNAL) && (pcmcia_own == nullptr))
        pcmcia_type = PCMCIA_CONTROLLER_NONE;
    if (pcmcia_type != PCMCIA_CONTROLLER_NONE) {
        QStringList pcmciaDevices;

        if (pcmcia_type == PCMCIA_CONTROLLER_INTERNAL) {
            pcmciaDevices.append(QString("%1 (%2)").arg(tr("Internal device"), DeviceConfig::DeviceName(pcmcia_own, pcmcia_own->internal_name, 0)));
            addHwCard(tr("PC Card"), nullptr, "internal", pcmcia_own);
        } else {
            // Not every controller has a device to ask for its name
            const QString name = tr(pcmcia_controller_get_name(pcmcia_type));
            pcmciaDevices.append(name);
            hwCards.append({ tr("PC Card"), name, (uint32_t) (pcmcia_controller_is_pci(pcmcia_type) ? DEVICE_PCI : DEVICE_ISA16), false });
        }

        for (int s = 0; s < pcmcia_controller_sockets(pcmcia_type); s++) {
            const QString key  = QString("socket_%1").arg(QChar('a' + s));
            const int     card = pcmcia_card_get_from_internal_name(pcmcia_config.value(key, "none").toUtf8().data());
            if (card <= 0)
                continue;

            const QString name = DeviceConfig::DeviceName(pcmcia_card_get_device(card), pcmcia_card_get_internal_name(card), 0);
            hwCards.append({ tr("PC Card"), name, (uint32_t) DEVICE_PCMCIA, false });

            QString link;
            if (pcmcia_card_is_network(card)) {
                const QString net = pcmcia_config.value(key + "_net_type", "slirp");
                link              = QString(" (%1)").arg((net == "pcap") ? QStringLiteral("PCap") : ((net == "none") ? tr("None") : QStringLiteral("SLiRP")));
            }
            pcmciaDevices.append(name + link);
        }
        display_table[VMManager::Display::Name::PCMCIA] = pcmciaDevices.join(VMManagerDetailSection::sectionSeparator);
    }

    setupWorkbenchVars(ci);
}

bool
VMManagerSystem::startServer()
{
    if (socket_server->startServer()) {
        serverIsRunning = true;
        return true;
    } else
        return false;
}

void
VMManagerSystem::setProcessEnvVars()
{
    QProcessEnvironment env          = QProcessEnvironment::systemEnvironment();
    QString             env_var_name = (socket_server_type == VMManagerServerSocket::ServerType::Standard) ? "VMM_BEIGE_SOCKET" : "BEIGE_MANAGER_SOCKET";
    env.insert(env_var_name, socket_server->getSocketPath());
#ifdef HAS_COLOR_SCHEME_HINT
    /* Beige: for a machine with no light or dark choice of its own */
    env.insert(util::managerColorSchemeVariable, QString::number(color_scheme));
#endif
    process->setProcessEnvironment(env);
}

void
VMManagerSystem::restartButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ResetVM);
}

void
VMManagerSystem::pauseButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::Pause);
}
void
VMManagerSystem::dataReceived()
{
    qInfo() << Q_FUNC_INFO << "Note: Respond to data received events here.";
}
void
VMManagerSystem::windowStatusChangeReceived(int status)
{
    window_obscured = status;
    emit windowStatusChanged();
    processStatusChanged();
}
QString
VMManagerSystem::getDisplayValue(VMManager::Display::Name key)
{
    return (display_table.contains(key)) ? display_table[key] : "";
}

void
VMManagerSystem::sendGlobalConfigurationChanged()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::GlobalConfigurationChanged,
                                     QJsonObject { { "color_scheme", color_scheme } });
}

void
VMManagerSystem::shutdownRequestButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::RequestShutdown);
}

void
VMManagerSystem::shutdownForceButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::ForceShutdown);
}

void
VMManagerSystem::cadButtonPressed()
{
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::CtrlAltDel);
}

void
VMManagerSystem::processStatusChanged()
{
    // set to running if the process is running and the state is stopped
    if (process->state() == QProcess::ProcessState::Running) {
        if (process_status == VMManagerSystem::ProcessStatus::Stopped)
            process_status = VMManagerSystem::ProcessStatus::Running;
    } else if (process->state() == QProcess::ProcessState::NotRunning) {
        if (serverIsRunning) {
            /* What the machine said last (a changed global configuration) may
               still be waiting to be read. */
            serverIsRunning = false;
            if (socket_server->socket) {
                socket_server->socket->waitForReadyRead(0);
                if (socket_server->socket->bytesAvailable() > 0)
                    socket_server->serverReceivedMessage();
            }
            socket_server->stopServer();
        }
        process_status  = VMManagerSystem::ProcessStatus::Stopped;
        window_obscured = false;
        settingsOnly    = false;
        previewTimer->stop();
        clearPreview();
    }
    logStatusChange();
    emit itemDataChanged();
    emit clientProcessStatusChanged();
}
void
VMManagerSystem::statusRefresh()
{
    processStatusChanged();
}
QString
VMManagerSystem::processStatusToString(VMManagerSystem::ProcessStatus status)
{
    // QMetaEnum qme = QMetaEnum::fromType<VMManagerSystem::ProcessStatus>();
    // return qme.valueToKey(static_cast<int>(status));
    switch (status) {
        case VMManagerSystem::ProcessStatus::Stopped:
            return tr("Powered Off");
        case VMManagerSystem::ProcessStatus::Running:
            return tr("Running");
        case VMManagerSystem::ProcessStatus::Paused:
            return tr("Paused");
        case VMManagerSystem::ProcessStatus::PausedWaiting:
            return QString("%1 (%2)").arg(tr("Paused"), tr("Waiting"));
        case VMManagerSystem::ProcessStatus::RunningWaiting:
            return QString("%1 (%2)").arg(tr("Running"), tr("Waiting"));
        default:
            return tr("Unknown Status");
    }
}

QString
VMManagerSystem::getProcessStatusString() const
{
    return processStatusToString(process_status);
}

VMManagerSystem::ProcessStatus
VMManagerSystem::getProcessStatus() const
{
    return process_status;
}
// Maps VMManagerProtocol::RunningState to VMManagerSystem::ProcessStatus
void
VMManagerSystem::runningStatusChangeReceived(VMManagerProtocol::RunningState state)
{
    /* Resumed: show the screen again without waiting for the next refresh */
    if ((state == VMManagerProtocol::RunningState::Running) && ((process_status == ProcessStatus::Paused) || (process_status == ProcessStatus::PausedWaiting)))
        QTimer::singleShot(300, this, &VMManagerSystem::requestPreview);
    if (state == VMManagerProtocol::RunningState::Running) {
        process_status  = VMManagerSystem::ProcessStatus::Running;
        window_obscured = false;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::Paused) {
        process_status  = VMManagerSystem::ProcessStatus::Paused;
        window_obscured = false;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::RunningWaiting) {
        process_status  = VMManagerSystem::ProcessStatus::RunningWaiting;
        window_obscured = true;
        windowStatusChanged();
    } else if (state == VMManagerProtocol::RunningState::PausedWaiting) {
        process_status  = VMManagerSystem::ProcessStatus::PausedWaiting;
        window_obscured = true;
        windowStatusChanged();
    } else {
        process_status = VMManagerSystem::ProcessStatus::Unknown;
    }
    processStatusChanged();
}
void
VMManagerSystem::configurationChangeReceived()
{
    reloadConfig();
    emit configurationChanged(this);
}

void
VMManagerSystem::reloadConfig()
{
    loadSettings();
    setupVars();
}

QDateTime
VMManagerSystem::timestamp()
{
    return lastUsedTimestamp;
}
void
VMManagerSystem::setIcon(const QString &newIcon)
{
    icon = newIcon;
    saveSettings();
    emit itemDataChanged();
}

/* Beige: the Workbench layout's data. */

void
VMManagerSystem::addHwCard(const QString &kind, const device_t *dev, const char *internal_name, const device_t *internal_dev)
{
    if ((internal_name == nullptr) || !strcmp(internal_name, "none"))
        return;

    if (!strcmp(internal_name, "internal")) {
        if (internal_dev != nullptr)
            hwCards.append({ kind, DeviceConfig::DeviceName(internal_dev, internal_dev->internal_name, 0), (uint32_t) internal_dev->flags, true });
        return;
    }

    if (dev != nullptr)
        hwCards.append({ kind, DeviceConfig::DeviceName(dev, internal_name, 0), (uint32_t) dev->flags, false });
}

/* A coarse processor family for the sidebar's filter: the generation a
   machine belongs to, whoever made the chip. */
QString
VMManagerSystem::cpuFamilyGroupFor(const QString &manufacturer, const QString &name)
{
    const auto has = [&name](const char *s) { return name.contains(QLatin1String(s), Qt::CaseInsensitive); };

    if (has("Pentium 4"))
        return QStringLiteral("Pentium 4");
    if (has("Pentium III") || has("Celeron (Coppermine)") || has("Celeron (Tualatin)"))
        return QStringLiteral("Pentium III");
    if (has("C3") || has("Cyrix III"))
        return QStringLiteral("VIA C3");
    if (has("Pentium II") || has("Celeron"))
        return QStringLiteral("Pentium II");
    if (has("Pentium Pro"))
        return QStringLiteral("Pentium Pro");
    if (has("Pentium"))
        return QStringLiteral("Pentium / MMX");
    if (has("K5") || has("K6"))
        return QStringLiteral("AMD K5 / K6");
    if (has("6x86") || has("MII") || has("MediaGX"))
        return QStringLiteral("Cyrix 6x86 / MII");
    if (has("WinChip"))
        return QStringLiteral("IDT WinChip");
    if (has("mP6"))
        return QStringLiteral("Rise mP6");
    if (has("486") || has("5x86") || has("DX4") || has("STPC"))
        return QStringLiteral("486 / 5x86");
    if (has("386") || has("RapidCAD") || has("M6117"))
        return QStringLiteral("386");
    if (has("286"))
        return QStringLiteral("286");
    if (has("8086") || has("8088") || has("V20") || has("V30") || has("8018") || has("K1810"))
        return QStringLiteral("8086 / 8088");

    return QString("%1 %2").arg(manufacturer, name).trimmed();
}

void
VMManagerSystem::setupWorkbenchVars(int ci)
{
    const auto machine_config = getCategory("Machine");

    machineId   = ci;
    machineName = (ci != -1) ? QString(machines[ci].name) : tr("Unknown machine");
    /* "[i450GX] ALR Revolution 6X6": the chipset has its own line */
    machineName.remove(QRegularExpression("^\\[[^\\]]*\\]\\s*"));
    chipsetName.clear();
    socketName.clear();
    if (ci != -1) {
        for (int i = 0; machine_chipsets[i].name != nullptr; i++) {
            if ((uintptr_t) machine_chipsets[i].id == machines[ci].chipset) {
                chipsetName = machine_chipsets[i].name;
                break;
            }
        }
        for (int i = 0;; i++) {
            if ((uint32_t) machine_types[i].id == machines[ci].type) {
                /* "[1996] Socket 7 (Dual Voltage)": the year is the filter's */
                socketName = QString(machine_types[i].name).remove(QRegularExpression("^\\[\\d+\\]\\s*"));
                break;
            }
            if (machine_types[i].id == MACHINE_TYPE_MISC)
                break;
        }
    }

    cpuCount = qMax(1, machine_config.value("cpu_count", "1").toInt());
    cpuFamilyGroup = tr("Unknown");
    cpuShort       = tr("Unknown CPU");
    for (int i = 0; cpu_families[i].package != 0; i++) {
        if (cpu_families[i].internal_name != machine_config["cpu_family"])
            continue;
        QString family = QString(cpu_families[i].name);
        cpuFamilyGroup = cpuFamilyGroupFor(cpu_families[i].manufacturer, family);
        /* "Pentium II (Deschutes)" -> "Pentium II" */
        cpuShort = QString(family).remove(QRegularExpression("\\s*\\(.*\\)")).trimmed();
        for (int j = 0; cpu_families[i].cpus[j].cpu_type != 0; j++) {
            if (cpu_families[i].cpus[j].rspeed == machine_config["cpu_speed"].toUInt()) {
                cpuShort += " " + QString(cpu_families[i].cpus[j].name).split("/").at(0).split(" (").at(0);
                break;
            }
        }
        break;
    }
    if (cpuCount > 1)
        cpuShort.prepend(QString("%1\u00d7 ").arg(cpuCount));

    memShort = display_table.value(VMManager::Display::Name::Memory);

    /* hdd_NN_parameters = sectors, heads, cylinders, write precompensation, bus */
    diskBytes = 0;
    diskCount = 0;
    const auto disk_config = getCategory("Hard disks");
    for (auto it = disk_config.constBegin(); it != disk_config.constEnd(); ++it) {
        if (!it.key().endsWith("_parameters"))
            continue;
        const auto p = it.value().split(',');
        if (p.size() < 3)
            continue;
        uint32_t sector_size;
        qint64   bytes = hardDiskBytes(disk_config, it.key().chopped(11), config_dir, &sector_size); /* less "_parameters" */
        if (sector_size == 256) /* rounded up, as in the list of disks */
            bytes = (bytes + 0xfffff) & ~(qint64) 0xfffff;
        diskBytes += bytes;
        diskCount++;
    }

}

void
VMManagerSystem::logEvent(const QString &text)
{
    eventLog.append(QString("%1  %2").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss"), text));
    while (eventLog.size() > 500)
        eventLog.removeFirst();
    emit eventLogged();
}

void
VMManagerSystem::logStatusChange()
{
    if (process_status == lastLoggedStatus)
        return;
    if (!((lastLoggedStatus == ProcessStatus::Unknown) && (process_status == ProcessStatus::Stopped)))
        logEvent(tr("Status: %1").arg(processStatusToString(process_status)));
    if ((process_status == ProcessStatus::Stopped) && (lastLoggedStatus != ProcessStatus::Unknown))
        startTime = QDateTime();
    lastLoggedStatus = process_status;
}

QString
VMManagerSystem::previewPath() const
{
    return QDir(config_dir).filePath("vmm-preview.png");
}

void
VMManagerSystem::requestPreview()
{
    if ((process->state() != QProcess::Running) || settingsOnly)
        return;
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::UpdatePreview);
    /* The machine saves it after its next frame */
    QTimer::singleShot(1000, this, &VMManagerSystem::loadPreview);
    QTimer::singleShot(3000, this, &VMManagerSystem::loadPreview);
}

void
VMManagerSystem::loadPreview()
{
    if (process->state() != QProcess::Running)
        return;
    const QFileInfo info(previewPath());
    if (!info.exists() || (info.lastModified() == previewFileTime))
        return;
    QImage image(info.filePath());
    if (image.isNull())
        return;
    previewFileTime = info.lastModified();
    preview         = image;
    previewTime     = QDateTime::currentDateTime();
    emit previewChanged();
}

void
VMManagerSystem::clearPreview()
{
    QFile::remove(previewPath());
    previewFileTime = QDateTime();
    if (preview.isNull())
        return;
    preview     = QImage();
    previewTime = QDateTime();
    emit previewChanged();
}

void
VMManagerSystem::screenshotButtonPressed()
{
    if (process->state() != QProcess::Running)
        return;
    socket_server->serverSendMessage(VMManagerProtocol::ManagerMessage::TakeScreenshot);
    logEvent(tr("Screenshot taken"));
    /* The machine writes the file after its next frame */
    QTimer::singleShot(1500, this, [this] { emit itemDataChanged(); });
}

QString
VMManagerSystem::hwReportPath() const
{
    return QDir(config_dir).filePath("hwreport.txt");
}
