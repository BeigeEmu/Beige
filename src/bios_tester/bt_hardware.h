/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          BeigeBIOS: Beige's machines and video cards (from
 *          Beige.exe --list-hardware) and the boot targets of an image.
 */
#ifndef BT_HARDWARE_H
#define BT_HARDWARE_H

#include <QString>
#include <QStringList>
#include <QSet>
#include <QVector>

struct bid_entry_t;
struct bid_info_t;
struct bid_index_t;

/* Bus bits: MACHINE_BUS_* and DEVICE_* share them. */
enum : quint64 {
    BT_BUS_ISA   = 0x4,
    BT_BUS_ISA16 = 0x20,
    BT_BUS_MCA   = 0x80,
    BT_BUS_EISA  = 0x1000,
    BT_BUS_VLB   = 0x8000,
    BT_BUS_PCI   = 0x10000,
    BT_BUS_AGP   = 0x80000,
    BT_BUS_MASK  = BT_BUS_ISA | BT_BUS_ISA16 | BT_BUS_MCA | BT_BUS_EISA | BT_BUS_VLB | BT_BUS_PCI | BT_BUS_AGP
};
enum : quint64 {
    BT_MACHINE_VIDEO      = 0x4,  /* MACHINE_VIDEO */
    BT_MACHINE_VIDEO_ONLY = 0x10  /* MACHINE_VIDEO_ONLY */
};

struct HwBios {
    QString     internal; /* "*": the files the availability probe asked for */
    QString     name;
    QStringList files;    /* "roms/machines/..." */
};

struct HwMachine {
    QString         id, name, chipset, type, vidDevice;
    quint64         bus   = 0;
    quint64         flags = 0;
    uint            ramMin = 0, ramMax = 0;
    bool            avail = false;
    QVector<HwBios> bios;
    QStringList     cpus;    /* eligible CPU families, Beige's order */
    QStringList     vendors; /* BIOS vendors (Award, AMI...), default BIOS first */
    quint32         romSize = 0;  /* the default BIOS's image, from the ROM set index */
    QString         romChipset;   /* ... and the chipset its BIOS ID names ("i440BX-W977") */
};

struct HwCard {
    QString         id, name;
    quint64         flags = 0;
    bool            avail = false;
    QVector<HwBios> bios;
    QVector<quint32> pci;   /* vendor << 16 | device of its ROMs' PCI headers (ROM set index) */
    QVector<quint32> sizes; /* its ROM images' sizes (ROM set index) */
};

struct BtTarget {
    bool    video = false; /* a video BIOS: card on a host machine */
    QString machine;       /* the machine, or the video card's host */
    QString card;          /* video only */
    int     score = 0;     /* 3 the exact file, 2 its folder, 1 near match */
    int     fit   = 0;     /* video: 1 when the card's bus suits the image (PCI header or not) */
    int     level = 0;     /* BID_MATCH_*, or BT_LEVEL_MANUAL */
    int     rank  = 0;     /* same chipset: how much else agrees (vendor, Super I/O, flash size, CPU) */
    QString why;

    bool    valid() const { return !machine.isEmpty() && (!video || !card.isEmpty()); }
    QString key() const { return (video ? "V:" + card + "@" : "M:") + machine; }
    static BtTarget fromKey(const QString &k);
};

enum { BT_LEVEL_MANUAL = 100 };
QString btLevelName(int level);

class Hardware {
public:
    QVector<HwMachine> machines;
    QVector<HwCard>    cards;
    bool               automation = false; /* Beige.exe has the automation socket (POST codes, quit) */

    /* Read the list, from the cache when Beige.exe has not changed. */
    bool load(const QString &beigeExe, const QString &romPath, QString *err);
    bool loaded() const { return !machines.isEmpty(); }

    const HwMachine *machine(const QString &id) const;
    const HwCard    *card(const QString &id) const;
    static bool      fits(const HwCard &c, const HwMachine &m);
    static QString   busClass(const HwCard &c); /* "agp", "pci", "vlb", "mca", "isa" */

    /* Targets for an image, best first: its ROM-set matches, then for a
       system BIOS the machines of its chipset family, ranked; a video
       target's host is left empty (the window picks it). */
    QVector<BtTarget> candidates(const bid_entry_t *e) const;

    /* Each machine's default BIOS as the ROM set index knows it (size,
       BIOS ID chipset), for ranking same-chipset candidates. */
    void noteRomSet(const bid_index_t *idx);

    /* The default host for a card: a machine with the bus, its own BIOS
       present and no on-board video. */
    QString defaultHost(const HwCard &c) const;

    QString describe(const BtTarget &t) const;

    /* A CPU family to boot a machine with: a plain Intel part of the board's
       era where it takes one (Beige's own default is its first family, e.g. a
       Pentium Pro on Slot 1 boards, which many of their BIOSes reject). */
    static QString cpuFor(const HwMachine &m, const bid_info_t *in = nullptr);

    /* Memory in KB for that CPU family: 486 16 MB, Pentium 32 MB, Pentium MMX,
       Pentium Pro and later 64 MB, older parts less; always inside the
       machine's range (Beige's own default, 64 KB, is below most boards'). */
    static quint32 ramFor(const HwMachine &m, const QString &cpu);

private:
    bool parse(const QString &path);
    void chipTextCandidates(const bid_entry_t *e, bool pcir, QSet<QString> &seen, QVector<BtTarget> &out) const;
    void familyCandidates(const bid_info_t *in, const QString &family, QSet<QString> &seen,
                          QVector<BtTarget> &out) const;
};

#endif
