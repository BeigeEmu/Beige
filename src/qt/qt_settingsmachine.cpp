/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Machine selection and configuration UI module.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *
 *          Copyright 2021 Joakim L. Gilje
 */
#include "qt_settings_completer.hpp"

#include "qt_settingsmachine.hpp"
#include "ui_qt_settingsmachine.h"

#include <QDebug>
#include <QDialog>
#include <QFrame>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QProgressDialog>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QCompleter>
#include <QSignalBlocker>
#include <QThread>
#include <QTimer>
#include <QDate>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>

#include <algorithm>

extern "C" {
#include "cpu_table.h"
#include "../cpu/cpu_smp.h"

#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/nvr.h>
#include <beige/weitek.h>
}

#include "qt_deviceconfig.hpp"
#include "qt_machinesearch.hpp"
#include "qt_models_common.hpp"

#include "qt_defs.hpp"

SettingsMachine::SettingsMachine(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::SettingsMachine)
{
    ui->setupUi(this);
    setupCustomBios();

    sc                              = new SettingsCompleter(ui->comboBoxMachine, ui->comboBoxMachineType);

    int         selectedMachineType = 0;
    auto       *machineTypesModel   = ui->comboBoxMachineType->model();
    QSignalBlocker machineTypeSignals(ui->comboBoxMachineType);
    Models::Batch machineTypeRows(machineTypesModel);

    /* Beige: each type with an available machine once, in the order of
       machine_types[] (indexed by type): the machines of one type need not
       be together in the machine table. */
    bool typeUsed[MACHINE_TYPE_MAX] = { false };
    for (int j = 0; j < machine_count(); j++) {
        const int type = machine_get_type(j);
        if (machine_available(j) && (type >= 0) && (type < MACHINE_TYPE_MAX)) {
            sc->addMachine(type, j);
            typeUsed[type] = true;
        }
    }
    for (int type = 0; type < MACHINE_TYPE_MAX; type++) {
        if (typeUsed[type]) {
            const int row = machineTypeRows.add(tr(machine_types[type].name), machine_types[type].id);
            if (type == machine_get_type(machine))
                selectedMachineType = row;
        }
    }
    machineTypeRows.commit();

    auto warning_icon = QIcon(":/misc/qt/icons/warning.ico");
    ui->accuracyWarningIcon->setPixmap(warning_icon.pixmap(warning_icon.actualSize(QSize(16, 16))));

    auto *waitStatesModel = ui->comboBoxWaitStates->model();
    waitStatesModel->insertRows(0, 9);
    auto idx = waitStatesModel->index(0, 0);
    waitStatesModel->setData(idx, tr("Default"), Qt::DisplayRole);
    waitStatesModel->setData(idx, 0, Qt::UserRole);
    for (int i = 0; i < 8; ++i) {
        idx = waitStatesModel->index(i + 1, 0);
        waitStatesModel->setData(idx, tr("%n wait state(s)", "", i), Qt::DisplayRole);
        waitStatesModel->setData(idx, i + 1, Qt::UserRole);
    }

    /* Beige: 1 up to what the board takes (cpu_smp_machine_max()); the
       rows are made again for each machine and processor. */
    ui->comboBoxProcessors->addItem(tr("1"), 1);
    /* Beige (MTTCG): how the two run on the host (cpu_smp_mode). Modes 1
       (separate threads in turns) and 2 (a barrier every period) are not
       offered (owner, 2026-11-06): they stay for measurements, through
       BEIGE_SMP_THREADS or the config, and a machine already set to one
       shows it, so opening Settings does not change it. */
    ui->comboBoxProcessorThreads->addItem(tr("CPUs on the same Host CPU Core (Slow)"), CPU_SMP_MODE_TURNS);
    if (cpu_smp_mode == CPU_SMP_MODE_LOCKSTEP)
        ui->comboBoxProcessorThreads->addItem(tr("Separate threads, in turns"), CPU_SMP_MODE_LOCKSTEP);
    if (cpu_smp_mode == CPU_SMP_MODE_BARRIER)
        ui->comboBoxProcessorThreads->addItem(tr("At the same time, barrier every period"), CPU_SMP_MODE_BARRIER);
    ui->comboBoxProcessorThreads->addItem(tr("CPUs on Multiple Host Cores (80µs - Fast)"), CPU_SMP_MODE_CONCURRENT_4);
    ui->comboBoxProcessorThreads->addItem(tr("CPUs on Multiple Host Cores (160µs - Faster)"), CPU_SMP_MODE_CONCURRENT_8);
    {
        const int idx = ui->comboBoxProcessorThreads->findData(cpu_smp_mode);
        ui->comboBoxProcessorThreads->setCurrentIndex((idx >= 0) ? idx : 0);
    }
    /* The choice the user makes (the rows are made again with signals
       blocked, so only a user's change lands here). */
    connect(ui->comboBoxProcessors, &QComboBox::currentIndexChanged, this, [this](int) {
        if (ui->comboBoxProcessors->currentIndex() >= 0)
            processorsWanted = ui->comboBoxProcessors->currentData().toInt();
        updateProcessorThreads();
    });

    if (pit_mode == 0)
        ui->radioButtonPitModeAccurate->setChecked(true);
    else if (pit_mode == 1)
        ui->radioButtonPitModeFast->setChecked(true);
    else
        ui->radioButtonPitModeAuto->setChecked(true);

    ui->groupBoxTimeSync->setChecked(time_sync & TIME_SYNC_ENABLED);
    if (time_sync & TIME_SYNC_UTC)
        ui->radioButtonUTC->setChecked(true);
    else
        ui->radioButtonLocalTime->setChecked(true);

    /* Clamp so the resulting year stays in 1980..2099. Config may hold
       a wider range; the spinner shows the clamped value, but the
       original is preserved on save unless the user changes the control. */
    original_years_offset = time_offset_years;
    original_fixed_year   = time_fixed_year;
    years_offset_manipulated = false;
    fixed_year_manipulated   = false;

    const int host_year  = QDate::currentDate().year();
    ui->spinBoxYearsOffset->setMinimum(1980 - host_year);
    ui->spinBoxYearsOffset->setMaximum(2099 - host_year);
    ui->spinBoxFixedYear->setMinimum(1980);
    ui->spinBoxFixedYear->setMaximum(2099);

    /* Pre-fill both spinners so the inactive mode already matches the
       guest year. Switching modes then needs no manual entry. */
    int offset_value = time_offset_years;
    int fixed_value  = (time_fixed_year != 0) ? time_fixed_year
                                              : qBound(1980, host_year, 2099);
    if (time_fixed_year != 0 && time_offset_years == 0) {
        offset_value = time_fixed_year - host_year;
        original_years_offset = offset_value;
    } else if (time_offset_years != 0 && time_fixed_year == 0) {
        fixed_value = host_year + time_offset_years;
        original_fixed_year = fixed_value;
    }
    {
        const QSignalBlocker b1(ui->spinBoxYearsOffset);
        const QSignalBlocker b2(ui->spinBoxFixedYear);
        ui->spinBoxYearsOffset->setValue(offset_value);
        ui->spinBoxFixedYear->setValue(fixed_value);
    }

    if (time_keep_date)
        ui->radioButtonKeepDate->setChecked(true);
    else if (time_fixed_year != 0)
        ui->radioButtonFixedYear->setChecked(true);
    else if (time_offset_years != 0)
        ui->radioButtonOffsetYears->setChecked(true);
    else
        ui->radioButtonHostDate->setChecked(true);

    updateTimeControlsEnabled();
    updateGuestYearLabel();

    preferredWaitStates = cpu_waitstates;
    preferSoftFloat = fpu_softfloat != 0;
    connect(ui->comboBoxWaitStates, QOverload<int>::of(&QComboBox::activated), this,
            [this](int index) { preferredWaitStates = index; });
    connect(ui->checkBoxFPUSoftfloat, &QCheckBox::clicked, this,
            [this](bool checked) { preferSoftFloat = checked; });

    preferEcc = mem_ecc != 0;
    ui->spinBoxECCRate->setSuffix(tr(" per hour"));
    ui->spinBoxECCRate->setValue(mem_ecc_rate);
    connect(ui->checkBoxECC, &QCheckBox::clicked, this, [this](bool checked) {
        preferEcc = checked;
        updateEccControls(currentMachineId());
    });
#ifdef USE_DYNAREC
    preferDynarec = cpu_use_dynarec != 0;
    connect(ui->checkBoxDynamicRecompiler, &QCheckBox::clicked, this,
            [this](bool checked) { preferDynarec = checked; });
#endif
    ui->checkBoxAccurateFPUEnvironment->setChecked(cpu_dyn_accurate_fpu_env);

    ui->comboBoxMachineType->setCurrentIndex(-1);
    machineTypeSignals.unblock();
    ui->comboBoxMachineType->setCurrentIndex(selectedMachineType);

    ui->checkBoxOverrideInterpreter->setChecked(cpu_override_interpreter ? true : false);
    ui->checkBoxLegacy808x->setChecked(cpu_legacy_808x ? true : false);
    ui->checkBoxDebugRegs486->setChecked(cpu_debug_regs_486 ? true : false);
    ui->checkBoxPentiumF00F->setChecked(cpu_pentium_f00f ? true : false);
    ui->checkBoxWeitek->setChecked(weitek_fpu ? true : false);

    /* Beige: the speed light */
    connect(ui->comboBoxSpeed, &QComboBox::currentIndexChanged, this, &SettingsMachine::speedChanged);
    connect(ui->comboBoxProcessors, &QComboBox::currentIndexChanged, this, &SettingsMachine::speedChanged);
    connect(ui->comboBoxProcessorThreads, &QComboBox::currentIndexChanged, this, &SettingsMachine::speedChanged);
    connect(ui->checkBoxDynamicRecompiler, &QCheckBox::toggled, this, &SettingsMachine::speedChanged);
    connect(ui->checkBoxOverrideInterpreter, &QCheckBox::toggled, this, &SettingsMachine::updateDebugRegisterControl);
    updateDebugRegisterControl();
    connect(ui->checkBoxFPUSoftfloat, &QCheckBox::toggled, this, &SettingsMachine::speedChanged);

#ifndef USE_DYNAREC
    ui->checkBoxDynamicRecompiler->setEnabled(false);
    ui->checkBoxDynamicRecompiler->setVisible(false);
    ui->checkBoxAccurateFPUEnvironment->setEnabled(false);
    ui->checkBoxAccurateFPUEnvironment->setVisible(false);
#endif
}

SettingsMachine::~SettingsMachine()
{
    delete sc;

    delete ui;
}

int
SettingsMachine::changed()
{
    int has_changed = 0;
    int temp;

    has_changed |= (machine                    != ui->comboBoxMachine->currentData().toInt());
    has_changed |= !originalMachineConfig.isEmpty();
    has_changed |= (cpu_f                      != const_cast<cpu_family_t *>(&cpu_families[ui->comboBoxCPU->currentData().toInt()]));
    has_changed |= (cpu                        != ui->comboBoxSpeed->currentData().toInt());
    has_changed |= (fpu_type                   != ui->comboBoxFPU->currentData().toInt());
    has_changed |= (cpu_override_interpreter   != (ui->checkBoxOverrideInterpreter->isChecked() ? 1 : 0));
    has_changed |= (cpu_legacy_808x            != (ui->checkBoxLegacy808x->isChecked() ? 1 : 0));
    has_changed |= (cpu_debug_regs_486         != (ui->checkBoxDebugRegs486->isChecked() ? 1 : 0));
    has_changed |= (cpu_pentium_f00f           != (ui->checkBoxPentiumF00F->isChecked() ? 1 : 0));
    has_changed |= (weitek_fpu                != (ui->checkBoxWeitek->isChecked() ? 1 : 0));
#ifdef USE_DYNAREC
    has_changed |= (cpu_use_dynarec            != (ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0));
    has_changed |= (cpu_dyn_accurate_fpu_env   != (ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0));
#endif
    has_changed |= (fpu_softfloat              != (ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0));

    has_changed |= (mem_size                   != selectedRamKiB());
    has_changed |= (QString::fromUtf8(machine_custom_bios) != customBiosPath());
    has_changed |= (mem_ecc                    != (ui->checkBoxECC->isChecked() ? 1 : 0));
    has_changed |= (mem_ecc_rate               != static_cast<uint32_t>(ui->spinBoxECCRate->value()));

    if (ui->comboBoxWaitStates->isEnabled())
        temp = ui->comboBoxWaitStates->currentData().toInt();
    else
        temp = 0;
    has_changed |= (cpu_waitstates             != temp);

    temp = ui->comboBoxProcessors->isEnabled() ? ui->comboBoxProcessors->currentData().toInt() : 1;
    has_changed |= (cpu_smp_requested          != temp);
    has_changed |= (cpu_smp_mode               != ui->comboBoxProcessorThreads->currentData().toInt());

    has_changed |= (pit_mode                   != pitMode());

    int sync;
    int offset_years;
    int fixed_year;
    int keep_date;
    timeSyncSettings(sync, offset_years, fixed_year, keep_date);
    has_changed |= (time_sync         != sync);
    has_changed |= (time_offset_years != offset_years);
    has_changed |= (time_fixed_year   != fixed_year);
    has_changed |= (time_keep_date    != keep_date);

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) : 0;
}

void
SettingsMachine::restore()
{
    auto ini = config_get_ini();
    for (auto device = originalMachineConfig.cbegin(); device != originalMachineConfig.cend(); ++device) {
        const char *section = device.key()->name;
        for (auto value = device.value().cbegin(); value != device.value().cend(); ++value) {
            if (value.value().isNull())
                ini_delete_var(ini, section, value.key().constData());
            else
                ini_set_string(ini, section, value.key().constData(), value.value().constData());
        }
        ini_delete_section_if_empty(ini, ini_find_section(ini, section));
    }
    originalMachineConfig.clear();
}

int
SettingsMachine::currentMachineId() const
{
    return ui->comboBoxMachine->currentData().toInt();
}

void
SettingsMachine::speedQuery(SpeedLight::Machine &m) const
{
    if ((ui->comboBoxCPU->currentIndex() < 0) || (ui->comboBoxSpeed->currentIndex() < 0))
        return;

    const CPU &c = cpu_families[ui->comboBoxCPU->currentData().toInt()].cpus[ui->comboBoxSpeed->currentData().toInt()];

    m.query.cpu_type     = (int) c.cpu_type;
    m.query.mhz          = c.rspeed / 1e6;
    m.query.recompiler   = ui->checkBoxDynamicRecompiler->isChecked();
    m.query.processors   = ui->comboBoxProcessors->isEnabled() ? ui->comboBoxProcessors->currentData().toInt() : 1;
    m.query.in_turns     = (ui->comboBoxProcessorThreads->currentData().toInt() == CPU_SMP_MODE_TURNS) ||
                           (ui->comboBoxProcessorThreads->currentData().toInt() == CPU_SMP_MODE_LOCKSTEP);
    m.query.host_threads = QThread::idealThreadCount();
    m.softFloat          = ui->checkBoxFPUSoftfloat->isChecked();
}

uint32_t
SettingsMachine::selectedRamKiB() const
{
    const int machineId = currentMachineId();
    const int granularity = machine_get_ram_granularity(machineId);
    const int minimum = machine_get_min_ram(machineId);
    const int maximum = machine_get_max_ram(machineId);
    const int ram = qBound(minimum, ui->spinBoxRAM->value() * ramUnitKiB, maximum);
    if (granularity == 0)
        return ram;
    return minimum + ((ram - minimum) / granularity) * granularity;
}

/* ECC modules only for machines whose chipset emulates ECC; the error rate
   only with them. */
void
SettingsMachine::updateEccControls(int machineId)
{
    const bool hasEcc = machine_has_flags_64(machineId, MACHINE_ECC);

    ui->checkBoxECC->setEnabled(hasEcc);
    ui->checkBoxECC->setChecked(hasEcc && preferEcc);
    ui->labelECCRate->setEnabled(ui->checkBoxECC->isChecked());
    ui->spinBoxECCRate->setEnabled(ui->checkBoxECC->isChecked());
}

void
SettingsMachine::save(int soft)
{
    if (soft)
        return;

    originalMachineConfig.clear();
    machine                  = ui->comboBoxMachine->currentData().toInt();
    cpu_f                    = const_cast<cpu_family_t *>(&cpu_families[ui->comboBoxCPU->currentData().toInt()]);
    cpu                      = ui->comboBoxSpeed->currentData().toInt();
    fpu_type                 = ui->comboBoxFPU->currentData().toInt();
    cpu_override_interpreter = ui->checkBoxOverrideInterpreter->isChecked() ? 1 : 0;
    cpu_legacy_808x          = ui->checkBoxLegacy808x->isChecked() ? 1 : 0;
    cpu_debug_regs_486       = ui->checkBoxDebugRegs486->isChecked() ? 1 : 0;
    cpu_pentium_f00f         = ui->checkBoxPentiumF00F->isChecked() ? 1 : 0;
    weitek_fpu              = ui->checkBoxWeitek->isChecked() ? 1 : 0;
#ifdef USE_DYNAREC
    cpu_use_dynarec          = ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0;
    cpu_dyn_accurate_fpu_env = ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0;
#endif
    fpu_softfloat            = ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0;

    mem_size     = selectedRamKiB();
    mem_ecc      = ui->checkBoxECC->isChecked() ? 1 : 0;
    mem_ecc_rate = ui->spinBoxECCRate->value();

    {
        const QByteArray fn = customBiosPath().toUtf8();
        memset(machine_custom_bios, 0, MAX_IMAGE_PATH_LEN);
        if (fn.size() < MAX_IMAGE_PATH_LEN)
            memcpy(machine_custom_bios, fn.constData(), fn.size());
    }

    if (ui->comboBoxWaitStates->isEnabled())
        cpu_waitstates = ui->comboBoxWaitStates->currentData().toInt();
    else
        cpu_waitstates = 0;

    cpu_smp_requested = ui->comboBoxProcessors->isEnabled() ? ui->comboBoxProcessors->currentData().toInt() : 1;
    cpu_smp_mode      = ui->comboBoxProcessorThreads->currentData().toInt();

    pit_mode = pitMode();

    timeSyncSettings(time_sync, time_offset_years, time_fixed_year, time_keep_date);
}

/* The PIT mode the page selects: -1 auto, 0 accurate, 1 fast. */
int
SettingsMachine::pitMode() const
{
    if (ui->radioButtonPitModeAccurate->isChecked())
        return 0;
    if (ui->radioButtonPitModeFast->isChecked())
        return 1;
    return -1;
}

/* The time sync settings the page currently describes. At most one date mode
   applies; the others are cleared. */
void
SettingsMachine::timeSyncSettings(int &sync, int &offset_years, int &fixed_year, int &keep_date) const
{
    sync = TIME_SYNC_DISABLED;
    if (ui->groupBoxTimeSync->isChecked())
        sync = TIME_SYNC_ENABLED | (ui->radioButtonUTC->isChecked() ? TIME_SYNC_UTC : 0);

    offset_years = 0;
    fixed_year   = 0;
    keep_date    = ui->radioButtonKeepDate->isChecked() ? 1 : 0;
    if (ui->radioButtonFixedYear->isChecked())
        fixed_year = fixed_year_manipulated
                         ? ui->spinBoxFixedYear->value()
                         : (original_fixed_year != 0 ? original_fixed_year
                                                    : ui->spinBoxFixedYear->value());
    else if (ui->radioButtonOffsetYears->isChecked())
        offset_years = years_offset_manipulated
                           ? ui->spinBoxYearsOffset->value()
                           : original_years_offset;
}

void
SettingsMachine::on_comboBoxMachineType_currentIndexChanged(int index)
{
    if (index >= 0) {
        auto *model      = ui->comboBoxMachine->model();
        int   removeRows = model->rowCount();

        int selectedMachineRow = 0;
        {
            /* Swapping the list over moves the selection through machines
               nobody chose; only the one it lands on is announced, so the
               other pages are not rebuilt for the others, nor drop devices
               those machines cannot take. */
            const QSignalBlocker blocker(ui->comboBoxMachine);

            QVector<int> ids;
            for (int i = 0; i < machine_count(); ++i) {
                if ((machine_get_type(i) == ui->comboBoxMachineType->currentData().toInt()) && machine_available(i))
                    ids.append(i);
            }
            std::stable_sort(ids.begin(), ids.end(), [](int a, int b) {
                return Models::NameLess(machines[a].name, machines[b].name);
            });

            Models::Batch rows(model);
            for (const int i : ids) {
                int row = rows.add(machines[i].name, i);
                if (i == machine)
                    selectedMachineRow = row - removeRows;
            }
            rows.commit();
            model->removeRows(0, removeRows);

            ui->comboBoxMachine->setCurrentIndex(-1);
        }
        ui->comboBoxMachine->setCurrentIndex(selectedMachineRow);
    }
}

void
SettingsMachine::on_comboBoxMachine_currentIndexChanged(int index)
{
    // win_settings_machine_recalc_machine
    if (index >= 0) {
        int         machineId = ui->comboBoxMachine->currentData().toInt();
        const auto *device    = machine_get_device(machineId);
        ui->pushButtonConfigure->setEnabled((device != nullptr) && (device->config != nullptr));

        updateBiosLine(machineId);
        updateCustomBiosNote();
        updateCpuChoices(machineId);

        const int pendingRam = ramUnitKiB ? ui->spinBoxRAM->value() * ramUnitKiB : mem_size;
        int divisor;
        if (machine_get_ram_granularity(machineId) < 1024) {
            divisor = 1;
            ui->spinBoxRAM->setSuffix(QCoreApplication::translate("", "KB").prepend(' '));
        } else {
            divisor = 1024;
            ui->spinBoxRAM->setSuffix(QCoreApplication::translate("", "MB").prepend(' '));
        }
        ui->spinBoxRAM->setMinimum(machine_get_min_ram(machineId) / divisor);
        ui->spinBoxRAM->setMaximum(machine_get_max_ram(machineId) / divisor);
        ui->spinBoxRAM->setSingleStep(machine_get_ram_granularity(machineId) / divisor);
        ui->spinBoxRAM->setValue(pendingRam / divisor);
        ramUnitKiB = divisor;
        ui->spinBoxRAM->setEnabled(machine_get_min_ram(machineId) != machine_get_max_ram(machineId));

        updateEccControls(machineId);

        emit currentMachineChanged(machineId);
    }
}

/* The CPU families the machine takes (upstream 159c5ac14, on Beige's list:
   the saved family is preferred on a machine change, the one shown after the
   machine's Configure, whose options can change what is eligible). */
void
SettingsMachine::updateCpuChoices(int machineId)
{
    const QVariant currentFamily = ui->comboBoxCPU->currentData();
    const auto *preferredFamily = currentFamily.isValid() ? &cpu_families[currentFamily.toInt()] : cpu_f;
    const QVariant currentSpeed = ui->comboBoxSpeed->currentData();
    const int preferredSpeed = currentSpeed.isValid() ? currentSpeed.toInt() : cpu;

    auto *modelCpu   = ui->comboBoxCPU->model();
    int   removeRows = modelCpu->rowCount();
    QSignalBlocker cpuSignals(ui->comboBoxCPU);

    int  i                    = 0;
    int  eligibleRows         = 0;
    int  selectedCpuFamilyRow = 0;
    int  baseCpuFamilyRow     = -1;
    bool preferredFound       = false;
    const bool carryOver      = (cpuMachineId < 0) || (cpuMachineId == machineId) ||
                                cpu_family_carries_over(preferredFamily, cpuMachineId, machineId);
    cpuMachineId              = machineId;
    Models::Batch cpuRows(modelCpu);
    while (cpu_families[i].package != 0) {
        if (cpu_family_is_eligible(&cpu_families[i], machineId)) {
            cpuRows.add(QString("%1 %2").arg(cpu_families[i].manufacturer, cpu_families[i].name), i);
            if ((baseCpuFamilyRow < 0) && cpu_family_is_base(&cpu_families[i], machineId))
                baseCpuFamilyRow = eligibleRows;
            if (carryOver && (&cpu_families[i] == preferredFamily)) {
                selectedCpuFamilyRow = eligibleRows;
                preferredFound       = true;
            }
            ++eligibleRows;
        }
        ++i;
    }
    /* Prefer the machine's base CPU series when the previous selection does
       not carry over; extra families (such as V30 on a 286 machine) stay
       available in the list without becoming the default. */
    if (!preferredFound && (baseCpuFamilyRow >= 0))
        selectedCpuFamilyRow = baseCpuFamilyRow;
    cpuRows.commit();
    modelCpu->removeRows(0, removeRows);
    ui->comboBoxCPU->setEnabled(eligibleRows > 1);
    ui->comboBoxCPU->setCurrentIndex(selectedCpuFamilyRow);
    cpuSignals.unblock();
    const auto *selectedFamily = &cpu_families[ui->comboBoxCPU->currentData().toInt()];
    updateCpuSpeeds(selectedFamily == preferredFamily ? preferredSpeed : 0);
}

void
SettingsMachine::on_comboBoxCPU_currentIndexChanged(int index)
{
    if (index >= 0) {
        const auto *family = &cpu_families[ui->comboBoxCPU->currentData().toInt()];
        updateCpuSpeeds(family == cpu_f ? cpu : 0);
    }
}

void
SettingsMachine::updateCpuSpeeds(int preferredSpeed)
{
    const int machineId = currentMachineId();
    const auto *cpuFamily = &cpu_families[ui->comboBoxCPU->currentData().toInt()];
    auto *model = ui->comboBoxSpeed->model();
    const int removeRows = model->rowCount();
    QSignalBlocker speedSignals(ui->comboBoxSpeed);

    int eligibleRows = 0;
    int selectedRow = 0;
    Models::Batch rows(model);
    for (int i = 0; cpuFamily->cpus[i].cpu_type != 0; ++i) {
        if (cpu_is_eligible(cpuFamily, i, machineId)) {
            const CPU *entry = &cpuFamily->cpus[i];
            auto cpuName = cpu_follows_board(machineId)
                               ? QString::number(cpu_board_speed(machineId, entry) / 1000000)
                               : QString::fromUtf8(entry->name);
            int  cpuFlags = entry->cpu_flags;

            if (cpuFlags & CPU_UNDERCLOCK)
                cpuName = cpuName.append(" (%1)").arg(tr("Underclocked"));
            else if (cpuFlags & CPU_OVERCLOCK)
                cpuName = cpuName.append(" (%1)").arg(tr("Overclocked"));

            if (cpuFlags & CPU_SAMPLE)
                cpuName = cpuName.append(" (%1)").arg(tr("Engineering Sample"));

            rows.add(cpuName, i);
            if (i == preferredSpeed)
                selectedRow = eligibleRows;
            ++eligibleRows;
        }
    }
    rows.commit();
    model->removeRows(0, removeRows);
    ui->comboBoxSpeed->setEnabled(eligibleRows > 1);
    ui->comboBoxSpeed->setCurrentIndex(selectedRow);
    speedSignals.unblock();
    on_comboBoxSpeed_currentIndexChanged(ui->comboBoxSpeed->currentIndex());
}

void
SettingsMachine::on_comboBoxSpeed_currentIndexChanged(int index)
{
    if (index >= 0) {
        // win_settings_machine_recalc_cpu
        int         cpuFamilyId = ui->comboBoxCPU->currentData().toInt();
        const auto *cpuFamily   = &cpu_families[cpuFamilyId];
        int         cpuId       = ui->comboBoxSpeed->currentData().toInt();
        uint        cpuType     = cpuFamily->cpus[cpuId].cpu_type;
        int         machineId   = ui->comboBoxMachine->currentData().toInt();
        /* The Tandy VIS has no wait states. */
        if ((cpuType >= CPU_286) && (cpuType < CPU_386DX) && machines[machineId].init != machine_at_tandy_vis_init) {
            ui->comboBoxWaitStates->setEnabled(true);
            ui->comboBoxWaitStates->setCurrentIndex(preferredWaitStates);
        } else {
            ui->comboBoxWaitStates->setCurrentIndex(0);
            ui->comboBoxWaitStates->setEnabled(false);
        }

#ifdef USE_DYNAREC
        uint8_t flags = cpuFamily->cpus[cpuId].cpu_flags;
        if (!(flags & CPU_SUPPORTS_DYNAREC)) {
            ui->checkBoxDynamicRecompiler->setChecked(false);
            ui->checkBoxDynamicRecompiler->setEnabled(false);
            ui->checkBoxAccurateFPUEnvironment->setEnabled(false);
        } else if ((flags & CPU_REQUIRES_DYNAREC) && !cpu_override) {
            ui->checkBoxDynamicRecompiler->setChecked(true);
            ui->checkBoxDynamicRecompiler->setEnabled(false);
            ui->checkBoxAccurateFPUEnvironment->setEnabled(true);
        } else {
            ui->checkBoxDynamicRecompiler->setChecked(preferDynarec);
            ui->checkBoxDynamicRecompiler->setEnabled(true);
            ui->checkBoxAccurateFPUEnvironment->setEnabled(cpu_use_dynarec);
        }
#endif

        ui->checkBoxAccurateFPUEnvironment->setChecked(cpu_dyn_accurate_fpu_env);

        /* Beige: more processors where the board has the sockets and the
           processor can share a bus: 1 up to the board's count. The choice
           made in the combo is kept while the machine or CPU changes, and
           the count in the settings until one is made, whatever boards the
           lists pass through while they fill. */
        {
            const int maxCpus = cpu_smp_cpu_type_capable(cpuFamily, cpuId) ? cpu_smp_machine_max(machineId) : 1;
            int       want    = (processorsWanted > 0) ? processorsWanted : cpu_smp_requested;
            ui->comboBoxProcessors->blockSignals(true);
            ui->comboBoxProcessors->clear();
            for (int n = 1; n <= maxCpus; n++)
                ui->comboBoxProcessors->addItem(QString::number(n), n);
            if (want > maxCpus)
                want = maxCpus;
            ui->comboBoxProcessors->setCurrentIndex(qMax(0, ui->comboBoxProcessors->findData(qMax(want, 1))));
            ui->comboBoxProcessors->setEnabled(maxCpus > 1);
            ui->comboBoxProcessors->blockSignals(false);
        }
        updateProcessorThreads();

        /* Beige: only the CPUs with the F00F erratum offer it. */
        ui->checkBoxPentiumF00F->setEnabled(cpu_family_has_f00f(cpuFamily, cpuId));
        /* Beige: the Weitek socket sits beside a 386DX. */
        ui->checkBoxWeitek->setEnabled(weitek_cpu_family_ok(cpuFamily) && !machine_has_flags(machineId, MACHINE_NO_FPU_SOCKET));

        if ((cpuType < CPU_286) || (cpuType == CPU_IBM486SLC) || (cpuType == CPU_IBM486BL) ||
            !strcmp(cpuFamily->manufacturer, "Cyrix") || !strcmp(cpuFamily->manufacturer, "ST") ||
            (cpuType > CPU_486DLC))
            ui->checkBoxOverrideInterpreter->setEnabled(false);
        else
            ui->checkBoxOverrideInterpreter->setEnabled(true);

        updateDebugRegisterControl();

        if (cpuType >= CPU_286)
            ui->checkBoxLegacy808x->setEnabled(false);
        else
            ui->checkBoxLegacy808x->setEnabled(true);

        // win_settings_machine_recalc_fpu
        // A board without an FPU socket only offers the CPU's own FPU.
        bool  noFpuSocket = machine_has_flags(machineId, MACHINE_NO_FPU_SOCKET);
        auto *modelFpu    = ui->comboBoxFPU->model();
        int   removeRows  = modelFpu->rowCount();
        const QVariant currentFpu = ui->comboBoxFPU->currentData();
        const int preferredFpu = currentFpu.isValid() ? currentFpu.toInt() : fpu_type;
        QSignalBlocker fpuSignals(ui->comboBoxFPU);

        int i              = 0;
        int row            = 0;
        int selectedFpuRow = 0;
        Models::Batch fpuRows(modelFpu);
        for (const char *fpuName         = fpu_get_name_from_index(cpuFamily, cpuId, i);
             fpuName != nullptr; fpuName = fpu_get_name_from_index(cpuFamily, cpuId, ++i)) {
            auto fpuType = fpu_get_type_from_index(cpuFamily, cpuId, i);
            if (noFpuSocket && (fpuType != FPU_NONE) && (fpuType != FPU_INTERNAL))
                continue;
            fpuRows.add(tr(fpuName), fpuType);
            if (preferredFpu == fpuType)
                selectedFpuRow = row;
            row++;
        }

        fpuRows.commit();
        modelFpu->removeRows(0, removeRows);
        ui->comboBoxFPU->setEnabled(modelFpu->rowCount() > 1);
        ui->comboBoxFPU->setCurrentIndex(selectedFpuRow);
        fpuSignals.unblock();
        on_comboBoxFPU_currentIndexChanged(ui->comboBoxFPU->currentIndex());

        /* The lists are refilled with their signals blocked. */
        emit speedChanged();
    }
}

void
SettingsMachine::on_comboBoxFPU_currentIndexChanged(int index)
{
    if (index >= 0) {
        int machineId = ui->comboBoxMachine->currentData().toInt();

        /* The FPU list can be filtered (a board without an FPU socket), so the
           type comes from the item data rather than from the raw CPU index. */
        if (ui->comboBoxFPU->currentData().toInt() == FPU_NONE) {
            ui->checkBoxFPUSoftfloat->setChecked(false);
            ui->checkBoxFPUSoftfloat->setEnabled(false);
        } else {
            ui->checkBoxFPUSoftfloat->setChecked(machine_has_flags(machineId, MACHINE_SOFTFLOAT_ONLY) || preferSoftFloat);
            ui->checkBoxFPUSoftfloat->setEnabled(machine_has_flags(machineId, MACHINE_SOFTFLOAT_ONLY) ? false : true);
        }
    }
}

void
SettingsMachine::on_pushButtonConfigure_clicked()
{
    const int   machineId = currentMachineId();
    const auto *device    = machine_get_device(machineId);
    if (!device || !device->config)
        return;

    // DeviceConfig edits the live INI so CPU eligibility can see the pending settings.
    const bool remember = !originalMachineConfig.contains(device);
    QHash<QByteArray, QByteArray> original;
    if (remember) {
        for (auto *option = device->config; option->type != CONFIG_END; ++option) {
            if (option->name && option->name[0])
                original.insert(option->name, config_get_string(device->name, option->name, nullptr));
        }
    }
    if (!DeviceConfig::ConfigureDevice(device))
        return;

    if (remember)
        originalMachineConfig.insert(device, original);
    if (cpu_follows_board(machineId))
        updateCpuSpeeds(0);

    /* The PB810 BIOS choice affects video and the IBM 5140's optional
       serial/parallel adapter determines whether COM1 is present. */
    if (!strcmp(machine_get_internal_name_ex(machineId), "pb810") || (machines[machineId].init == machine_ibm5140_init))
        emit currentMachineChanged(machineId);
}

void
SettingsMachine::on_pushButtonAdvancedSearch_clicked()
{
    MachineSearchDialog dialog(this);

    {
        QProgressDialog progress(tr("Loading the machine list..."), tr("Cancel"), 0, 0, this);
        progress.setWindowTitle(tr("Advanced Search"));
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(0);
        progress.setAutoClose(false);
        progress.setAutoReset(false);
        progress.show();

        if (!dialog.load(&progress))
            return;
    }

    if (dialog.exec() != QDialog::Accepted)
        return;

    const int machineId = dialog.selectedMachine();
    if (machineId < 0)
        return;

    const int typeRow = ui->comboBoxMachineType->findData(machine_get_type(machineId));
    if (typeRow < 0)
        return;
    ui->comboBoxMachineType->setCurrentIndex(typeRow);

    const int machineRow = ui->comboBoxMachine->findData(machineId);
    if (machineRow >= 0)
        ui->comboBoxMachine->setCurrentIndex(machineRow);
}

/* Beige (MTTCG): the processor threads mode means something only with two
   processors; it keeps its choice while greyed out. */
void
SettingsMachine::updateProcessorThreads()
{
    const bool two = ui->comboBoxProcessors->isEnabled() && (ui->comboBoxProcessors->currentData().toInt() > 1);

    ui->comboBoxProcessorThreads->setEnabled(two);
    ui->labelProcessorThreads->setEnabled(two);
}

/* The 386 interpreter always checks the debug registers; only the 486
   interpreter and the recompiler make the checks optional. A processor below
   the 386 has none. The box keeps its choice while greyed out. */
void
SettingsMachine::updateDebugRegisterControl()
{
    const auto &family = cpu_families[ui->comboBoxCPU->currentData().toInt()];
    const auto  type   = family.cpus[ui->comboBoxSpeed->currentData().toInt()].cpu_type;

    /* A greyed out override box above a 286: this processor always runs on
       the 486 interpreter. */
    bool use486 = !ui->checkBoxOverrideInterpreter->isEnabledTo(this) || ui->checkBoxOverrideInterpreter->isChecked();
#if defined(USE_DYNAREC) && !defined(USE_GDBSTUB)
    use486 = use486 || ui->checkBoxDynamicRecompiler->isChecked();
#endif
    ui->checkBoxDebugRegs486->setEnabled((type >= CPU_386SX) && use486);
}

void
SettingsMachine::on_checkBoxDynamicRecompiler_stateChanged(int state)
{
#ifdef USE_DYNAREC
    ui->checkBoxAccurateFPUEnvironment->setEnabled(state);
    updateDebugRegisterControl();
#endif
}

void
SettingsMachine::updateGuestYearLabel()
{
    const int host_year = QDate::currentDate().year();
    const int guest_year = host_year + ui->spinBoxYearsOffset->value();
    //: Same-line preview after the offset spinner. %1 is the guest year the offset gives this year.
    ui->labelGuestYear->setText(tr("(currently %1)").arg(guest_year));
}

void
SettingsMachine::updateTimeControlsEnabled()
{
    /* The group box enables and disables its children as it is checked;
       this only narrows that down to the selected date mode. */
    const bool sync = ui->groupBoxTimeSync->isChecked();

    const bool offset_mode = sync && ui->radioButtonOffsetYears->isChecked();
    const bool fixed_mode  = sync && ui->radioButtonFixedYear->isChecked();
    ui->spinBoxYearsOffset->setEnabled(offset_mode);
    ui->labelGuestYear->setEnabled(offset_mode);
    ui->spinBoxFixedYear->setEnabled(fixed_mode);
}

void
SettingsMachine::on_spinBoxYearsOffset_valueChanged(int value)
{
    Q_UNUSED(value);
    years_offset_manipulated = true;
    updateGuestYearLabel();
}

void
SettingsMachine::on_spinBoxFixedYear_valueChanged(int value)
{
    Q_UNUSED(value);
    fixed_year_manipulated = true;
}

void
SettingsMachine::on_groupBoxTimeSync_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}

void
SettingsMachine::on_radioButtonOffsetYears_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}

void
SettingsMachine::on_radioButtonFixedYear_toggled(bool checked)
{
    Q_UNUSED(checked);
    updateTimeControlsEnabled();
}

/* Beige: the custom BIOS file row of the Machine tab ([Machine] custom_bios):
   a file that replaces the board's BIOS image at the next hard reset (the ROM
   set is left alone; rom.c's BIOS override lays it into the BIOS window). */
void
SettingsMachine::setupCustomBios()
{
    auto *label  = new QLabel(tr("Custom BIOS:"), this);
    auto *row    = new QWidget(this);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);

    lineEditCustomBios = new QLineEdit(row);
    lineEditCustomBios->setPlaceholderText(tr("None (the board's own BIOS)"));
    lineEditCustomBios->setToolTip(tr("A BIOS image file used instead of the board's own at the next hard reset. "
                                      "The ROM set is not changed."));
    lineEditCustomBios->setText(QString::fromUtf8(machine_custom_bios));
    auto *browse = new QPushButton(tr("Browse..."), row);
    auto *clear  = new QPushButton(tr("Clear"), row);
    layout->addWidget(lineEditCustomBios, 1);
    layout->addWidget(browse);
    layout->addWidget(clear);

    labelCustomBiosNote = new QLabel(this);
    labelCustomBiosNote->setWordWrap(true);
    labelCustomBiosNote->setTextInteractionFlags(Qt::TextSelectableByMouse);

    label->setBuddy(lineEditCustomBios);
    ui->gridLayout->addWidget(label, 5, 0);
    ui->gridLayout->addWidget(row, 5, 1, 1, 2);
    ui->gridLayout->addWidget(labelCustomBiosNote, 6, 1, 1, 2);

    connect(browse, &QPushButton::clicked, this, [this]() {
        QString dir = QFileInfo(customBiosPath()).absolutePath();
        if (customBiosPath().isEmpty())
            dir = QString::fromUtf8(usr_path);
        const QString fn = QFileDialog::getOpenFileName(this, tr("Choose a BIOS image"), dir,
                                                        tr("BIOS images (*.bin *.rom *.bio *.awd *.ami *.bios *.img);;All files (*)"));
        if (!fn.isEmpty())
            lineEditCustomBios->setText(QDir::fromNativeSeparators(fn));
    });
    connect(clear, &QPushButton::clicked, lineEditCustomBios, &QLineEdit::clear);
    connect(lineEditCustomBios, &QLineEdit::textChanged, this, [this]() {
        updateBiosLine(currentMachineId());
        updateCustomBiosNote();
    });
    updateCustomBiosNote();
}

QString
SettingsMachine::customBiosPath() const
{
    return lineEditCustomBios ? lineEditCustomBios->text().trimmed() : QString();
}

QString
SettingsMachine::boardBiosVendors(int machineId) const
{
    QStringList biosVendors;
    for (int i = 0; const char *vendor = machine_get_bios_vendor(machineId, i); ++i)
        biosVendors << QString::fromUtf8(vendor);
    if (biosVendors.isEmpty())
        return tr("Unknown");
    if (biosVendors.size() == 1)
        return biosVendors.first();
    return tr("%1 (default); %2 selectable in Configure")
        .arg(biosVendors.first(), biosVendors.mid(1).join(", "));
}

void
SettingsMachine::updateBiosLine(int machineId)
{
    if (machineId < 0)
        return;
    const QString own = boardBiosVendors(machineId);
    if (customBiosPath().isEmpty())
        ui->labelBiosVendor->setText(own);
    else
        ui->labelBiosVendor->setText(tr("Custom file %1 (the board's own: %2)")
                                         .arg(QFileInfo(customBiosPath()).fileName(), own));
}

/* Size check against the BIOS the board asks for: rom.c mirrors a smaller
   image through the window and grows the window for a larger one. */
void
SettingsMachine::updateCustomBiosNote()
{
    if (labelCustomBiosNote == nullptr)
        return;

    const QString fn = customBiosPath();
    if (fn.isEmpty()) {
        labelCustomBiosNote->hide();
        return;
    }
    labelCustomBiosNote->show();

    QString path = fn;
    if (QFileInfo(path).isRelative())
        path = QDir(QString::fromUtf8(usr_path)).filePath(path);
    const QFileInfo fi(path);
    const QString   warn = QStringLiteral("<span style=\"color:#c00000\">%1</span>");

    if (!fi.isFile() || !fi.isReadable()) {
        labelCustomBiosNote->setText(warn.arg(tr("The file cannot be read: the board's own BIOS will be used.")));
        return;
    }
    const qint64 size = fi.size();
    if ((size <= 0) || (size > 0x00100000)) {
        labelCustomBiosNote->setText(warn.arg(tr("The file must hold 1 byte to 1 MB: the board's own BIOS will be used.")));
        return;
    }

    const int machineId = (ui->comboBoxMachine->count() > 0) ? currentMachineId() : -1;
    uint32_t  board     = 0;
    if (machineId >= 0) {
        /* The size of a board with a BIOS choice follows Configure, so only
           the probe of a board without one is kept. */
        const auto *dev = machine_get_device(machineId);
        bool        choice = false;
        if ((dev != nullptr) && (dev->config != nullptr))
            for (const device_config_t *c = dev->config; c->type != CONFIG_END; c++)
                choice |= (c->type == CONFIG_BIOS) && (c->bios_fits == nullptr);
        if (!choice && boardBiosSize.contains(machineId))
            board = boardBiosSize.value(machineId);
        else {
            board = machine_get_bios_size(machineId);
            if (!choice)
                boardBiosSize.insert(machineId, board);
        }
    }

    const auto kb = [](qint64 n) {
        return (n % 1024) ? QString::number(n) + QStringLiteral(" bytes") : QString::number(n / 1024) + QStringLiteral(" KB");
    };
    QString text;
    if (board == 0)
        text = tr("%1. The board's BIOS size is not known.").arg(kb(size));
    else if ((uint32_t) size == board)
        text = tr("%1, the size of the board's BIOS.").arg(kb(size));
    else if ((uint32_t) size < board)
        text = warn.arg(tr("%1, smaller than the board's %2 BIOS: it is repeated to fill the BIOS area. "
                           "This may not be a BIOS for this board.").arg(kb(size), kb(board)));
    else
        text = warn.arg(tr("%1, larger than the board's %2 BIOS: the BIOS area is enlarged to %3. "
                           "This may not be a BIOS for this board.")
                            .arg(kb(size), kb(board), kb(bios_override_window((uint32_t) size))));
    labelCustomBiosNote->setText(text);
}
