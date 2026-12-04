/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: Beige's machines and video cards and the boot
 *          targets of an image.
 */
#include "bt_hardware.h"

#include <algorithm>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>

extern "C" {
#include <bios_id.h>
}

QString btDataDir(); /* bt_mainwindow.cpp */

BtTarget
BtTarget::fromKey(const QString &k)
{
    BtTarget t;
    if (k.startsWith("M:")) {
        t.machine = k.mid(2);
    } else if (k.startsWith("V:")) {
        const int at = k.indexOf('@');
        t.video      = true;
        t.card       = k.mid(2, (at < 0) ? -1 : (at - 2));
        if (at >= 0)
            t.machine = k.mid(at + 1);
    }
    t.why = "chosen";
    return t;
}

bool
Hardware::load(const QString &beigeExe, const QString &romPath, QString *err)
{
    const QFileInfo fi(beigeExe);
    if (!fi.exists()) {
        *err = QString("Beige.exe not found: %1").arg(beigeExe);
        return false;
    }
    const QString dir   = btDataDir();
    const QString list  = dir + "/hardware.tsv";
    const QString stamp = QString("%1|%2|%3|%4")
                              .arg(fi.absoluteFilePath())
                              .arg(fi.size())
                              .arg(fi.lastModified().toMSecsSinceEpoch())
                              .arg(QDir(romPath).absolutePath());

    QFile sf(dir + "/hardware.stamp");
    if (sf.open(QIODevice::ReadOnly)) {
        const QString old = QString::fromUtf8(sf.readAll()).trimmed();
        sf.close();
        if ((old == stamp) && parse(list))
            return true;
    }

    /* Beige needs a VM folder of its own to start: an empty scratch one. */
    QTemporaryDir vm(QDir::tempPath() + "/BeigeBIOS-list-XXXXXX");
    QProcess      p;
    p.setWorkingDirectory(vm.path());
    p.start(beigeExe, { "--vmpath", vm.path(), "--rompath", romPath, "--list-hardware", list, "--noconfirm" });
    if (!p.waitForFinished(120000)) {
        p.kill();
        *err = "Beige.exe --list-hardware did not finish";
        return false;
    }
    if (!parse(list)) {
        *err = QString("Beige.exe --list-hardware wrote no usable list (exit %1). Is this Beige.exe new enough?")
                   .arg(p.exitCode());
        return false;
    }
    if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        sf.write(stamp.toUtf8());
        sf.close();
    }
    return true;
}

bool
Hardware::parse(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QTextStream in(&f);
    in.setEncoding(QStringConverter::Utf8);
    if (!in.readLine().startsWith("BEIGE-HARDWARE 1"))
        return false;

    QVector<HwMachine> ms;
    QVector<HwCard>    cs;
    bool               autom = false;
    while (!in.atEnd()) {
        const QStringList c = in.readLine().split('\t');
        if (c.isEmpty())
            continue;
        if ((c[0] == "F") && (c.size() >= 3)) {
            if (c[1] == "automation")
                autom = (c[2] == "1");
        } else if ((c[0] == "M") && (c.size() >= 12)) {
            HwMachine m;
            m.id        = c[1];
            m.name      = c[2];
            m.chipset   = c[3];
            m.type      = c[4];
            m.bus       = c[5].toULongLong(nullptr, 16);
            m.flags     = c[6].toULongLong(nullptr, 16);
            m.vidDevice = c[8];
            m.ramMin    = c[9].toUInt();
            m.ramMax    = c[10].toUInt();
            m.avail     = (c[11] == "1");
            ms.append(m);
        } else if ((c[0] == "V") && (c.size() >= 5)) {
            HwCard k;
            k.id    = c[1];
            k.name  = c[2];
            k.flags = c[3].toULongLong(nullptr, 16);
            k.avail = (c[4] == "1");
            cs.append(k);
        } else if ((c[0] == "MC") && (c.size() >= 3)) {
            if (!ms.isEmpty() && (ms.last().id == c[1]))
                ms.last().cpus = c[2].split(',', Qt::SkipEmptyParts);
        } else if (((c[0] == "MB") || (c[0] == "VB")) && (c.size() >= 5)) {
            HwBios b;
            b.internal = c[2];
            b.name     = c[3];
            b.files    = c[4].split('|', Qt::SkipEmptyParts);
            if ((c[0] == "MB") && !ms.isEmpty() && (ms.last().id == c[1]))
                ms.last().bios.append(b);
            else if ((c[0] == "VB") && !cs.isEmpty() && (cs.last().id == c[1]))
                cs.last().bios.append(b);
        }
    }
    if (ms.isEmpty())
        return false;
    machines   = ms;
    cards      = cs;
    automation = autom;
    return true;
}

const HwMachine *
Hardware::machine(const QString &id) const
{
    for (const HwMachine &m : machines)
        if (m.id == id)
            return &m;
    return nullptr;
}

const HwCard *
Hardware::card(const QString &id) const
{
    for (const HwCard &c : cards)
        if (c.id == id)
            return &c;
    return nullptr;
}

bool
Hardware::fits(const HwCard &c, const HwMachine &m)
{
    const quint64 need = c.flags & BT_BUS_MASK;
    if (!need)
        return true;
    /* A card needs one of its buses on the machine (an AGP card the AGP slot,
       an ISA16 card an AT bus). */
    return (need & m.bus) == need || ((need & (BT_BUS_PCI | BT_BUS_AGP | BT_BUS_VLB | BT_BUS_MCA)) & m.bus);
}

QString
Hardware::busClass(const HwCard &c)
{
    if (c.flags & BT_BUS_AGP)
        return "agp";
    if (c.flags & BT_BUS_PCI)
        return "pci";
    if (c.flags & BT_BUS_VLB)
        return "vlb";
    if (c.flags & BT_BUS_MCA)
        return "mca";
    return "isa";
}

QString
Hardware::defaultHost(const HwCard &c) const
{
    /* Plain, well-tested boards first; then any machine that takes the card. */
    static const char *pref_pci[] = { "ax6bc", "p2bls", "p3bf", "ax59pro", nullptr };
    static const char *pref_vlb[] = { "px486p3", "486vipio2", "pb410a", nullptr };
    static const char *pref_isa[] = { "ax6bc", "px486p3", "ibmat", nullptr };
    const QString      cls        = busClass(c);
    const char       **pref       = ((cls == "pci") || (cls == "agp")) ? pref_pci : ((cls == "vlb") ? pref_vlb : pref_isa);

    for (int i = 0; pref[i]; i++) {
        const HwMachine *m = machine(pref[i]);
        if (m && m->avail && fits(c, *m) && !(m->flags & BT_MACHINE_VIDEO_ONLY))
            return m->id;
    }
    for (const HwMachine &m : machines)
        if (m.avail && fits(c, m) && !(m.flags & (BT_MACHINE_VIDEO | BT_MACHINE_VIDEO_ONLY)))
            return m.id;
    for (const HwMachine &m : machines)
        if (m.avail && fits(c, m) && !(m.flags & BT_MACHINE_VIDEO_ONLY))
            return m.id;
    return QString();
}

static QString
dirOf(const QString &rel)
{
    const int s = rel.lastIndexOf('/');
    return (s < 0) ? QString() : rel.left(s);
}

QVector<BtTarget>
Hardware::candidates(const bid_entry_t *e) const
{
    QVector<BtTarget> out;
    if ((e == nullptr) || !e->match[0])
        return out;

    QString text = QString::fromLocal8Bit(e->match);
    const int more = text.indexOf(" (+");
    if (more >= 0)
        text.truncate(more);
    const bool exact = (e->match_level == BID_MATCH_EXACT);
    QSet<QString> seen;

    for (const QString &item : text.split(", ", Qt::SkipEmptyParts)) {
        QString folder, file;
        if (exact) {
            file   = item.section(';', 0, 0);
            folder = dirOf(file);
        } else {
            folder = item;
        }
        const QString romFolder = "roms/" + folder;
        const QString romFile   = file.isEmpty() ? QString() : ("roms/" + file);

        auto score = [&](const QVector<HwBios> &bios) {
            int best = 0;
            for (const HwBios &b : bios)
                for (const QString &f : b.files) {
                    if (!romFile.isEmpty() && !f.compare(romFile, Qt::CaseInsensitive))
                        best = qMax(best, 3);
                    const QString d = dirOf(f);
                    if (!d.compare(romFolder, Qt::CaseInsensitive) || d.startsWith(romFolder + "/", Qt::CaseInsensitive))
                        best = qMax(best, exact ? 2 : 1);
                }
            return best;
        };

        if (folder.startsWith("machines/")) {
            if (!e->info || !e->info->is_system)
                continue;
            for (const HwMachine &m : machines) {
                const int s = score(m.bios);
                if (!s || seen.contains("M:" + m.id))
                    continue;
                seen.insert("M:" + m.id);
                BtTarget t;
                t.machine = m.id;
                t.score   = s;
                t.why     = QString("%1 -> %2").arg(bid_match_name(e->match_level), item);
                out.append(t);
            }
        } else if (folder.startsWith("video/")) {
            /* Cards of one ROM folder differ by bus (the ET4000/w32 ISA, VLB
               and PCI share one): a ROM with a PCI header goes to PCI/AGP
               cards first, one without to the others. */
            bool pcir = false;
            if (e->info)
                for (int k = 0; k < e->info->n_optroms; k++)
                    pcir |= !!e->info->optroms[k].has_pcir;
            for (const HwCard &c : cards) {
                const int s = score(c.bios);
                if (!s || seen.contains("V:" + c.id))
                    continue;
                seen.insert("V:" + c.id);
                BtTarget t;
                t.video = true;
                t.card  = c.id;
                t.score = s;
                t.fit   = (!!(c.flags & (BT_BUS_PCI | BT_BUS_AGP)) == pcir) ? 1 : 0;
                t.why   = QString("%1 -> %2").arg(bid_match_name(e->match_level), item);
                out.append(t);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const BtTarget &a, const BtTarget &b) {
        return (a.score != b.score) ? (a.score > b.score) : (a.fit > b.fit);
    });
    return out;
}

QString
Hardware::cpuFor(const HwMachine &m)
{
    static const char *pref[] = { "pentium2_deschutes", "pentium2_klamath", "celeron_mendocino", "pentium3_katmai",
                                  "pentium3_coppermine", "pentium4_willamette", "pentiumpro", "pentium_p54c",
                                  "pentium_p55c", "pentium_p5", "i486dx2", "i486dx", "i486sx", "am486dx2", "i386dx",
                                  "i386sx", "286", "8088", "8086", nullptr };
    for (int i = 0; pref[i]; i++)
        if (m.cpus.contains(pref[i]))
            return pref[i];
    return QString(); /* Beige's first */
}

quint32
Hardware::ramFor(const HwMachine &m, const QString &cpu)
{
    quint32 kb;
    if (cpu.isEmpty() || cpu.startsWith("pentium2") || cpu.startsWith("pentium3") || cpu.startsWith("pentium4")
        || cpu.startsWith("celeron") || (cpu == "pentiumpro") || (cpu == "pentium_p55c"))
        kb = 65536;
    else if (cpu.startsWith("pentium"))
        kb = 32768;
    else if (cpu.contains("486"))
        kb = 16384;
    else if (cpu.contains("386"))
        kb = 4096;
    else if (cpu == "286")
        kb = 1024;
    else
        kb = 640;
    if (m.ramMax && (kb > m.ramMax))
        kb = m.ramMax;
    if (kb < m.ramMin)
        kb = m.ramMin;
    return kb;
}

QString
Hardware::describe(const BtTarget &t) const
{
    if (!t.video) {
        const HwMachine *m = machine(t.machine);
        return m ? QString("%1 (%2)").arg(m->name, m->id) : t.machine;
    }
    const HwCard    *c = card(t.card);
    const HwMachine *m = machine(t.machine);
    return QString("%1 on %2").arg(c ? c->name : t.card, m ? m->name : (t.machine.isEmpty() ? "?" : t.machine));
}
