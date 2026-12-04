/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: batch mode.
 *
 *          One job at a time (the host's other work keeps its cores): Beige
 *          starts minimized on the job's scratch folder, and once its
 *          automation connection answers the batch turns fast forward on,
 *          runs 'seconds' of emulated time ("step"), then reads the POST
 *          card's codes, the text screen and a screenshot, and quits it.
 *          results.md and results.tsv in the output folder say what each
 *          image did.
 */
#include "bt_batch.h"

#include <QDateTime>
#include <QMap>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTextStream>

/* Waits: Beige's automation answering, and the step itself (a slow machine
   under fast forward still runs a few times real time). */
static const int READY_MS = 60000;

BtBatch::BtBatch(QObject *parent)
    : QObject(parent)
{
    guard.setSingleShot(true);
    connect(&guard, &QTimer::timeout, this, &BtBatch::timedOut);
}

BtBatch::~BtBatch()
{
    if (runner)
        runner->stopNow();
}

bool
BtBatch::start(const QVector<Job> &j, const QString &out, int secs, const QString &src, QString *err)
{
    if (active()) {
        *err = "a batch is running";
        return false;
    }
    if (!QDir().mkpath(out)) {
        *err = "cannot create " + out;
        return false;
    }
    jobs      = j;
    outDir    = out;
    source    = src;
    seconds   = qMax(1, secs);
    cancelled = false;
    results.clear();
    results.resize(jobs.size());
    if (!runner) {
        runner = new BtRunner(this);
        connect(runner, &BtRunner::ready, this, &BtBatch::onReady);
        connect(runner, &BtRunner::finished, this, &BtBatch::onFinished);
        connect(runner, &BtRunner::post, this, [this](int code, const QList<int> &trail, quint32 seq) {
            if ((cur < 0) || (cur >= results.size()) || collected)
                return;
            results[cur].lastCode = seq ? code : -1;
            results[cur].codes    = seq;
            results[cur].trail    = trail;
        });
    }
    total.start();
    cur = -1;
    next();
    return true;
}

void
BtBatch::cancel()
{
    if (!active())
        return;
    cancelled = true;
    if (runner->running())
        runner->stop();
    else
        next();
}

void
BtBatch::abort()
{
    if (!active())
        return;
    cancelled = true;
    if (runner->running())
        runner->stopNow(); /* its finished signal ends the batch */
    if (active()) {
        guard.stop();
        next();
    }
}

/* A file name from the image's name: "07 9kk5-2.png". */
static QString
shot_name(int n, const QString &image)
{
    QString base = QFileInfo(image.section(" + ", 0, 0)).completeBaseName();
    base.replace(QRegularExpression("[^A-Za-z0-9._()-]+"), "_");
    return QString("%1 %2.png").arg(n + 1, 3, 10, QChar('0')).arg(base.left(60));
}

void
BtBatch::next()
{
    for (;;) {
        cur++;
        if (cancelled || (cur >= jobs.size())) {
            const bool c = cancelled;
            for (int i = cur; i < jobs.size(); i++)
                if (results[i].outcome.isEmpty())
                    results[i].outcome = "not run (batch stopped)";
            writeReport();
            cur = -1;
            emit finished(c);
            return;
        }
        emit progress(cur, jobs.size(), jobs[cur].name);
        Result &r = results[cur];
        if (!jobs[cur].skip.isEmpty()) {
            r.outcome = "skipped";
            r.detail  = jobs[cur].skip;
            continue;
        }
        collected = false;
        wall.start();
        QString err;
        BtRunner::Boot b = jobs[cur].boot;
        b.embed          = false;
        b.minimized      = true;
        b.noFatalDialog  = true;
        if (!b.automation) {
            r.outcome = "skipped";
            r.detail  = "Beige.exe was built without AUTOMATION";
            continue;
        }
        if (!runner->start(b, &err)) {
            r.outcome = "could not start";
            r.detail  = err;
            continue;
        }
        guard.start(READY_MS);
        return;
    }
}

void
BtBatch::onReady()
{
    if ((cur < 0) || collected)
        return;
    /* The step may take a while at a slow machine's speed: allow 4x real
       time below 1x, plus a minute. */
    guard.start(seconds * 4000 + 60000);
    runner->command("ff on");
    runner->command(QString("step %1").arg(seconds * 1000), [this](const QByteArray &r) {
        if (r.contains("\"fatal\":true")) {
            /* Beige stopped on a fatal error: record it and end this image
               now (a build without BEIGE_FATAL_NO_DIALOG waits behind its
               message box: stop() kills it 10 s later). */
            Result &res = results[cur];
            res.outcome = "Beige fatal error";
            res.detail  = QJsonDocument::fromJson(r).object().value("error").toString().left(200);
            if (res.detail.isEmpty())
                res.detail = QString::fromUtf8(r).left(200);
            runner->stop();
            return;
        }
        if (!r.contains("\"ok\":true"))
            results[cur].detail = "step: " + QString::fromUtf8(r).left(120);
    });
    collect();
}

void
BtBatch::collect()
{
    Result       &r    = results[cur];
    const QString shot = shot_name(cur, jobs[cur].name);
    runner->command("post 0", [this](const QByteArray &rep) {
        const QJsonObject o = QJsonDocument::fromJson(rep).object();
        if (!o.value("ok").toBool())
            return;
        Result &r = results[cur];
        r.codes   = (quint32) o.value("seq").toDouble();
        r.lastCode = r.codes ? o.value("codes").toArray().at(0).toInt() : -1;
        r.trail.clear();
        const QString t = o.value("trail").toString();
        for (int i = 0; (i + 1) < t.size(); i += 2)
            r.trail.append(t.mid(i, 2).toInt(nullptr, 16));
    });
    runner->command("text", [this](const QByteArray &rep) {
        const QJsonObject o = QJsonDocument::fromJson(rep).object();
        Result           &r = results[cur];
        r.textMode          = o.value("ok").toBool();
        for (const QJsonValue &row : o.value("chars").toArray()) {
            const QByteArray raw = QByteArray::fromHex(row.toString().toLatin1());
            QString          line;
            for (char ch : raw) {
                const uchar c = (uchar) ch;
                line += ((c >= 0x20) && (c < 0x7f)) ? QChar(c) : QChar(' ');
            }
            line = line.trimmed();
            if (!line.isEmpty())
                r.screen << line.simplified();
        }
    });
    runner->command("screenshot " + QDir::toNativeSeparators(outDir + "/" + shot), [this, shot](const QByteArray &rep) {
        if (rep.contains("\"ok\":true"))
            results[cur].shot = shot;
        else if (rep.contains("no frame"))
            results[cur].shot = "(nothing drawn)";
        /* All read: quit Beige (killed 10 s later if it hangs). */
        collected = true;
        runner->stop();
    });
    (void) r;
}

/* What the screen says, in a few words. */
static QString
verdict(const BtBatch::Result &r)
{
    const QString s = r.screen.join('\n').toUpper();
    static const QRegularExpression noboot(
        "NO ROM BASIC|BOOT DISK|SYSTEM DISK|DISK BOOT FAILURE|OPERATING SYSTEM|NO BOOT|BOOT DEVICE|INSERT .*DISK"
        "|NON-SYSTEM|BOOT FAIL|REBOOT AND SELECT|PRESS A KEY TO REBOOT|BOOTABLE|INSERT BOOT");
    static const QRegularExpression prompt(
        "F1 TO|PRESS F1|<F1>|DEL TO ENTER|ENTER SETUP|PRESS F2|<F2>|RUN SETUP|TO CONTINUE|SETUP UTILITY|CMOS SETUP");
    if (s.contains(noboot))
        return "POST done (no boot disk)";
    if (s.contains(prompt))
        return "stopped at a prompt";
    if (!r.textMode)
        return r.codes ? "graphics screen" : "no POST codes, graphics screen";
    if (r.screen.isEmpty())
        return r.codes ? "blank screen" : "no POST codes, blank screen";
    return "text on screen";
}

void
BtBatch::onFinished()
{
    if (cur < 0)
        return;
    guard.stop();
    Result &r = results[cur];
    r.wallMs  = wall.elapsed();
    if (r.outcome.isEmpty()) {
        if (collected)
            r.outcome = verdict(r);
        else if (cancelled)
            r.outcome = "stopped";
        else
            r.outcome = "Beige exited early";
    }
    /* A boot that did not end well keeps Beige's log and how Beige ended,
       to find out why afterwards (the scratch folder is gone by now). */
    if ((r.outcome == "Beige exited early") || (r.outcome == "timed out") || (r.outcome == "Beige fatal error")) {
        QString how = runner->lastCrashed() ? QString("crashed (%1)").arg((quint32) runner->lastExitCode(), 8, 16, QChar('0'))
                                            : QString("exit code %1").arg(runner->lastExitCode());
        how += QString(", %1 automation connection(s)").arg(runner->lastConnects());
        r.detail = r.detail.isEmpty() ? how : r.detail + "; " + how;
        const QByteArray log = runner->lastLog();
        if (!log.isEmpty()) {
            r.log = shot_name(cur, jobs[cur].name);
            r.log.chop(4);
            r.log += ".log";
            QFile lf(outDir + "/" + r.log);
            if (lf.open(QIODevice::WriteOnly))
                lf.write(log);
            else
                r.log.clear();
        }
    }
    next();
}

void
BtBatch::timedOut()
{
    if (cur < 0)
        return;
    Result &r = results[cur];
    r.outcome = runner->hasAutomation() ? "timed out" : "no automation";
    r.detail  = collected ? "Beige did not quit" : "no answer from Beige's automation";
    runner->stop();
}

static QString
hex2(int c)
{
    return QString("%1").arg(c, 2, 16, QChar('0')).toUpper();
}

void
BtBatch::writeReport() const
{
    QMap<QString, int> counts;
    for (const Result &r : results)
        counts[r.outcome]++;

    QFile md(outDir + "/results.md");
    if (md.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream o(&md);
        o << "# BeigeBIOS batch: " << source << "\n\n";
        o << QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm") << ", " << jobs.size() << " images, "
          << seconds << " emulated seconds each with fast forward, " << (total.elapsed() / 1000) << " s in all.\n\n";
        o << "| Result | Images |\n|---|---|\n";
        for (auto it = counts.cbegin(); it != counts.cend(); ++it)
            o << "| " << it.key() << " | " << it.value() << " |\n";
        o << "\n| # | Image | Target | Match | Result | Last POST | Codes | Screen | Shot |\n";
        o << "|---|---|---|---|---|---|---|---|---|\n";
        for (int i = 0; i < jobs.size(); i++) {
            const Result &r = results[i];
            QString       screen;
            /* The first line (the BIOS's banner) and the last (where it stopped). */
            if (!r.screen.isEmpty())
                screen = r.screen.first().left(70);
            if (r.screen.size() > 1)
                screen += " ... " + r.screen.last().left(70);
            if (!r.detail.isEmpty())
                screen = r.detail + (screen.isEmpty() ? "" : " -- " + screen);
            screen.replace('|', '/');
            o << "| " << (i + 1) << " | " << QString(jobs[i].name).replace('|', '/') << " | " << jobs[i].target << " | "
              << jobs[i].level << " | " << r.outcome << " | " << ((r.lastCode >= 0) ? hex2(r.lastCode) : "-") << " | "
              << r.codes << " | " << screen << " | "
              << (r.shot.isEmpty() ? (r.log.isEmpty() ? QString("-") : QString("[log](<%1>)").arg(r.log))
                                   : r.shot.startsWith('(') ? r.shot : QString("[png](<%1>)").arg(r.shot)) << " |\n";
        }
        o << "\nLast POST: the POST card's last code; Codes: how many were written. A machine that stops at a "
             "prompt or a missing boot disk has finished its POST; a graphics screen is often a logo still on "
             "(look at the screenshot).\n";
    }

    QFile tsv(outDir + "/results.tsv");
    if (tsv.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream o(&tsv);
        o << "image\ttarget\tmatch\tresult\tlast_post\tcodes\ttrail\tscreen\tshot\twall_ms\n";
        for (int i = 0; i < jobs.size(); i++) {
            const Result &r = results[i];
            QStringList   trail;
            for (int k = qMax(0, (int) r.trail.size() - 32); k < r.trail.size(); k++)
                trail << hex2(r.trail[k]);
            QString screen = (r.detail.isEmpty() ? QString() : r.detail + " -- ") + r.screen.join(" / ");
            screen.replace('\t', ' ');
            o << jobs[i].name << "\t" << jobs[i].target << "\t" << jobs[i].level << "\t" << r.outcome << "\t"
              << ((r.lastCode >= 0) ? hex2(r.lastCode) : "") << "\t" << r.codes << "\t" << trail.join(' ') << "\t"
              << screen << "\t" << (r.shot.isEmpty() ? r.log : r.shot) << "\t" << r.wallMs << "\n";
        }
    }
}
