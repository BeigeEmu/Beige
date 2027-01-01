#ifndef QT_SETTINGS_HPP
#define QT_SETTINGS_HPP

#include "qt_pageddialog.hpp"

class SettingsMachine;
class SettingsDisplay;
class SettingsInput;
class SettingsSound;
class SettingsNetwork;
class SettingsPorts;
class SettingsStorageControllers;
class SettingsHarddisks;
class SettingsFloppyCDROM;
class SettingsOtherRemovable;
class SettingsOtherPeripherals;

class Settings : public PagedDialog {
    Q_OBJECT

public:
    explicit Settings(QWidget *parent = nullptr);
    ~Settings();
    void save(int soft);

    /* What the dialog holds now, or what is saved for a page not built. */
    int currentMachine() const;
    int currentHdc(int i) const;
    int currentFdc() const;
    int currentCDInterface() const;
    int currentSoundCard(int i) const;
    int currentScsiCard(int i) const;
    int currentNetCard(int i) const;
    int currentPcmciaCard(int s) const;
    int currentUsbCard(int i = 0) const;
    void currentUsbCards(int *cards) const;   /* USBN_CARDS of them */
    /* Beige: the USB state as the pages have it now (the USB page). */
    int     currentUsbHub(int hub) const;
    bool    currentUsbKeyboard() const;
    bool    currentUsbMouse() const;
    int     currentUsbGamepads() const;   /* how many the joystick type can have */
    int     currentUsbAssigned(const char *what) const;   /* the slot, -1 */
    QString currentUsbAssignment(int slot) const;
    bool    currentUsbPortExists(int slot) const;
    void    usbStateChanged();   /* a page changed it: the others follow */
    int     currentMouse() const;
    int     currentTablet() const;
    void    portDevicesChanged();   /* a network card, mouse or tablet that may be on a COM or LPT port */
    void    modemsChanged();     /* a COM port or the internal modem changed */
    void    showModemsPage(int com);   /* Ports' Configure on a modem: Modems, and its Configure */
    class SettingsPorts            *portsPage() const { return ports; }
    class SettingsOtherPeripherals *otherPage() const { return otherPeripherals; }
    bool currentLptEnabled(int port) const;

    static Settings *settings;
protected slots:
    void accept() override;
    void reject() override;

private:
    /* The pages in the order of the list beside them. */
    enum {
        PAGE_MACHINE = 0,
        PAGE_DISPLAY,
        PAGE_SOUND,
        PAGE_INPUT,
        PAGE_HARDDISKS,
        PAGE_FLOPPYCDROM,
        PAGE_REMOVABLE,
        PAGE_STORAGE,
        PAGE_NETWORK,
        PAGE_PORTS,
        PAGE_USB,
        PAGE_MODEMS,
        PAGE_OTHER,
        PAGE_INTEGRATION,
        PAGE_COUNT
    };

    /* Beige: the speed light follows what the pages hold. */
    void updateSpeedLight();

    void aboutToShowPage(int index) override;
    void placePage(int index, QWidget *page);
    void ensurePage(int index);
    void ensureAllPages();

    SettingsMachine            *machine;
    SettingsDisplay            *display;
    SettingsInput              *input;
    SettingsSound              *sound;
    SettingsNetwork            *network;
    SettingsPorts              *ports;
    SettingsStorageControllers *storageControllers;
    SettingsHarddisks          *harddisks;
    SettingsFloppyCDROM        *floppyCdrom;
    SettingsOtherRemovable     *otherRemovable;
    SettingsOtherPeripherals   *otherPeripherals;
    class SettingsModems *modems = nullptr;
    QWidget              *usb    = nullptr;   /* Beige: the USB cards and the USB ports */
    class SpeedLight     *speedLight = nullptr;

    friend class SettingsMachine;
    friend class SettingsDisplay;
    friend class SettingsInput;
    friend class SettingsSound;
    friend class SettingsNetwork;
    friend class SettingsPorts;
    friend class SettingsStorageControllers;
    friend class SettingsHarddisks;
    friend class SettingsFloppyCDROM;
    friend class SettingsOtherRemovable;
    friend class SettingsOtherPeripherals;
    friend class DeviceConfig;
};

#endif // QT_SETTINGS_HPP
