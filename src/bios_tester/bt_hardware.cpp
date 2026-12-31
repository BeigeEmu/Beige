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
#include <cstring>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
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
    t.why   = "chosen by hand";
    t.level = BT_LEVEL_MANUAL;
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
        } else if ((c[0] == "MV") && (c.size() >= 3)) {
            if (!ms.isEmpty() && (ms.last().id == c[1]))
                ms.last().vendors = c[2].split('|', Qt::SkipEmptyParts);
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
    if (e == nullptr)
        return out;

    const bid_info_t *in = e->info;
    const QString     family = (in && in->is_system) ? QString::fromLocal8Bit(in->chipset_family) : QString();
    QSet<QString>     seen;

    /* A same-chipset match from the index (an image in the ROM set with the
       same chipset text) is covered, and ranked, by the family below. */
    QString text = (family.size() && (e->match_level == BID_MATCH_CHIPSET)) ? QString() : QString::fromLocal8Bit(e->match);
    const int more = text.indexOf(" (+");
    if (more >= 0)
        text.truncate(more);
    const bool exact = (e->match_level == BID_MATCH_EXACT);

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
            bool found = false;
            for (const HwMachine &m : machines) {
                const int s = score(m.bios);
                if (!s)
                    continue;
                found = true;
                if (seen.contains("M:" + m.id))
                    continue;
                seen.insert("M:" + m.id);
                BtTarget t;
                t.machine = m.id;
                t.score   = s;
                t.level   = e->match_level;
                t.why     = QString("%1 -> %2").arg(bid_match_name(e->match_level), item);
                out.append(t);
            }
            if (found)
                continue;
            /* A ROM-set folder no machine loads from (other versions kept
               beside the board's: machines/pc1640/1987 8K, ami286_dells200,
               tx97e): the machine whose folder holds it, or whose name it
               carries. */
            const QString     base   = folder.section('/', 1, 1).toLower();
            const QStringList tokens = base.split('_', Qt::SkipEmptyParts);
            for (const HwMachine &m : machines) {
                bool parent = false;
                for (const HwBios &b : m.bios)
                    for (const QString &f : b.files)
                        parent |= romFolder.startsWith(dirOf(f) + "/", Qt::CaseInsensitive);
                bool named = false;
                for (const QString &tk : tokens)
                    named |= (tk == m.id) || ((m.id.size() >= 4) && tk.startsWith(m.id) && (tk.size() <= m.id.size() + 2));
                if (!(parent || named) || seen.contains("M:" + m.id))
                    continue;
                seen.insert("M:" + m.id);
                BtTarget t;
                t.machine = m.id;
                t.score   = 1;
                t.level   = BID_MATCH_BOARD;
                t.why     = QString("%1 -> %2, a ROM-set folder %3").arg(bid_match_name(e->match_level), item,
                                                                     parent ? "inside the machine's" : "named after the machine");
                out.append(t);
            }
        } else if (folder.startsWith("video/") && !(in && in->is_system)) {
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
                t.level = e->match_level;
                t.fit   = (!!(c.flags & (BT_BUS_PCI | BT_BUS_AGP)) == pcir) ? 1 : 0;
                t.why   = QString("%1 -> %2").arg(bid_match_name(e->match_level), item);
                out.append(t);
            }
        }
    }
    if (family.size())
        familyCandidates(in, family, seen, out);

    /* A video BIOS with a PCI header that matched no card exactly: the cards
       whose own ROMs carry the same PCI vendor:device, else the same vendor
       (another chip of the maker: an S3 Trio64V+ BIOS on a Trio64). */
    uint32_t pci = 0;
    if (in && !in->is_system)
        for (int r = 0; r < in->n_optroms; r++)
            if ((in->optroms[r].off == 0) && in->optroms[r].has_pcir && !strcmp(in->optroms[r].where, "image"))
                pci = ((uint32_t) in->optroms[r].pci_vendor << 16) | in->optroms[r].pci_device;
    const bool videoRom = in && !in->is_system && in->is_optrom;
    bool       pcir     = false;
    if (in)
        for (int k = 0; k < in->n_optroms; k++)
            pcir |= !!in->optroms[k].has_pcir;
    for (int pass = 0; (pass < 3) && pci && out.isEmpty(); pass++) {
        if (pass == 1) {
            /* between the PCI ID and the vendor: the chip the ROM's text names */
            chipTextCandidates(e, pcir, seen, out);
            continue;
        }
        {
            for (const HwCard &c : cards) {
                bool hit = false;
                for (quint32 p : c.pci)
                    hit |= pass ? ((p >> 16) == (pci >> 16)) : (p == pci);
                if (!hit || seen.contains("V:" + c.id))
                    continue;
                seen.insert("V:" + c.id);
                BtTarget t;
                t.video = true;
                t.card  = c.id;
                t.level = pass ? BID_MATCH_CHIPSET : BID_MATCH_PCI;
                t.fit   = !!(c.flags & (BT_BUS_PCI | BT_BUS_AGP));
                t.rank  = c.avail ? 0 : -10;
                t.why   = QString(pass ? "same PCI vendor %1 (card's ROM %2)" : "same PCI ID %1 (card's ROM %2)")
                            .arg(QString::number(pci >> 16, 16).rightJustified(4, '0') +
                                     (pass ? "" : ":" + QString::number(pci & 0xffff, 16).rightJustified(4, '0')),
                                 QString::number(c.pci[0], 16).rightJustified(8, '0'));
                out.append(t);
            }
        }
    }
    if (videoRom && !pci && out.isEmpty())
        chipTextCandidates(e, pcir, seen, out);

    std::stable_sort(out.begin(), out.end(), [](const BtTarget &a, const BtTarget &b) {
        if (a.score != b.score)
            return a.score > b.score;
        if (a.fit != b.fit)
            return a.fit > b.fit;
        return a.rank > b.rank;
    });
    return out;
}

/* The Super I/O (or southbridge) an Award BIOS ID names after the chipset
   ("i440BX-W977EF" -> W977EF, "694X-686A" -> 686A), in one spelling:
   W83977 and W977 alike, UMC8669 and 8669, ITE8671 and IT8671. */
static QString
superIo(const QString &chipset)
{
    const QStringList p = chipset.split(QRegularExpression("[-,>/ ]"), Qt::SkipEmptyParts);
    if (p.size() < 2)
        return QString();
    QString s = p[1].toUpper().remove(QRegularExpression("[^A-Z0-9]"));
    if (s.startsWith("W83"))
        s = "W" + s.mid(3);
    if (s.startsWith("UMC"))
        s = s.mid(3);
    if (s.startsWith("ITE"))
        s = "IT" + s.mid(3);
    if (s.startsWith("SMC"))
        s = s.mid(3);
    return s;
}

static bool
sameSuperIo(const QString &a, const QString &b)
{
    if ((a.size() < 3) || (b.size() < 3))
        return false;
    return a.startsWith(b) || b.startsWith(a);
}

/* Beige CPU families an image carries Intel microcode for, oldest first. */
static QStringList
microcodeFamilies(const bid_info_t *in)
{
    static const struct {
        int         fam, model;
        const char *names;
    } map[] = {
        { 5, 2, "pentium_p54c" },
        { 5, 4, "pentium_p55c" },
        { 6, 1, "pentiumpro,pentiumpro_512k,pentiumpro_1m" },
        { 6, 3, "pentium2_klamath,pentium2_od" },
        { 6, 5, "pentium2_deschutes,celeron_covington,pentium2_xeon,pentium2_xeon_512k,pentium2_xeon_2m" },
        { 6, 6, "celeron_mendocino" },
        { 6, 7, "pentium3_katmai,pentium3_xeon_512k,pentium3_xeon_1m,pentium3_xeon_2m" },
        { 6, 8, "pentium3_coppermine,pentium3_coppermine_slot1,celeron_coppermine" },
        { 6, 10, "pentium3_xeon_1m,pentium3_xeon_2m" },
        { 6, 11, "pentium3_tualatin,pentium3_tualatin_s,celeron_tualatin" },
        { 15, -1, "pentium4_willamette" },
    };
    QStringList out;
    if (in == nullptr)
        return out;
    for (const auto &m : map) {
        for (int i = 0; i < in->n_microcode; i++) {
            const uint32_t sig   = in->microcode[i].signature;
            const int      fam   = (sig >> 8) & 0xf;
            const int      model = (sig >> 4) & 0xf;
            if ((fam == m.fam) && ((m.model < 0) || (model == m.model))) {
                out.append(QString(m.names));
                break;
            }
        }
    }
    return out;
}

void
Hardware::familyCandidates(const bid_info_t *in, const QString &family, QSet<QString> &seen,
                           QVector<BtTarget> &out) const
{
    const QStringList fams   = family.split('|');
    const QString     vendor = QString::fromLocal8Bit(in->vendor);
    const QString     sio    = superIo(QString::fromLocal8Bit(in->chipset));
    const QStringList micro  = microcodeFamilies(in);

    for (const HwMachine &m : machines) {
        if (!fams.contains(m.chipset) || seen.contains("M:" + m.id))
            continue;
        seen.insert("M:" + m.id);

        BtTarget    t;
        QStringList agree;
        t.machine = m.id;
        t.level   = BID_MATCH_CHIPSET;
        if (vendor.size() && m.vendors.size() && m.vendors[0].startsWith(vendor, Qt::CaseInsensitive)) {
            t.rank += 3;
            agree << vendor;
        }
        if (sio.size() && sameSuperIo(sio, superIo(m.romChipset))) {
            t.rank += 3;
            agree << sio;
        }
        if (m.romSize && (m.romSize == in->size)) {
            t.rank += 2;
            agree << QString("%1K").arg(in->size / 1024);
        }
        /* CPU: the board takes a processor the BIOS has microcode for, and
           above all the newest one (Coppermine microcode: a board for it). */
        int took = 0;
        for (const QString &mc : micro)
            for (const QString &f : mc.split(','))
                if (m.cpus.contains(f)) {
                    took++;
                    break;
                }
        if (took) {
            t.rank += 1;
            bool newest = false;
            for (const QString &f : micro.last().split(','))
                newest |= m.cpus.contains(f);
            if (newest)
                t.rank += 1;
            agree << (newest ? "CPU" : "some CPUs");
        }
        if (!m.avail)
            t.rank -= 10; /* its own BIOS is missing: list it, last */
        t.why = QString("same chipset (%1, from %2)%3%4")
                    .arg(m.chipset, QString::fromLocal8Bit(in->chipset_from), agree.isEmpty() ? "" : ": ",
                         agree.join(", "));
        out.append(t);
    }
}

/* Video chips as their BIOSes name them, and as Beige's card names do
   (letters and digits only, upper case); the more specific first. */
static const struct {
    const char *rom, *card;
} chip_text[] = {
    { "ET4000W32P", "ET4000W32P" }, { "ET4000W32I", "ET4000W32I" }, { "ET4000W32", "ET4000W32" },
    { "ET4000", "ET4000AX" },       { "ET3000", "ET3000" },         { "ET2000", "ET2000" },
    { "PVGA1A", "PVGA1A" },         { "WD90C11", "WD90C11" },       { "WD90C30", "WD90C30" },
    { "WD90C31", "WD90C31" },       { "WD90C33", "WD90C33" },       { "OTI037", "OTI037" },
    { "OTI067", "OTI067" },         { "OTI077", "OTI077" },         { "OTI087", "OTI087" },
    { "TVGA8900", "TVGA8900" },     { "TVGA9000", "TVGA9000" },     { "TGUI9400", "TGUI9400" },
    { "TGUI9440", "TGUI9440" },     { "HT208", "HT208" },           { "HT209", "HT209" },
    { "HT216", "HT216" },           { "GD5401", "GD5401" },         { "GD5402", "GD5402" },
    { "GD5420", "GD5420" },         { "GD5422", "GD5422" },         { "GD5424", "GD5424" },
    { "GD5426", "GD5426" },         { "GD5428", "GD5428" },         { "GD5429", "GD5429" },
    { "GD5430", "GD5430" },         { "GD5434", "GD5434" },         { "68800", "MACH32" },
    { "MACH32", "MACH32" },         { "38800", "MACH8" },           { "MACH8", "MACH8" },
    { "28800", "28800" },           { "18800", "18800" },           { "VGAWONDER", "VGAWONDER" },
    { "EGAWONDER", "EGAWONDER" },   { "86C911", "86C911" },         { "86C924", "86C924" },
    { "86C928", "86C928" },         { "86C801", "86C801" },         { "86C805", "86C805" },
    { "82C450", "82C450" },         { "82C451", "82C451" },         { "82C452", "82C452" },
    { "65545", "65545" },           { "65548", "65548" },           { "77C22", "77C22" },
    { "RTG3105", "RTG3105" },       { "RTG3106", "RTG3106" },       { "VIDEOSEVEN", "VIDEO7" },
    { "VIDEO7", "VIDEO7" },
};

static QByteArray
squashText(const uint8_t *p, uint32_t n)
{
    QByteArray s;
    s.reserve(n);
    for (uint32_t i = 0; i < n; i++)
        if (isalnum(p[i]))
            s.append((char) toupper(p[i]));
    return s;
}

void
Hardware::chipTextCandidates(const bid_entry_t *e, bool pcir, QSet<QString> &seen, QVector<BtTarget> &out) const
{
    if (!e->data || !e->size)
        return;
    const QByteArray rom = squashText(e->data, e->size);
    for (const auto &ct : chip_text) {
        if (!rom.contains(ct.rom))
            continue;
        for (const HwCard &c : cards) {
            const QByteArray name = squashText((const uint8_t *) c.name.toLatin1().constData(), c.name.toLatin1().size());
            if (!name.contains(ct.card) || seen.contains("V:" + c.id))
                continue;
            seen.insert("V:" + c.id);
            BtTarget t;
            t.video = true;
            t.card  = c.id;
            t.level = BID_MATCH_PCI;
            t.fit   = (!!(c.flags & (BT_BUS_PCI | BT_BUS_AGP)) == pcir) ? 1 : 0;
            t.rank  = c.avail ? 0 : -10;
            t.why   = QString("same chip: the ROM's text names %1").arg(ct.rom);
            out.append(t);
        }
        if (!out.isEmpty())
            return;
    }

    /* Only the maker: its cards, as "may boot", those whose own ROM has the
       image's size first. */
    static const struct {
        const char *rom, *card;
    } maker[] = {
        { "TSENG", "TSENG" },       { "OAKVGA", "OAK" },        { "OAKTECHNOLOGY", "OAK" }, { "PARADISE", "PARADISE" },
        { "WESTERNDIGITAL", "PARADISE" }, { "TRIDENT", "TRIDENT" }, { "761295520", "ATI" },     { "CIRRUS", "CIRRUS" },
        { "HEADLAND", "HEADLAND" }, { "CHIPSANDTECH", "CHIPS" },  { "REALTEK", "REALTEK" },   { "S3INC", "S3" },
    };
    for (const auto &mk : maker) {
        if (!rom.contains(mk.rom))
            continue;
        for (const HwCard &c : cards) {
            const QByteArray name = squashText((const uint8_t *) c.name.toLatin1().constData(), c.name.toLatin1().size());
            if (!name.startsWith(mk.card) || seen.contains("V:" + c.id))
                continue;
            seen.insert("V:" + c.id);
            BtTarget t;
            t.video = true;
            t.card  = c.id;
            t.level = BID_MATCH_CHIPSET;
            t.fit   = (!!(c.flags & (BT_BUS_PCI | BT_BUS_AGP)) == pcir) ? 1 : 0;
            t.rank  = (c.avail ? 0 : -10) + (c.sizes.contains(e->size) ? 1 : 0);
            t.why   = QString("same maker: the ROM's text names %1%2")
                        .arg(mk.rom, c.sizes.contains(e->size) ? ", the card's ROM has its size" : "");
            out.append(t);
        }
        if (!out.isEmpty())
            return;
    }
}

void
Hardware::noteRomSet(const bid_index_t *idx)
{
    for (HwMachine &m : machines) {
        m.romSize = 0;
        m.romChipset.clear();
        for (const HwBios &b : m.bios) {
            for (const QString &f : b.files) {
                const QByteArray rel = (f.startsWith("roms/") ? f.mid(5) : f).toLocal8Bit();
                uint32_t         size = 0;
                char             cs[64] = "";
                if (bid_index_file(idx, rel.constData(), &size, nullptr, cs, sizeof(cs))) {
                    m.romSize    = size;
                    m.romChipset = QString::fromLocal8Bit(cs);
                    break;
                }
            }
            if (m.romSize)
                break; /* the default BIOS: the first that is there */
        }
    }
    for (HwCard &c : cards) {
        c.pci.clear();
        c.sizes.clear();
        for (const HwBios &b : c.bios)
            for (const QString &f : b.files) {
                const QByteArray rel = (f.startsWith("roms/") ? f.mid(5) : f).toLocal8Bit();
                uint32_t         pci = 0, size = 0;
                if (!bid_index_file(idx, rel.constData(), &size, &pci, nullptr, 0))
                    continue;
                if (pci && !c.pci.contains(pci))
                    c.pci.append(pci);
                if (size && !c.sizes.contains(size))
                    c.sizes.append(size);
            }
    }
}

QString
btLevelName(int level)
{
    return (level == BT_LEVEL_MANUAL) ? QString("manual") : QString(bid_match_name(level));
}

QString
Hardware::cpuFor(const HwMachine &m, const bid_info_t *in)
{
    static const char *pref[] = { "pentium2_deschutes", "pentium2_klamath", "celeron_mendocino", "pentium3_katmai",
                                  "pentium3_coppermine", "pentium4_willamette", "pentiumpro", "pentium_p54c",
                                  "pentium_p55c", "pentium_p5", "i486dx2", "i486dx", "i486sx", "am486dx2", "i386dx",
                                  "i386sx", "286", "8088", "8086", nullptr };
    /* One the BIOS carries microcode for first: without it many P6 BIOSes
       stop at POST or refuse the processor. */
    const QStringList micro = microcodeFamilies(in);
    for (int i = 0; pref[i]; i++)
        if (m.cpus.contains(pref[i]))
            for (const QString &mc : micro)
                if (mc.split(',').contains(pref[i]))
                    return pref[i];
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
