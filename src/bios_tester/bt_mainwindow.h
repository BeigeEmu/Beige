/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: the main window.
 */
#ifndef BT_MAINWINDOW_H
#define BT_MAINWINDOW_H

#include <QMainWindow>
#include <QVector>

#include "bt_batch.h"
#include "bt_hardware.h"
#include "bt_runner.h"

extern "C" {
#include <bios_id.h>
}

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSettings;
class QSplitter;
class QTabWidget;
class QTreeWidget;
class QTreeWidgetItem;

class BtMainWindow : public QMainWindow {
    Q_OBJECT
public:
    BtMainWindow();
    ~BtMainWindow() override;

    void openFolder(const QString &path);
    void setPendingBoot(const QString &name) { pendingBoot = name; }
    /* --batch: once the folder is read, boot every image for 'seconds' and
       write the results to 'out', then quit. */
    void setPendingBatch(const QString &out, int seconds) { pendingBatchOut = out; pendingBatchSecs = seconds; }
    void setRecurse(bool on);
    /* --report: scan a folder (and below) without the window and write every
       image's identification and boot targets to a text file. */
    int  writeReport(const QString &folder, const QString &out);

protected:
    void closeEvent(QCloseEvent *ev) override;

private slots:
    void browse();
    void rescan();
    void applyFilter();
    void selectionChanged();
    void boot();
    void stopMachine();
    void resetMachine();
    void screenshot();
    void chooseTarget();
    void swapOrder();
    void hostChanged(int idx);
    void settingsDialog();
    void onPost(int code, const QList<int> &trail, quint32 seq);
    void onWindow(quintptr hwnd);
    void onFinished();
    void batchBoot();

private:
    struct EntryState {
        bool              swapped = false;
        QVector<BtTarget> candidates;
        bool              video = false;
    };

    QSettings     *settings;
    Hardware       hw;
    bid_list_t     list   = { nullptr, 0 };
    QVector<EntryState> states;
    QString        scannedFolder;
    bool           scanning = false;

    QLineEdit     *folderEdit;
    QCheckBox     *recurseBox;
    QLineEdit     *filterEdit;
    QComboBox     *kindCombo;
    QTreeWidget   *tree;
    QSplitter     *split;
    QTabWidget    *tabs;
    QPlainTextEdit *details;
    QScrollArea   *screenArea;
    QWidget       *screenHost;
    QLabel        *screenNote;
    QLabel        *postLabel;
    QLabel        *trailLabel;
    QLabel        *targetLabel;
    QLabel        *hostTitle;
    QComboBox     *hostCombo;
    QCheckBox     *embedBox;
    QPushButton   *bootBtn, *resetBtn, *stopBtn, *shotBtn, *targetBtn, *swapBtn;

    BtRunner       runner;
    quintptr       childHwnd = 0;
    int            bootedEntry = -1;
    QString        bootedName;
    QString        pendingBoot;
    BtBatch        batch;
    QAction       *batchAct = nullptr;
    QString        pendingBatchOut;
    int            pendingBatchSecs = 20;
    bool           batchCli = false;

    int        current() const;
    QString    entryKey(int i) const;
    BtTarget   targetFor(int i) const;
    bool       prepareBoot(int i, const BtTarget &t, BtRunner::Boot *b, QString *err) const;
    bool       startBatch(const QString &out, int seconds, QString *err);
    void       setTargetCells(QTreeWidgetItem *it, int i) const;
    QString    hostFor(const HwCard &c) const;
    QString    gfxFor(const HwMachine &m) const;
    QByteArray imageFor(int i) const;
    bool       canSwap(int i) const;
    QString    entryName(int i) const;
    QString    kindText(int i) const;
    QString    beigeExe() const;
    QString    romPath() const;
    bool       ensurePaths();
    void       populate();
    void       showEntry(int i);
    void       updateButtons();
    void       fitChild();
};

#endif
