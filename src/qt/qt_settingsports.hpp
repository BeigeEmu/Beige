#ifndef QT_SETTINGSPORTS_HPP
#define QT_SETTINGSPORTS_HPP

#include <QWidget>

extern "C" {
#include <beige/usb_next.h>
}

class QComboBox;
class QLabel;

#define SERIAL_MAX_UI 4

namespace Ui {
class SettingsPorts;
}

class SettingsPorts : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPorts(QWidget *parent = nullptr);
    ~SettingsPorts();

    int  changed();

    void restore();
    void save(int soft);

    /* Beige: the USB page, what is on each USB port, and the hub (1 the
       USB 1.1 one, 2 the USB 2.0 one, 0 none) chosen on one of them. */
    QString usbAssignment(int slot) const;

    /* Beige: the COM ports, for the Modems page. */
    int  comDevice(int i) const;
    bool comEnabled(int i) const;
    void setComDevice(int i, int device);
    void comConfigured(int i);
    int     usbHub(int hub) const;
    void    refreshUsb();
    QWidget *usbPage() const { return usbTab; }   /* shown by Settings on the USB page */
    /**
     * @brief Whether a parallel port is enabled in the dialog, saved or not.
     *
     * @param port Port number, 0 for LPT1.
     */
    bool lptEnabled(int port) const;
    /* Beige: the network cards, mouse or tablet chosen on the other pages changed. */
    void updateDevicePortControls();

public slots:
    void onCurrentMachineChanged(int machineId);

private slots:
    void on_comboBoxLpt1_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt1_clicked();
    void on_comboBoxLpt2_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt2_clicked();
    void on_comboBoxLpt3_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt3_clicked();
    void on_comboBoxLpt4_currentIndexChanged(int index);
    void on_pushButtonConfigureLpt4_clicked();

    void on_checkBoxParallel1_stateChanged(int state);
    void on_checkBoxParallel2_stateChanged(int state);
    void on_checkBoxParallel3_stateChanged(int state);
    void on_checkBoxParallel4_stateChanged(int state);

    void on_comboBoxSerialBoard_currentIndexChanged(int index);
    void on_pushButtonConfigureSerialBoard_clicked();

    void on_comboBoxCom1_currentIndexChanged(int index);
    void on_pushButtonConfigureCom1_clicked();
    void on_comboBoxCom2_currentIndexChanged(int index);
    void on_pushButtonConfigureCom2_clicked();
    void on_comboBoxCom3_currentIndexChanged(int index);
    void on_pushButtonConfigureCom3_clicked();
    void on_comboBoxCom4_currentIndexChanged(int index);
    void on_pushButtonConfigureCom4_clicked();

private:
    Ui::SettingsPorts *ui;
    int                machineId             = 0;
    int                preferredSerialBoard  = -1;
    int                requestedComPorts     = 0;
    int                comPortsUsingDefaults = 0;

    void updateLptPortTracking(int i);
    void updateSerialBoardControls();
    void updateLptPortControls(int i);
    void updateComPortControls(int i);
    bool portUsedByNetworkOrMouse(bool parallel, int port) const;
    void buildUsbTab();
    void comChanged(int i);
    QLabel *comNote[SERIAL_MAX_UI] {};
    void usbChoiceChanged(int slot, const QString &what);

    void usbRow(class QVBoxLayout *layout, int slot, int indent, bool controllerPort);

    QWidget     *usbTab  = nullptr;
    QWidget     *usbTree = nullptr;   /* rebuilt by refreshUsb() */
    QString      usbCfg[USBN_PORTS];  /* the choices, kept for ports not shown now */
    int          usbHubType[USBN_HUBS] = { 0 };
    bool         usbFilling = false;

    int                serial_board_cfg_changed  = 0;
    int                lpt_device_cfg_changed[4] = { 0, 0, 0, 0 };
    int                com_device_cfg_changed[SERIAL_MAX_UI] = { 0 };

    SettingsCompleter *scLpt[4];
    SettingsCompleter *scCom[SERIAL_MAX_UI];
};

#endif // QT_SETTINGSPORTS_HPP
