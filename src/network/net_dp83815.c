/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          Emulation of the DP83815/16 Network Interface Controller used in
 *          NETGEAR FA311/FA312 and etc.
 *
 * Authors: NexGenDriven,
 *
 *          Copyright 2026 NexGenDriven.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/dma.h>
#include <beige/pci.h>
#include <beige/random.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/net_wol.h>
#include <beige/nvr.h>
#include <beige/acpi.h>
#include <beige/plat_unused.h>
#include <beige/bswap.h>
#include <beige/nmc93cxx.h>

#define DP83815_VENDOR_ID      0x100B
#define DP83815_DEVICE_ID      0x0020
#define DP83815_IO_SIZE        0x100
#define DP83815_MMIO_SIZE      0x1000
#define DP83815_IO_BAR_MASK    0xFFFFFF00u
#define DP83815_MMIO_BAR_MASK  0xFFFFF000u
#define DP83815_MAX_FRAME      2048
#define DP83815_MAX_DESC_CHAIN 256

#ifdef ENABLE_DP83815_LOG
int dp83815_do_log = ENABLE_DP83815_LOG;

static void
dp83815_log(const char *fmt, ...)
{
    va_list ap;

    if (dp83815_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define dp83815_log(fmt, ...)
#endif

/* Operational register offsets */
enum {
    ChipCmd      = 0x00,
    ChipConfig   = 0x04,
    EECtrl       = 0x08,
    PCIBusCfg    = 0x0C,
    IntrStatus   = 0x10,
    IntrMask     = 0x14,
    IntrEnable   = 0x18,
    IntrHoldoff  = 0x1C,
    TxRingPtr    = 0x20,
    TxConfig     = 0x24,
    RxRingPtr    = 0x30,
    RxConfig     = 0x34,
    ClkRun       = 0x3C,
    WOLCmd       = 0x40,
    PauseCmd     = 0x44,
    RxFilterAddr = 0x48,
    RxFilterData = 0x4C,
    BootRomAddr  = 0x50,
    BootRomData  = 0x54,
    SiliconRev   = 0x58,
    StatsCtrl    = 0x5C,
    BMCR         = 0x80,
    BMSR         = 0x84,
    PHYIDR1      = 0x88,
    PHYIDR2      = 0x8C,
    ANAR         = 0x90,
    ANLPAR       = 0x94,
    ANER         = 0x98,
    ANNPTR       = 0x9C,
    PHYSTS       = 0xC0,
    MICR         = 0xC4,
    MISR         = 0xC8,
    FCSCR        = 0xD0,
    RECR         = 0xD4,
    PCSR         = 0xD8,
    PHYCR        = 0xE4,
    TBTSCR       = 0xE8,
};

#define PHY_REG(off) (((off) - 0x80) >> 2)

enum ChipCmd_bits {
    ChipReset = 0x100,
    SWIntr    = 0x80,
    RxReset   = 0x20,
    TxReset   = 0x10,
    RxOff     = 0x08,
    RxOn      = 0x04,
    TxOff     = 0x02,
    TxOn      = 0x01,
};

#define EEDI              0x00000001u
#define EEDO              0x00000002u
#define EECLK             0x00000004u
#define EECS              0x00000008u
#define PCI_EEPROM_RELOAD 0x00000004u

enum ChipConfig_bits {
    CfgPhyDis     = 0x200,
    CfgPhyRst     = 0x400,
    CfgExtPhy     = 0x1000,
    CfgAnegEnable = 0x2000,
    CfgAneg100    = 0x4000,
    CfgAnegFull   = 0x8000,
    CfgAnegDone   = 0x08000000,
    CfgFullDuplex = 0x20000000,
    CfgSpeed100   = 0x40000000,
    CfgLink       = 0x80000000,
};
#define CFG_RO_MASK    0xF8000000u /* LNKSTS, SPEED100, FDUP, POL, ANEG_DN */
#define CFG_ANEG_SEL   (CfgAnegEnable | CfgAneg100 | CfgAnegFull)
#define CFG_PAUSE_ADV  0x00010000u

enum IntrStatus_bits {
    IntrRxDone      = 0x0001,
    IntrRxIntr      = 0x0002, /* RXDESC */
    IntrRxErr       = 0x0004,
    IntrRxEarly     = 0x0008,
    IntrRxIdle      = 0x0010,
    IntrRxOverrun   = 0x0020,
    IntrTxDone      = 0x0040,
    IntrTxIntr      = 0x0080, /* TXDESC */
    IntrTxErr       = 0x0100,
    IntrTxIdle      = 0x0200,
    IntrTxUnderrun  = 0x0400,
    IntrSWInt       = 0x1000,
    IntrWOLPkt      = 0x2000,
    IntrLinkChange  = 0x4000,
    IntrHighBitsErr = 0x8000,
    IntrRxResetDone = 0x01000000,
    IntrTxResetDone = 0x02000000,
};

#define TXCFG_MLB 0x20000000u /* MAC loopback */

#define MII_BMCR_RESET        0x8000u
#define MII_BMCR_LOOPBACK     0x4000u
#define MII_BMCR_SPEEDSEL     0x2000u
#define MII_BMCR_AUTONEGEN    0x1000u
#define MII_BMCR_POWERDOWN    0x0800u
#define MII_BMCR_ISOLATE      0x0400u
#define MII_BMCR_RESTARTAN    0x0200u
#define MII_BMCR_DUPLEX       0x0100u
#define MII_BMSR_100BASE_T4   0x8000u
#define MII_BMSR_100BASE_TXF  0x4000u
#define MII_BMSR_100BASE_TXH  0x2000u
#define MII_BMSR_10BASE_TF    0x1000u
#define MII_BMSR_10BASE_TH    0x0800u
#define MII_BMSR_MFPRESUP     0x0040u
#define MII_BMSR_ANEGCOMPLETE 0x0020u
#define MII_BMSR_REMOTEFAULT  0x0010u
#define MII_BMSR_ANEGCAPABLE  0x0008u
#define MII_BMSR_LINKSTATUS   0x0004u
#define MII_BMSR_EXTCAP       0x0001u
#define MII_BMSR_CAPS         (MII_BMSR_100BASE_TXF | MII_BMSR_100BASE_TXH | MII_BMSR_10BASE_TF | \
                               MII_BMSR_10BASE_TH | MII_BMSR_MFPRESUP | MII_BMSR_ANEGCAPABLE | \
                               MII_BMSR_EXTCAP)
#define MII_ANAR_100FD        0x0100u
#define MII_ANAR_100HD        0x0080u
#define MII_ANAR_10FD         0x0040u
#define MII_ANAR_10HD         0x0020u

#define MII_PAUSE             0x0400u /* in ANAR and ANLPAR */
#define MICR_INTEN            0x0002u
#define MISR_MINT             0x8000u
#define MISR_MSK_LINK         0x4000u
#define MISR_MSK_ANC          0x0800u

#define PHYSTS_LINK           0x0001u
#define PHYSTS_SPEED10        0x0002u
#define PHYSTS_DUPLEX         0x0004u
#define PHYSTS_LOOPBACK       0x0008u
#define PHYSTS_ANEG_DONE      0x0010u

/* Descriptor fields */
#define DescOwn          0x80000000u
#define DescMore         0x40000000u
#define DescIntr         0x20000000u
#define DescNoCRC        0x10000000u
#define DescPktOK        0x08000000u
#define DescSizeMask     0x00000FFFu
#define DescRxDestShift  23
#define DescRxLoop       0x00020000u
#define DescStatusMask   0x07FF0000u

/* Receive filter control register */
#define RFCR_RFEN 0x80000000u
#define RFCR_AAB  0x40000000u
#define RFCR_AAM  0x20000000u
#define RFCR_AAU  0x10000000u
#define RFCR_APM  0x08000000u
#define RFCR_APAT_SHIFT 23 /* four bits, pattern 0 first */
#define RFCR_AARP 0x00400000u
#define RFCR_MHEN 0x00200000u
#define RFCR_UHEN 0x00100000u
/* Beige: in the receive filter's RAM, by word: pattern counts, SecureOn password */
#define RF_PCOUNT    0x03
#define RF_SOPAS     0x05
#define RFCR_DEFAULT 0xC8000000u /* RFEN | AAB | APM, as loaded from the EEPROM */

/* Beige: wake command/status. The status bit of each of the enables 0-8 is 22
   bits higher; a Magic Packet has its own pair. Reading clears the status. */
#define WCSR_WKPHY        0x00000001u
#define WCSR_WKUCP        0x00000002u
#define WCSR_WKMCP        0x00000004u
#define WCSR_WKBCP        0x00000008u
#define WCSR_WKARP        0x00000010u
#define WCSR_WKPAT_SHIFT  5
#define WCSR_WKMAG        0x00000200u
#define WCSR_MPSOE        0x00000400u
#define WCSR_ENABLES      0x000003FFu
#define WCSR_RW           0x000007FFu
#define WCSR_STATUS_SHIFT 22
#define WCSR_SOHACK       0x00100000u
#define WCSR_MPR          0x80000000u

/* Beige: pause control/status */
#define PCR_PSEN     0x80000000u
#define PCR_PS_MCAST 0x40000000u
#define PCR_PS_DA    0x20000000u
#define PCR_PS_ACT   0x00800000u
#define PCR_PS_RCVD  0x00400000u
#define PCR_PSNEG    0x00200000u
#define PCR_MLD_EN   0x00010000u
#define PCR_RW       (PCR_PSEN | PCR_PS_MCAST | PCR_PS_DA)

/* Beige: PCI power management */
#define PMCSR_STATE  0x0003u
#define PMCSR_PMEEN  0x0100u
#define PMCSR_PMESTS 0x8000u

struct dp83815_desc {
    uint32_t next_desc;
    uint32_t cmd_status;
    uint32_t addr;
    uint32_t software_use;
};

typedef struct dp83815_t {
    uint8_t       pci_conf[256];
    uint8_t       pci_slot;
    int           inst;
    uint8_t       irq_state;
    bar_t         pci_bar[2];
    uint32_t      io_base;
    bool          io_mapped;
    uint32_t      mmio_base;
    mem_mapping_t mmio_mapping;

    netcard_t *nic;
    uint8_t    mac[6];

    uint32_t chipconfig;
    uint32_t eectrl;
    uint32_t pci_bus_cfg;
    uint32_t intr_status;
    uint32_t intr_mask;
    uint32_t intr_enable;
    uint32_t intr_holdoff;
    uint32_t tx_ring_ptr;
    uint32_t tx_config;
    uint32_t rx_ring_ptr;
    uint32_t rx_config;
    uint32_t clk_run;
    uint32_t wol_cmd;
    uint32_t pause_cmd;
    uint32_t mib_ctrl;
    uint32_t rfcr;
    uint16_t rf_ram[0x200]; /* receive filter RAM, 16 bits per word, byte address >> 1 */
    uint8_t  rf_mask[0x200]; /* Beige: two mask bits per word: set = byte not compared */
    uint32_t silicon_rev;
    uint16_t mii_regs[0x20];

    nmc93cxx_eeprom_t *eeprom;
    uint16_t           eeprom_words[64];

    bool tx_enabled;
    bool tx_active;
    bool tx_cur_done; /* "CTDD": current Tx descriptor is done, follow its link next */
    bool rx_enabled;
    bool rx_active;
    bool rx_cur_done; /* "CRDD": current Rx descriptor is done, follow its link next */

    uint16_t pmcsr;        /* Beige: PCI power management control/status */
    bool     pause_rcvd;   /* Beige: the pause under way came from a frame */
    uint32_t wake_len;     /* Beige: the packet that woke the machine, kept in the FIFO */
    uint32_t wake_dest;
    uint8_t  wake_pkt[DP83815_MAX_FRAME];

    bool net_link_up; /* what the Beige network layer says */
    bool phy_link_up; /* what the emulated PHY reports */

    uint32_t tx_pkt_len;
    uint8_t  tx_pkt[DP83815_MAX_FRAME];
} dp83815_t;

static void dp83815_update_irq(dp83815_t *dev);
static void dp83815_tx_run(dp83815_t *dev);

static void
dp83815_update_irq(dp83815_t *dev)
{
    uint32_t intr_status = dev->intr_status;

    if (intr_status & 0x03FF0000) /* bits 16-25 set */
        intr_status |= IntrHighBitsErr;

    /* Beige: no interrupts in D1-D3. */
    if ((intr_status & dev->intr_mask) && (dev->intr_enable & 1) && !(dev->pmcsr & PMCSR_STATE))
        pci_set_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
    else
        pci_clear_irq(dev->pci_slot, PCI_INTA, &dev->irq_state);
}

/* Beige: wake on LAN (data sheet, "Power Management and Wake-On-LAN"). A wake-up
   event sets PME Status and the ISR's PME bit in every power state; PME# is
   asserted while PME Enable is set too, and reaches the board's ACPI as the
   general-purpose input, as the other cards' does. */
static void
dp83815_pme_event(dp83815_t *dev, uint32_t wcsr_status)
{
    dev->wol_cmd |= wcsr_status;
    dev->pmcsr |= PMCSR_PMESTS;
    dev->intr_status |= IntrWOLPkt;
    if (dev->pmcsr & PMCSR_PMEEN) {
        dp83815_log("DP83815: PME#, WCSR %08X\n", dev->wol_cmd);
        acpi_gpe_event(ACPI_GPE_GPI);
    }
}

/* This chip wakes from D0 as well, if a wake-up condition is set. */
static void
dp83815_wake_armed(dp83815_t *dev)
{
    if (dev->nic)
        network_set_wake(dev->nic, (dev->pmcsr & PMCSR_PMEEN) &&
                                   ((dev->pmcsr & PMCSR_STATE) || (dev->wol_cmd & WCSR_ENABLES)));
}

/* PME Status (cleared by writing 1) and PME Enable, in PMCSR and in CCSR. */
static void
dp83815_pme_write(dp83815_t *dev, uint16_t val)
{
    const uint16_t old = dev->pmcsr;

    dev->pmcsr = (old & ~(PMCSR_PMEEN | (val & PMCSR_PMESTS))) | (val & PMCSR_PMEEN);
    dp83815_wake_armed(dev);
    /* Enabled with an event still pending: PME# is asserted now. */
    if (!(old & PMCSR_PMEEN) && ((dev->pmcsr & (PMCSR_PMEEN | PMCSR_PMESTS)) == (PMCSR_PMEEN | PMCSR_PMESTS)))
        acpi_gpe_event(ACPI_GPE_GPI);
}

/* PHY */
static void
dp83815_update_phy_state(dp83815_t *dev, bool notify)
{
    uint16_t bmcr = dev->mii_regs[0];
    uint16_t bmsr = dev->mii_regs[1];
    bool     link = dev->net_link_up;
    bool     aneg = (bmcr & MII_BMCR_AUTONEGEN) != 0;
    bool     speed100;
    bool     full;
    uint16_t phy_sts = 0;
    uint32_t cfg;

    if (bmcr & MII_BMCR_POWERDOWN)
        link = false;

    if (aneg) {
        uint16_t common = dev->mii_regs[4] & dev->mii_regs[5];

        if (common & MII_ANAR_100FD) {
            speed100 = true;
            full     = true;
        } else if (common & MII_ANAR_100HD) {
            speed100 = true;
            full     = false;
        } else if (common & MII_ANAR_10FD) {
            speed100 = false;
            full     = true;
        } else {
            speed100 = false;
            full     = false;
        }
    } else {
        /* BMCR speed/duplex bits only matter when auto-negotiation is off. */
        speed100 = (bmcr & MII_BMCR_SPEEDSEL) != 0;
        full     = (bmcr & MII_BMCR_DUPLEX) != 0;
    }

    bmsr &= ~(MII_BMSR_ANEGCOMPLETE | MII_BMSR_LINKSTATUS);
    if (link) {
        bmsr |= MII_BMSR_LINKSTATUS;
        if (aneg)
            bmsr |= MII_BMSR_ANEGCOMPLETE;
    }
    dev->mii_regs[1] = bmsr;

    if (link)
        phy_sts |= PHYSTS_LINK;
    if (!speed100)
        phy_sts |= PHYSTS_SPEED10;
    if (full)
        phy_sts |= PHYSTS_DUPLEX;
    if (bmcr & MII_BMCR_LOOPBACK)
        phy_sts |= PHYSTS_LOOPBACK;
    if (link && aneg)
        phy_sts |= PHYSTS_ANEG_DONE;
    dev->mii_regs[PHY_REG(PHYSTS)] = phy_sts;

    cfg = dev->chipconfig & ~CFG_RO_MASK;
    if (link)
        cfg |= CfgLink;
    if (speed100)
        cfg |= CfgSpeed100;
    if (full)
        cfg |= CfgFullDuplex;
    if (link && aneg)
        cfg |= CfgAnegDone;
    dev->chipconfig = cfg;

    if (dev->phy_link_up != link) {
        dev->phy_link_up = link;
        dp83815_log("DP83815: link is now %s\n", link ? "UP" : "DOWN");
        if (notify) {
            uint16_t *misr = &dev->mii_regs[PHY_REG(MISR)];

            dev->intr_status |= IntrLinkChange;
            /* Beige: the PHY's interrupt, for a link change or the end of the
               auto-negotiation, can wake the machine. */
            if ((dev->mii_regs[PHY_REG(MICR)] & MICR_INTEN) &&
                (!(*misr & MISR_MSK_LINK) || (link && aneg && !(*misr & MISR_MSK_ANC)))) {
                *misr |= MISR_MINT;
                if ((dev->wol_cmd & WCSR_WKPHY) && (dev->rfcr & RFCR_RFEN))
                    dp83815_pme_event(dev, WCSR_WKPHY << WCSR_STATUS_SHIFT);
            }
        }
    }

    if (dev->nic)
        dev->nic->byte_period = speed100 ? NET_PERIOD_100M : NET_PERIOD_10M;

    if (notify)
        dp83815_update_irq(dev);
}

static void
dp83815_phy_reset(dp83815_t *dev)
{
    memset(dev->mii_regs, 0, sizeof(dev->mii_regs));

    dev->mii_regs[0] = MII_BMCR_AUTONEGEN | MII_BMCR_SPEEDSEL | MII_BMCR_DUPLEX;
    dev->mii_regs[1] = MII_BMSR_CAPS;
    dev->mii_regs[2] = 0x2000;
    dev->mii_regs[3] = 0x5C21;
    dev->mii_regs[4] = 0x05E1;
    dev->mii_regs[5] = 0x45E1;
    dev->mii_regs[6] = 0x0001;

    dp83815_update_phy_state(dev, false);
}

/* EEPROM */
static uint16_t
dp83815_mac_word(const uint8_t *mac, int index)
{
    return ((uint16_t) mac[index + 1] << 8) | ((uint16_t) mac[index]);
}

/* MAC words are bit-serial encoded across consecutive EEPROM words */
static uint16_t
dp83815_encode_mac_word(uint16_t mac_word, uint16_t next_mac_word)
{
    uint16_t encoded = next_mac_word & 1;

    for (int bit = 1; bit < 16; bit++) {
        if (mac_word & (1u << bit))
            encoded |= (uint16_t) (1u << (16 - bit));
    }

    return encoded;
}

static void
dp83815_eeprom_get_mac(const uint16_t *eeprom, int first, uint8_t *mac)
{
    uint64_t bits = (uint64_t) (eeprom[first] & 1);

    for (int j = 0; j < 16; j++) {
        if (eeprom[first + 1] & (1u << (15 - j)))
            bits |= 1ULL << (1 + j);
        if (eeprom[first + 2] & (1u << (15 - j)))
            bits |= 1ULL << (17 + j);
        if ((j < 15) && (eeprom[first + 3] & (1u << (15 - j))))
            bits |= 1ULL << (33 + j);
    }

    for (int i = 0; i < 6; i++)
        mac[i] = (uint8_t) (bits >> (8 * i));
}

static uint8_t
dp83815_eeprom_checksum(const uint16_t *eeprom)
{
    uint32_t sum = 0;

    for (int i = 0; i < 11; i++)
        sum += (eeprom[i] >> 8) + (eeprom[i] & 0xFF);

    sum += 0x55;

    return (uint8_t) (0 - (uint8_t) sum);
}

static void
dp83815_build_eeprom(dp83815_t *dev)
{
    memset(dev->eeprom_words, 0, sizeof(dev->eeprom_words));

    dev->eeprom_words[0x00] = 0xD008;
    dev->eeprom_words[0x01] = 0x0400;
    dev->eeprom_words[0x02] = 0x2CD0;
    dev->eeprom_words[0x03] = 0xCF82;
    dev->eeprom_words[0x04] = 0x0000;
    dev->eeprom_words[0x05] = 0x0000;
    dev->eeprom_words[0x06] = dp83815_mac_word(dev->mac, 0) & 1;
    dev->eeprom_words[0x07] = dp83815_encode_mac_word(dp83815_mac_word(dev->mac, 0),
                                                       dp83815_mac_word(dev->mac, 2));
    dev->eeprom_words[0x08] = dp83815_encode_mac_word(dp83815_mac_word(dev->mac, 2),
                                                       dp83815_mac_word(dev->mac, 4));
    dev->eeprom_words[0x09] = dp83815_encode_mac_word(dp83815_mac_word(dev->mac, 4), 0);
    dev->eeprom_words[0x0A] = 0xA098;

    dev->eeprom_words[0x0B] = ((uint16_t) dp83815_eeprom_checksum(dev->eeprom_words) << 8) | 0x0055;
}

/* Beige: whether the EEPROM is there, with a good checksum. */
static bool
dp83815_eeprom_valid(const dp83815_t *dev)
{
    const uint16_t *eeprom = dev->eeprom ? nmc93cxx_eeprom_data(dev->eeprom) : NULL;

    return eeprom && (eeprom[0x0B] == (((uint16_t) dp83815_eeprom_checksum(eeprom) << 8) | 0x0055));
}

/* Beige: count bits from bit top of the word down, the first one the lowest. */
static uint32_t
dp83815_eeprom_bits(uint16_t word, int top, int count)
{
    uint32_t ret = 0;

    for (int i = 0; i < count; i++)
        ret |= (uint32_t) ((word >> (top - i)) & 1) << i;
    return ret;
}

/* Emulates the "EEPROM auto-load": PMATCH, RFCR defaults and CFG defaults */
static void
dp83815_eeprom_reload(dp83815_t *dev)
{
    uint8_t mac[6];

    memcpy(mac, dev->mac, 6);
    if (dev->eeprom)
        dp83815_eeprom_get_mac(nmc93cxx_eeprom_data(dev->eeprom), 6, mac);

    for (int i = 0; i < 3; i++)
        dev->rf_ram[i] = dp83815_mac_word(mac, i * 2);

    dev->rfcr       = RFCR_DEFAULT;
    dev->chipconfig = (dev->chipconfig & CFG_RO_MASK) | CFG_ANEG_SEL | CFG_PAUSE_ADV;

    /* Beige: the rest of the EEPROM map: CFG, the SecureOn password, the
       wake-up conditions and RFCR. Each field has its lowest bit first. */
    if (dp83815_eeprom_valid(dev)) {
        const uint16_t *eeprom = nmc93cxx_eeprom_data(dev->eeprom);

        dev->chipconfig = (dev->chipconfig & CFG_RO_MASK) |
                          (dp83815_eeprom_bits(eeprom[3], 11, 4) << 13) |
                          (dp83815_eeprom_bits(eeprom[3], 7, 6) << 18);
        dev->wol_cmd = (eeprom[9] & 1) | (dp83815_eeprom_bits(eeprom[10], 15, 4) << 1) |
                       (dp83815_eeprom_bits(eeprom[10], 11, 2) << 9);
        dev->rfcr = (dp83815_eeprom_bits(eeprom[10], 9, 1) << 20) |
                    (dp83815_eeprom_bits(eeprom[10], 8, 1) << 22) |
                    (dp83815_eeprom_bits(eeprom[10], 7, 5) << 27);
        /* The password is stored as the address is, three words before it. */
        dp83815_eeprom_get_mac(eeprom, 3, mac);
        for (int i = 0; i < 3; i++)
            dev->rf_ram[RF_SOPAS + i] = dp83815_mac_word(mac, i * 2);
    }
    dp83815_update_phy_state(dev, false);
}

/* Reset */
static void
dp83815_soft_reset(dp83815_t *dev)
{
    dev->tx_enabled = false;
    dev->tx_active  = false;
    dev->tx_cur_done = false;
    dev->rx_enabled = false;
    dev->rx_active  = false;
    dev->rx_cur_done = false;
    dev->tx_pkt_len = 0;

    dev->eectrl       = 0;
    dev->pci_bus_cfg  = 0;
    dev->intr_status  = IntrRxResetDone | IntrTxResetDone;
    dev->intr_mask    = 0;
    dev->intr_enable  = 0;
    dev->intr_holdoff = 0;
    dev->tx_ring_ptr  = 0;
    dev->tx_config    = 0;
    dev->rx_ring_ptr  = 0;
    dev->rx_config    = 0;
    dev->clk_run      = 0;
    dev->wol_cmd      = 0;
    dev->pause_cmd    = 0;
    dev->mib_ctrl     = 0;
    dev->rfcr         = RFCR_DEFAULT;
    dev->pause_rcvd   = false;
    dev->wake_len     = 0;
    if (dev->nic)
        network_tx_pause(dev->nic, 0);

    dp83815_wake_armed(dev);
    dp83815_update_phy_state(dev, false);
    dp83815_update_irq(dev);
}

static void
dp83815_hard_reset(dp83815_t *dev)
{
    memset(dev->rf_ram, 0, sizeof(dev->rf_ram));
    memset(dev->rf_mask, 0, sizeof(dev->rf_mask));
    dev->chipconfig = CFG_ANEG_SEL;
    dp83815_phy_reset(dev);
    dp83815_soft_reset(dev);
    dp83815_eeprom_reload(dev);
}

/* Receive filter */
static uint32_t
dp83815_crc32_fcs(const uint8_t *buf, uint32_t size)
{
    uint32_t crc = 0xFFFFFFFFu;

    for (uint32_t i = 0; i < size; i++) {
        crc ^= buf[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

/* Big-endian CRC, used to index the 512-bit multicast/unicast hash table */
static uint32_t
dp83815_crc32_be(const uint8_t *buf, uint32_t size)
{
    uint32_t crc = 0xFFFFFFFFu;

    for (uint32_t i = 0; i < size; i++) {
        uint8_t c = buf[i];

        for (int bit = 0; bit < 8; bit++) {
            if (((crc >> 31) ^ c) & 1)
                crc = (crc << 1) ^ 0x04C11DB7u;
            else
                crc <<= 1;
            c >>= 1;
        }
    }

    return crc;
}

static bool
dp83815_pmatch_hit(const dp83815_t *dev, const uint8_t *da)
{
    for (int i = 0; i < 3; i++) {
        if (da[i * 2] != (dev->rf_ram[i] & 0xFF) || da[i * 2 + 1] != (dev->rf_ram[i] >> 8))
            return false;
    }

    return true;
}

static bool
dp83815_hash_hit(const dp83815_t *dev, const uint8_t *da)
{
    uint32_t idx   = (dp83815_crc32_be(da, 6) >> 23) & 0x1FF;
    uint32_t baddr = 0x200 + (idx >> 3);
    uint16_t word  = dev->rf_ram[baddr >> 1];

    return ((word >> (((baddr & 1) * 8) + (idx & 7))) & 1) != 0;
}

/* Beige: whether the frame's first bytes match pattern buffer n. Buffers 0 and 1
   (64 bytes) and 2 and 3 (128 bytes) take turns, word by word. Whole words are
   compared: Windows' driver writes one more than the number of bytes. */
static bool
dp83815_pattern_hit(const dp83815_t *dev, int n, const uint8_t *buf, int size)
{
    const int count = (dev->rf_ram[RF_PCOUNT + (n >> 1)] >> ((n & 1) * 8)) & 0xFE;
    const int first = ((n < 2) ? 0x140 : 0x180) + (n & 1);

    if ((count < 2) || (count > ((n < 2) ? 64 : 128)))
        return false;
    for (int i = 0; i < count; i++) {
        const int word = first + ((i >> 1) * 2);

        if (dev->rf_mask[word] & (1 << (i & 1)))
            continue;
        if ((i >= size) || (buf[i] != ((dev->rf_ram[word] >> ((i & 1) * 8)) & 0xFF)))
            return false;
    }
    return true;
}

static bool
dp83815_is_arp(const uint8_t *buf)
{
    return (buf[12] == 0x08) && (buf[13] == 0x06);
}

/* Returns the DEST class: 0 = rejected, 1 = unicast match, 2 = multicast, 3 = broadcast. */
static uint32_t
dp83815_rx_filter_da(const dp83815_t *dev, const uint8_t *da)
{
    uint32_t rfcr     = dev->rfcr;
    bool     is_bcast = (da[0] & da[1] & da[2] & da[3] & da[4] & da[5]) == 0xFF;
    bool     is_mcast = ((da[0] & 1) != 0) && !is_bcast;

    if (!(rfcr & RFCR_RFEN)) {
        if (is_bcast)
            return 3;
        if (!is_mcast && dp83815_pmatch_hit(dev, da))
            return 1;
        return 0;
    }

    if (is_bcast) {
        if (rfcr & (RFCR_AAB | RFCR_AAM))
            return 3;
        if ((rfcr & RFCR_MHEN) && dp83815_hash_hit(dev, da))
            return 3;
        return 0;
    }

    if (is_mcast) {
        if (rfcr & RFCR_AAM)
            return 2;
        if ((rfcr & RFCR_MHEN) && dp83815_hash_hit(dev, da))
            return 2;
        return 0;
    }

    if (rfcr & RFCR_AAU)
        return 1;
    if ((rfcr & RFCR_APM) && dp83815_pmatch_hit(dev, da))
        return 1;
    if ((rfcr & RFCR_UHEN) && dp83815_hash_hit(dev, da))
        return 1;

    return 0;
}

/* Beige: the whole frame: ARP and the pattern buffers accept any address. */
static uint32_t
dp83815_rx_filter(const dp83815_t *dev, const uint8_t *buf, int size)
{
    uint32_t dest = dp83815_rx_filter_da(dev, buf);
    bool     hit  = false;

    if (dest || !(dev->rfcr & RFCR_RFEN))
        return dest;

    if ((dev->rfcr & RFCR_AARP) && dp83815_is_arp(buf))
        hit = true;
    for (int n = 0; !hit && (n < 4); n++)
        hit = ((dev->rfcr >> (RFCR_APAT_SHIFT + n)) & 1) && dp83815_pattern_hit(dev, n, buf, size);
    if (!hit)
        return 0;
    return !(buf[0] & 1) ? 1 : ((buf[0] & buf[1] & buf[2] & buf[3] & buf[4] & buf[5]) == 0xFF) ? 3 : 2;
}

/* Beige: a frame that passed the receive filter: true if it is a wake-up event. */
static bool
dp83815_wake_frame(dp83815_t *dev, const uint8_t *buf, int size, uint32_t dest)
{
    uint32_t hit = (dest == 1) ? WCSR_WKUCP : (dest == 2) ? WCSR_WKMCP : WCSR_WKBCP;
    uint32_t status;

    if (dp83815_is_arp(buf))
        hit |= WCSR_WKARP;
    for (int n = 0; n < 4; n++) {
        const uint32_t bit = 1u << (WCSR_WKPAT_SHIFT + n);

        if ((dev->wol_cmd & bit) && dp83815_pattern_hit(dev, n, buf, size))
            hit |= bit;
    }
    status = (hit & dev->wol_cmd) << WCSR_STATUS_SHIFT;

    if (dev->wol_cmd & WCSR_WKMAG) {
        uint8_t mac[6];
        uint8_t password[6];
        int     magic;

        for (int i = 0; i < 6; i++) {
            mac[i]      = dev->rf_ram[i >> 1] >> ((i & 1) * 8);
            password[i] = dev->rf_ram[RF_SOPAS + (i >> 1)] >> ((i & 1) * 8);
        }
        magic = net_magic_packet_password(buf, size, mac, password);
        if (magic && !(dev->wol_cmd & WCSR_MPSOE))
            magic = NET_MAGIC_PASSWORD;
        if (magic == NET_MAGIC_PASSWORD)
            status |= WCSR_MPR;
        else if (magic)
            dev->wol_cmd |= WCSR_SOHACK; /* a wrong password does not wake */
    }

    if (!status)
        return false;
    dp83815_pme_event(dev, status);
    dp83815_update_irq(dev);
    return true;
}

/* Beige: 802.3x flow control: received PAUSE frames stop the transmitter. The
   chip never sends any (it has no such function). */
static bool
dp83815_pause_negotiated(const dp83815_t *dev)
{
    return dev->phy_link_up && (dev->chipconfig & CFG_PAUSE_ADV) && (dev->chipconfig & CfgFullDuplex) &&
           (dev->mii_regs[0] & MII_BMCR_AUTONEGEN) && (dev->mii_regs[4] & dev->mii_regs[5] & MII_PAUSE);
}

static bool
dp83815_pause_frame(dp83815_t *dev, const uint8_t *buf, int size)
{
    uint8_t mac[6];
    int     quanta;

    if (!(dev->pause_cmd & PCR_PSEN) && !dp83815_pause_negotiated(dev))
        return false;
    if (!(dev->pause_cmd & ((buf[0] & 1) ? PCR_PS_MCAST : PCR_PS_DA)))
        return false;
    for (int i = 0; i < 6; i++)
        mac[i] = dev->rf_ram[i >> 1] >> ((i & 1) * 8);
    quanta = net_pause_time(buf, size, mac);
    if (quanta < 0)
        return false;
    dev->pause_rcvd = quanta != 0;
    if (dev->nic)
        network_tx_pause(dev->nic, quanta);
    return true;
}

static uint32_t
dp83815_pause_read(const dp83815_t *dev)
{
    uint32_t ret = dev->pause_cmd;

    if (dp83815_pause_negotiated(dev))
        ret |= PCR_PSNEG;
    if (dev->nic && (dev->nic->tx_pause > 0.0)) {
        double count = dev->nic->tx_pause / (64.0 * dev->nic->byte_period);

        ret |= PCR_PS_ACT | (dev->pause_rcvd ? PCR_PS_RCVD : 0);
        ret |= (count >= 65535.0) ? 0xFFFF : (uint32_t) count;
    }
    return ret;
}

static void
dp83815_pause_write(dp83815_t *dev, uint32_t val)
{
    const bool active = dev->nic && (dev->nic->tx_pause > 0.0);

    if ((dev->pause_cmd & PCR_PSEN) && !(val & PCR_PSEN) && active)
        network_tx_pause(dev->nic, 0);
    else if ((val & PCR_MLD_EN) && !active && dev->nic) {
        dev->pause_rcvd = false;
        network_tx_pause(dev->nic, val & 0xFFFF);
    }
    dev->pause_cmd = val & PCR_RW;
}

/* Receive path */
static void
dp83815_rx_idle(dp83815_t *dev)
{
    if (dev->rx_active) {
        dev->rx_active = false;
        dev->intr_status |= IntrRxIdle;
    }
    dp83815_update_irq(dev);
}

static bool
dp83815_rx_advance(dp83815_t *dev)
{
    struct dp83815_desc desc;
    uint32_t            link;

    if (!dev->rx_ring_ptr)
        return false;

    dma_bm_read(dev->rx_ring_ptr, (uint8_t *) &desc, sizeof(desc), 4);
    link = le32_to_cpu(desc.next_desc);
    if (!link)
        return false;

    dev->rx_ring_ptr = link;
    dev->rx_cur_done = false;
    return true;
}

static int
dp83815_rx_frame(dp83815_t *dev, const uint8_t *buf, int size, uint32_t dest, bool loopback)
{
    uint8_t  frame[DP83815_MAX_FRAME + 8];
    uint32_t len;
    uint32_t total;
    uint32_t off   = 0;
    uint32_t chain = 0;
    uint32_t crc;

    if (!dev->rx_enabled)
        return 1;
    if (size < 14)
        return 1;

    len = (uint32_t) size;
    if (len > DP83815_MAX_FRAME - 4)
        len = DP83815_MAX_FRAME - 4;
    memcpy(frame, buf, len);

    if (len < 60) {
        memset(frame + len, 0, 60 - len);
        len = 60;
    }

    crc = cpu_to_le32(dp83815_crc32_fcs(frame, len));
    memcpy(frame + len, &crc, sizeof(crc));
    total = len + 4;

    if (dev->rx_cur_done) {
        if (!dp83815_rx_advance(dev)) {
            dp83815_rx_idle(dev);
            return 1;
        }
    }

    while (off < total) {
        struct dp83815_desc desc;
        uint32_t            cmd;
        uint32_t            buf_len;
        uint32_t            chunk;
        uint32_t            status;
        uint32_t            link;
        bool                last;

        if ((++chain > DP83815_MAX_DESC_CHAIN) || !dev->rx_ring_ptr) {
            dp83815_rx_idle(dev);
            return 1;
        }

        dma_bm_read(dev->rx_ring_ptr, (uint8_t *) &desc, sizeof(desc), 4);
        cmd     = le32_to_cpu(desc.cmd_status);
        buf_len = cmd & DescSizeMask;

        if ((cmd & DescOwn) || (buf_len == 0)) {
            dp83815_log("DP83815: RX out of descriptors (desc=%08X cmd=%08X)\n",
                        dev->rx_ring_ptr, cmd);
            dp83815_rx_idle(dev);
            return 1;
        }

        chunk = total - off;
        if (chunk > buf_len)
            chunk = buf_len;

        dma_bm_write(le32_to_cpu(desc.addr), frame + off, chunk, 4);
        off += chunk;
        last = (off >= total);

        status = (cmd & DescIntr) | DescOwn | chunk;
        if (last) {
            status |= DescPktOK | (dest << DescRxDestShift);
            if (loopback)
                status |= DescRxLoop;
        } else
            status |= DescMore;

        desc.cmd_status = cpu_to_le32(status);
        dma_bm_write(dev->rx_ring_ptr + 4, (uint8_t *) &desc.cmd_status, 4, 4);

        dev->rx_active = true;
        if (cmd & DescIntr)
            dev->intr_status |= IntrRxIntr;

        link = le32_to_cpu(desc.next_desc);
        if (link)
            dev->rx_ring_ptr = link;
        else {
            dev->rx_cur_done = true;
            if (!last) {
                dp83815_rx_idle(dev);
                return 1;
            }
        }
    }

    dev->intr_status |= IntrRxDone;
    if (dev->rx_cur_done)
        dp83815_rx_idle(dev);
    dp83815_update_irq(dev);

    return 1;
}

static int
dp83815_receive(void *priv, uint8_t *buf, int size)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   dest;

    if (!dev->rx_enabled || !dev->phy_link_up || (size < 14))
        return 1;
    /* Beige: without PME the PHY is off in D3. */
    if (((dev->pmcsr & PMCSR_STATE) == 3) && !(dev->pmcsr & PMCSR_PMEEN))
        return 1;

    if (!(dev->pmcsr & PMCSR_STATE) && dp83815_pause_frame(dev, buf, size))
        return 1;

    dest = dp83815_rx_filter(dev, buf, size);
    if (!dest) {
        dp83815_log("DP83815: RX filter rejected %02X:%02X:%02X:%02X:%02X:%02X\n",
                    buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]);
        return 1;
    }

    /* Beige: while PME is enabled, in D0 too, only wake-up packets get in. The
       first one stays in the FIFO until the driver has set up the receiver:
       there is no DMA in D1-D3, or while the descriptor pointer is null. */
    if ((dev->pmcsr & (PMCSR_PMEEN | PMCSR_STATE)) || (dev->wol_cmd & WCSR_ENABLES)) {
        const bool wake = dp83815_wake_frame(dev, buf, size, dest);

        if (wake && !dev->wake_len && ((dev->pmcsr & PMCSR_STATE) || !dev->rx_ring_ptr)) {
            dev->wake_len  = (size > DP83815_MAX_FRAME) ? DP83815_MAX_FRAME : size;
            dev->wake_dest = dest;
            memcpy(dev->wake_pkt, buf, dev->wake_len);
        }
        if ((dev->pmcsr & PMCSR_STATE) || (wake && !dev->rx_ring_ptr) || (!wake && (dev->pmcsr & PMCSR_PMEEN)))
            return 1;
    }

    return dp83815_rx_frame(dev, buf, size, dest, false);
}

/* Transmit path */
static void
dp83815_tx_frame(dp83815_t *dev)
{
    uint32_t len = dev->tx_pkt_len;

    if (len < 60) {
        memset(dev->tx_pkt + len, 0, 60 - len);
        len = 60;
    }

    if ((dev->tx_config & TXCFG_MLB) || (dev->mii_regs[0] & MII_BMCR_LOOPBACK))
        dp83815_rx_frame(dev, dev->tx_pkt, (int) len, 1, true);
    else if (dev->nic && dev->phy_link_up)
        network_tx(dev->nic, dev->tx_pkt, (int) len);
}

static void
dp83815_tx_run(dp83815_t *dev)
{
    struct dp83815_desc desc;
    uint32_t            chain = 0;

    if (!dev->tx_enabled || !dev->tx_ring_ptr)
        return;

    if (dev->tx_cur_done) {
        uint32_t link;

        dma_bm_read(dev->tx_ring_ptr, (uint8_t *) &desc, sizeof(desc), 4);
        link = le32_to_cpu(desc.next_desc);
        if (!link)
            return;
        dev->tx_ring_ptr = link;
        dev->tx_cur_done = false;
    }

    dev->tx_active = true;

    while (++chain <= DP83815_MAX_DESC_CHAIN) {
        uint32_t cmd;
        uint32_t len;
        uint32_t newcmd;
        uint32_t link;

        dma_bm_read(dev->tx_ring_ptr, (uint8_t *) &desc, sizeof(desc), 4);
        cmd = le32_to_cpu(desc.cmd_status);

        if (!(cmd & DescOwn))
            break;

        len = cmd & DescSizeMask;
        if (len > DP83815_MAX_FRAME - dev->tx_pkt_len)
            len = DP83815_MAX_FRAME - dev->tx_pkt_len;
        if (len) {
            dma_bm_read(le32_to_cpu(desc.addr), dev->tx_pkt + dev->tx_pkt_len, len, 4);
            dev->tx_pkt_len += len;
        }

        newcmd = cmd & ~(DescOwn | DescPktOK | DescStatusMask);

        if (!(cmd & DescMore)) {
            newcmd |= DescPktOK;
            dp83815_tx_frame(dev);
            dev->tx_pkt_len = 0;
            dev->intr_status |= IntrTxDone;
        }
        if (cmd & DescIntr)
            dev->intr_status |= IntrTxIntr;

        desc.cmd_status = cpu_to_le32(newcmd);
        dma_bm_write(dev->tx_ring_ptr + 4, (uint8_t *) &desc.cmd_status, 4, 4);

        link = le32_to_cpu(desc.next_desc);
        if (!link) {
            dev->tx_cur_done = true;
            break;
        }
        dev->tx_ring_ptr = link;
    }

    dev->tx_active = false;
    dev->intr_status |= IntrTxIdle;
    dp83815_update_irq(dev);
}

/* Register access */
static uint32_t
dp83815_reg_read_ex(dp83815_t *dev, uint32_t off, bool side_effects)
{
    switch (off) {
        case ChipCmd:
            return (dev->rx_enabled ? RxOn : 0) | (dev->tx_enabled ? TxOn : 0);
        case ChipConfig:
            return dev->chipconfig;
        case EECtrl:
            {
                uint32_t ret = dev->eectrl;

                if (dev->eeprom && nmc93cxx_eeprom_read(dev->eeprom))
                    ret |= EEDO;

                return ret;
            }
        case PCIBusCfg:
            return dev->pci_bus_cfg;
        case IntrStatus:
            {
                uint32_t status = dev->intr_status;

                if (status & 0x03FF0000) /* bits 16-25 set */
                    status |= IntrHighBitsErr;
                if (side_effects) {
                    dev->intr_status = 0; /* reading the ISR clears it */
                    dp83815_update_irq(dev);
                }
                return status;
            }
        case IntrMask:
            return dev->intr_mask;
        case IntrEnable:
            return dev->intr_enable;
        case IntrHoldoff:
            return dev->intr_holdoff;
        case TxRingPtr:
            return dev->tx_ring_ptr;
        case TxConfig:
            return dev->tx_config;
        case RxRingPtr:
            return dev->rx_ring_ptr;
        case RxConfig:
            return dev->rx_config;
        case ClkRun:
            return dev->clk_run | (dev->pmcsr & (PMCSR_PMESTS | PMCSR_PMEEN));
        case WOLCmd:
            {
                uint32_t ret = dev->wol_cmd;

                if (side_effects)
                    dev->wol_cmd &= WCSR_RW; /* reading clears the status */
                return ret;
            }
        case PauseCmd:
            return dp83815_pause_read(dev);
        case RxFilterAddr:
            return dev->rfcr;
        case RxFilterData:
            /* RFADDR is a BYTE address; each data word covers two bytes. */
            return dev->rf_ram[(dev->rfcr & 0x3FE) >> 1] | ((uint32_t) dev->rf_mask[(dev->rfcr & 0x3FE) >> 1] << 16);
        case BootRomAddr:
        case BootRomData:
            return 0;
        case SiliconRev:
            return dev->silicon_rev;
        case StatsCtrl:
            return dev->mib_ctrl;
        default:
            if ((off >= 0x60) && (off < 0x80))
                return 0; /* MIB counters */
            if ((off >= 0x80) && (off < 0x100)) {
                uint16_t ret = dev->mii_regs[PHY_REG(off)];

                if ((off == MISR) && side_effects)
                    dev->mii_regs[PHY_REG(off)] &= ~MISR_MINT; /* cleared by reading */
                return ret;
            }
            return 0;
    }
}

static uint32_t
dp83815_reg_read(dp83815_t *dev, uint32_t off)
{
    uint32_t val = dp83815_reg_read_ex(dev, off, true);
    return val;
}

static int
dp83815_set_link_status(void *priv, uint32_t link_state)
{
    dp83815_t *dev = (dp83815_t *) priv;
    bool       up  = !(link_state & NET_LINK_DOWN);

    dp83815_log("DP83815: set_link_status(%08X) -> %s\n", link_state, up ? "up" : "down");

    dev->net_link_up = up;
    dp83815_update_phy_state(dev, true);

    return 0;
}

static void
dp83815_cmd_write(dp83815_t *dev, uint32_t val)
{
    dp83815_log("DP83815: CR write %08X\n", val);

    if (val & ChipReset) {
        dp83815_soft_reset(dev);
        return;
    }

    if (val & RxReset) {
        dev->rx_enabled  = false;
        dev->rx_active   = false;
        dev->rx_cur_done = false;
        dev->wake_len    = 0;
        dev->intr_status |= IntrRxIdle | IntrRxResetDone;
    }
    if (val & TxReset) {
        dev->tx_enabled  = false;
        dev->tx_active   = false;
        dev->tx_cur_done = false;
        dev->tx_pkt_len  = 0;
        dev->intr_status |= IntrTxIdle | IntrTxResetDone;
    }

    /* RXD/TXD take precedence over RXE/TXE in the same write */
    if (val & RxOff) {
        dev->rx_enabled = false;
        dev->rx_active  = false;
    } else if (val & RxOn) {
        dev->rx_enabled = true;
        dev->rx_active  = true;
        /* Beige: the wake-up packet that waits in the FIFO. */
        if (dev->wake_len && dev->rx_ring_ptr) {
            const int len = (int) dev->wake_len;

            dev->wake_len = 0;
            dp83815_rx_frame(dev, dev->wake_pkt, len, dev->wake_dest, false);
        }
    }

    if (val & TxOff) {
        dev->tx_enabled = false;
        dev->tx_active  = false;
    } else if (val & TxOn) {
        dev->tx_enabled = true;
        dp83815_tx_run(dev);
    }

    if (val & SWIntr)
        dev->intr_status |= IntrSWInt;

    dp83815_update_irq(dev);
}

static void
dp83815_reg_write(dp83815_t *dev, uint32_t off, uint32_t val)
{
    switch (off) {
        case ChipCmd:
            dp83815_cmd_write(dev, val);
            break;
        case ChipConfig:
            dev->chipconfig = (dev->chipconfig & CFG_RO_MASK) | (val & ~CFG_RO_MASK & ~(uint32_t) CfgPhyRst);
            if (val & CfgPhyRst)
                dp83815_phy_reset(dev); /* self-clearing */
            dp83815_update_phy_state(dev, true);
            break;
        case EECtrl:
            {
                bool eecs = (val & EECS) != 0;
                bool eesk = (val & EECLK) != 0;
                bool eedi = (val & EEDI) != 0;

                if (dev->eeprom)
                    nmc93cxx_eeprom_write(dev->eeprom, eecs, eesk, eedi);

                dev->eectrl = val & (EECS | EECLK | EEDI);
                break;
            }
        case PCIBusCfg:
            dev->pci_bus_cfg = val & ~PCI_EEPROM_RELOAD;
            if (val & PCI_EEPROM_RELOAD) {
                dp83815_log("DP83815: EEPROM reload\n");
                dp83815_eeprom_reload(dev); /* completes immediately */
            }
            break;
        case IntrStatus:
            break; /* read-only, cleared by reading */
        case IntrMask:
            dev->intr_mask = val;
            dp83815_update_irq(dev);
            break;
        case IntrEnable:
            dev->intr_enable = val & 1;
            dp83815_update_irq(dev);
            break;
        case IntrHoldoff:
            dev->intr_holdoff = val;
            break;
        case TxRingPtr:
            dp83815_log("DP83815: TXDP = %08X\n", val);
            dev->tx_ring_ptr = val & ~3u;
            dev->tx_cur_done = false;
            dev->tx_pkt_len  = 0;
            break;
        case TxConfig:
            dev->tx_config = val;
            break;
        case RxRingPtr:
            dp83815_log("DP83815: RXDP = %08X\n", val);
            dev->rx_ring_ptr = val & ~3u;
            dev->rx_cur_done = false;
            break;
        case RxConfig:
            dev->rx_config = val;
            break;
        case ClkRun:
            dev->clk_run = val & 1;
            dp83815_pme_write(dev, (uint16_t) val);
            break;
        case WOLCmd:
            dev->wol_cmd = (dev->wol_cmd & ~WCSR_RW) | (val & WCSR_RW);
            dp83815_wake_armed(dev);
            break;
        case PauseCmd:
            dp83815_pause_write(dev, val);
            break;
        case RxFilterAddr:
            dev->rfcr = val;
            break;
        case RxFilterData:
            dev->rf_ram[(dev->rfcr & 0x3FE) >> 1] = (uint16_t) val; /* no auto-increment */
            dev->rf_mask[(dev->rfcr & 0x3FE) >> 1] = (val >> 16) & 3;
            break;
        case StatsCtrl:
            dev->mib_ctrl = val;
            break;
        case BMCR:
            if (val & MII_BMCR_RESET) {
                dp83815_phy_reset(dev);
                dp83815_update_phy_state(dev, true);
            } else {
                /* RESTART_AN is self-clearing; negotiation completes instantly */
                dev->mii_regs[0] = (uint16_t) val & ~MII_BMCR_RESTARTAN;
                dp83815_update_phy_state(dev, true);
            }
            break;
        case BMSR:
        case PHYIDR1:
        case PHYIDR2:
        case ANLPAR:
        case ANER:
        case PHYSTS:
            break; /* read-only */
        case MISR:
            dev->mii_regs[PHY_REG(MISR)] = (dev->mii_regs[PHY_REG(MISR)] & MISR_MINT) | ((uint16_t) val & ~MISR_MINT);
            break;
        case ANAR:
            dev->mii_regs[4] = (uint16_t) val;
            dp83815_update_phy_state(dev, true);
            break;
        default:
            if ((off >= 0x80) && (off < 0x100))
                dev->mii_regs[PHY_REG(off)] = (uint16_t) val;
            break;
    }
}

/* Sub-dword accesses */
static uint32_t
dp83815_access_read(dp83815_t *dev, uint32_t off, int len)
{
    uint32_t val = dp83815_reg_read(dev, off & ~3u) >> ((off & 3u) * 8);

    return (len == 1) ? (val & 0xFF) : (len == 2) ? (val & 0xFFFF) : val;
}

static void
dp83815_access_write(dp83815_t *dev, uint32_t off, int len, uint32_t val)
{
    uint32_t reg   = off & ~3u;
    uint32_t shift = (off & 3u) * 8;
    uint32_t mask;

    if (len == 4) {
        dp83815_reg_write(dev, reg, val);
        return;
    }

    mask = ((len == 1) ? 0xFFu : 0xFFFFu) << shift;

    if (reg == ChipCmd) {
        dp83815_reg_write(dev, reg, (val << shift) & mask);
        return;
    }

    dp83815_reg_write(dev, reg,
                      (dp83815_reg_read_ex(dev, reg, false) & ~mask) | ((val << shift) & mask));
}

static uint8_t
dp83815_mmio_readb(uint32_t addr, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    return (off >= DP83815_MMIO_SIZE) ? 0xFF : (uint8_t) dp83815_access_read(dev, off, 1);
}

static uint16_t
dp83815_mmio_readw(uint32_t addr, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    return (off >= DP83815_MMIO_SIZE) ? 0xFFFF : (uint16_t) dp83815_access_read(dev, off, 2);
}

static uint32_t
dp83815_mmio_readl(uint32_t addr, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    return (off >= DP83815_MMIO_SIZE) ? 0xFFFFFFFF : dp83815_access_read(dev, off, 4);
}

static void
dp83815_mmio_writeb(uint32_t addr, uint8_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    if (off < DP83815_MMIO_SIZE)
        dp83815_access_write(dev, off, 1, val);
}

static void
dp83815_mmio_writew(uint32_t addr, uint16_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    if (off < DP83815_MMIO_SIZE)
        dp83815_access_write(dev, off, 2, val);
}

static void
dp83815_mmio_writel(uint32_t addr, uint32_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = addr - dev->mmio_base;

    if (off < DP83815_MMIO_SIZE)
        dp83815_access_write(dev, off, 4, val);
}

static uint8_t
dp83815_io_readb(uint16_t port, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    return (off >= DP83815_IO_SIZE) ? 0xFF : (uint8_t) dp83815_access_read(dev, off, 1);
}

static uint16_t
dp83815_io_readw(uint16_t port, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    return (off >= DP83815_IO_SIZE) ? 0xFFFF : (uint16_t) dp83815_access_read(dev, off, 2);
}

static uint32_t
dp83815_io_readl(uint16_t port, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    return (off >= DP83815_IO_SIZE) ? 0xFFFFFFFF : dp83815_access_read(dev, off, 4);
}

static void
dp83815_io_writeb(uint16_t port, uint8_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    if (off < DP83815_IO_SIZE)
        dp83815_access_write(dev, off, 1, val);
}

static void
dp83815_io_writew(uint16_t port, uint16_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    if (off < DP83815_IO_SIZE)
        dp83815_access_write(dev, off, 2, val);
}

static void
dp83815_io_writel(uint16_t port, uint32_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;
    uint32_t   off = (uint32_t) port - dev->io_base;

    if (off < DP83815_IO_SIZE)
        dp83815_access_write(dev, off, 4, val);
}

static void
dp83815_io_update(dp83815_t *dev)
{
    if (dev->io_mapped) {
        io_removehandler((uint16_t) dev->io_base, DP83815_IO_SIZE,
                         dp83815_io_readb, dp83815_io_readw, dp83815_io_readl,
                         dp83815_io_writeb, dp83815_io_writew, dp83815_io_writel,
                         dev);
        dev->io_mapped = false;
    }

    dev->io_base = dev->pci_bar[0].addr & DP83815_IO_BAR_MASK;
    /* Beige: only configuration space answers in D1-D3. */
    if ((dev->pci_conf[0x04] & PCI_COMMAND_IO) && !(dev->pmcsr & PMCSR_STATE) && dev->io_base &&
        (dev->io_base <= UINT16_MAX - DP83815_IO_SIZE + 1)) {
        io_sethandler((uint16_t) dev->io_base, DP83815_IO_SIZE,
                      dp83815_io_readb, dp83815_io_readw, dp83815_io_readl,
                      dp83815_io_writeb, dp83815_io_writew, dp83815_io_writel,
                      dev);
        dev->io_mapped = true;
    }
}

static void
dp83815_mmio_update(dp83815_t *dev)
{
    dev->mmio_base = dev->pci_bar[1].addr & DP83815_MMIO_BAR_MASK;
    mem_mapping_disable(&dev->mmio_mapping);
    if ((dev->pci_conf[0x04] & PCI_COMMAND_MEM) && !(dev->pmcsr & PMCSR_STATE) && dev->mmio_base)
        mem_mapping_set_addr(&dev->mmio_mapping, dev->mmio_base, DP83815_MMIO_SIZE);
}

/* Beige: the power management capability, as the EEPROM's word 3 sets it up: its
   top three bits are the capability list, PME# from D3cold and "device specific
   initialization". */
static uint16_t
dp83815_pm_setup(const dp83815_t *dev)
{
    return dp83815_eeprom_valid(dev) ? nmc93cxx_eeprom_data(dev->eeprom)[3] : 0xC000;
}

static uint16_t
dp83815_pmc(const dp83815_t *dev)
{
    const uint16_t setup = dp83815_pm_setup(dev);

    /* Version 2, D1 and D2, PME# from every state; 320 mA with D3cold. */
    return ((setup & 0x4000) ? 0xFF82 : 0x7E02) | ((setup & 0x2000) ? 0x0020 : 0);
}

/* A new power state. Leaving D3 resets the configuration registers, but not the
   PME bits, and the whole chip if it was not waiting for a wake-up event. */
static void
dp83815_set_power_state(dp83815_t *dev, uint8_t state)
{
    const uint8_t old = dev->pmcsr & PMCSR_STATE;

    dev->pmcsr = (dev->pmcsr & ~PMCSR_STATE) | state;
    if ((old == 3) && (state == 0)) {
        dev->pci_conf[0x04]  = 0x00;
        dev->pci_conf[0x05]  = 0x00;
        dev->pci_conf[0x0D]  = 0x00;
        dev->pci_conf[0x3C]  = 0x00;
        dev->pci_bar[0].addr = 0;
        dev->pci_bar[1].addr = 0;
        if (!(dev->pmcsr & PMCSR_PMEEN) || !(dev->wol_cmd & WCSR_ENABLES))
            dp83815_hard_reset(dev);
    }
    dp83815_io_update(dev);
    dp83815_mmio_update(dev);
    dp83815_wake_armed(dev);
    dp83815_update_irq(dev);
}

/* PCI configuration space */
static uint8_t
dp83815_pci_read(UNUSED(int func), int addr, UNUSED(int len), void *priv)
{
    const dp83815_t *dev = (const dp83815_t *) priv;
    uint8_t          ret = 0x00;

    switch (addr) {
        case 0x00: ret = DP83815_VENDOR_ID & 0xFF; break;
        case 0x01: ret = DP83815_VENDOR_ID >> 8; break;
        case 0x02: ret = DP83815_DEVICE_ID & 0xFF; break;
        case 0x03: ret = DP83815_DEVICE_ID >> 8; break;
        case 0x04: ret = dev->pci_conf[0x04]; break;
        case 0x05: ret = dev->pci_conf[0x05]; break;
        case 0x06: ret = (dp83815_pm_setup(dev) & 0x8000) ? 0x90 : 0x80; break; /* fast back-to-back capable, capability list */
        case 0x07: ret = 0x02; break; /* DEVSEL timing = medium (datasheet: status 0x0290/0x0280) */
        case 0x08: ret = 0x01; break;
        case 0x09: ret = 0x00; break;
        case 0x0A: ret = 0x00; break;
        case 0x0B: ret = 0x02; break;
        case 0x0C: ret = 0x00; break;
        case 0x0D: ret = dev->pci_conf[0x0D]; break; /* latency timer: read back what was written */
        case 0x0E: ret = 0x00; break;
        case 0x0F: ret = 0x00; break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            ret = (((dev->pci_bar[0].addr & DP83815_IO_BAR_MASK) | 0x01) >> ((addr & 3) * 8)) & 0xFF;
            break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            ret = ((dev->pci_bar[1].addr & DP83815_MMIO_BAR_MASK) >> ((addr & 3) * 8)) & 0xFF;
            break;
        case 0x2C:
        case 0x2D:
        case 0x2E:
        case 0x2F:
            ret = dev->pci_conf[addr];
            break;
        /* Beige: the power management capability. */
        case 0x34: ret = (dp83815_pm_setup(dev) & 0x8000) ? 0x40 : 0x00; break;
        case 0x40:
        case 0x42:
        case 0x43:
        case 0x44:
        case 0x45:
            if (dp83815_pm_setup(dev) & 0x8000)
                ret = (addr == 0x40) ? 0x01 : (addr == 0x42) ? (dp83815_pmc(dev) & 0xFF) :
                      (addr == 0x43) ? (dp83815_pmc(dev) >> 8) : (addr == 0x44) ? (dev->pmcsr & 0xFF) : (dev->pmcsr >> 8);
            break;
        case 0x3C: ret = dev->pci_conf[0x3C]; break;
        case 0x3D: ret = PCI_INTA; break;
        case 0x3E: ret = 0x0B; break; /* MIN_GNT = 11 */
        case 0x3F: ret = 0x34; break; /* MAX_LAT = 52 */
        default:
            break;
    }

    return ret;
}

static void
dp83815_pci_write(UNUSED(int func), int addr, UNUSED(int len), uint8_t val, void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;

    switch (addr) {
        case 0x04:
            dev->pci_conf[0x04] = val & 0x47;
            dp83815_io_update(dev);
            dp83815_mmio_update(dev);
            break;
        case 0x05:
            dev->pci_conf[0x05] = val & 0x03;
            break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            {
                int      shift = (addr & 3) * 8;
                uint32_t mask  = 0xFFu << shift;

                dev->pci_bar[0].addr = (dev->pci_bar[0].addr & ~mask) | (((uint32_t) val << shift) & mask);
                dp83815_io_update(dev);
                break;
            }
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            {
                int      shift = (addr & 3) * 8;
                uint32_t mask  = 0xFFu << shift;

                dev->pci_bar[1].addr = (dev->pci_bar[1].addr & ~mask) | (((uint32_t) val << shift) & mask);
                dp83815_mmio_update(dev);
                break;
            }
        case 0x0D:
            dev->pci_conf[0x0D] = val;
            break;
        case 0x3C:
            dev->pci_conf[0x3C] = val;
            break;
        /* Beige: PMCSR */
        case 0x44:
            if (dp83815_pm_setup(dev) & 0x8000)
                dp83815_set_power_state(dev, val & PMCSR_STATE);
            break;
        case 0x45:
            if (dp83815_pm_setup(dev) & 0x8000)
                dp83815_pme_write(dev, (uint16_t) (val << 8));
            break;
        default:
            break;
    }
}

static void
dp83815_reset(void *priv)
{
    dp83815_t     *dev = (dp83815_t *) priv;
    const uint32_t wol = dev->wol_cmd;

    /* Beige: back to D0. The PME bits have auxiliary power and stay, and with
       PME enabled so does what woke the machine. */
    dev->pmcsr &= PMCSR_PMEEN | PMCSR_PMESTS;
    dp83815_hard_reset(dev);
    if (dev->pmcsr & PMCSR_PMEEN)
        dev->wol_cmd = wol;
    dp83815_wake_armed(dev);
    dp83815_io_update(dev);
    dp83815_mmio_update(dev);
}

static void *
dp83815_init(UNUSED(const device_t *info))
{
    dp83815_t *dev = calloc(1, sizeof(dp83815_t));
    if (!dev)
        return NULL;

    dev->inst = device_get_instance();

    int card_model = (info->local & 0x8000) ? (info->local & 0x7fff) : device_get_config_int("model");

    int mac = device_get_config_mac("mac", -1);

    if (info->local >> 16) {
        /* Custom OUI. */
        dev->mac[0] = info->local >> 32;
        dev->mac[1] = info->local >> 24;
        dev->mac[2] = info->local >> 16;
    } else if (card_model > 0) {
        /* Lite-On OUI. */
        dev->mac[0] = 0x00;
        dev->mac[1] = 0x02;
        dev->mac[2] = 0xE3;
    } else {
        /* NSC OUI. */
        dev->mac[0] = 0x08;
        dev->mac[1] = 0x00;
        dev->mac[2] = 0x17;
    }

    if (mac < 0) {
        dev->mac[3] = random_generate();
        dev->mac[4] = random_generate();
        dev->mac[5] = random_generate();

        device_set_config_mac("mac",
                              ((int) dev->mac[3] << 16) |
                              ((int) dev->mac[4] << 8) |
                              dev->mac[5]);
    } else {
        dev->mac[3] = (mac >> 16) & 0xff;
        dev->mac[4] = (mac >> 8) & 0xff;
        dev->mac[5] = mac & 0xff;
    }

    dp83815_build_eeprom(dev);

    nmc93cxx_eeprom_params_t eeprom_params;
    char                     eeprom_filename[512];

    memset(&eeprom_params, 0, sizeof(eeprom_params));
    memset(eeprom_filename, 0, sizeof(eeprom_filename));

    snprintf(eeprom_filename, sizeof(eeprom_filename),
             "dp83815_%d.nvr", dev->inst);

    eeprom_params.type            = NMC_93C46_x16_64;
    eeprom_params.filename        = eeprom_filename;
    eeprom_params.default_content = dev->eeprom_words;

    dev->eeprom = device_add_inst_params(&nmc93cxx_device,
                                         dev->inst,
                                         &eeprom_params);

    if (!dev->eeprom) {
        free(dev);
        return NULL;
    }

    uint16_t *eeprom_data = (uint16_t *) nmc93cxx_eeprom_data(dev->eeprom);
        for (uint16_t word = 0x06; word <= 0x09; word++)
            eeprom_data[word] = dev->eeprom_words[word];
        eeprom_data[0x0B] = ((uint16_t) dp83815_eeprom_checksum(eeprom_data) << 8) | 0x0055;

    dev->silicon_rev = 0x00000302;

    mem_mapping_add(&dev->mmio_mapping, 0, DP83815_MMIO_SIZE,
                    dp83815_mmio_readb, dp83815_mmio_readw, dp83815_mmio_readl,
                    dp83815_mmio_writeb, dp83815_mmio_writew, dp83815_mmio_writel,
                    NULL, MEM_MAPPING_EXTERNAL, dev);
    mem_mapping_disable(&dev->mmio_mapping);

    /* Setup default PCI config */
    dev->pci_conf[0x04] = PCI_COMMAND_L_MEM | PCI_COMMAND_L_BM;
    dev->pci_conf[0x05] = 0x00;
    dev->pci_conf[0x08] = 0x01;
    dev->pci_conf[0x0A] = 0x00;
    dev->pci_conf[0x0B] = 0x02;

    switch (card_model) {
        case 1: /* NETGEAR FA311 */
            dev->pci_conf[0x2C] = 0x85;
            dev->pci_conf[0x2D] = 0x13;
            dev->pci_conf[0x2E] = 0x11;
            dev->pci_conf[0x2F] = 0xF3;
            break;
        case 2: /* NETGEAR FA312 */
            dev->pci_conf[0x2C] = 0x85;
            dev->pci_conf[0x2D] = 0x13;
            dev->pci_conf[0x2E] = 0x12;
            dev->pci_conf[0x2F] = 0xF3;
            break;
        case 0: /* Generic DP83815 */
        default:
            dev->pci_conf[0x2C] = 0x0B;
            dev->pci_conf[0x2D] = 0x10;
            dev->pci_conf[0x2E] = 0x20;
            dev->pci_conf[0x2F] = 0x00;
            break;
    }

    dev->net_link_up = true;
    dp83815_hard_reset(dev);

    dev->nic = network_attach(dev, dev->mac, dp83815_receive, dp83815_set_link_status);
    pci_add_card((info->local & 0x8000) ? PCI_ADD_NETWORK : PCI_ADD_NORMAL, dp83815_pci_read, dp83815_pci_write, dev, &dev->pci_slot);

    dp83815_update_phy_state(dev, false);

    dp83815_log("DP83815: init inst=%d MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
                dev->inst,
                dev->mac[0], dev->mac[1], dev->mac[2],
                dev->mac[3], dev->mac[4], dev->mac[5]);

    return dev;
}

static void
dp83815_close(void *priv)
{
    dp83815_t *dev = (dp83815_t *) priv;

    if (dev->io_mapped)
        io_removehandler((uint16_t) dev->io_base, DP83815_IO_SIZE,
                         dp83815_io_readb, dp83815_io_readw, dp83815_io_readl,
                         dp83815_io_writeb, dp83815_io_writew, dp83815_io_writel,
                         dev);
    mem_mapping_disable(&dev->mmio_mapping);
    netcard_close(dev->nic);
    free(dev);
}

static const device_config_t dp83815_config[] = {
    {
        .name           = "model",
        .description    = "Model",
        .type           = CONFIG_SELECTION,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            {
                .description = "Generic DP83815",
                .value       = 0
            },
            {
                .description = "NETGEAR FA311",
                .value       = 1
            },
            {
                .description = "NETGEAR FA312",
                .value       = 2
            },
            { .description = "" }
        },
        .bios           = { { 0 } }
    },
    {
        .name           = "mac",
        .description    = "MAC Address",
        .type           = CONFIG_MAC,
        .default_string = NULL,
        .default_int    = -1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};

const device_t dp83815_device = {
    .name          = "National Semiconductor DP83815/16",
    .internal_name = "dp83815",
    .flags         = DEVICE_PCI,
    .local         = 0x0000,
    .init          = dp83815_init,
    .close         = dp83815_close,
    .reset         = dp83815_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .alias         = "National Semiconductor MacPhyter",
    .config        = dp83815_config
};

const device_t dp83815_onboard_device = {
    .name          = "National Semiconductor DP83815/16 (On-Board)",
    .internal_name = "dp83815_onboard",
    .flags         = DEVICE_PCI,
    .local         = 0x8000,
    .init          = dp83815_init,
    .close         = dp83815_close,
    .reset         = dp83815_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = &dp83815_config[1]
};

