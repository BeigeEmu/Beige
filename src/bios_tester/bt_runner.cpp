/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: one boot.
 *
 *          The scratch VM folder (%TEMP%\BeigeBIOS\<pid>-<n>) holds a
 *          minimal beige.cfg, an empty nvr folder (flash boards would
 *          otherwise load an old chip from it) and the image. Beige.exe
 *          runs on it with --sys-bios or --vid-bios and an automation
 *          port; the POST codes come over that connection ("post <seq>").
 *          The folder is deleted when Beige exits.
 */
#include "bt_runner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>

#ifdef Q_OS_WIN
#    include <windows.h>
#endif

static int run_counter = 0;

BtRunner::BtRunner(QObject *parent)
    : QObject(parent)
{
    timer.setInterval(100);
    connect(&timer, &QTimer::timeout, this, &BtRunner::tick);
}

BtRunner::~BtRunner()
{
    stopNow();
}

bool
BtRunner::start(const Boot &b, QString *err)
{
    if (running()) {
        *err = "a machine is still running";
        return false;
    }
    dir = QDir::tempPath() + QString("/BeigeBIOS/%1-%2").arg(QCoreApplication::applicationPid()).arg(++run_counter);
    QDir(dir).removeRecursively();
    if (!QDir().mkpath(dir + "/nvr")) {
        *err = "cannot create " + dir;
        return false;
    }

    QFile img(dir + "/image.bin");
    if (!img.open(QIODevice::WriteOnly) || (img.write(b.image) != b.image.size())) {
        *err = "cannot write " + img.fileName();
        return false;
    }
    img.close();

    QFile cfg(dir + "/beige.cfg");
    if (!cfg.open(QIODevice::WriteOnly | QIODevice::Text)) {
        *err = "cannot write " + cfg.fileName();
        return false;
    }
    /* The CPU family's slowest part (Beige's first family when none is
       given); memory by the CPU (Hardware::ramFor), in the machine's range. The POST card
       shows codes on Beige's status bar too. */
    QByteArray c = "[Machine]\nmachine = " + b.machine.toUtf8() + "\n";
    if (!b.cpu.isEmpty())
        c += "cpu_family = " + b.cpu.toUtf8() + "\ncpu_speed = 0\n";
    if (b.ramKb)
        c += "mem_size = " + QByteArray::number(b.ramKb) + "\n";
    c += "cpu_use_dynarec = 1\n\n";
    if (!b.card.isEmpty())
        c += "[Video]\ngfxcard = " + b.card.toUtf8() + "\n\n";
    c += "[Other peripherals]\npostcard_enabled = 1\n";
    cfg.write(c);
    cfg.close();

    {
        QTcpServer probe;
        probe.listen(QHostAddress::LocalHost, 0);
        port = probe.serverPort();
    }

    proc = new QProcess(this);
    proc->setWorkingDirectory(dir);
    proc->setProgram(b.beigeExe);
    if (b.noFatalDialog) {
        /* Nobody is there to press OK: Beige logs the error, sends it to the
           automation client and exits (older builds ignore the variable). */
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("BEIGE_FATAL_NO_DIALOG", "1");
        proc->setProcessEnvironment(env);
    }
    QStringList args = { "--vmpath", QDir::toNativeSeparators(dir), "--rompath", QDir::toNativeSeparators(b.romPath),
                         "--noconfirm", "--logfile", QDir::toNativeSeparators(dir + "/beige.log"),
                         b.video ? "--vid-bios" : "--sys-bios", QDir::toNativeSeparators(dir + "/image.bin") };
    /* A Beige.exe built without AUTOMATION (the releases) refuses the option:
       it then runs without POST codes and is closed through its window. */
    if (b.automation)
        args << "--automation" << QString("tcp:%1").arg(port);
    proc->setArguments(args);
    embed      = b.embed;
    automation = b.automation;
    hwnd       = 0;
#ifdef Q_OS_WIN
    if (embed || b.minimized) {
        /* Start minimized and without focus: the window is put into ours,
           or (batch) left on the task bar out of the way. */
        proc->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *a) {
            a->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
            a->startupInfo->wShowWindow = SW_SHOWMINNOACTIVE;
        });
    }
#endif
    connect(proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        exitCode = code;
        crashed  = (st == QProcess::CrashExit);
        QFile lf(dir + "/beige.log");
        if (lf.open(QIODevice::ReadOnly)) {
            if (lf.size() > 16384)
                lf.seek(lf.size() - 16384);
            logTail = lf.readAll();
        }
        emit message(QString("Beige exited (%1).").arg(code));
        cleanup();
        emit finished();
    });
    authed   = false;
    hwndSent = false;
    ticks    = 0;
    seq      = 0;
    trail.clear();
    queue.clear();
    waiting = false;
    buf.clear();
    exitCode = 0;
    crashed  = false;
    logTail.clear();
    connects = 0;
    runId++;
    proc->start();
    if (!proc->waitForStarted(10000)) {
        *err = "cannot start " + b.beigeExe + ": " + proc->errorString();
        delete proc;
        proc = nullptr;
        QDir(dir).removeRecursively();
        return false;
    }
    timer.start();
    return true;
}

#ifdef Q_OS_WIN
struct FindWin {
    DWORD pid;
    HWND  hwnd;
};

static BOOL CALLBACK
find_win(HWND h, LPARAM lp)
{
    FindWin *f = reinterpret_cast<FindWin *>(lp);
    DWORD    pid = 0;
    wchar_t  cls[64];
    GetWindowThreadProcessId(h, &pid);
    if ((pid != f->pid) || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) || (GetWindowTextLengthW(h) == 0))
        return TRUE;
    /* The main window, not a message box (those have no minimize box). */
    if (!(GetWindowLongPtrW(h, GWL_STYLE) & WS_MINIMIZEBOX))
        return TRUE;
    GetClassNameW(h, cls, 64);
    if (wcsncmp(cls, L"Qt", 2))
        return TRUE;
    f->hwnd = h;
    return FALSE;
}
#endif

void
BtRunner::tick()
{
    if (!running())
        return;
    ticks++;

    /* A connection that failed or was closed before the token was taken
       (refused, or a token read before Beige had written it all): drop it
       and try again. */
    if (sock && !authed && (sock->state() == QAbstractSocket::UnconnectedState) && (connects < 20)) {
        sock->disconnect(this);
        sock->deleteLater();
        sock = nullptr;
        queue.clear();
        waiting = false;
        buf.clear();
    }
    QString tok;
    if (automation && !sock) {
        /* Beige creates the token file, then writes it: wait for the whole
           token (64 hex digits), not just the file. */
        QFile tf(dir + "/automation.token");
        if (tf.open(QIODevice::ReadOnly))
            tok = QString::fromUtf8(tf.readAll()).trimmed();
    }
    if (automation && !sock && (tok.size() == 64)) {
        connects++;
        sock = new QTcpSocket(this);
        connect(sock, &QTcpSocket::readyRead, this, &BtRunner::readReply);
        sock->connectToHost(QHostAddress::LocalHost, port);
        queue.prepend({ "auth " + tok, [this](const QByteArray &r) {
                           authed = r.contains("\"ok\":true");
                           if (!authed)
                               emit message("Automation refused the token: " + QString::fromUtf8(r));
                           else
                               emit ready();
                       } });
    }
    if (sock && (sock->state() == QAbstractSocket::ConnectedState) && !waiting)
        sendNext();

#ifdef Q_OS_WIN
    /* Beige's main window: with automation, once it answers (a usage box or
       other message before that is never taken). */
    if (!hwnd && (authed || (!automation && (ticks >= 5)))) {
        FindWin f = { (DWORD) proc->processId(), nullptr };
        EnumWindows(find_win, (LPARAM) &f);
        if (f.hwnd) {
            hwnd = (quintptr) f.hwnd;
            if (embed && !hwndSent) {
                hwndSent = true;
                emit windowFound(hwnd);
            }
        }
    }
#endif

    if (authed && !waiting && queue.isEmpty()) {
        command(QString("post %1").arg(seq), [this](const QByteArray &r) {
            const QJsonObject o = QJsonDocument::fromJson(r).object();
            if (!o.value("ok").toBool())
                return;
            const QString t = o.value("trail").toString();
            for (int i = 0; (i + 1) < t.size(); i += 2)
                trail.append(t.mid(i, 2).toInt(nullptr, 16));
            while (trail.size() > 256)
                trail.removeFirst();
            const quint32 ns = (quint32) o.value("seq").toDouble();
            const int     code = o.value("codes").toArray().at(0).toInt();
            if ((ns != seq) || (ticks <= 2))
                emit post(code, trail, ns);
            seq = ns;
        });
    }
}

void
BtRunner::command(const QString &line, std::function<void(const QByteArray &)> done)
{
    queue.enqueue({ line, done });
    if (sock && (sock->state() == QAbstractSocket::ConnectedState) && !waiting)
        sendNext();
}

void
BtRunner::sendNext()
{
    if (queue.isEmpty() || waiting || !sock)
        return;
    waiting = true;
    sock->write(queue.head().line.toUtf8() + "\n");
}

void
BtRunner::readReply()
{
    buf += sock->readAll();
    int nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
        const QByteArray line = buf.left(nl);
        buf.remove(0, nl + 1);
        if (queue.isEmpty())
            continue;
        Pending p = queue.dequeue();
        waiting   = false;
        if (p.done)
            p.done(line);
    }
    sendNext();
}

void
BtRunner::stop()
{
    if (!running())
        return;
    if (authed || closeWindow()) {
        if (authed)
            command("quit");
        /* Not the QProcess pointer: the next run's QProcess can be made at
           the freed one's address, and this timer then killed that run a
           second or two into it (exit code F291h, "crashed"). */
        const quint64 id = runId;
        QTimer::singleShot(10000, this, [this, id]() {
            if ((runId == id) && running())
                proc->kill();
        });
    } else {
        proc->kill();
    }
}

void
BtRunner::stopNow()
{
    if (!running())
        return;
    if (authed && sock) {
        sock->write("quit\n");
        sock->flush();
        if (proc->waitForFinished(10000))
            return;
    } else if (closeWindow() && proc->waitForFinished(10000)) {
        return;
    }
    proc->kill();
    proc->waitForFinished(5000);
}

/* Without automation: close Beige's window (--noconfirm: it quits at once). */
bool
BtRunner::closeWindow()
{
#ifdef Q_OS_WIN
    if (hwnd && IsWindow(reinterpret_cast<HWND>(hwnd))) {
        PostMessageW(reinterpret_cast<HWND>(hwnd), WM_CLOSE, 0, 0);
        return true;
    }
#endif
    return false;
}

void
BtRunner::cleanup()
{
    timer.stop();
    if (sock) {
        sock->disconnect(this);
        sock->deleteLater();
        sock = nullptr;
    }
    if (proc) {
        proc->deleteLater();
        proc = nullptr;
    }
    authed = false;
    queue.clear();
    waiting = false;
    if (!dir.isEmpty())
        QDir(dir).removeRecursively();
}
