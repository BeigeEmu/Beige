/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Beige VM manager details module: the Workbench's right side.
 *          The header names the machine, its board and folder, with its
 *          main action (Start, Resume or Show window), Configure and a menu
 *          of the rest. Overview has its screen, the facts beside it and a
 *          card for each drive;
 *          Hardware its components and which card sits in which slot, from
 *          the report the machine writes at each hard reset (hwreport.c);
 *          Notes and Log what they say.
 *
 * Authors: cold-brewed
 *
 *          Copyright 2024 cold-brewed
 */
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFontDatabase>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include "qt_lineicon.hpp"
#include "qt_preferences.hpp"
#include "qt_util.hpp"
#include "qt_vmmanager_details.hpp"
#include "qt_vmmanager_theme.hpp"
#include "qt_vmmanager_workbench.hpp"

extern "C" {
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/machine.h>
#include <beige/pci.h>
}

namespace {

void
clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget())
            w->deleteLater();
        else if (QLayout *l = item->layout())
            clearLayout(l);
        delete item;
    }
}

QLabel *
label(const QString &text, QWidget *parent = nullptr)
{
    auto *l = new QLabel(text, parent);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

void
setMuted(QLabel *l, qreal scale = 1.0)
{
    QPalette p = l->palette();
    /* By group: GTK's themes dim the text of a window that isn't active */
    QPalette app = QApplication::palette();
    for (const auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
        app.setCurrentColorGroup(group);
        app.setColor(group, QPalette::Text, app.color(group, QPalette::WindowText));
        p.setColor(group, QPalette::WindowText, Workbench::muted(app));
    }
    l->setPalette(p);
    if (scale != 1.0) {
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * scale);
        l->setFont(f);
    }
}

/* "BEIGE CAPS" heading in the accent */
QLabel *
heading(const QString &text)
{
    auto *l = new QLabel(text.toUpper());
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * 0.8);
    f.setBold(true);
    f.setLetterSpacing(QFont::PercentageSpacing, 110);
    l->setFont(f);
    QPalette p = l->palette();
    p.setColor(QPalette::WindowText, Workbench::accentText(QApplication::palette()));
    l->setPalette(p);
    return l;
}

/* Several values in one display entry are separated by ";" */
QStringList
parts(const QString &value)
{
    QStringList list;
    for (const auto &p : value.split(VMManagerDetailSection::sectionSeparator)) {
        if (!p.trimmed().isEmpty())
            list << p.trimmed();
    }
    return list;
}

/* "[PCI] S3 Trio64V+": the name alone, its bus apart */
QString
withoutBus(const QString &name, QString *bus = nullptr)
{
    static const QRegularExpression prefix(QStringLiteral("^\\[([^\\]]*)\\]\\s*"));
    const auto                      match = prefix.match(name);

    if (!match.hasMatch())
        return name;
    if (bus)
        *bus = match.captured(1);
    return name.mid(match.capturedLength());
}

QStringList
withoutBuses(QStringList names)
{
    for (auto &name : names)
        name = withoutBus(name);
    return names;
}

/* Slot pills: the bus's colour, readable in either scheme */
void
pillColors(WbPill *pill, const QString &bus)
{
    struct C {
        const char *bus;
        QRgb        bg;
        QRgb        fg;
    };
    static const C table[] = {
        { "AGP",     0x33294F, 0xC9B8FF },
        { "PCI",     0x1D3350, 0x9CC7FF },
        { "ISA",     0x46381B, 0xF0C674 },
        { "EISA",    0x4A2A22, 0xF2A08A },
        { "VLB",     0x24402F, 0x9ADBB4 },
        { "MCA",     0x3A2440, 0xE0A8F0 },
        { "PC Card", 0x1F3F42, 0x8FD8DC },
        { "Onboard", 0x3A3226, 0xD9B98C },
    };
    QColor bg(0x30, 0x32, 0x38);
    QColor fg(0xC8, 0xCC, 0xD4);
    for (const auto &c : table) {
        if (bus.startsWith(QLatin1String(c.bus))) {
            bg = QColor(c.bg);
            fg = QColor(c.fg);
            break;
        }
    }
    const QPalette &pal = QApplication::palette();
    if (!Workbench::isDark(pal)) {
        /* Light scheme: a pale wash of the colour, dark text */
        bg = Workbench::mix(fg, pal.color(QPalette::Base), 0.30);
        fg = Workbench::mix(QColor(Qt::black), bg.darker(260), 0.35);
    }
    pill->setColors(bg, fg);
}

QPushButton *
actionButton(const QString &text, const QIcon &icon = {})
{
    auto *b = new QPushButton(icon, text);
    b->setCursor(Qt::PointingHandCursor);
    b->setMinimumHeight(34);
    b->setProperty("label", text);
    b->setAccessibleName(text);
    return b;
}

void
paintPrimary(QPushButton *b, const QColor &color)
{
    const QColor hover = color.lighter(110);
    const QColor down  = color.darker(112);
    b->setStyleSheet(QString("QPushButton { background: %1; color: #15161A; border: none; border-radius: 7px;"
                             " padding: 6px 18px; font-weight: 600; }"
                             "QPushButton:hover { background: %2; }"
                             "QPushButton:pressed { background: %3; }"
                             "QPushButton:disabled { background: %4; color: %5; }")
                         .arg(color.name(), hover.name(), down.name(),
                              Workbench::border(QApplication::palette()).name(), Workbench::muted(QApplication::palette()).name()));
}

}

VMManagerDetails::VMManagerDetails(QWidget *parent)
    : VMManagerDetailsPane(parent)
    , sysconfig(new VMManagerSystem())
{
#ifdef Q_OS_WINDOWS
    QApplication::setFont(Preferences::getUIFont());
#endif

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    welcome            = new QWidget;
    auto *welcomeRow   = new QHBoxLayout(welcome);
    auto *welcomeLabel = new QLabel(welcomeText());
    auto *welcomeImage = new QLabel;
    welcomeRow->setContentsMargins(26, 18, 26, 18);
    welcomeLabel->setWordWrap(true);
    welcomeImage->setPixmap(QIcon(":/settings/qt/icons/Beige-gray.ico").pixmap(QSize(128, 128)));
    connect(welcomeLabel, &QLabel::linkActivated, this, &VMManagerDetails::welcomeLink);
    welcomeRow->addWidget(welcomeLabel, 1, Qt::AlignTop);
    welcomeRow->addWidget(welcomeImage, 0, Qt::AlignTop);
    outer->addWidget(welcome, 1);

    content = new QWidget;
    outer->addWidget(content, 1);

    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(26, 18, 26, 0);
    layout->setSpacing(0);

    buildHeader(layout);

    tabBar = new QTabBar;
    tabBar->setDocumentMode(true);
    tabBar->setDrawBase(false);
    tabBar->setExpanding(false);
    tabBar->addTab(tr("Overview"));
    tabBar->addTab(tr("Hardware"));
    tabBar->addTab(tr("Notes"));
    tabBar->addTab(tr("Log"));
    tabBar->setCursor(Qt::PointingHandCursor);
    layout->addSpacing(14);
    layout->addWidget(tabBar);

    auto *line = new QFrame;
    line->setFixedHeight(1);
    line->setAutoFillBackground(true);
    line->setObjectName("wbTabLine");
    layout->addWidget(line);

    pages = new QStackedWidget;
    layout->addWidget(pages, 1);

    const auto scrolled = [](QWidget *content) {
        auto *area = new QScrollArea;
        area->setWidgetResizable(true);
        area->setFrameShape(QFrame::NoFrame);
        area->setWidget(content);
        area->viewport()->setAutoFillBackground(false);
        content->setAutoFillBackground(false);
        return area;
    };
    pages->addWidget(scrolled(buildOverview()));
    pages->addWidget(scrolled(buildHardware()));

    auto *notesPage   = new QWidget;
    auto *notesLayout = new QVBoxLayout(notesPage);
    notesLayout->setContentsMargins(0, 18, 0, 18);
    notesEdit = new QPlainTextEdit;
    notesEdit->setPlaceholderText(tr("Notes about this machine: what it is for, what is installed, what to remember…"));
    notesEdit->installEventFilter(this);
    notesLayout->addWidget(notesEdit);
    pages->addWidget(notesPage);

    auto *logPage   = new QWidget;
    auto *logLayout = new QVBoxLayout(logPage);
    logLayout->setContentsMargins(0, 18, 0, 18);
    logView = new QPlainTextEdit;
    logView->setReadOnly(true);
    logView->setPlaceholderText(tr("Nothing yet: starts, stops and status changes of this machine show here while the manager runs."));
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    logView->setFont(mono);
    logLayout->addWidget(logView);
    pages->addWidget(logPage);

    connect(tabBar, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);

    uptimeTimer = new QTimer(this);
    uptimeTimer->setInterval(5 * 1000);
    connect(uptimeTimer, &QTimer::timeout, this, &VMManagerDetails::updateUptime);
    uptimeTimer->start();

    applyColors();
    reset();
}

VMManagerDetails::~VMManagerDetails() = default;

void
VMManagerDetails::buildHeader(QVBoxLayout *layout)
{
    auto *row = new QHBoxLayout;
    row->setSpacing(16);

    iconLabel = new QLabel;
    iconLabel->setFixedSize(60, 60);
    row->addWidget(iconLabel, 0, Qt::AlignTop);

    auto *titles  = new QVBoxLayout;
    titles->setSpacing(4);
    auto *nameRow = new QHBoxLayout;
    nameRow->setSpacing(12);
    nameLabel = new QLabel;
    QFont big = nameLabel->font();
    big.setPointSizeF(big.pointSizeF() * 1.75);
    big.setWeight(QFont::DemiBold);
    nameLabel->setFont(big);
    nameLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    nameRow->addWidget(nameLabel);
    statusPill = new WbPill;
    nameRow->addWidget(statusPill, 0, Qt::AlignVCenter);
    nameRow->addStretch(1);
    titles->addLayout(nameRow);
    subLabel = label(QString());
    setMuted(subLabel);
    titles->addWidget(subLabel);
    row->addLayout(titles, 1);

    actionRow     = new QWidget;
    auto *buttons = new QHBoxLayout(actionRow);
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(8);
    primaryButton = actionButton(tr("Start"));
    connect(primaryButton, &QPushButton::clicked, this, &VMManagerDetails::primaryClicked);
    configureButton = actionButton(tr("Configure"), lineIcon(LineIcon::Sliders));
    connect(configureButton, &QPushButton::clicked, this, [this] { sysconfig->launchSettings(); });
    pauseButton = actionButton(tr("Pause"), lineIcon(LineIcon::Pause));
    connect(pauseButton, &QPushButton::clicked, this, [this] { sysconfig->pauseButtonPressed(); });
    resetButton = actionButton(tr("Reset"), lineIcon(LineIcon::Reset));
    resetButton->setToolTip(tr("Hard reset"));
    connect(resetButton, &QPushButton::clicked, this, [this] { sysconfig->restartButtonPressed(); });
    stopButton = actionButton(tr("Shut down"), lineIcon(LineIcon::Power));
    stopButton->setToolTip(tr("Force shutdown"));
    connect(stopButton, &QPushButton::clicked, this, [this] { sysconfig->shutdownForceButtonPressed(); });
    moreButton = new QToolButton;
    moreButton->setText(QString::fromUtf8("\u22ef"));
    moreButton->setToolTip(tr("More actions"));
    moreButton->setAccessibleName(tr("More actions"));
    moreButton->setMinimumSize(34, 34);
    moreButton->setPopupMode(QToolButton::InstantPopup);
    moreButton->setCursor(Qt::PointingHandCursor);

    /* The machine's whole menu, the same as in the menu bar and the list */
    auto *menu = new QMenu(moreButton);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] { emit machineMenuRequested(menu); });
    moreButton->setMenu(menu);

    for (QWidget *w : std::initializer_list<QWidget *> { primaryButton, pauseButton, resetButton, stopButton, configureButton, moreButton })
        buttons->addWidget(w);
    /* Narrower than its buttons' text it may get: fitHeader() leaves their icons */
    actionRow->setMinimumWidth(1);
    row->addWidget(actionRow, 0, Qt::AlignTop);
    layout->addLayout(row);
}

/* The buttons beside the name show their text while it fits, and their icons
   alone when the pane is too narrow for it */
void
VMManagerDetails::fitHeader()
{
    const QList<QPushButton *> buttons = { primaryButton, pauseButton, resetButton, stopButton, configureButton };
    const int                  spacing = actionRow->layout()->spacing();
    int                        full    = moreButton->sizeHint().width();

    for (auto *b : buttons) {
        b->setText(b->property("label").toString());
        b->setAccessibleName(b->text());
        if (!b->isHidden())
            full += b->sizeHint().width() + spacing;
    }
    const int  title  = qMin(360, qMax(nameLabel->sizeHint().width() + statusPill->sizeHint().width() + 12, 240));
    const bool narrow = (width() > 0) && (full + title + iconLabel->width() + 2 * 16 + 2 * 26 > width());
    if (narrow) {
        full = moreButton->sizeHint().width();
        for (auto *b : buttons) {
            b->setText(QString());
            if (!b->isHidden())
                full += b->sizeHint().width() + spacing;
        }
    }
    for (auto *b : buttons) {
        if (b->toolTip().isEmpty() || b->property("ownTip").toBool()) {
            b->setProperty("ownTip", true);
            b->setToolTip(narrow ? b->property("label").toString() : QString());
        }
    }
    actionRow->setMinimumWidth(full);
}

void
VMManagerDetails::resizeEvent(QResizeEvent *event)
{
    VMManagerDetailsPane::resizeEvent(event);
    fitHeader();
}

QWidget *
VMManagerDetails::buildOverview()
{
    auto *page = new QWidget;
    auto *v    = new QVBoxLayout(page);
    v->setContentsMargins(0, 18, 4, 22);
    v->setSpacing(16);

    auto *top = new QHBoxLayout;
    top->setSpacing(22);
    screenshot = new WbScreenshot;
    connect(screenshot, &WbScreenshot::startClicked, this, [this] { sysconfig->startButtonPressed(); });
    top->addWidget(screenshot, 1, Qt::AlignTop);
    factsList = new QVBoxLayout;
    factsList->setSpacing(0);
    top->addLayout(factsList, 1);
    v->addLayout(top);

    drivesTitle = new QLabel(tr("Drives"));
    QFont f     = drivesTitle->font();
    f.setWeight(QFont::DemiBold);
    drivesTitle->setFont(f);
    v->addSpacing(4);
    v->addWidget(drivesTitle);
    driveGrid = new QGridLayout;
    driveGrid->setSpacing(12);
    for (int i = 0; i < 3; i++)
        driveGrid->setColumnStretch(i, 1);
    v->addLayout(driveGrid);
    v->addStretch(1);
    return page;
}

QWidget *
VMManagerDetails::buildHardware()
{
    auto *page = new QWidget;
    auto *h    = new QHBoxLayout(page);
    h->setContentsMargins(0, 18, 4, 22);
    h->setSpacing(16);

    auto *components = new WbCard;
    components->setMinimumWidth(340);
    components->setMaximumWidth(440);
    auto *cv = new QVBoxLayout(components);
    cv->setContentsMargins(18, 16, 18, 16);
    cv->setSpacing(10);
    cv->addWidget(heading(tr("Components")));
    componentsList = new QVBoxLayout;
    componentsList->setSpacing(10);
    cv->addLayout(componentsList);
    cv->addStretch(1);
    h->addWidget(components, 0, Qt::AlignTop);

    auto *slotCard = new WbCard;
    auto *sv    = new QVBoxLayout(slotCard);
    sv->setContentsMargins(18, 16, 18, 16);
    sv->setSpacing(10);
    auto *sh = new QHBoxLayout;
    sh->addWidget(heading(tr("Slots")));
    sh->addStretch(1);
    slotsSummary = new QLabel;
    setMuted(slotsSummary, 0.92);
    sh->addWidget(slotsSummary);
    sv->addLayout(sh);
    slotsList = new QVBoxLayout;
    slotsList->setSpacing(0);
    sv->addLayout(slotsList);
    slotsNote = new QLabel;
    slotsNote->setWordWrap(true);
    setMuted(slotsNote, 0.92);
    sv->addWidget(slotsNote);

    sv->addStretch(1);
    h->addWidget(slotCard, 1, Qt::AlignTop);
    return page;
}

void
VMManagerDetails::reset()
{
    disconnect(sysconfig, nullptr, this, nullptr);
    disconnect(sysconfig->process, nullptr, this, nullptr);
    sysconfig = new VMManagerSystem();

    welcome->show();
    content->hide();
    iconLabel->clear();
    nameLabel->setText(tr("No machines yet"));
    statusPill->hide();
    subLabel->setText(tr("Create one with New machine, or put machine folders in %1").arg(QDir::toNativeSeparators(QString(vmm_path))));
    primaryButton->setEnabled(false);
    configureButton->setEnabled(false);
    moreButton->setEnabled(false);
    for (auto *b : { pauseButton, resetButton, stopButton })
        b->hide();
    paintPrimary(primaryButton, Workbench::running());
    tabBar->setEnabled(false);
    screenshot->setScreen({}, WbScreenshot::Mode::Off, {});
    screenshot->startButton->hide();
    clearLayout(factsList);
    clearLayout(driveGrid);
    clearLayout(componentsList);
    clearLayout(slotsList);
    slotsSummary->clear();
    slotsNote->clear();
    notesEdit->setPlainText("");
    notesEdit->setEnabled(false);
    logView->clear();
}

void
VMManagerDetails::updateData(VMManagerSystem *passed_sysconfig)
{
    disconnect(sysconfig, nullptr, this, nullptr);
    disconnect(sysconfig->process, nullptr, this, nullptr);

    sysconfig = passed_sysconfig;

    connect(sysconfig->process, &QProcess::stateChanged, this, &VMManagerDetails::updateProcessStatus);
    connect(sysconfig, &VMManagerSystem::windowStatusChanged, this, &VMManagerDetails::updateWindowStatus);
    connect(sysconfig, &VMManagerSystem::clientProcessStatusChanged, this, &VMManagerDetails::updateProcessStatus);
    connect(sysconfig, &VMManagerSystem::configurationChanged, this, &VMManagerDetails::onConfigUpdated);
    connect(sysconfig, &VMManagerSystem::itemDataChanged, this, [this] { updateScreenshots(sysconfig); });
    connect(sysconfig, &VMManagerSystem::previewChanged, this, [this] { updateScreenshots(sysconfig); });
    connect(sysconfig, &VMManagerSystem::eventLogged, this, &VMManagerDetails::updateLog);

    welcome->hide();
    content->show();
    tabBar->setEnabled(true);
    moreButton->setEnabled(true);
    notesEdit->setPlainText(sysconfig->notes);
    notesEdit->setEnabled(true);

    updateConfig(sysconfig);
    updateLog();
    updateProcessStatus();
}

QString
VMManagerDetails::value(VMManager::Display::Name name) const
{
    return sysconfig->getDisplayValue(name);
}

void
VMManagerDetails::updateConfig(VMManagerSystem *passed_sysconfig)
{
    sysconfig = passed_sysconfig;

    {
        const qreal dpr = devicePixelRatioF();
        QPixmap     badge(QSize(60, 60) * dpr);
        badge.setDevicePixelRatio(dpr);
        badge.fill(Qt::transparent);
        QPainter p(&badge);
        p.setRenderHint(QPainter::Antialiasing);
        wbPaintBadge(&p, QRectF(0, 0, 60, 60), sysconfig->icon, sysconfig->cpuFamilyGroup, palette(), font());
        p.end();
        iconLabel->setPixmap(badge);
    }

    nameLabel->setText(sysconfig->displayName);

    /* Board · chipset · .\VMs\name */
    QString where = QDir::toNativeSeparators(sysconfig->config_dir);
    const QString exeDir = QDir(QString(exe_path)).absolutePath();
    const QString rel    = QDir(exeDir).relativeFilePath(sysconfig->config_dir);
    if (!rel.startsWith(".."))
        where = QDir::toNativeSeparators("./" + rel);
    QStringList sub;
    sub << sysconfig->machineName;
    if (!sysconfig->chipsetName.isEmpty() && (sysconfig->chipsetName != "None") && (sysconfig->chipsetName != "Discrete"))
        sub << sysconfig->chipsetName;
    sub << where;
    subLabel->setText(sub.join(QString::fromUtf8("  \u00b7  ")));
    subLabel->setToolTip(QDir::toNativeSeparators(sysconfig->config_dir));

    updateScreenshots(sysconfig);
    updateFacts();
    updateDrives();
    updateHardware();
}

void
VMManagerDetails::updateScreenshots(VMManagerSystem *passed_sysconfig)
{
    WbScreenshot::Mode mode = WbScreenshot::Mode::Live;
    switch (passed_sysconfig->getProcessStatus()) {
        case VMManagerSystem::ProcessStatus::Stopped:
            mode = WbScreenshot::Mode::Off;
            break;
        case VMManagerSystem::ProcessStatus::Paused:
        case VMManagerSystem::ProcessStatus::PausedWaiting:
            mode = WbScreenshot::Mode::Paused;
            break;
        default:
            break;
    }
    if (passed_sysconfig->isSettingsOnly())
        mode = WbScreenshot::Mode::Off;
    screenshot->setScreen(passed_sysconfig->preview, mode, passed_sysconfig->previewTime);
    screenshot->startButton->setEnabled(!passed_sysconfig->window_obscured);
}

/* "1h 12m" while it runs, when it last ran otherwise */
QString
VMManagerDetails::uptimeText() const
{
    if (sysconfig->getProcessStatus() != VMManagerSystem::ProcessStatus::Stopped)
        return tr("%1, since %2").arg(Workbench::uptime(sysconfig->startTime), sysconfig->startTime.toString("HH:mm"));
    return Workbench::hasRun(sysconfig->timestamp()) ? Workbench::lastRun(sysconfig->timestamp()) : tr("Never");
}

void
VMManagerDetails::updateUptime()
{
    if (uptimeLabel && sysconfig->isValid())
        uptimeLabel->setText(uptimeText());
}

/* The facts beside the screen, each said once */
void
VMManagerDetails::updateFacts()
{
    clearLayout(factsList);
    uptimeLabel = nullptr;
    if (!sysconfig->isValid())
        return;

    using N = VMManager::Display::Name;

    /* One column for the names, as wide as the longest in this language */
    int nameWidth = 96;
    for (const QString &name : { tr("Uptime"), tr("Last run"), tr("Processor"), tr("Memory"), tr("Video"), tr("Sound"), tr("Network") })
        nameWidth = qMax(nameWidth, fontMetrics().horizontalAdvance(name) + 2);

    const auto addFact = [this, nameWidth](const QString &name, const QString &val, const QStringList &subs, bool last = false) {
        auto *row = new QWidget;
        auto *g   = new QGridLayout(row);
        g->setContentsMargins(0, 8, 0, 8);
        g->setHorizontalSpacing(14);
        g->setVerticalSpacing(2);
        auto *l = new QLabel(name);
        setMuted(l);
        l->setFixedWidth(nameWidth);
        g->addWidget(l, 0, 0, Qt::AlignTop);
        auto *v = label(val);
        v->setWordWrap(true);
        g->addWidget(v, 0, 1);
        if (!subs.isEmpty()) {
            auto *s = label(subs.join("\n"));
            setMuted(s, 0.9);
            s->setWordWrap(true);
            g->addWidget(s, 1, 1);
        }
        g->setColumnStretch(1, 1);
        factsList->addWidget(row);
        if (!last) {
            auto *line = new QFrame;
            line->setFixedHeight(1);
            line->setAutoFillBackground(true);
            QPalette p = line->palette();
            p.setColor(QPalette::Window, Workbench::border(palette()));
            line->setPalette(p);
            factsList->addWidget(line);
        }
        return v;
    };
    /* A card with its bus, or with the others of its kind */
    const auto addCards = [&addFact](const QString &name, QStringList cards, bool last = false) {
        QString     bus;
        QStringList sub;
        const QString first = cards.isEmpty() ? tr("None") : withoutBus(cards.takeFirst(), &bus);
        if (!bus.isEmpty() && cards.isEmpty())
            sub << bus;
        sub << withoutBuses(cards);
        addFact(name, first, sub, last);
    };

    const bool active = sysconfig->getProcessStatus() != VMManagerSystem::ProcessStatus::Stopped;
    uptimeLabel       = addFact(active ? tr("Uptime") : tr("Last run"), uptimeText(), {});
    addFact(tr("Processor"), sysconfig->cpuShort, {});
    addFact(tr("Memory"), sysconfig->memShort, {});

    auto video = parts(value(N::Video));
    if (!value(N::Voodoo).isEmpty())
        video << value(N::Voodoo);
    if (!value(N::VideoCapture).isEmpty())
        video << value(N::VideoCapture);
    addCards(tr("Video"), video);

    auto audio = parts(value(N::Audio));
    if (!value(N::MidiOut).isEmpty() && (value(N::MidiOut) != tr("None")))
        audio << tr("MIDI: %1").arg(withoutBus(value(N::MidiOut)));
    addCards(tr("Sound"), audio);
    addCards(tr("Network"), parts(value(N::NIC)), true);
    factsList->addStretch(1);
}

/* A card for each drive: what it is, then its kind, bus and size */
void
VMManagerDetails::updateDrives()
{
    clearLayout(driveGrid);
    if (!sysconfig->isValid())
        return;

    using N = VMManager::Display::Name;
    struct Drive {
        QString name;
        QString about;
    };
    QList<Drive>  drives;
    const QString dot = QString::fromUtf8(" \u00b7 ");

    /* "Disk 1: 4.0 GiB (IDE)" and the disk's model */
    const auto disks = sysconfig->diskCount ? parts(value(N::Disks)) : QStringList();
    for (int i = 0; i < disks.size(); i++) {
        static const QRegularExpression form(QStringLiteral("([0-9.]+ \\S+) \\(([^)]*)\\)$"));
        const auto                      m = form.match(disks[i]);
        QStringList                     about { tr("Hard disk") };
        if (m.hasMatch())
            about << m.captured(2) << m.captured(1);
        drives << Drive { sysconfig->diskModels.value(i, disks[i]), about.join(dot) };
    }
    /* "8x Beige DVD 5.00 (ATAPI)" */
    const auto add = [&](N which, const QString &kind) {
        for (const auto &text : parts(value(which))) {
            const int   open = text.lastIndexOf(" (");
            QStringList about { kind };
            QString     name = text;
            if ((open > 0) && text.endsWith(')')) {
                about << text.mid(open + 2).chopped(1);
                name = text.left(open);
            }
            drives << Drive { name.simplified(), about.join(dot) };
        }
    };
    add(N::CD, tr("CD/DVD drive"));
    int letter = 0;
    for (const auto &text : parts(value(N::Floppy))) {
        if (text != tr("None"))
            drives << Drive { text, (letter < 2) ? tr("Floppy drive %1:").arg(QChar('A' + letter)) : tr("Floppy drive") };
        letter++;
    }
    add(N::RDisk, tr("Removable disk"));
    add(N::MO, tr("MO drive"));
    add(N::Tape, tr("Tape drive"));
    add(N::MD, tr("MD DATA drive"));

    drivesTitle->setVisible(!drives.isEmpty());
    for (int i = 0; i < drives.size(); i++) {
        auto *card = new WbCard;
        auto *v    = new QVBoxLayout(card);
        v->setContentsMargins(14, 12, 14, 12);
        v->setSpacing(3);
        auto *name = label(drives[i].name);
        name->setWordWrap(true);
        v->addWidget(name);
        auto *about = label(drives[i].about);
        setMuted(about, 0.9);
        about->setWordWrap(true);
        v->addWidget(about);
        v->addStretch(1);
        driveGrid->addWidget(card, i / 3, i % 3);
    }
}

void
VMManagerDetails::updateHardware()
{
    clearLayout(componentsList);
    clearLayout(slotsList);
    if (!sysconfig->isValid())
        return;

    using N = VMManager::Display::Name;
    const int ci = sysconfig->machineId;

    /* The report counts only if it is this board's */
    WbHwReport report = WbHwReport::read(sysconfig->hwReportPath());
    const QString internal = sysconfig->getCategory("Machine").value("machine");
    bool          stale    = false;
    if (report.valid && (report.machine != internal)) {
        report.valid = false;
        stale        = true;
    }

    /* ---- Components ---- */
    QStringList chipParts;
    QStringList superIo;
    QStringList monitors;
    if (report.valid) {
        for (const auto &s : report.slotList) {
            if ((s.type <= PCI_CARD_SOUTHBRIDGE_USB) && s.occupied && !s.name.isEmpty() && !chipParts.contains(s.name))
                chipParts << s.name;
        }
        for (const auto &d : report.devices) {
            if (d.name.contains("Super I/O", Qt::CaseInsensitive) && !d.name.contains("Detection") && !superIo.contains(d.name))
                superIo << d.name;
            else if ((d.name.contains("Hardware Monitor", Qt::CaseInsensitive) || d.name.contains("Temperature Sensor", Qt::CaseInsensitive))
                     && !monitors.contains(d.name))
                monitors << d.name;
        }
    }

    int nameWidth = 112;
    for (const QString &name : { tr("Motherboard"), tr("Monitoring"), tr("Processor"), tr("Memory"), tr("Video capture"), tr("MIDI out"), tr("Hard disks") })
        nameWidth = qBound(nameWidth, fontMetrics().horizontalAdvance(name), 150);

    const auto addComponent = [this, nameWidth](const QString &name, const QString &val, const QStringList &subs) {
        if (val.isEmpty())
            return;
        auto *row = new QWidget;
        auto *g   = new QGridLayout(row);
        g->setContentsMargins(0, 0, 0, 0);
        g->setHorizontalSpacing(14);
        g->setVerticalSpacing(1);
        auto *l = new QLabel(name);
        setMuted(l, 0.92);
        l->setFixedWidth(nameWidth);
        l->setWordWrap(true);
        l->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        g->addWidget(l, 0, 0, 2, 1, Qt::AlignTop);
        auto *v = label(val);
        v->setWordWrap(true);
        g->addWidget(v, 0, 1);
        QStringList sub;
        for (const auto &s : subs) {
            if (!s.isEmpty())
                sub << s;
        }
        if (!sub.isEmpty()) {
            auto *s = label(sub.join("\n"));
            setMuted(s, 0.88);
            s->setWordWrap(true);
            g->addWidget(s, 1, 1);
        }
        g->setColumnStretch(1, 1);
        componentsList->addWidget(row);
    };

    QStringList board;
    if (!sysconfig->socketName.isEmpty() && (sysconfig->socketName != "Miscellaneous"))
        board << sysconfig->socketName;
    QString chipset = sysconfig->chipsetName;
    if (!chipParts.isEmpty())
        chipset = tr("Chipset: %1").arg(chipParts.join(" + "));
    else if (!chipset.isEmpty())
        chipset = tr("Chipset: %1").arg(chipset);
    board << chipset;
    addComponent(tr("Motherboard"), sysconfig->machineName, board);
    if (!superIo.isEmpty())
        addComponent(tr("Super I/O"), superIo.join("\n"), {});
    if (!monitors.isEmpty())
        addComponent(tr("Monitoring"), monitors.join("\n"), {});
    addComponent(tr("Processor"), value(N::CPU), { sysconfig->cpuCount > 1 ? tr("%n processor(s)", "", sysconfig->cpuCount) : QString() });
    addComponent(tr("Memory"), value(N::Memory), {});
    auto video = parts(value(N::Video));
    if (!value(N::Voodoo).isEmpty())
        video << value(N::Voodoo);
    video = withoutBuses(video);
    addComponent(tr("Video"), video.value(0), video.mid(1));
    addComponent(tr("Video capture"), withoutBus(value(N::VideoCapture)), {});
    auto audio = withoutBuses(parts(value(N::Audio)));
    addComponent(tr("Sound"), audio.value(0), audio.mid(1));
    addComponent(tr("MIDI out"), withoutBus(value(N::MidiOut)), {});
    auto nic = withoutBuses(parts(value(N::NIC)));
    addComponent(tr("Network"), nic.value(0), nic.mid(1));
    auto ctrl = withoutBuses(parts(value(N::StorageController)) + parts(value(N::SCSIController)));
    QStringList diskSub = ctrl;
    if (sysconfig->diskCount > 1)
        diskSub.prepend(tr("%1 in all").arg(Workbench::size(sysconfig->diskBytes)));
    addComponent(tr("Hard disks"), sysconfig->diskCount ? parts(value(N::Disks)).join("\n") : tr("None"), diskSub);
    addComponent(tr("CD-ROM"), parts(value(N::CD)).join("\n"), {});
    addComponent(tr("MD DATA"), parts(value(N::MD)).join("\n"), {});
    addComponent(tr("Floppy"), parts(value(N::Floppy)).join("\n"), {});
    QStringList input;
    input << value(N::Mouse);
    if (!value(N::Joystick).isEmpty() && (value(N::Joystick) != tr("None")))
        input << value(N::Joystick);
    addComponent(tr("Input"), value(N::Keyboard), input);
    addComponent(tr("Ports"), QString("%1\n%2").arg(value(N::Serial), value(N::Parallel)).trimmed(), {});
    const auto pcmcia = withoutBuses(parts(value(N::PCMCIA)));
    addComponent(tr("PCMCIA"), pcmcia.value(0), pcmcia.mid(1));

    /* ---- Slots ---- */
    struct Row {
        QString bus;
        QString name;
        QString note;
        QString kind;
        bool    empty;
    };
    QList<Row> rows;

    const auto kindOf = [this](const QString &name) -> QString {
        for (const auto &c : sysconfig->hwCards) {
            if (!c.name.isEmpty() && (name.contains(c.name, Qt::CaseInsensitive) || c.name.contains(name, Qt::CaseInsensitive)))
                return c.kind;
        }
        if (name.contains("bridge", Qt::CaseInsensitive) || name.contains("21150") || name.contains("21152"))
            return tr("Bridge");
        return tr("Card");
    };
    const auto typeKind = [](int type) -> QString {
        switch (type) {
            case PCI_CARD_VIDEO:
                return QObject::tr("Video");
            case PCI_CARD_SOUND:
                return QObject::tr("Sound");
            case PCI_CARD_NETWORK:
                return QObject::tr("Network");
            case PCI_CARD_IDE:
            case PCI_CARD_SCSI:
                return QObject::tr("Storage");
            case PCI_CARD_USB:
                return QObject::tr("USB");
            case PCI_CARD_MODEM:
                return QObject::tr("Modem");
            case PCI_CARD_UART:
                return QObject::tr("I/O");
            default:
                return QObject::tr("Device");
        }
    };

    if (report.valid) {
        int  agp = 0;
        for (const auto &s : report.slotList)
            agp += (s.type == PCI_CARD_AGP);
        for (int i = 0; i < report.slotList.size(); i++) {
            const auto &s = report.slotList[i];
            if (s.type == PCI_CARD_AGP)
                rows << Row { "AGP", s.occupied ? s.name : tr("Empty"), {}, s.occupied ? kindOf(s.name) : QString(), !s.occupied };
            else if (s.type == PCI_CARD_NORMAL) {
                if (!s.occupied) {
                    /* Fold a run of empty slots: PCI 3–6 */
                    int last = i;
                    while ((last + 1 < report.slotList.size()) && (report.slotList[last + 1].type == PCI_CARD_NORMAL) && !report.slotList[last + 1].occupied)
                        last++;
                    const int a = s.number;
                    const int b = report.slotList[last].number;
                    rows << Row { (a == b) ? QString("PCI %1").arg(a) : QString::fromUtf8("PCI %1\u2013%2").arg(a).arg(b), tr("Empty"), {}, {}, true };
                    i = last;
                } else
                    rows << Row { QString("PCI %1").arg(s.number), s.name, {}, kindOf(s.name), false };
            } else if ((s.type > PCI_CARD_SOUTHBRIDGE_USB) && s.occupied && (s.number == 0))
                rows << Row { "Onboard", s.name, {}, typeKind(s.type), false };
        }
        (void) agp;
    }

    /* The cards that are not on the PCI bus, and every card without a report */
    for (const auto &c : sysconfig->hwCards) {
        const bool pci = c.flags & (DEVICE_PCI | DEVICE_AGP);
        if (report.valid && pci)
            continue;
        QString bus;
        if (c.onboard)
            bus = "Onboard";
        else if (c.flags & DEVICE_AGP)
            bus = "AGP";
        else if (c.flags & DEVICE_PCI)
            bus = "PCI";
        else if (c.flags & DEVICE_VLB)
            bus = "VLB";
        else if (c.flags & DEVICE_EISA)
            bus = "EISA";
        else if (c.flags & (DEVICE_MCA | DEVICE_MCA32))
            bus = "MCA";
        else if (c.flags & DEVICE_PCMCIA)
            bus = "PC Card";
        else if (c.flags & (DEVICE_ISA | DEVICE_ISA16))
            bus = "ISA";
        else
            bus = "Onboard";
        rows << Row { bus, c.name, {}, c.kind, false };
    }

    /* The board's own parts that a card replaced */
    if (ci != -1) {
        struct Own {
            const device_t *dev;
            QString         kind;
            QString         note;
        };
        const Own own[] = {
            { machine_get_vid_device(ci), tr("Video"), tr("Off: a video card is fitted") },
            { machine_get_snd_device(ci), tr("Sound"), tr("Off: a sound card is fitted") },
            { machine_get_net_device(ci), tr("Network"), tr("Off: a network card is fitted") },
        };
        for (const auto &o : own) {
            if (o.dev == nullptr)
                continue;
            bool used = false;
            bool any  = false;
            for (const auto &c : sysconfig->hwCards) {
                if (c.kind == o.kind) {
                    any = true;
                    used |= c.onboard;
                }
            }
            if (!used)
                rows << Row { "Onboard", DeviceConfig::DeviceName(o.dev, o.dev->internal_name, 0), any ? o.note : tr("Off"), o.kind, true };
        }
    }

    int fitted = 0;
    for (const auto &r : rows) {
        auto *w = new QWidget;
        auto *h = new QHBoxLayout(w);
        h->setContentsMargins(0, 7, 0, 7);
        h->setSpacing(12);
        auto *pill = new WbPill;
        pill->setText(r.bus == "Onboard" ? tr("Onboard") : r.bus);
        pill->setFixedPillWidth(84);
        pillColors(pill, r.bus);
        h->addWidget(pill);
        auto *names = new QVBoxLayout;
        names->setSpacing(0);
        auto *n = label(withoutBus(r.name));
        if (r.empty)
            setMuted(n);
        n->setWordWrap(true);
        names->addWidget(n);
        if (!r.note.isEmpty()) {
            auto *note = new QLabel(r.note);
            setMuted(note, 0.86);
            names->addWidget(note);
        }
        h->addLayout(names, 1);
        if (!r.kind.isEmpty()) {
            auto *k = new QLabel(r.kind);
            setMuted(k, 0.88);
            h->addWidget(k);
        }
        slotsList->addWidget(w);

        auto *sep = new QFrame;
        sep->setFixedHeight(1);
        sep->setAutoFillBackground(true);
        QPalette sp = sep->palette();
        sp.setColor(QPalette::Window, Workbench::border(QApplication::palette()));
        sep->setPalette(sp);
        slotsList->addWidget(sep);

        if (!r.empty && (r.bus != "Onboard"))
            fitted++;
    }
    slotsSummary->setText(tr("%n card(s) fitted", "", fitted));

    if (stale)
        slotsNote->setText(tr("The board changed since the machine last ran: start it once to see which slot each card is in."));
    else if (!report.valid)
        slotsNote->setText(tr("Start the machine once to see which slot each card is in."));
    else
        slotsNote->setText(tr("As of the machine's last start, %1.").arg(report.written.toString("yyyy-MM-dd HH:mm")));
}

void
VMManagerDetails::updateLog()
{
    /* Empty, the placeholder says what will be here */
    logView->setPlainText(sysconfig->eventLog.join("\n"));
    logView->moveCursor(QTextCursor::End);
}

void
VMManagerDetails::primaryClicked()
{
    switch (sysconfig->getProcessStatus()) {
        case VMManagerSystem::ProcessStatus::Paused:
        case VMManagerSystem::ProcessStatus::PausedWaiting:
            sysconfig->pauseButtonPressed();
            break;
        default:
            /* Stopped: start it; running: bring its window to the front */
            sysconfig->startButtonPressed();
            break;
    }
}

void
VMManagerDetails::updateProcessStatus()
{
    const auto status  = sysconfig->getProcessStatus();
    const bool running = sysconfig->process->state() == QProcess::ProcessState::Running;

    QString text;
    QColor  color;
    switch (status) {
        case VMManagerSystem::ProcessStatus::Running:
            text  = tr("Running");
            color = Workbench::running();
            break;
        case VMManagerSystem::ProcessStatus::RunningWaiting:
        case VMManagerSystem::ProcessStatus::PausedWaiting:
            text  = tr("Waiting");
            color = Workbench::paused();
            break;
        case VMManagerSystem::ProcessStatus::Paused:
            text  = tr("Paused");
            color = Workbench::paused();
            break;
        default:
            text  = running ? tr("Starting") : tr("Powered off");
            color = Workbench::muted(palette());
            break;
    }
    statusPill->setText(QString::fromUtf8("\u25cf  ") + text);
    statusPill->setColors(Workbench::mix(color, palette().color(QPalette::Base), 0.16), color);
    statusPill->show();
    if (running && sysconfig->process->processId())
        statusPill->setToolTip(tr("Process ID %1").arg(sysconfig->process->processId()));
    else
        statusPill->setToolTip(QString());

    const bool paused = (status == VMManagerSystem::ProcessStatus::Paused) || (status == VMManagerSystem::ProcessStatus::PausedWaiting);
    if (paused) {
        primaryButton->setProperty("label", tr("Resume"));
        primaryButton->setIcon(lineIcon(LineIcon::Play, Workbench::ink()));
        paintPrimary(primaryButton, Workbench::paused());
    } else if (running) {
        primaryButton->setProperty("label", tr("Show window"));
        primaryButton->setIcon(lineIcon(LineIcon::Window, Workbench::ink()));
        paintPrimary(primaryButton, Workbench::running());
    } else {
        primaryButton->setProperty("label", tr("Start"));
        primaryButton->setIcon(lineIcon(LineIcon::Play, Workbench::ink()));
        paintPrimary(primaryButton, Workbench::running());
    }
    /* Off: start it or set it up; on: pause, reset or stop it (its settings
       are in the menu then) */
    const bool on = running && !sysconfig->isSettingsOnly();
    pauseButton->setVisible(on && !paused);
    resetButton->setVisible(on);
    stopButton->setVisible(on);
    configureButton->setVisible(!on);
    for (auto *b : { primaryButton, pauseButton, resetButton, stopButton, configureButton })
        b->setEnabled(!sysconfig->window_obscured);
    fitHeader();

    updateScreenshots(sysconfig);
    updateFacts();
}

void
VMManagerDetails::updateWindowStatus()
{
    updateProcessStatus();
}

void
VMManagerDetails::onConfigUpdated(VMManagerSystem *passed_sysconfig)
{
    updateConfig(passed_sysconfig);
}

void
VMManagerDetails::saveNotes() const
{
    if (sysconfig->isValid())
        sysconfig->setNotes(notesEdit->toPlainText());
}

bool
VMManagerDetails::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == notesEdit) && (event->type() == QEvent::FocusOut))
        saveNotes();
    return QWidget::eventFilter(watched, event);
}

void
VMManagerDetails::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange) {
        applyColors();
        if (sysconfig->isValid())
            updateData(sysconfig);
    }
    QWidget::changeEvent(event);
}

/* Colours worked out from the palette follow it */
void
VMManagerDetails::applyColors()
{
    {
        if (auto *line = findChild<QFrame *>("wbTabLine")) {
            QPalette p = line->palette();
            p.setColor(QPalette::Window, Workbench::border(palette()));
            line->setPalette(p);
        }
        tabBar->setStyleSheet(QString("QTabBar::tab { padding: 8px 14px; margin-right: 6px; border: none;"
                                      " border-bottom: 2px solid transparent; background: transparent; color: %1; }"
                                      "QTabBar::tab:selected { border-bottom: 2px solid %2; color: %3; font-weight: 600; }"
                                      "QTabBar::tab:hover:!selected { color: %3; }")
                                  .arg(Workbench::muted(palette()).name(), Workbench::accent().name(), palette().color(QPalette::Text).name()));
        const QString plain = QString("QPushButton { border: 1px solid %1; border-radius: 7px; padding: 6px 14px; background: %2; }"
                                      "QPushButton:hover { border-color: %3; } QPushButton:pressed { background: %1; }"
                                      "QPushButton:disabled { color: %4; }")
                                  .arg(Workbench::border(palette()).name(), Workbench::card(palette()).name(),
                                       Workbench::accent().name(), Workbench::muted(palette()).name());
        for (auto *b : { pauseButton, resetButton, stopButton, configureButton })
            b->setStyleSheet(plain);
        moreButton->setStyleSheet(QString("QToolButton { border: 1px solid %1; border-radius: 7px; font-size: 14pt; padding: 0 6px; }"
                                          "QToolButton:hover { background: %2; } QToolButton::menu-indicator { image: none; width: 0; }")
                                      .arg(Workbench::border(palette()).name(), Workbench::card(palette()).name()));
    }
}

#ifdef Q_OS_WINDOWS
void
VMManagerDetails::updateStyle()
{
    QEvent e(QEvent::PaletteChange);
    changeEvent(&e);
    emit styleUpdated();
}
#endif
