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
#include <QTimer>
#include <QDate>

#include <algorithm>

extern "C" {
#include "cpu_table.h"
#include "../cpu/cpu_smp.h"

#include <beige/beige.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/device.h>
#include <beige/machine.h>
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

    sc                              = new SettingsCompleter(ui->comboBoxMachine, ui->comboBoxMachineType);

    int         selectedMachineType = 0;
    auto       *machineTypesModel   = ui->comboBoxMachineType->model();
    int         i                   = -1;
    int         j                   = 0;
    int         cur_j               = 0;
    const void *miname;
    Models::Batch machineTypeRows(machineTypesModel);
    do {
        miname = machine_get_internal_name_ex(j);

        if ((miname == nullptr) || (machine_get_type(j) != i)) {
            if ((i != -1) && (cur_j != 0)) {
                int row = machineTypeRows.add(tr(machine_types[i].name), machine_types[i].id);
                if (machine_types[i].id == machine_get_type(machine))
                    selectedMachineType = row;
            }

            i     = machine_get_type(j);
            cur_j = 0;
        }

        if (machine_available(j)) {
            sc->addMachine(i, j);

            cur_j++;
        }

        j++;
    } while (miname != nullptr);
    machineTypeRows.commit();

    auto warning_icon = QIcon(":/misc/qt/icons/warning.ico");
    ui->softFloatWarningIcon->setPixmap(warning_icon.pixmap(warning_icon.actualSize(QSize(16, 16))));
    ui->softFloatWarningIcon->setVisible(false);
    ui->softFloatWarningText->setVisible(false);
    ui->debugRegs486WarningIcon->setPixmap(warning_icon.pixmap(warning_icon.actualSize(QSize(16, 16))));
    ui->debugRegs486WarningIcon->setVisible(false);
    ui->debugRegs486WarningText->setVisible(false);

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

    auto *pitModeModel = ui->comboBoxPitMode->model();
    pitModeModel->insertRows(0, 3);
    idx = pitModeModel->index(0, 0);
    pitModeModel->setData(idx, tr("Auto"), Qt::DisplayRole);
    pitModeModel->setData(idx, -1, Qt::UserRole);
    idx = pitModeModel->index(1, 0);
    pitModeModel->setData(idx, tr("Slow"), Qt::DisplayRole);
    pitModeModel->setData(idx, 0, Qt::UserRole);
    idx = pitModeModel->index(2, 0);
    pitModeModel->setData(idx, tr("Fast"), Qt::DisplayRole);
    pitModeModel->setData(idx, 1, Qt::UserRole);

    ui->comboBoxPitMode->setCurrentIndex(-1);
    ui->comboBoxPitMode->setCurrentIndex(pit_mode + 1);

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

    ui->comboBoxMachineType->setCurrentIndex(-1);
    ui->comboBoxMachineType->setCurrentIndex(selectedMachineType);

    ui->radioButtonLargerFrames->setChecked(force_10ms);
    ui->radioButtonSmallerFrames->setChecked(!force_10ms);

    ui->checkBoxFastForwardOnStart->setChecked(fast_forward_on_start);

    ui->checkBoxOverrideInterpreter->setChecked(cpu_override_interpreter ? true : false);
    ui->checkBoxDebugRegs486->setChecked(cpu_debug_regs_486 ? true : false);
    ui->checkBoxPentiumF00F->setChecked(cpu_pentium_f00f ? true : false);
    ui->checkBoxWeitek->setChecked(weitek_3167 ? true : false);

#ifndef USE_DYNAREC
    ui->checkBoxDynamicRecompiler->setEnabled(false);
    ui->checkBoxDynamicRecompiler->setVisible(false);
    ui->checkBoxBlockLinking->setVisible(false);
#else
    ui->checkBoxBlockLinking->setVisible(codegen_has_block_link);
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
    has_changed |= (cpu_debug_regs_486         != (ui->checkBoxDebugRegs486->isChecked() ? 1 : 0));
    has_changed |= (cpu_pentium_f00f           != (ui->checkBoxPentiumF00F->isChecked() ? 1 : 0));
    has_changed |= (weitek_3167                != (ui->checkBoxWeitek->isChecked() ? 1 : 0));
#ifdef USE_DYNAREC
    has_changed |= (cpu_use_dynarec            != (ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0));
    has_changed |= (cpu_dyn_accurate_fpu_env   != (ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0));
    has_changed |= (cpu_dyn_block_link         != (ui->checkBoxBlockLinking->isChecked() ? 1 : 0));
#endif
    has_changed |= (fpu_softfloat              != (ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0));
    has_changed |= (force_10ms                 != (ui->radioButtonLargerFrames->isChecked() ? 1 : 0));

    int64_t temp_mem_size;
    if (machine_get_ram_granularity(machine) < 1024)
        temp_mem_size = ui->spinBoxRAM->value();
    else
        temp_mem_size = ui->spinBoxRAM->value() * 1024;

    const int gran = machine_get_ram_granularity(machine);
    const int min  = machine_get_min_ram(machine);
    if (temp_mem_size > min)
        temp_mem_size = min + ((temp_mem_size - min) / gran) * gran;
    if (temp_mem_size < machine_get_min_ram(machine))
        temp_mem_size = machine_get_min_ram(machine);
    else if (temp_mem_size > machine_get_max_ram(machine))
        temp_mem_size = machine_get_max_ram(machine);
    has_changed |= (mem_size                   != static_cast<uint32_t>(temp_mem_size));

    if (ui->comboBoxWaitStates->isEnabled())
        temp = ui->comboBoxWaitStates->currentData().toInt();
    else
        temp = 0;
    has_changed |= (cpu_waitstates             != temp);

    temp = ui->comboBoxProcessors->isEnabled() ? ui->comboBoxProcessors->currentData().toInt() : 1;
    has_changed |= (cpu_smp_requested          != temp);
    has_changed |= (cpu_smp_mode               != ui->comboBoxProcessorThreads->currentData().toInt());

    has_changed |= (pit_mode                   !=  ui->comboBoxPitMode->currentData().toInt());

    int sync;
    int offset_years;
    int fixed_year;
    int keep_date;
    timeSyncSettings(sync, offset_years, fixed_year, keep_date);
    has_changed |= (time_sync         != sync);
    has_changed |= (time_offset_years != offset_years);
    has_changed |= (time_fixed_year   != fixed_year);
    has_changed |= (time_keep_date    != keep_date);

    /* Only takes effect the next time the machine is started */
    const int soft_changed = (fast_forward_on_start != (ui->checkBoxFastForwardOnStart->isChecked() ? 1 : 0));

    return has_changed ? (SETTINGS_CHANGED | SETTINGS_REQUIRE_HARD_RESET) :
                         (soft_changed ? SETTINGS_CHANGED : 0);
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
SettingsMachine::save(int soft)
{
    fast_forward_on_start = ui->checkBoxFastForwardOnStart->isChecked() ? 1 : 0;

    if (soft)
        return;

    originalMachineConfig.clear();
    machine                  = ui->comboBoxMachine->currentData().toInt();
    cpu_f                    = const_cast<cpu_family_t *>(&cpu_families[ui->comboBoxCPU->currentData().toInt()]);
    cpu                      = ui->comboBoxSpeed->currentData().toInt();
    fpu_type                 = ui->comboBoxFPU->currentData().toInt();
    cpu_override_interpreter = ui->checkBoxOverrideInterpreter->isChecked() ? 1 : 0;
    cpu_debug_regs_486       = ui->checkBoxDebugRegs486->isChecked() ? 1 : 0;
    cpu_pentium_f00f         = ui->checkBoxPentiumF00F->isChecked() ? 1 : 0;
    weitek_3167              = ui->checkBoxWeitek->isChecked() ? 1 : 0;
#ifdef USE_DYNAREC
    cpu_use_dynarec          = ui->checkBoxDynamicRecompiler->isChecked() ? 1 : 0;
    cpu_dyn_accurate_fpu_env = ui->checkBoxAccurateFPUEnvironment->isChecked() ? 1 : 0;
    cpu_dyn_block_link       = ui->checkBoxBlockLinking->isChecked() ? 1 : 0;
#endif
    fpu_softfloat            = ui->checkBoxFPUSoftfloat->isChecked() ? 1 : 0;
    force_10ms               = ui->radioButtonLargerFrames->isChecked() ? 1 : 0;

    int64_t temp_mem_size;
    if (machine_get_ram_granularity(machine) < 1024)
        temp_mem_size = ui->spinBoxRAM->value();
    else
        temp_mem_size = ui->spinBoxRAM->value() * 1024;

    const int gran = machine_get_ram_granularity(machine);
    const int min  = machine_get_min_ram(machine);
    if (temp_mem_size > min)
        temp_mem_size = min + ((temp_mem_size - min) / gran) * gran;
    if (temp_mem_size < machine_get_min_ram(machine))
        temp_mem_size = machine_get_min_ram(machine);
    else if (temp_mem_size > machine_get_max_ram(machine))
        temp_mem_size = machine_get_max_ram(machine);
    mem_size = static_cast<uint32_t>(temp_mem_size);

    if (ui->comboBoxWaitStates->isEnabled())
        cpu_waitstates = ui->comboBoxWaitStates->currentData().toInt();
    else
        cpu_waitstates = 0;

    cpu_smp_requested = ui->comboBoxProcessors->isEnabled() ? ui->comboBoxProcessors->currentData().toInt() : 1;
    cpu_smp_mode      = ui->comboBoxProcessorThreads->currentData().toInt();

    pit_mode = ui->comboBoxPitMode->currentData().toInt();

    timeSyncSettings(time_sync, time_offset_years, time_fixed_year, time_keep_date);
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

            Models::Batch rows(model);
            for (int i = 0; i < machine_count(); ++i) {
                if ((machine_get_type(i) == ui->comboBoxMachineType->currentData().toInt()) && machine_available(i)) {
                    int row = rows.add(machines[i].name, i);
                    if (i == machine)
                        selectedMachineRow = row - removeRows;
                }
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

        QStringList biosVendors;
        for (int i = 0; const char *vendor = machine_get_bios_vendor(machineId, i); ++i)
            biosVendors << QString::fromUtf8(vendor);
        if (biosVendors.isEmpty())
            ui->labelBiosVendor->setText(tr("Unknown"));
        else if (biosVendors.size() == 1)
            ui->labelBiosVendor->setText(biosVendors.first());
        else
            ui->labelBiosVendor->setText(tr("%1 (default); %2 selectable in Configure")
                                             .arg(biosVendors.first(), biosVendors.mid(1).join(", ")));

        updateCpuChoices(machineId, false);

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
        ui->spinBoxRAM->setValue(mem_size / divisor);
        ui->spinBoxRAM->setEnabled(machine_get_min_ram(machineId) != machine_get_max_ram(machineId));

        emit currentMachineChanged(machineId);
    }
}

/* The CPU families the machine takes (upstream 159c5ac14, on Beige's list:
   the saved family is preferred on a machine change, the one shown after the
   machine's Configure, whose options can change what is eligible). */
void
SettingsMachine::updateCpuChoices(int machineId, bool keepCurrent)
{
    const QVariant currentFamily   = ui->comboBoxCPU->currentData();
    const auto    *preferredFamily = (keepCurrent && currentFamily.isValid()) ? &cpu_families[currentFamily.toInt()] : cpu_f;

    auto *modelCpu   = ui->comboBoxCPU->model();
    int   removeRows = modelCpu->rowCount();

    int i                    = 0;
    int eligibleRows         = 0;
    int selectedCpuFamilyRow = 0;
    Models::Batch cpuRows(modelCpu);
    while (cpu_families[i].package != 0) {
        if (cpu_family_is_eligible(&cpu_families[i], machineId)) {
            cpuRows.add(QString("%1 %2").arg(cpu_families[i].manufacturer, cpu_families[i].name), i);
            if (&cpu_families[i] == preferredFamily)
                selectedCpuFamilyRow = eligibleRows;
            ++eligibleRows;
        }
        ++i;
    }
    cpuRows.commit();
    modelCpu->removeRows(0, removeRows);
    ui->comboBoxCPU->setEnabled(eligibleRows > 1);
    ui->comboBoxCPU->setCurrentIndex(-1);
    ui->comboBoxCPU->setCurrentIndex(selectedCpuFamilyRow);
}

void
SettingsMachine::on_comboBoxCPU_currentIndexChanged(int index)
{
    if (index >= 0) {
        int         machineId   = ui->comboBoxMachine->currentData().toInt();
        int         cpuFamilyId = ui->comboBoxCPU->currentData().toInt();
        const auto *cpuFamily   = &cpu_families[cpuFamilyId];

        auto *modelSpeed = ui->comboBoxSpeed->model();
        int   removeRows = modelSpeed->rowCount();

        // win_settings_machine_recalc_cpu_m
        int i                = 0;
        int eligibleRows     = 0;
        int selectedSpeedRow = 0;
        Models::Batch speedRows(modelSpeed);
        while (cpuFamily->cpus[i].cpu_type != 0) {
            if (cpu_is_eligible(cpuFamily, i, machineId)) {
                speedRows.add(QString("%1").arg(cpuFamily->cpus[i].name), i);
                if (cpu == i)
                    selectedSpeedRow = eligibleRows;
                ++eligibleRows;
            }
            ++i;
        }
        speedRows.commit();
        modelSpeed->removeRows(0, removeRows);
        ui->comboBoxSpeed->setEnabled(eligibleRows > 1);
        ui->comboBoxSpeed->setCurrentIndex(-1);
        ui->comboBoxSpeed->setCurrentIndex(selectedSpeedRow);
    }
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
            ui->comboBoxWaitStates->setCurrentIndex(cpu_waitstates);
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
            ui->checkBoxBlockLinking->setEnabled(false);
        } else if ((flags & CPU_REQUIRES_DYNAREC) && !cpu_override) {
            ui->checkBoxDynamicRecompiler->setChecked(true);
            ui->checkBoxDynamicRecompiler->setEnabled(false);
            ui->checkBoxAccurateFPUEnvironment->setEnabled(true);
            ui->checkBoxBlockLinking->setEnabled(true);
        } else {
            ui->checkBoxDynamicRecompiler->setChecked(cpu_use_dynarec);
            ui->checkBoxDynamicRecompiler->setEnabled(true);
            ui->checkBoxAccurateFPUEnvironment->setEnabled(cpu_use_dynarec);
            ui->checkBoxBlockLinking->setEnabled(cpu_use_dynarec);
        }
#endif

        ui->checkBoxAccurateFPUEnvironment->setChecked(cpu_dyn_accurate_fpu_env);
        ui->checkBoxBlockLinking->setChecked(cpu_dyn_block_link);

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

        // win_settings_machine_recalc_fpu
        // A board without an FPU socket only offers the CPU's own FPU.
        bool  noFpuSocket = machine_has_flags(machineId, MACHINE_NO_FPU_SOCKET);
        auto *modelFpu    = ui->comboBoxFPU->model();
        int   removeRows  = modelFpu->rowCount();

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
            if (fpu_type == fpuType)
                selectedFpuRow = row;
            row++;
        }

        fpuRows.commit();
        modelFpu->removeRows(0, removeRows);
        ui->comboBoxFPU->setEnabled(modelFpu->rowCount() > 1);
        ui->comboBoxFPU->setCurrentIndex(-1);
        ui->comboBoxFPU->setCurrentIndex(selectedFpuRow);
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
            ui->checkBoxFPUSoftfloat->setChecked(machine_has_flags(machineId, MACHINE_SOFTFLOAT_ONLY) ? true : fpu_softfloat);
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
    const bool skipTimerChecks = config_get_int(device->name, "skip_timer_checks", 0) != 0;
    if (!DeviceConfig::ConfigureDevice(device))
        return;

    if (remember)
        originalMachineConfig.insert(device, original);
    if (skipTimerChecks != (config_get_int(device->name, "skip_timer_checks", 0) != 0))
        updateCpuChoices(machineId, true);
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

void
SettingsMachine::on_checkBoxFPUSoftfloat_stateChanged(int state)
{
    if (state == Qt::Checked) {
        ui->softFloatWarningIcon->setVisible(true);
        ui->softFloatWarningText->setVisible(true);
    } else {
        ui->softFloatWarningIcon->setVisible(false);
        ui->softFloatWarningText->setVisible(false);
    }
}

void
SettingsMachine::on_checkBoxDebugRegs486_stateChanged(int state)
{
    ui->debugRegs486WarningIcon->setVisible(state == Qt::Checked);
    ui->debugRegs486WarningText->setVisible(state == Qt::Checked);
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

void
SettingsMachine::on_checkBoxDynamicRecompiler_stateChanged(int state)
{
#ifdef USE_DYNAREC
    ui->checkBoxAccurateFPUEnvironment->setEnabled(state);
    ui->checkBoxBlockLinking->setEnabled(state);
#endif
}

void
SettingsMachine::on_radioButtonSmallerFrames_clicked()
{
    ui->radioButtonLargerFrames->setChecked(false);
}

void
SettingsMachine::on_radioButtonLargerFrames_clicked()
{
    ui->radioButtonSmallerFrames->setChecked(false);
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
