/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: list the BIOS images of a folder, read out what they
 *          hold and boot one in Beige.exe.
 */
#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QMutex>
#include "bt_mainwindow.h"

QString btDataDir(); /* bt_mainwindow.cpp */

/* Messages go to %LOCALAPPDATA%/BeigeBIOS/beigebios.log (a GUI program has no console). */
static void
bt_log(QtMsgType, const QMessageLogContext &, const QString &msg)
{
    static QMutex m;
    QMutexLocker  l(&m);
    QFile         f(btDataDir() + "/beigebios.log");
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        f.write((QDateTime::currentDateTime().toString("HH:mm:ss.zzz ") + msg + "\n").toUtf8());
}

int
main(int argc, char **argv)
{
    QFile::remove(btDataDir() + "/beigebios.log");
    qInstallMessageHandler(bt_log);
    QApplication app(argc, argv);
    QApplication::setApplicationName("BeigeBIOS");
    QApplication::setOrganizationName("Beige");

    BtMainWindow w;
    {
        const QStringList a = QApplication::arguments();
        const int         r = a.indexOf("--report");
        if ((r > 0) && ((r + 2) < a.size()))
            return w.writeReport(a[r + 1], a[r + 2]);
    }
    w.show();
    /* BeigeBIOS [folder] [--boot name]: open the folder, then boot the first
       image whose name contains 'name'. */
    const QStringList args = QApplication::arguments();
    QString           folder, boot;
    for (int i = 1; i < args.size(); i++) {
        if ((args[i] == "--boot") && ((i + 1) < args.size()))
            boot = args[++i];
        else
            folder = args[i];
    }
    w.setPendingBoot(boot);
    if (!folder.isEmpty())
        w.openFolder(folder);
    return app.exec();
}
