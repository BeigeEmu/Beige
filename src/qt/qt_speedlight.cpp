/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The speed light of the Settings dialog, and the host's speed
 *          behind it.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#include "qt_speedlight.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <QToolButton>

#ifdef Q_OS_WINDOWS
#    include <windows.h>
#endif

extern "C" {
#include <beige/beige.h>
#include <beige/plat.h>
}

/* A test takes about two seconds; a host too slow for this has its answer. */
static constexpr int testTimeoutMs = 30000;

HostSpeed::HostSpeed(QObject *parent)
    : QObject(parent)
{
}

HostSpeed *
HostSpeed::instance()
{
    static HostSpeed *host = new HostSpeed(qApp);
    return host;
}

QString
HostSpeed::iniPath() const
{
    char dir[1024] = { 0 };

    plat_get_global_config_dir(dir, sizeof(dir) - 1);
    return QDir(QString::fromUtf8(dir)).filePath(QStringLiteral("host-speed.ini"));
}

/* The hardware a result belongs to: another processor or graphics card is
   measured again. */
QString
HostSpeed::hostName() const
{
    char cpu[1024] = { 0 };

    plat_get_cpu_string(cpu, 255);
    QString name = QStringLiteral("%1 x%2").arg(QString::fromUtf8(cpu).simplified()).arg(QThread::idealThreadCount());
#ifdef Q_OS_WINDOWS
    DISPLAY_DEVICEW dd = {};
    dd.cb              = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
        if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
            name += QStringLiteral(" / ") + QString::fromWCharArray(dd.DeviceString).simplified();
    }
#endif
    return name;
}

bool
HostSpeed::load()
{
    const QSettings ini(iniPath(), QSettings::IniFormat);

    if ((ini.value("version").toInt() != HOSTSPEED_VERSION) || (ini.value("host").toString() != hostName()))
        return false;
    speed.cpu_mhz    = ini.value("cpu_mhz").toDouble();
    speed.sse_mhz    = ini.value("sse_mhz").toDouble();
    speed.interp_mhz = ini.value("interp_mhz").toDouble();
    speed.gpu_score  = ini.value("gpu_score").toDouble();
    when             = QDateTime::fromString(ini.value("tested").toString(), Qt::ISODate);
    return speed.cpu_mhz > 0.0;
}

void
HostSpeed::save() const
{
    QSettings ini(iniPath(), QSettings::IniFormat);

    ini.setValue("version", HOSTSPEED_VERSION);
    ini.setValue("host", hostName());
    ini.setValue("tested", when.toString(Qt::ISODate));
    ini.setValue("cpu_mhz", speed.cpu_mhz);
    ini.setValue("sse_mhz", speed.sse_mhz);
    ini.setValue("interp_mhz", speed.interp_mhz);
    ini.setValue("gpu_score", speed.gpu_score);
}

void
HostSpeed::ensure()
{
    if (current != Unknown)
        return;
    if (load()) {
        current = Ready;
        emit changed();
    } else
        test();
}

void
HostSpeed::test()
{
    if (process != nullptr)
        return;

    outPath = QDir::temp().filePath(QStringLiteral("beige-host-speed-%1.txt").arg(QCoreApplication::applicationPid()));
    QFile::remove(outPath);

    process = new QProcess(this);
    process->setStandardOutputFile(QProcess::nullDevice());
    process->setStandardErrorFile(QProcess::nullDevice());
    connect(process, &QProcess::finished, this, [this] { finished(); });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finished();
    });
    QTimer::singleShot(testTimeoutMs, process, [this] { process->kill(); });

    current = Testing;
    emit changed();
    QString program = QCoreApplication::applicationFilePath();
#ifdef Q_OS_LINUX
    if (qEnvironmentVariableIsSet("APPIMAGE"))
        program = qEnvironmentVariable("APPIMAGE");
#endif
    process->start(program, { QStringLiteral("--host-speed"), outPath });
}

/* Whatever the test wrote counts, also when a graphics driver ended it. */
void
HostSpeed::finished()
{
    hostspeed_t r       = {};
    int         version = 0;
    QFile       file(outPath);

    process->deleteLater();
    process = nullptr;

    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const auto lines = QString::fromLatin1(file.readAll()).split('\n');
        for (const QString &line : lines) {
            const QString key   = line.section('=', 0, 0);
            const double  value = line.section('=', 1).toDouble();
            if (key == "version")
                version = (int) value;
            else if (key == "cpu_mhz")
                r.cpu_mhz = value;
            else if (key == "sse_mhz")
                r.sse_mhz = value;
            else if (key == "interp_mhz")
                r.interp_mhz = value;
            else if (key == "gpu_score")
                r.gpu_score = value;
        }
        file.close();
    }
    QFile::remove(outPath);

    if ((version == HOSTSPEED_VERSION) && (r.cpu_mhz > 0.0)) {
        speed   = r;
        when    = QDateTime::currentDateTime();
        current = Ready;
        save();
    } else
        current = (speed.cpu_mhz > 0.0) ? Ready : Failed;
    emit changed();
}

SpeedLight::SpeedLight(QWidget *parent)
    : QWidget(parent)
    , light(new QLabel(this))
    , text(new QLabel(this))
    , again(new QToolButton(this))
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(light);
    layout->addWidget(text);
    layout->addWidget(again);
    layout->addStretch();

    light->setObjectName("speedLight");
    text->setObjectName("speedLightText");
    again->setObjectName("speedLightTestAgain");
    again->setText(tr("Test again"));
    again->setToolTip(tr("Measure this computer's speed again (about two seconds)"));
    again->setAutoRaise(true);

    auto *host = HostSpeed::instance();
    connect(again, &QToolButton::clicked, host, &HostSpeed::test);
    connect(host, &HostSpeed::changed, this, &SpeedLight::refresh);
    refresh();
    QTimer::singleShot(0, host, &HostSpeed::ensure);
}

void
SpeedLight::setMachine(const Machine &m)
{
    machine = m;
    refresh();
}

static QPixmap
lightPixmap(const QColor &color, int size, qreal ratio)
{
    QPixmap pixmap(QSize(size, size) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);

    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    QRadialGradient g(size * 0.38, size * 0.33, size * 0.7);
    g.setColorAt(0.0, color.lighter(155));
    g.setColorAt(0.6, color);
    g.setColorAt(1.0, color.darker(135));
    p.setBrush(g);
    p.setPen(QPen(color.darker(170), 1));
    p.drawEllipse(QRectF(1, 1, size - 2, size - 2));
    return pixmap;
}

void
SpeedLight::refresh()
{
    const auto          *host  = HostSpeed::instance();
    const auto           state = host->state();
    hostspeed_estimate_t e     = {};
    QColor               color(0x90, 0x90, 0x90);
    QString              line;
    QStringList          tip;

    if (state == HostSpeed::Ready)
        hostspeed_estimate(&host->result(), &machine.query, &e);

    /* Colour alone does not tell everyone apart: the text says it too. */
    switch (e.light) {
        case HOSTSPEED_LIGHT_GREEN:
            color = QColor(0x2e, 0xb0, 0x4a);
            line  = tr("Estimated speed: should keep 100%");
            break;
        case HOSTSPEED_LIGHT_ORANGE:
            color = QColor(0xf0, 0x90, 0x10);
            line  = tr("Estimated speed: may drop below 100%");
            break;
        case HOSTSPEED_LIGHT_RED:
            color = QColor(0xd8, 0x30, 0x2c);
            line  = tr("Estimated speed: unlikely to keep 100%");
            break;
        default:
            if ((state == HostSpeed::Testing) || (state == HostSpeed::Unknown))
                line = tr("Estimated speed: testing this computer...");
            else if (state == HostSpeed::Failed)
                line = tr("Estimated speed: the test failed");
            else
                line = tr("Estimated speed: no estimate");
            break;
    }

    if (e.light != HOSTSPEED_LIGHT_UNKNOWN) {
        const QString video = machine.videoNames[e.limit_video];

        if (e.limit == HOSTSPEED_LIMIT_VIDEO) {
            tip << tr("Slowest part: 3D on the %1, about %2% of full speed under full load.").arg(video).arg(qRound(e.margin * 100.0));
            if (e.gpu_would_help)
                tip << tr("Drawing its 3D on the host GPU (Vulkan), an option of the card, should help.");
            tip << tr("2D and DOS programs may still run at full speed.");
        } else if (e.limit == HOSTSPEED_LIMIT_SSE)
            tip << tr("Programs that use SSE may run at about %1%. Others should keep 100%.").arg(qRound(e.margin * 100.0));
        else
            tip << tr("Slowest part: the processor, about %1% of full speed under full load.").arg(qRound(e.margin * 100.0));
        if (e.light == HOSTSPEED_LIGHT_RED)
            tip << tr("Programs that do not load the machine fully can still run at 100%.");
        if (e.video_unmeasured)
            tip << tr("A fitted 3D card has not been measured; its 3D is not part of the estimate.");
        if (e.gpu_missing)
            tip << tr("Vulkan did not work on this computer; 3D is taken as drawn on the CPU.");
        if (machine.softFloat)
            tip << tr("SoftFloat FPU is slower than this estimate.");
        tip << tr("This is an estimate from a short test of this computer on %1.")
                   .arg(QLocale::system().toString(host->tested().date(), QLocale::ShortFormat));
    } else if (state == HostSpeed::Ready)
        tip << tr("Processors before the 386 are not estimated.");
    else if (state == HostSpeed::Failed)
        tip << tr("This computer's speed could not be measured.");

    light->setPixmap(lightPixmap(color, qMax(12, fontMetrics().height() - 2), devicePixelRatioF()));
    text->setText(line);
    light->setToolTip(tip.join('\n'));
    text->setToolTip(tip.join('\n'));
    text->setAccessibleDescription(tip.join('\n'));
    again->setEnabled(state != HostSpeed::Testing);
}
