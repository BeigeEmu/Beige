/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The PCMCIA settings page: the PC Card controller, and the card
 *             in each of its sockets with that card's settings.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#ifndef QT_SETTINGSPCMCIA_HPP
#define QT_SETTINGSPCMCIA_HPP

#include <QWidget>

#include <vector>

#include "qt_slirpforwardingdialog.hpp"

extern "C" {
#include <beige/device.h>
#include <beige/pcmcia.h>
}

class QComboBox;
class QGroupBox;
class QLabel;
class QPushButton;

class SettingsPcmcia : public QWidget {
    Q_OBJECT

public:
    explicit SettingsPcmcia(QWidget *parent = nullptr);

    int  changed();
    void save(int soft);
    int  socketCard(int s) const;   /* the card chosen now; 0 with the controller off */

public slots:
    void onCurrentMachineChanged(int machineId);

private:
    struct Socket {
        QGroupBox   *group;
        QComboBox   *card;
        QPushButton *configure;
        QLabel      *netLabel;
        QComboBox   *netType;
        QLabel      *hostLabel;
        QComboBox   *host;
        QPushButton *slirpFwd;
        int          cfgChanged = 0;
    };

    /* SLiRP port forwarding rules accepted from the dialog, written to
       the configuration only when the settings are saved. */
    bool                              fwdChanged[PCMCIA_SOCKETS] = { false, false };
    std::vector<SlirpForwardingDialog::Rule> fwdNew[PCMCIA_SOCKETS];

    void updateSocket(int s);
    void updateState();
    void updateInternalItem(int m);
    const device_t *controllerDevice() const;
    int  controller() const;   /* the one chosen, if this machine takes it */
    bool fits(int type) const;
    int  hostIndex(int s) const;
    bool cardSettingsChanged(int s) const;

    int          machineId { -1 };
    QComboBox   *enable;
    QPushButton *configure;   /* the controller's own settings */
    int          ctlCfgChanged = 0;
    QLabel      *hint;
    Socket       sock[PCMCIA_SOCKETS];
};

#endif // QT_SETTINGSPCMCIA_HPP
