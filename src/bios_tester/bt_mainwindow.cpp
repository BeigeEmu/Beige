/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: the main window -- a folder's BIOS images (split sets
 *          merged) on the left, the machine's screen, its POST codes and the
 *          read-out of the image on the right.
 */
#include "bt_mainwindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialog>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#    include <windows.h>
#endif

QString
btDataDir()
{
    QString base = qEnvironmentVariable("LOCALAPPDATA");
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const QString d = base + "/BeigeBIOS";
    QDir().mkpath(d);
    return d;
}

/* Sorts by the number in UserRole + 1 where there is one. */
class BtItem : public QTreeWidgetItem {
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &o) const override
    {
        const int     col = treeWidget() ? treeWidget()->sortColumn() : 0;
        const QVariant a  = data(col, Qt::UserRole + 1);
        const QVariant b  = o.data(col, Qt::UserRole + 1);
        if (a.isValid() && b.isValid())
            return a.toLongLong() < b.toLongLong();
        return text(col).compare(o.text(col), Qt::CaseInsensitive) < 0;
    }
};

enum { COL_FILE, COL_KIND, COL_SIZE, COL_VENDOR, COL_ID, COL_TARGET, COL_MATCH, COL_N };

BtMainWindow::BtMainWindow()
{
    settings = new QSettings(btDataDir() + "/beigebios.ini", QSettings::IniFormat, this);
    setWindowTitle("BeigeBIOS - BIOS tester");

    /* Menu. */
    QMenu *file = menuBar()->addMenu("&File");
    file->addAction("&Open folder...", this, &BtMainWindow::browse);
    file->addAction("&Rescan", this, &BtMainWindow::rescan);
    batchAct = file->addAction("&Batch boot...", this, &BtMainWindow::batchBoot);
    file->addSeparator();
    file->addAction("&Settings...", this, &BtMainWindow::settingsDialog);
    file->addSeparator();
    file->addAction("E&xit", this, &QWidget::close);
    QMenu *help = menuBar()->addMenu("&Help");
    help->addAction("&About", this, [this]() {
        QMessageBox::about(this, "BeigeBIOS",
                           "<b>BeigeBIOS</b>, the BIOS tester of Beige.<br><br>"
                           "Lists the BIOS images of a folder (odd/even, 4-way, halves and Intel .BIO sets are "
                           "merged), reads out what each holds and boots one in Beige.exe: a motherboard BIOS on "
                           "its machine, a video BIOS on its card in a host machine.<br><br>"
                           "A BIOS only boots where its chipset, Super I/O and flash are emulated. The source files "
                           "are never written: each boot runs in a scratch folder with an empty nvr.");
    });

    /* Top row. */
    QWidget     *top  = new QWidget;
    QHBoxLayout *tl   = new QHBoxLayout(top);
    tl->setContentsMargins(6, 6, 6, 0);
    folderEdit        = new QLineEdit;
    folderEdit->setPlaceholderText("Folder with BIOS images");
    QPushButton *br   = new QPushButton("Browse...");
    recurseBox        = new QCheckBox("Include subfolders");
    QPushButton *rs   = new QPushButton("Rescan");
    filterEdit        = new QLineEdit;
    filterEdit->setPlaceholderText("Filter");
    filterEdit->setClearButtonEnabled(true);
    kindCombo = new QComboBox;
    kindCombo->addItems({ "All kinds", "System BIOS", "Video BIOS", "Other option ROM", "Unknown", "With a target",
                          "Without a target" });
    tl->addWidget(new QLabel("Folder:"));
    tl->addWidget(folderEdit, 3);
    tl->addWidget(br);
    tl->addWidget(recurseBox);
    tl->addWidget(rs);
    tl->addSpacing(12);
    tl->addWidget(filterEdit, 1);
    tl->addWidget(kindCombo);
    connect(br, &QPushButton::clicked, this, &BtMainWindow::browse);
    connect(rs, &QPushButton::clicked, this, &BtMainWindow::rescan);
    connect(folderEdit, &QLineEdit::returnPressed, this, &BtMainWindow::rescan);
    connect(filterEdit, &QLineEdit::textChanged, this, &BtMainWindow::applyFilter);
    connect(kindCombo, &QComboBox::currentIndexChanged, this, &BtMainWindow::applyFilter);

    /* Left: the list. */
    tree = new QTreeWidget;
    tree->setColumnCount(COL_N);
    tree->setHeaderLabels({ "File / set", "Kind", "Size", "Vendor", "BIOS ID / version", "Target", "Match" });
    tree->setRootIsDecorated(true);
    tree->setUniformRowHeights(true);
    tree->setSortingEnabled(true);
    tree->sortByColumn(COL_FILE, Qt::AscendingOrder);
    tree->setAlternatingRowColors(true);
    tree->header()->setStretchLastSection(false);
    connect(tree, &QTreeWidget::itemSelectionChanged, this, &BtMainWindow::selectionChanged);
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *, int) { boot(); });

    /* Right: screen and details. */
    tabs = new QTabWidget;

    QWidget     *scr = new QWidget;
    QVBoxLayout *sl  = new QVBoxLayout(scr);
    screenArea       = new QScrollArea;
    screenArea->setAlignment(Qt::AlignCenter);
    screenArea->setStyleSheet("QScrollArea { background: #202020; }");
    screenHost = new QWidget;
    screenHost->setAttribute(Qt::WA_NativeWindow);
    screenHost->setMinimumSize(640, 480);
    QVBoxLayout *hl = new QVBoxLayout(screenHost);
    screenNote      = new QLabel("Pick an image and press Boot (or double-click it).");
    screenNote->setAlignment(Qt::AlignCenter);
    screenNote->setStyleSheet("color: #c0c0c0;");
    hl->addWidget(screenNote);
    screenArea->setWidget(screenHost);
    screenArea->setWidgetResizable(false);
    sl->addWidget(screenArea, 1);

    QHBoxLayout *pl = new QHBoxLayout;
    postLabel       = new QLabel("--");
    QFont pf        = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    pf.setPointSize(26);
    pf.setBold(true);
    postLabel->setFont(pf);
    postLabel->setMinimumWidth(80);
    postLabel->setToolTip("The last POST code (port 80h)");
    trailLabel = new QLabel;
    QFont tf   = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    tf.setPointSize(11);
    trailLabel->setFont(tf);
    trailLabel->setToolTip("The codes before it, oldest first");
    trailLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    pl->addWidget(new QLabel("POST:"));
    pl->addWidget(postLabel);
    pl->addWidget(trailLabel, 1);
    sl->addLayout(pl);

    QHBoxLayout *gl = new QHBoxLayout;
    targetLabel     = new QLabel("-");
    targetLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    hostTitle = new QLabel("Host:");
    hostCombo = new QComboBox;
    hostCombo->setMinimumWidth(240);
    hostCombo->setToolTip("The machine a video BIOS boots in (remembered per bus)");
    connect(hostCombo, &QComboBox::activated, this, &BtMainWindow::hostChanged);
    gl->addWidget(new QLabel("Target:"));
    gl->addWidget(targetLabel, 1);
    gl->addWidget(hostTitle);
    gl->addWidget(hostCombo);
    sl->addLayout(gl);

    QHBoxLayout *bl = new QHBoxLayout;
    bootBtn         = new QPushButton("Boot");
    resetBtn        = new QPushButton("Reset");
    stopBtn         = new QPushButton("Stop");
    shotBtn         = new QPushButton("Screenshot...");
    targetBtn       = new QPushButton("Target...");
    swapBtn         = new QPushButton("Swap order");
    swapBtn->setToolTip("Merge the set's pieces the other way round");
    embedBox = new QCheckBox("Screen in this window");
    embedBox->setChecked(settings->value("embed", true).toBool());
    connect(embedBox, &QCheckBox::toggled, this, [this](bool on) { settings->setValue("embed", on); });
    for (QPushButton *b : { bootBtn, resetBtn, stopBtn, shotBtn, targetBtn, swapBtn })
        bl->addWidget(b);
    bl->addStretch(1);
    bl->addWidget(embedBox);
    sl->addLayout(bl);
    connect(bootBtn, &QPushButton::clicked, this, &BtMainWindow::boot);
    connect(resetBtn, &QPushButton::clicked, this, &BtMainWindow::resetMachine);
    connect(stopBtn, &QPushButton::clicked, this, &BtMainWindow::stopMachine);
    connect(shotBtn, &QPushButton::clicked, this, &BtMainWindow::screenshot);
    connect(targetBtn, &QPushButton::clicked, this, &BtMainWindow::chooseTarget);
    connect(swapBtn, &QPushButton::clicked, this, &BtMainWindow::swapOrder);

    tabs->addTab(scr, "Screen");
    details = new QPlainTextEdit;
    details->setReadOnly(true);
    details->setLineWrapMode(QPlainTextEdit::NoWrap);
    details->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    tabs->addTab(details, "Details");

    split = new QSplitter(Qt::Horizontal);
    split->addWidget(tree);
    split->addWidget(tabs);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);

    QWidget     *central = new QWidget;
    QVBoxLayout *cl      = new QVBoxLayout(central);
    cl->setContentsMargins(0, 0, 0, 0);
    cl->addWidget(top);
    cl->addWidget(split, 1);
    setCentralWidget(central);

    connect(&runner, &BtRunner::post, this, &BtMainWindow::onPost);
    connect(&runner, &BtRunner::windowFound, this, &BtMainWindow::onWindow);
    connect(&runner, &BtRunner::finished, this, &BtMainWindow::onFinished);
    connect(&batch, &BtBatch::progress, this, [this](int done, int total, const QString &what) {
        statusBar()->showMessage(QString("Batch: %1 of %2, %3").arg(done + 1).arg(total).arg(what));
        qInfo("batch: %d/%d %s", done + 1, total, qPrintable(what));
    });
    connect(&batch, &BtBatch::finished, this, [this](bool cancelled) {
        batchAct->setText("&Batch boot...");
        updateButtons();
        const QString msg = QString("Batch %1: %2").arg(cancelled ? "stopped" : "done", batch.reportPath());
        statusBar()->showMessage(msg);
        qInfo("batch: %s", qPrintable(msg));
        if (batchCli)
            QCoreApplication::exit(0);
    });
    connect(&runner, &BtRunner::message, this, [this](const QString &m) { statusBar()->showMessage(m, 8000); });

    QTimer *fit = new QTimer(this);
    fit->setInterval(250);
    connect(fit, &QTimer::timeout, this, &BtMainWindow::fitChild);
    fit->start();

    folderEdit->setText(settings->value("folder").toString());
    recurseBox->setChecked(settings->value("recurse", false).toBool());
    if (!restoreGeometry(settings->value("geometry").toByteArray()))
        resize(1500, 900);
    split->restoreState(settings->value("split").toByteArray());
    tree->header()->restoreState(settings->value("columns").toByteArray());
    updateButtons();

    if (!folderEdit->text().isEmpty())
        QTimer::singleShot(0, this, &BtMainWindow::rescan);
}

BtMainWindow::~BtMainWindow()
{
    bid_list_free(&list);
}

void
BtMainWindow::closeEvent(QCloseEvent *ev)
{
    if (scanning) {
        ev->ignore();
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    batch.abort();
    runner.stopNow();
    QApplication::restoreOverrideCursor();
    settings->setValue("geometry", saveGeometry());
    settings->setValue("split", split->saveState());
    settings->setValue("columns", tree->header()->saveState());
    ev->accept();
}

QString
BtMainWindow::beigeExe() const
{
    const QString s = settings->value("beige_exe").toString();
    if (!s.isEmpty())
        return s;
    return QCoreApplication::applicationDirPath() + "/Beige.exe";
}

QString
BtMainWindow::romPath() const
{
    const QString s = settings->value("rom_path").toString();
    if (!s.isEmpty())
        return s;
    const QString d = QCoreApplication::applicationDirPath() + "/roms";
    return QDir(d + "/machines").exists() ? d : QString();
}

bool
BtMainWindow::ensurePaths()
{
    if (!romPath().isEmpty() && QDir(romPath() + "/machines").exists() && QFileInfo::exists(beigeExe()))
        return true;
    qInfo("paths: Beige.exe '%s' (%s), ROM set '%s' (%s)", qPrintable(beigeExe()),
          QFileInfo::exists(beigeExe()) ? "found" : "missing", qPrintable(romPath()),
          QDir(romPath() + "/machines").exists() ? "found" : "missing");
    settingsDialog();
    return !romPath().isEmpty() && QDir(romPath() + "/machines").exists() && QFileInfo::exists(beigeExe());
}

void
BtMainWindow::settingsDialog()
{
    QDialog      d(this);
    QFormLayout *f = new QFormLayout(&d);
    d.setWindowTitle("BeigeBIOS settings");
    QLineEdit   *exe = new QLineEdit(beigeExe());
    QLineEdit   *rom = new QLineEdit(romPath());
    QPushButton *eb  = new QPushButton("...");
    QPushButton *rb  = new QPushButton("...");
    QHBoxLayout *el  = new QHBoxLayout;
    el->addWidget(exe, 1);
    el->addWidget(eb);
    QHBoxLayout *rl = new QHBoxLayout;
    rl->addWidget(rom, 1);
    rl->addWidget(rb);
    f->addRow("Beige.exe:", el);
    f->addRow("ROM set (the folder holding machines and video):", rl);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    f->addRow(bb);
    connect(eb, &QPushButton::clicked, &d, [&]() {
        const QString s = QFileDialog::getOpenFileName(&d, "Beige.exe", exe->text(), "Beige.exe (Beige.exe);;Programs (*.exe)");
        if (!s.isEmpty())
            exe->setText(s);
    });
    connect(rb, &QPushButton::clicked, &d, [&]() {
        const QString s = QFileDialog::getExistingDirectory(&d, "ROM set", rom->text());
        if (!s.isEmpty())
            rom->setText(s);
    });
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    d.resize(700, d.sizeHint().height());
    if (d.exec() != QDialog::Accepted)
        return;
    if (!QDir(rom->text() + "/machines").exists())
        QMessageBox::warning(this, "BeigeBIOS", "That ROM folder has no 'machines' folder.");
    settings->setValue("beige_exe", exe->text());
    settings->setValue("rom_path", rom->text());
    hw = Hardware(); /* read again with the new paths */
}

void
BtMainWindow::browse()
{
    const QString s = QFileDialog::getExistingDirectory(this, "Folder with BIOS images", folderEdit->text());
    if (!s.isEmpty())
        openFolder(s);
}

void
BtMainWindow::openFolder(const QString &path)
{
    folderEdit->setText(QDir::toNativeSeparators(path));
    rescan();
}

void
BtMainWindow::rescan()
{
    if (scanning)
        return;
    const QString folder = folderEdit->text().trimmed();
    if (folder.isEmpty() || !QDir(folder).exists()) {
        statusBar()->showMessage("No such folder.", 5000);
        return;
    }
    if (!ensurePaths()) {
        statusBar()->showMessage("Set Beige.exe and the ROM set first (File > Settings).", 8000);
        return;
    }
    settings->setValue("folder", folder);
    settings->setValue("recurse", recurseBox->isChecked());

    scanning = true;
    setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    statusBar()->showMessage("Reading " + folder + " ...");

    const QByteArray dir     = QDir::toNativeSeparators(folder).toLocal8Bit();
    const QByteArray roms    = QDir::toNativeSeparators(romPath()).toLocal8Bit();
    const QByteArray cache   = QDir::toNativeSeparators(btDataDir() + "/romindex.tsv").toLocal8Bit();
    const bool       recurse = recurseBox->isChecked();
    const QString    exe     = beigeExe();
    const QString    rp      = romPath();
    auto            *out     = new bid_list_t { nullptr, 0 };
    auto            *err     = new QString;
    auto            *ms      = new qint64(0);

    QThread *t = QThread::create([=]() {
        QElapsedTimer et;
        et.start();
        if (!hw.loaded()) {
            qInfo("scan: loading the machine list from %s", qPrintable(exe));
            if (!hw.load(exe, rp, err))
                qWarning("scan: %s", qPrintable(*err));
            qInfo("scan: %d machines, %d cards (%lld ms)", (int) hw.machines.size(), (int) hw.cards.size(), et.elapsed());
        }
        bid_scan_dir(dir.constData(), recurse, 0, 4, out);
        qInfo("scan: %d images in %s (%lld ms)", out->n, dir.constData(), et.elapsed());
        bid_index_t *idx = bid_index_open(roms.constData(), cache.constData());
        qInfo("scan: ROM set index %d folders (%lld ms)", bid_index_count(idx), et.elapsed());
        hw.noteRomSet(idx);
        for (int i = 0; i < out->n; i++)
            bid_index_match(idx, &out->e[i]);
        bid_index_close(idx);
        *ms = et.elapsed();
    });
    connect(t, &QThread::finished, this, [=]() {
        t->deleteLater();
        qInfo("scan: done, showing the list");
        runner.stopNow();
        bid_list_free(&list);
        list = *out;
        delete out;
        scannedFolder = folder;
        populate();
        scanning = false;
        setEnabled(true);
        QApplication::restoreOverrideCursor();
        int sys = 0, vid = 0;
        for (int i = 0; i < list.n; i++) {
            sys += list.e[i].info && list.e[i].info->is_system;
            vid += states[i].video;
        }
        QString msg = QString("%1 images: %2 system BIOSes, %3 video BIOSes (%4 s).")
                          .arg(list.n)
                          .arg(sys)
                          .arg(vid)
                          .arg(*ms / 1000.0, 0, 'f', 1);
        if (!err->isEmpty())
            msg += "  " + *err;
        statusBar()->showMessage(msg);
        delete err;
        delete ms;
        if (!pendingBoot.isEmpty()) {
            for (int r = 0; r < tree->topLevelItemCount(); r++) {
                QTreeWidgetItem *it = tree->topLevelItem(r);
                if (it->text(COL_FILE).contains(pendingBoot, Qt::CaseInsensitive)) {
                    tree->setCurrentItem(it);
                    boot();
                    break;
                }
            }
            pendingBoot.clear();
        }
        if (!pendingBatchOut.isEmpty()) {
            QString       berr;
            const QString out = pendingBatchOut;
            pendingBatchOut.clear();
            batchCli = true;
            if (!startBatch(out, pendingBatchSecs, &berr)) {
                qWarning("batch: %s", qPrintable(berr));
                QCoreApplication::exit(1);
            }
        }
    });
    t->start();
}

static bool
pci_display(const bid_info_t *in)
{
    for (int r = 0; in && (r < in->n_optroms); r++)
        if (in->optroms[r].has_pcir && ((in->optroms[r].pci_class >> 16) == 3) && (in->optroms[r].off == 0))
            return true;
    return false;
}

QString
BtMainWindow::entryName(int i) const
{
    const bid_entry_t &e = list.e[i];
    QDir               base(scannedFolder);
    QStringList        names;
    for (int p = 0; p < e.n_pieces; p++) {
        QString rel = base.relativeFilePath(QString::fromLocal8Bit(e.pieces[p]));
        if (p)
            rel = QFileInfo(rel).fileName();
        names << rel;
    }
    return names.join(" + ");
}

QString
BtMainWindow::kindText(int i) const
{
    const bid_entry_t &e = list.e[i];
    QString            k;
    if (e.info && e.info->is_system)
        k = "system BIOS";
    else if (states[i].video)
        k = "video BIOS";
    else if (e.info && e.info->is_optrom)
        k = "option ROM";
    else
        k = "unknown";
    if (e.kind != BID_SET_SINGLE)
        k += QString(" (%1)").arg(bid_set_kind_name(e.kind));
    return k;
}

int
BtMainWindow::writeReport(const QString &folder, const QString &outPath)
{
    QFile f(outPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return 1;
    QTextStream o(&f);
    QString     err;
    if (!hw.loaded() && !hw.load(beigeExe(), romPath(), &err)) {
        o << "No machine list: " << err << "\n";
        return 1;
    }
    bid_list_t l { nullptr, 0 };
    bid_scan_dir(QDir::toNativeSeparators(folder).toLocal8Bit().constData(), 1, 0, 0, &l);
    bid_index_t *idx = bid_index_open(QDir::toNativeSeparators(romPath()).toLocal8Bit().constData(),
                                      QDir::toNativeSeparators(btDataDir() + "/romindex.tsv").toLocal8Bit().constData());
    hw.noteRomSet(idx);
    for (int i = 0; i < l.n; i++)
        bid_index_match(idx, &l.e[i]);
    bid_index_close(idx);

    int levels[BT_LEVEL_MANUAL + 1] = {};
    for (int i = 0; i < l.n; i++) {
        const bid_entry_t &e  = l.e[i];
        const bid_info_t  *in = e.info;
        QString            name = QDir(folder).relativeFilePath(QString::fromLocal8Bit(e.pieces[0]));
        for (int p = 1; p < e.n_pieces; p++)
            name += " + " + QFileInfo(QString::fromLocal8Bit(e.pieces[p])).fileName();
        o << "==== " << name << "\n";
        if (in) {
            o << "  " << (in->is_system ? "system BIOS" : in->is_optrom ? "option ROM" : "unknown") << ", "
              << (e.size / 1024) << "K, " << (in->vendor[0] ? in->vendor : "-") << ", "
              << (in->bios_id[0] ? in->bios_id : in->version) << "\n";
            if (in->chipset_family[0])
                o << "  chipset family: " << in->chipset_family << " (from " << in->chipset_from << ")\n";
            if (in->n_microcode) {
                QStringList cpuids;
                for (int m = 0; m < in->n_microcode; m++) {
                    const QString c = QString::number(in->microcode[m].signature, 16);
                    if (!cpuids.contains(c))
                        cpuids << c;
                }
                o << "  microcode for CPUID " << cpuids.join(" ") << "\n";
            }
        }
        if (e.match_level)
            o << "  ROM set: " << bid_match_name(e.match_level) << " -> " << e.match << "\n";
        const QVector<BtTarget> c = hw.candidates(&e);
        levels[c.isEmpty() ? 0 : c[0].level]++;
        if (c.isEmpty())
            o << "  no target\n";
        for (int k = 0; (k < c.size()) && (k < 8); k++) {
            BtTarget t = c[k];
            if (t.video && t.machine.isEmpty())
                if (const HwCard *hc = hw.card(t.card))
                    t.machine = hostFor(*hc);
            o << "  " << (k + 1) << ". [" << btLevelName(t.level);
            if (t.level == BID_MATCH_CHIPSET)
                o << " " << t.rank;
            o << "] " << hw.describe(t) << " -- " << t.why << "\n";
        }
        if (c.size() > 8)
            o << "  (+" << (c.size() - 8) << " more)\n";
    }
    o << "\n" << l.n << " images; best target: ";
    for (int lv : { (int) BID_MATCH_EXACT, (int) BID_MATCH_BOARD, (int) BID_MATCH_PCI, (int) BID_MATCH_CHIPSET, 0 })
        o << (lv ? btLevelName(lv) : QString("none")) << " " << levels[lv] << (lv ? ", " : "\n");
    bid_list_free(&l);
    return 0;
}

void
BtMainWindow::populate()
{
    states.clear();
    states.resize(list.n);
    tree->setSortingEnabled(false);
    tree->clear();

    for (int i = 0; i < list.n; i++) {
        const bid_entry_t &e  = list.e[i];
        const bid_info_t  *in = e.info;
        EntryState        &s  = states[i];
        s.candidates          = hw.candidates(&e);
        const QString lower   = QString::fromLocal8Bit(e.pieces[0]).toLower();
        s.video = in && !in->is_system && in->is_optrom &&
                  (pci_display(in) || (!s.candidates.isEmpty() && s.candidates[0].video) || lower.contains("vga") ||
                   lower.contains("video"));

        BtItem *it = new BtItem(tree);
        it->setData(COL_FILE, Qt::UserRole, i);
        it->setText(COL_FILE, entryName(i));
        it->setToolTip(COL_FILE, QString::fromLocal8Bit(e.pieces[0]));
        it->setText(COL_KIND, kindText(i));
        it->setText(COL_SIZE, QString("%1K").arg((e.size + 1023) / 1024));
        it->setData(COL_SIZE, Qt::UserRole + 1, (qlonglong) e.size);
        it->setTextAlignment(COL_SIZE, Qt::AlignRight | Qt::AlignVCenter);
        if (in) {
            it->setText(COL_VENDOR, QString::fromLocal8Bit(in->vendor));
            QString id = QString::fromLocal8Bit(in->bios_id[0] ? in->bios_id : in->version);
            for (int r = 0; !id.size() && (r < in->n_optroms); r++)
                if (in->optroms[r].off == 0)
                    id = QString::fromLocal8Bit(in->optroms[r].text);
            it->setText(COL_ID, id.simplified());
            it->setToolTip(COL_ID, id);
        }
        setTargetCells(it, i);

        if (e.n_pieces > 1) {
            for (int p = 0; p < e.n_pieces; p++) {
                QTreeWidgetItem *c = new BtItem(it);
                const QFileInfo  fi(QString::fromLocal8Bit(e.pieces[p]));
                c->setText(COL_FILE, QString("%1. %2").arg(p + 1).arg(fi.fileName()));
                c->setText(COL_KIND, (e.kind == BID_SET_ODDEVEN) ? (p ? "odd bytes" : "even bytes") : "piece");
                c->setText(COL_SIZE, QString("%1K").arg((fi.size() + 1023) / 1024));
                c->setData(COL_FILE, Qt::UserRole, i);
            }
        }
    }
    tree->setSortingEnabled(true);
    for (int c = 0; c < COL_N; c++)
        if (tree->columnWidth(c) < 40)
            tree->resizeColumnToContents(c);
    if (settings->value("columns").isNull()) {
        tree->setColumnWidth(COL_FILE, 300);
        tree->setColumnWidth(COL_ID, 260);
        tree->setColumnWidth(COL_TARGET, 220);
    }
    applyFilter();
    details->clear();
    updateButtons();
}

void
BtMainWindow::applyFilter()
{
    const QString f = filterEdit->text().trimmed();
    const int     k = kindCombo->currentIndex();
    for (int r = 0; r < tree->topLevelItemCount(); r++) {
        QTreeWidgetItem *it = tree->topLevelItem(r);
        const int        i  = it->data(COL_FILE, Qt::UserRole).toInt();
        const bid_info_t *in = list.e[i].info;
        bool              show = true;
        switch (k) {
            case 1: show = in && in->is_system; break;
            case 2: show = states[i].video; break;
            case 3: show = in && !in->is_system && in->is_optrom && !states[i].video; break;
            case 4: show = !in || (!in->is_system && !in->is_optrom); break;
            case 5: show = targetFor(i).valid(); break;
            case 6: show = !targetFor(i).valid(); break;
            default: break;
        }
        if (show && !f.isEmpty()) {
            bool any = false;
            for (int c = 0; c < COL_N && !any; c++)
                any = it->text(c).contains(f, Qt::CaseInsensitive);
            any = any || it->toolTip(COL_FILE).contains(f, Qt::CaseInsensitive);
            show = any;
        }
        it->setHidden(!show);
    }
}

int
BtMainWindow::current() const
{
    const QList<QTreeWidgetItem *> sel = tree->selectedItems();
    if (sel.isEmpty())
        return -1;
    const QVariant v = sel.first()->data(COL_FILE, Qt::UserRole);
    return v.isValid() ? v.toInt() : -1;
}

QString
BtMainWindow::entryKey(int i) const
{
    const bid_entry_t &e = list.e[i];
    return QString("%1-%2").arg(e.info ? e.info->crc32 : 0, 8, 16, QChar('0')).arg(e.size);
}

QString
BtMainWindow::hostFor(const HwCard &c) const
{
    const QString s = settings->value("host/" + Hardware::busClass(c)).toString();
    const HwMachine *m = hw.machine(s);
    if (m && Hardware::fits(c, *m))
        return s;
    return hw.defaultHost(c);
}

/* A dot for the confidence column: green exact, blue same board, teal same
   chip, amber same chipset, grey manual. */
static QIcon
levelIcon(int level)
{
    QColor c;
    switch (level) {
        case BID_MATCH_EXACT:   c = QColor(0x2e, 0xa0, 0x43); break;
        case BID_MATCH_BOARD:   c = QColor(0x2f, 0x6f, 0xd0); break;
        case BID_MATCH_PCI:     c = QColor(0x1a, 0x9a, 0xa0); break;
        case BID_MATCH_CHIPSET: c = QColor(0xd9, 0x8c, 0x1a); break;
        case BT_LEVEL_MANUAL:   c = QColor(0x80, 0x80, 0x80); break;
        default:                return QIcon();
    }
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(1, 1, 10, 10);
    return QIcon(pm);
}

void
BtMainWindow::setTargetCells(QTreeWidgetItem *it, int i) const
{
    const BtTarget t = targetFor(i);
    it->setText(COL_TARGET, t.valid() ? hw.describe(t) : QString());
    it->setText(COL_MATCH, t.valid() ? btLevelName(t.level) : QString());
    it->setIcon(COL_MATCH, t.valid() ? levelIcon(t.level) : QIcon());
    /* Sorts by confidence: manual counts as unknown. */
    it->setData(COL_MATCH, Qt::UserRole + 1, (t.valid() && (t.level != BT_LEVEL_MANUAL)) ? t.level : 0);
    it->setToolTip(COL_MATCH, t.why);
}

BtTarget
BtMainWindow::targetFor(int i) const
{
    BtTarget t;
    const QString chosen = settings->value("targets/" + entryKey(i)).toString();
    if (!chosen.isEmpty())
        t = BtTarget::fromKey(chosen);
    else if (!states[i].candidates.isEmpty())
        t = states[i].candidates[0];
    if (t.video && !t.card.isEmpty()) {
        const HwCard *c = hw.card(t.card);
        if (c && (t.machine.isEmpty() || chosen.isEmpty()))
            t.machine = hostFor(*c);
    }
    return t;
}

QString
BtMainWindow::gfxFor(const HwMachine &m) const
{
    if (!m.vidDevice.isEmpty() || (m.flags & (BT_MACHINE_VIDEO | BT_MACHINE_VIDEO_ONLY)))
        return "internal";
    static const char *pref[] = { "vga", "et4000ax", "cl_gd5446_migrated_pci", "s3_trio64_pci", "et4000w32p_migrated_pci",
                                  "cl_gd5428_migrated_vlb", "et4000w32p_migrated_vlb", nullptr };
    for (int p = 0; pref[p]; p++) {
        const HwCard *c = hw.card(pref[p]);
        if (c && c->avail && Hardware::fits(*c, m))
            return c->id;
    }
    for (const HwCard &c : hw.cards)
        if (c.avail && Hardware::fits(c, m))
            return c.id;
    return QString();
}

bool
BtMainWindow::canSwap(int i) const
{
    const bid_entry_t &e = list.e[i];
    if ((e.kind != BID_SET_ODDEVEN) && (e.kind != BID_SET_QUAD) && (e.kind != BID_SET_HALVES))
        return false;
    const qint64 sz = QFileInfo(QString::fromLocal8Bit(e.pieces[0])).size();
    for (int p = 1; p < e.n_pieces; p++)
        if (QFileInfo(QString::fromLocal8Bit(e.pieces[p])).size() != sz)
            return false;
    return sz > 0;
}

QByteArray
BtMainWindow::imageFor(int i) const
{
    const bid_entry_t &e = list.e[i];
    if (!states[i].swapped || !canSwap(i))
        return QByteArray(reinterpret_cast<const char *>(e.data), e.size);

    /* The pieces merged in the reverse order. */
    QVector<QByteArray> p;
    for (int k = e.n_pieces - 1; k >= 0; k--) {
        QFile f(QString::fromLocal8Bit(e.pieces[k]));
        if (!f.open(QIODevice::ReadOnly))
            return QByteArray();
        p.append(f.readAll());
    }
    const int  n  = p.size();
    const int  sz = p[0].size();
    QByteArray out;
    if (e.kind == BID_SET_HALVES) {
        for (const QByteArray &b : p)
            out += b;
    } else {
        out.resize(sz * n);
        for (int b = 0; b < sz; b++)
            for (int k = 0; k < n; k++)
                out[b * n + k] = p[k][b];
    }
    return out;
}

void
BtMainWindow::selectionChanged()
{
    const int i = current();
    if (i >= 0)
        showEntry(i);
    updateButtons();
}

void
BtMainWindow::showEntry(int i)
{
    const bid_entry_t &e = list.e[i];
    QString            text;
    const QString      tmp = btDataDir() + "/details.tmp";
    FILE              *f   = fopen(QDir::toNativeSeparators(tmp).toLocal8Bit().constData(), "w+");
    if (f) {
        bid_print_entry(f, &e, 1);
        fclose(f);
        QFile qf(tmp);
        if (qf.open(QIODevice::ReadOnly))
            text = QString::fromLocal8Bit(qf.readAll());
        qf.close();
        QFile::remove(tmp);
    }
    text += "\nBoot targets, best first (exact / same board / same chip / same chipset):\n";
    if (states[i].candidates.isEmpty())
        text += "  none -- pick one with Target...\n";
    for (const BtTarget &t : states[i].candidates) {
        BtTarget s = t;
        if (s.video)
            if (const HwCard *c = hw.card(s.card))
                s.machine = hostFor(*c);
        text += QString("  %1  [%2%3]\n")
                    .arg(hw.describe(s), t.why,
                         (t.level == BID_MATCH_CHIPSET) ? QString(", rank %1").arg(t.rank) : QString());
    }
    const QString chosen = settings->value("targets/" + entryKey(i)).toString();
    if (!chosen.isEmpty())
        text += QString("Chosen by hand: %1\n").arg(hw.describe(BtTarget::fromKey(chosen)));
    details->setPlainText(text);

    const BtTarget t = targetFor(i);
    QString        tl = t.valid() ? hw.describe(t) : QString("none -- use Target...");
    if (t.valid() && !t.video)
        if (const HwMachine *m = hw.machine(t.machine)) {
            const QString cpu = Hardware::cpuFor(*m, list.e[i].info);
            const quint32 kb = Hardware::ramFor(*m, cpu);
            tl += QString(" -- CPU: %1, %2, video: %3")
                      .arg(cpu.isEmpty() ? QString("Beige's default") : cpu,
                           (kb >= 1024) ? QString("%1 MB").arg(kb / 1024.0, 0, 'g', 4) : QString("%1 KB").arg(kb),
                           gfxFor(*m));
            if (!m->avail)
                tl += " (the machine's own ROMs are missing)";
        }
    if (canSwap(i))
        tl += states[i].swapped ? "  [order swapped]" : "";
    targetLabel->setText(tl);

    hostCombo->clear();
    const bool video = t.video && !t.card.isEmpty();
    hostTitle->setVisible(video);
    hostCombo->setVisible(video);
    if (video) {
        if (const HwCard *c = hw.card(t.card)) {
            for (const HwMachine &m : hw.machines)
                if (m.avail && Hardware::fits(*c, m) && !(m.flags & BT_MACHINE_VIDEO_ONLY))
                    hostCombo->addItem(QString("%1 (%2)").arg(m.name, m.id), m.id);
            hostCombo->setCurrentIndex(hostCombo->findData(t.machine));
        }
    }
}

void
BtMainWindow::hostChanged(int idx)
{
    const int i = current();
    if ((i < 0) || (idx < 0))
        return;
    const BtTarget t = targetFor(i);
    const HwCard  *c = hw.card(t.card);
    if (!c)
        return;
    const QString host = hostCombo->itemData(idx).toString();
    settings->setValue("host/" + Hardware::busClass(*c), host);
    const QString chosen = settings->value("targets/" + entryKey(i)).toString();
    if (!chosen.isEmpty())
        settings->setValue("targets/" + entryKey(i), "V:" + t.card + "@" + host);
    showEntry(i);
}

void
BtMainWindow::updateButtons()
{
    const int  i   = current();
    const bool run = runner.running();
    bootBtn->setEnabled((i >= 0) && !batch.active());
    targetBtn->setEnabled(i >= 0);
    swapBtn->setEnabled((i >= 0) && canSwap(i));
    resetBtn->setEnabled(run && runner.hasAutomation());
    stopBtn->setEnabled(run);
    shotBtn->setEnabled(run && runner.hasAutomation());
}

void
BtMainWindow::boot()
{
    const int i = current();
    if (i < 0)
        return;
    BtTarget t = targetFor(i);
    if (!t.valid()) {
        chooseTarget();
        t = targetFor(i);
        if (!t.valid())
            return;
    }
    if (batch.active()) {
        statusBar()->showMessage("A batch is running (File > Stop batch).", 5000);
        return;
    }
    BtRunner::Boot b;
    QString        why;
    if (!prepareBoot(i, t, &b, &why)) {
        QMessageBox::warning(this, "BeigeBIOS", why);
        return;
    }
    b.embed = embedBox->isChecked();

    if (runner.running()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        statusBar()->showMessage("Stopping the running machine...");
        runner.stopNow();
        QApplication::processEvents();
        QApplication::restoreOverrideCursor();
    }
    childHwnd = 0;
    postLabel->setText("--");
    trailLabel->setText(b.automation ? QString()
                                     : QString("No POST codes: this Beige.exe was built without AUTOMATION "
                                               "(Beige's status bar shows them)."));
    QString err;
    if (!runner.start(b, &err)) {
        QMessageBox::warning(this, "BeigeBIOS", err);
        return;
    }
    bootedEntry = i;
    bootedName  = entryName(i);
    screenNote->setText(b.embed ? "Starting Beige..." : "Beige runs in its own window.");
    screenNote->show();
    setWindowTitle(QString("BeigeBIOS - %1 on %2").arg(bootedName, hw.describe(t)));
    statusBar()->showMessage(QString("Booting %1 on %2 (%3 KB image).").arg(bootedName, hw.describe(t)).arg(b.image.size() / 1024));
    tabs->setCurrentIndex(0);
    updateButtons();
}

bool
BtMainWindow::prepareBoot(int i, const BtTarget &t, BtRunner::Boot *b, QString *err) const
{
    const HwMachine *m = hw.machine(t.machine);
    if (!m) {
        *err = "Unknown machine " + t.machine;
        return false;
    }
    b->image      = imageFor(i);
    b->video      = t.video;
    b->machine    = t.machine;
    b->card       = t.video ? t.card : gfxFor(*m);
    b->cpu        = Hardware::cpuFor(*m, list.e[i].info);
    b->ramKb      = Hardware::ramFor(*m, b->cpu);
    b->beigeExe   = beigeExe();
    b->romPath    = romPath();
    b->automation = hw.automation;
    if (b->image.isEmpty()) {
        *err = "Cannot read the image.";
        return false;
    }
    return true;
}

void
BtMainWindow::setRecurse(bool on)
{
    recurseBox->setChecked(on);
}

/* Every image the list shows (the filter applies), in its order. */
bool
BtMainWindow::startBatch(const QString &out, int seconds, QString *err)
{
    if (!hw.automation) {
        *err = "This Beige.exe was built without AUTOMATION: a batch needs it.";
        return false;
    }
    QVector<BtBatch::Job> jobs;
    for (int r = 0; r < tree->topLevelItemCount(); r++) {
        QTreeWidgetItem *it = tree->topLevelItem(r);
        if (it->isHidden())
            continue;
        const int i = it->data(COL_FILE, Qt::UserRole).toInt();
        BtBatch::Job j;
        j.name             = entryName(i);
        const BtTarget t   = targetFor(i);
        if (!t.valid()) {
            j.skip = "no target";
        } else {
            j.target = hw.describe(t);
            j.level  = btLevelName(t.level);
            if ((t.level == BID_MATCH_CHIPSET) && !settings->contains("targets/" + entryKey(i)))
                j.level += QString(" %1").arg(t.rank);
            QString why;
            if (!prepareBoot(i, t, &j.boot, &why))
                j.skip = why;
        }
        jobs.append(j);
    }
    if (jobs.isEmpty()) {
        *err = "No images to boot.";
        return false;
    }
    if (runner.running())
        runner.stopNow();
    if (!batch.start(jobs, out, seconds, scannedFolder, err))
        return false;
    batchAct->setText("Stop &batch");
    updateButtons();
    qInfo("batch: %d images, %d s each, results in %s", (int) jobs.size(), seconds, qPrintable(out));
    return true;
}

void
BtMainWindow::batchBoot()
{
    if (batch.active()) {
        batch.cancel();
        statusBar()->showMessage("Stopping the batch after the running machine...");
        return;
    }
    if (list.n == 0) {
        statusBar()->showMessage("Open a folder first.", 5000);
        return;
    }
    QDialog      d(this);
    QFormLayout *f = new QFormLayout(&d);
    d.setWindowTitle("Batch boot");
    QSpinBox *secs = new QSpinBox;
    secs->setRange(1, 600);
    secs->setSuffix(" s");
    secs->setValue(settings->value("batch_seconds", 20).toInt());
    QString def = settings->value("batch_dir").toString();
    if (def.isEmpty())
        def = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/BeigeBIOS batches";
    def += "/" + QDir(scannedFolder).dirName() + " " + QDateTime::currentDateTime().toString("yyyy-MM-dd HHmm");
    QLineEdit   *outEdit = new QLineEdit(def);
    QPushButton *ob      = new QPushButton("...");
    QHBoxLayout *ol      = new QHBoxLayout;
    ol->addWidget(outEdit, 1);
    ol->addWidget(ob);
    connect(ob, &QPushButton::clicked, &d, [&]() {
        const QString s = QFileDialog::getExistingDirectory(&d, "Results folder", outEdit->text());
        if (!s.isEmpty())
            outEdit->setText(s);
    });
    int shown = 0;
    for (int r = 0; r < tree->topLevelItemCount(); r++)
        shown += !tree->topLevelItem(r)->isHidden();
    f->addRow(new QLabel(QString("Boots the %1 images the list shows, one after the other, each for the time below\n"
                                 "of emulated time (fast forward on), and saves a screenshot, the last POST code\n"
                                 "and the screen's text of each in results.md / results.tsv.").arg(shown)));
    f->addRow("Time per image:", secs);
    f->addRow("Results folder:", ol);
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    f->addRow(bb);
    if (d.exec() != QDialog::Accepted)
        return;
    settings->setValue("batch_seconds", secs->value());
    settings->setValue("batch_dir", QFileInfo(outEdit->text()).absolutePath());
    QString err;
    if (!startBatch(outEdit->text(), secs->value(), &err))
        QMessageBox::warning(this, "BeigeBIOS", err);
}

void
BtMainWindow::stopMachine()
{
    runner.stop();
    statusBar()->showMessage("Stopping...", 5000);
}

void
BtMainWindow::resetMachine()
{
    postLabel->setText("--");
    runner.command("reset hard");
}

void
BtMainWindow::screenshot()
{
    QString dir = settings->value("shot_dir").toString();
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    QString base = QFileInfo(bootedName.section(" + ", 0, 0)).completeBaseName();
    const QString s = QFileDialog::getSaveFileName(this, "Screenshot", dir + "/" + base + ".png", "PNG (*.png)");
    if (s.isEmpty())
        return;
    settings->setValue("shot_dir", QFileInfo(s).absolutePath());
    runner.command("screenshot " + QDir::toNativeSeparators(s), [this, s](const QByteArray &r) {
        statusBar()->showMessage(r.contains("\"ok\":true") ? ("Saved " + s) : ("Screenshot failed: " + QString::fromUtf8(r)), 8000);
    });
}

void
BtMainWindow::chooseTarget()
{
    const int i = current();
    if (i < 0)
        return;
    if (!hw.loaded()) {
        QMessageBox::warning(this, "BeigeBIOS", "The machine list is not loaded (File > Settings, then Rescan).");
        return;
    }
    BtTarget cur = targetFor(i);

    QDialog      d(this);
    d.setWindowTitle("Boot target for " + entryName(i));
    QVBoxLayout *l     = new QVBoxLayout(&d);
    QRadioButton *asM  = new QRadioButton("Motherboard BIOS: boot it on a machine");
    QRadioButton *asV  = new QRadioButton("Video BIOS: put it on a video card (in the host machine)");
    QLineEdit    *flt  = new QLineEdit;
    QListWidget  *lst  = new QListWidget;
    QCheckBox    *all  = new QCheckBox("Also list machines and cards whose own ROMs are missing");
    QDialogButtonBox *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset);
    bb->button(QDialogButtonBox::Reset)->setText("Automatic");
    flt->setPlaceholderText("Filter by name, internal name or chipset");
    flt->setClearButtonEnabled(true);
    l->addWidget(asM);
    l->addWidget(asV);
    l->addWidget(flt);
    l->addWidget(lst, 1);
    l->addWidget(all);
    l->addWidget(bb);
    const bool video = cur.valid() ? cur.video : states[i].video;
    (video ? asV : asM)->setChecked(true);

    auto fill = [&]() {
        lst->clear();
        const QString f = flt->text().trimmed();
        if (asM->isChecked()) {
            for (const HwMachine &m : hw.machines) {
                if (!all->isChecked() && !m.avail)
                    continue;
                const QString text = QString("%1  (%2, %3)").arg(m.name, m.id, m.chipset);
                if (!f.isEmpty() && !text.contains(f, Qt::CaseInsensitive))
                    continue;
                QListWidgetItem *it = new QListWidgetItem(text + (m.avail ? "" : "  [ROMs missing]"), lst);
                it->setData(Qt::UserRole, "M:" + m.id);
                if (!cur.video && (cur.machine == m.id))
                    lst->setCurrentItem(it);
            }
        } else {
            for (const HwCard &c : hw.cards) {
                if (!all->isChecked() && !c.avail)
                    continue;
                const QString text = QString("%1  (%2, %3)").arg(c.name, c.id, Hardware::busClass(c).toUpper());
                if (!f.isEmpty() && !text.contains(f, Qt::CaseInsensitive))
                    continue;
                QListWidgetItem *it = new QListWidgetItem(text + (c.avail ? "" : "  [ROMs missing]"), lst);
                it->setData(Qt::UserRole, "V:" + c.id);
                if (cur.video && (cur.card == c.id))
                    lst->setCurrentItem(it);
            }
        }
        if (lst->currentItem())
            lst->scrollToItem(lst->currentItem());
    };
    fill();
    connect(asM, &QRadioButton::toggled, &d, fill);
    connect(all, &QCheckBox::toggled, &d, fill);
    connect(flt, &QLineEdit::textChanged, &d, fill);
    connect(lst, &QListWidget::itemDoubleClicked, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    connect(bb->button(QDialogButtonBox::Reset), &QPushButton::clicked, &d, [&]() { d.done(2); });
    d.resize(640, 600);
    const int r = d.exec();
    if (r == 2) {
        settings->remove("targets/" + entryKey(i));
    } else if ((r == QDialog::Accepted) && lst->currentItem()) {
        QString key = lst->currentItem()->data(Qt::UserRole).toString();
        if (key.startsWith("V:"))
            if (const HwCard *c = hw.card(key.mid(2)))
                key += "@" + hostFor(*c);
        settings->setValue("targets/" + entryKey(i), key);
    } else {
        return;
    }
    if (QTreeWidgetItem *it = tree->currentItem()) {
        if (it->parent())
            it = it->parent();
        setTargetCells(it, i);
    }
    showEntry(i);
}

void
BtMainWindow::swapOrder()
{
    const int i = current();
    if ((i < 0) || !canSwap(i))
        return;
    states[i].swapped = !states[i].swapped;
    showEntry(i);
    statusBar()->showMessage(states[i].swapped ? "The set will be merged in the reverse order." : "The set will be merged in the order found.", 6000);
}

void
BtMainWindow::onPost(int code, const QList<int> &trail, quint32 seq)
{
    postLabel->setText(seq ? QString("%1").arg(code, 2, 16, QChar('0')).toUpper() : QString("--"));
    QStringList t;
    const int   n = trail.size();
    for (int k = qMax(0, n - 17); k < n - 1; k++)
        t << QString("%1").arg(trail[k], 2, 16, QChar('0')).toUpper();
    trailLabel->setText(t.join(' '));
    QStringList all;
    for (int c : trail)
        all << QString("%1").arg(c, 2, 16, QChar('0')).toUpper();
    trailLabel->setToolTip(QString("%1 codes so far; the last %2:\n%3").arg(seq).arg(all.size()).arg(all.join(' ')));
}

void
BtMainWindow::onWindow(quintptr hwnd)
{
#ifdef Q_OS_WIN
    HWND h = reinterpret_cast<HWND>(hwnd);
    LONG_PTR st = GetWindowLongPtrW(h, GWL_STYLE);
    st &= ~(LONG_PTR) (WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX);
    st |= WS_CHILD;
    SetWindowLongPtrW(h, GWL_STYLE, st);
    SetParent(h, reinterpret_cast<HWND>(screenHost->winId()));
    ShowWindow(h, SW_RESTORE);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    childHwnd = hwnd;
    screenNote->hide();
    fitChild();
    /* The keyboard goes to the machine from the start (Beige takes keys while
       the focus is in its window: clicking the screen gives it back later).
       SetParent joined the two programs' input, so SetFocus reaches it. */
    if (isActiveWindow())
        SetFocus(h);
#else
    (void) hwnd;
#endif
}

void
BtMainWindow::fitChild()
{
#ifdef Q_OS_WIN
    if (!childHwnd)
        return;
    HWND h = reinterpret_cast<HWND>(childHwnd);
    if (!IsWindow(h)) {
        childHwnd = 0;
        return;
    }
    RECT r;
    GetWindowRect(h, &r);
    const qreal dpr = screenHost->devicePixelRatioF();
    const QSize sz(qRound((r.right - r.left) / dpr), qRound((r.bottom - r.top) / dpr));
    if (sz != screenHost->size()) {
        screenHost->setMinimumSize(sz);
        screenHost->resize(sz);
    }
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#endif
}

void
BtMainWindow::onFinished()
{
    childHwnd = 0;
    screenHost->setMinimumSize(640, 480);
    screenHost->resize(640, 480);
    screenNote->setText("The machine stopped. Pick an image and press Boot.");
    screenNote->show();
    setWindowTitle("BeigeBIOS - BIOS tester");
    bootedEntry = -1;
    updateButtons();
}
