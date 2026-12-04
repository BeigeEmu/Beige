/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: one boot -- a scratch VM folder, Beige.exe started on
 *          it with the override, and its automation connection.
 */
#ifndef BT_RUNNER_H
#define BT_RUNNER_H

#include <QByteArray>
#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QTcpSocket>
#include <QTimer>
#include <functional>

class BtRunner : public QObject {
    Q_OBJECT
public:
    struct Boot {
        QByteArray image;
        bool       video = false;
        QString    machine;
        QString    card;       /* video: the card; else the machine's video card ("internal", "vga"...) */
        QString    cpu;        /* CPU family, empty: Beige's first eligible one */
        quint32    ramKb = 0;  /* 0: Beige's default */
        QString    beigeExe;
        QString    romPath;
        bool       embed = true;
        bool       minimized = false; /* not embedded: start minimized, without focus (batch boots) */
        bool       noFatalDialog = false; /* BEIGE_FATAL_NO_DIALOG: a fatal error ends Beige without a message box */
        bool       automation = true; /* Beige.exe has the automation socket */
    };

    explicit BtRunner(QObject *parent = nullptr);
    ~BtRunner() override;

    bool    start(const Boot &b, QString *err);
    void    stop();          /* automation quit, killed 10 s later if still there */
    void    stopNow();       /* for the window's close */
    bool    running() const { return proc && (proc->state() != QProcess::NotRunning); }
    bool    hasAutomation() const { return automation; }
    void    command(const QString &line, std::function<void(const QByteArray &)> done = nullptr);
    QString folder() const { return dir; }
    qint64  pid() const { return proc ? proc->processId() : 0; }
    /* The last run, kept past its end (finished() has been sent): Beige's
       exit code, whether it crashed, and the end of its log. */
    int        lastExitCode() const { return exitCode; }
    bool       lastCrashed() const { return crashed; }
    QByteArray lastLog() const { return logTail; }
    int        lastConnects() const { return connects; }

signals:
    void post(int code, const QList<int> &recent, quint32 seq);
    void ready(); /* the automation connection took the token */
    void windowFound(quintptr hwnd);
    void message(const QString &text);
    void finished();

private slots:
    void tick();
    void readReply();

private:
    struct Pending {
        QString                                 line;
        std::function<void(const QByteArray &)> done;
    };
    QProcess      *proc = nullptr;
    QTcpSocket    *sock = nullptr;
    QTimer         timer;
    QString        dir;
    quint16        port   = 0;
    bool           authed = false;
    bool           embed  = true;
    bool           automation = true;
    bool           hwndSent = false;
    quintptr       hwnd     = 0; /* Beige's main window, once found */
    int            ticks  = 0;
    quint32        seq    = 0;
    QList<int>     trail;
    QQueue<Pending> queue;
    bool           waiting = false;
    QByteArray     buf;
    int            exitCode = 0;
    bool           crashed  = false;
    QByteArray     logTail;
    int            connects = 0; /* automation connections tried this run */
    quint64        runId    = 0; /* counts start()s: a timer of an earlier run must not act on this one */

    void sendNext();
    void cleanup();
    bool closeWindow();
};

#endif
