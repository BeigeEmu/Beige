#ifndef QT_SPEEDLIGHT_HPP
#define QT_SPEEDLIGHT_HPP

#include <QDateTime>
#include <QString>
#include <QWidget>

extern "C" {
#include <beige/hostspeed.h>
}

class QLabel;
class QProcess;
class QToolButton;

/* Beige: the host's measured speed (hostspeed.h), kept between runs in
   host-speed.ini in the global configuration folder. The test runs in a
   second Beige process, as it takes over the emulator's state. */
class HostSpeed : public QObject {
    Q_OBJECT

public:
    enum State {
        Unknown,
        Testing,
        Ready,
        Failed
    };

    static HostSpeed *instance();

    State              state() const { return current; }
    const hostspeed_t &result() const { return speed; }
    QDateTime          tested() const { return when; }

    /* Measures the host when no result for it is kept. */
    void ensure();
    void test();

signals:
    void changed();

private:
    explicit HostSpeed(QObject *parent);
    bool    load();
    void    save() const;
    void    finished();
    QString iniPath() const;
    QString hostName() const;

    State       current = Unknown;
    hostspeed_t speed   = {};
    QDateTime   when;
    QProcess   *process = nullptr;
    QString     outPath;
};

/* The light at the foot of the Settings dialog: whether the machine as the
   pages have it is likely to keep 100% on this host. */
class SpeedLight : public QWidget {
    Q_OBJECT

public:
    /* What the pages hold besides the estimate's own input. */
    struct Machine {
        hostspeed_query_t query = {};
        QString           videoNames[HOSTSPEED_VIDEO_MAX];
        bool              softFloat = false;
    };

    explicit SpeedLight(QWidget *parent = nullptr);

    void setMachine(const Machine &machine);

private:
    void refresh();

    Machine      machine;
    QLabel      *light;
    QLabel      *text;
    QToolButton *again;
};

#endif // QT_SPEEDLIGHT_HPP
