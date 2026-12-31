#ifndef QT_SETTINGSMACHINE_HPP
#define QT_SETTINGSMACHINE_HPP

#include <cstdint>

#include <QByteArray>
#include <QHash>
#include <QWidget>

#include "qt_speedlight.hpp"

namespace Ui {
class SettingsMachine;
}

class SettingsCompleter;
class QLineEdit;
class QLabel;
struct _device_;

class SettingsMachine : public QWidget {
    Q_OBJECT

public:
    explicit SettingsMachine(QWidget *parent = nullptr);
    ~SettingsMachine();

    int  changed();

    void restore();
    void save(int soft);
    /* The machine selected on the page, saved or not. */
    int  currentMachineId() const;

    /* Beige: the processor part of the speed light's question, as the page has it. */
    void speedQuery(SpeedLight::Machine &m) const;

signals:
    void currentMachineChanged(int machineId);
    void speedChanged();

private slots:
    void on_pushButtonConfigure_clicked();
    void on_pushButtonAdvancedSearch_clicked();
    void on_comboBoxFPU_currentIndexChanged(int index);
    void on_comboBoxSpeed_currentIndexChanged(int index);
    void on_comboBoxCPU_currentIndexChanged(int index);
    void on_comboBoxMachine_currentIndexChanged(int index);
    void on_comboBoxMachineType_currentIndexChanged(int index);
    void on_checkBoxDynamicRecompiler_stateChanged(int state);

    void on_groupBoxTimeSync_toggled(bool checked);
    void on_spinBoxYearsOffset_valueChanged(int value);
    void on_spinBoxFixedYear_valueChanged(int value);
    void on_radioButtonOffsetYears_toggled(bool checked);
    void on_radioButtonFixedYear_toggled(bool checked);

private:
    void updateProcessorThreads();
    void updateDebugRegisterControl();
    /* Beige: the custom BIOS file row (Machine tab). */
    void    setupCustomBios();
    void    updateBiosLine(int machineId);
    void    updateCustomBiosNote();
    QString customBiosPath() const;
    QString boardBiosVendors(int machineId) const;
    void updateCpuChoices(int machineId);
    void updateCpuSpeeds(int preferredSpeed);
    uint32_t selectedRamKiB() const;
    void updateGuestYearLabel();
    void updateTimeControlsEnabled();
    void updateEccControls(int machineId);
    int  pitMode() const;
    void timeSyncSettings(int &sync, int &offset_years, int &fixed_year, int &keep_date) const;
    Ui::SettingsMachine *ui;

    int                  machine_cfg_changed;
    int                  ramUnitKiB = 0;
    int                  cpuMachineId = -1; /* the board the CPU list was last filled for */
    int                  preferredWaitStates = 0;
    bool                 preferSoftFloat = false;
    bool                 preferEcc = false;
#ifdef USE_DYNAREC
    bool                 preferDynarec = false;
#endif
    QHash<const _device_ *, QHash<QByteArray, QByteArray>> originalMachineConfig;
    int                  original_years_offset = 0;
    int                  original_fixed_year = 0;
    bool                 years_offset_manipulated = false;
    bool                 fixed_year_manipulated = false;
    /* Beige: the processor count asked for, kept apart from what the combo
       shows: the combo is clamped to each board and processor the lists
       pass through while they fill, which must not lower the choice. */
    int                  processorsWanted = 0; /* 0: cpu_smp_requested */

    SettingsCompleter *  sc;
    QLineEdit *          lineEditCustomBios = nullptr;
    QLabel *             labelCustomBiosNote = nullptr;
    QHash<int, uint32_t> boardBiosSize; /* machine_get_bios_size() per machine */
};

#endif // QT_SETTINGSMACHINE_HPP
