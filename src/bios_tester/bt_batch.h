/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: batch mode -- boot a list of images one after the
 *          other for a set time each and write what each one did.
 */
#ifndef BT_BATCH_H
#define BT_BATCH_H

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QVector>

#include "bt_runner.h"

class BtBatch : public QObject {
    Q_OBJECT
public:
    struct Job {
        QString        name;   /* the image (or set), as the list shows it */
        QString        target; /* "[chipset] machine (internal)" */
        QString        level;  /* exact, same board, ... */
        QString        skip;   /* not booted, and why */
        BtRunner::Boot boot;
    };
    struct Result {
        QString     outcome;
        QString     detail;
        QString     shot;  /* screenshot file name, in the output folder */
        QString     log;   /* Beige's log of a failed boot, in the output folder */
        QStringList screen; /* the text screen's non-blank lines */
        bool        textMode = false;
        int         lastCode = -1;
        quint32     codes = 0; /* POST codes written in all */
        QList<int>  trail;
        qint64      wallMs = 0;
    };

    explicit BtBatch(QObject *parent = nullptr);
    ~BtBatch() override;

    /* Boots every job for 'seconds' of emulated time (fast forward on);
       screenshots and results.md / results.tsv go in outDir. */
    bool    start(const QVector<Job> &jobs, const QString &outDir, int seconds, const QString &source, QString *err);
    void    cancel();
    void    abort(); /* now: the running machine killed, the report written */
    bool    active() const { return cur >= 0; }
    QString reportPath() const { return outDir + "/results.md"; }

signals:
    void progress(int done, int total, const QString &what);
    void finished(bool cancelled);

private:
    QVector<Job>    jobs;
    QVector<Result> results;
    QString         outDir, source;
    int             seconds   = 20;
    int             cur       = -1;
    bool            cancelled = false;
    bool            collected = false; /* the job's readings are in */
    BtRunner       *runner    = nullptr;
    QTimer          guard;
    QElapsedTimer   wall;
    QElapsedTimer   total;

    void next();
    void onReady();
    void onFinished();
    void timedOut();
    void collect();
    void writeReport() const;
};

#endif
