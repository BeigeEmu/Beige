/*
 * Beige  A fork of 86Box with extra features.
 *
 *             The PC Card controller: a Cirrus Logic CL-PD6722 (Intel
 *             82365SL compatible) on ISA at 0x3E0, two sockets.  From
 *             MegaPPBox, where it is the PC Card slots of the Merit MAXX I/O
 *             board; here it is also a card of its own (Settings > Other
 *             peripherals > PCMCIA), with the cards in pcmcia.c's list in
 *             its sockets.
 *
 * ---------------------------------------------------------------------------
 *
 * On the MAXX: its I/O cards carry a "PCMCIA connector" (90003007, board
 * identification) -- the "PC CARD SLOTS" of the MAXX service manuals -- used
 * for the TournaMAXX / MegaNET modem, for flash cards (books export, ad
 * screens) and for updates (/etc/init.d/update.pcmcia).  The software finds
 * the controller the way PC laptops of the day did:
 *
 *   - DOS MAXX 1st loads CardSoft with SSCIRRUS.EXE, the Cirrus socket
 *     services;
 *   - the Linux releases load pcmcia_core + i82365 + ds and start cardmgr
 *     (/etc/sysconfig/pcmcia: PCIC=i82365).  Without a controller the i82365
 *     probe fails, cardmgr has nothing to manage, and the boot reports the
 *     errors; /sbin/modemdetect.sh then takes the path meant for the later
 *     Force cabinets ("Detecting Force modem") instead of the MAXX one.
 *
 * What a driver *identifies* the chip by is emulated:
 *
 *   0x00  revision, 0x83 (82365SL step B, which the PD67xx reports; Linux
 *         wants bits 6:4 clear before it believes an interrupt is ours)
 *   0x1F  chip information: bits 7:6 read 11 then 00 alternately (the Cirrus
 *         signature; a write restarts it), bit 5 set = two sockets
 *   0x2E  extended index, read back (Linux tells a PD67xx from a VIA VT83C469
 *         by it); 0x2F extended data behind it
 *
 * and, for each socket, what drives a card:
 *
 *   0x01  status: card detect, battery good, power, ready
 *   0x02  power: VCC on (bit 4) and outputs enabled (bit 7) power the card
 *   0x03  bits 3:0 the IRQ the card's IREQ is steered to, bit 5 I/O card,
 *         bit 6 clear = card held in RESET
 *   0x04  card status change: bit 3 card detect changed (a card went in or
 *         came out), bit 2 ready changed, bits 1:0 battery; reading it clears
 *         it
 *   0x05  status change interrupt: bits 7:4 the IRQ, bits 3:0 which changes
 *         raise it (the same bits as 0x04)
 *   0x06  window enables: memory windows 0-4 (bits 0-4), I/O 0-1 (bits 6-7)
 *   0x07  I/O window control: 16-bit data path (bit 0/4) or the card's
 *         -IOIS16 (bit 1/5) per window; else word cycles are split in two.
 *         Bit 3/7 picks the window's timing set (below)
 *   0x08  I/O windows: start and stop, 16 bits each (0x08-0x0F)
 *   0x10  memory windows, eight registers apart: start, stop (4 KB units,
 *         ISA's 16 MB) and the offset to the card address, whose bit 14
 *         selects attribute memory -- clear, the card's common memory -- and
 *         bit 15 write-protects the window; stop high bits 7:6 pick its
 *         timing set (00 set 0, else set 1)
 *   0x36  I/O window offsets, 16 bits each (0x36-0x39), added to the host port
 *         to give the card's (bit 0 always 0)
 *   0x16  Misc Control 1: bit 5, software interrupt -- a card detect change
 *         on the socket's status change IRQ, whatever 0x05's enables say,
 *         until 0x04 is read (Linux's i82365 IRQ scan; the CL-PD6710/'22
 *         data sheet calls the bit scratchpad, the 82365SL step B has it);
 *         bit 2/3 pulse instead of level for the status change / card
 *         interrupts (a rising edge each, so a line can be shared); bit 0,
 *         5 V detect, reads 1 (every card here is a 5 V card)
 *   0x17  FIFO Control: bit 7 reads 1, empty -- a write reaches the card at
 *         once, so the write FIFO never holds anything
 *   0x1E  Misc Control 2, one for the chip: bit 0 bypasses the clock
 *         synthesizer (slower cycles), bit 2 suspends (the windows stop
 *         answering), bit 4 makes IRQ12 the LED output, bit 5 floats bit 7
 *         of reads at 3F7h/377h, bit 6 makes IRQ9/IRQ10 the DMA handshake,
 *         bit 7 IRQ15 the ring indicate output -- those IRQs then no longer
 *         carry interrupts
 *   0x26  ATA Control: bit 0, ATA mode, in which no memory cycles are made
 *   0x2F  extended registers: 01h/02h Data Mask 0/1 (masked bits of reads
 *         through I/O window 0/1 not driven, 8-bit only), 03h Extension
 *         Control 1 (bit 0 locks VCC Power, bit 1 keeps it when the card is
 *         taken out -- else it is cleared), socket B's 0Ah the VS1#/VS2#
 *         levels (all high: 5 V cards or none)
 *   0x3A  timing sets 0 (3Ah-3Ch) and 1 (3Dh-3Fh): setup, command and
 *         recovery, each (prescaler x value) + 1 internal clocks of 40 ns
 *         (data sheet 15.3.6).  A card cycle longer than set 0's reset
 *         value (2 + 7 + 4 clocks, an ISA bus cycle) holds the CPU for the
 *         difference; card memory writes go through the write FIFO without
 *         waiting
 *
 * Everything else a driver writes is kept and read back.  Each socket has
 * its own status changes and its own status change IRQ; the two sockets and
 * their cards may share an IRQ, so every IRQ line is worked out from all of
 * them together (pcic_irq_refresh()).
 *
 * Not emulated: DMA (no emulated card has a DMA request), the speaker and
 * ring indicate outputs (no emulated card drives -SPKR or -STSCHG/-RI),
 * the LEDs, -INPACK and the GPSTB strobes (nothing is wired to them).
 *
 * The plain Intel 82365SL (PCIC_CHIP_I82365SL, i82365SL data sheet, 1992-11)
 * is the same register set without the Cirrus extensions: ID 82h (revision
 * 0), 16h, 17h, 1Eh, 1Fh, 26h, 27h, 2Eh, 2Fh and 36h-3Fh reserved (they read
 * 00h), no I/O window offsets, and its wait states in ISA clocks: 07h bit
 * 3/7 one more for 16-bit I/O, memory stop high bits 7:6 up to three more
 * for 16-bit memory (start high bit 7).
 *
 * Index 0x00-0x3F is socket A, 0x40-0x7F socket B; there is no socket C or D,
 * and those indexes read 0xFF, which is how the drivers tell.
 *
 * Cards are hot-pluggable (the PC Card status bar icon, pcmcia.c): a request
 * from the UI thread is carried out by the controller's poll on the
 * emulation thread; a card going in or out latches a card detect change, and
 * a card gone stops answering in its windows.
 *
 * ---------------------------------------------------------------------------
 *
 * The socket core here is also the Intel 82092AA's (pcic_i82092aa.c, pcic.h):
 * the same 82365SL register set, for up to four sockets (index 80h-BFh socket
 * C, C0h-FFh D), with the 82092AA's own differences where its data sheet
 * (82092AA PCI to PCMCIA/Enhanced-IDE Controller, 1993-12, section 3.2) says
 * so -- see pcic_reg_read_i82092() and pcic_reg_write_i82092().  Its
 * index/data ports are wherever its PCI base address puts them, its memory
 * windows are in PCI memory (a 16 MB page per socket, 26h) and answer only
 * with memory space enabled, and each socket's two interrupts go to an ISA
 * IRQ or to INTA# as its PPIRR says.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pic.h>
#include <beige/timer.h>
#include <beige/pcmcia.h>
#include <beige/plat_unused.h>
#include "pcic.h"

#define PCIC_BASE     0x3e0
#define PCIC_SOCKETS  PCMCIA_SOCKETS /* the most a controller has */
#define PCIC_MEMWIN   5
#define PCIC_IOWIN    2

#define REG_IDENT     0x00
#define REG_STATUS    0x01
#define REG_POWER     0x02
#define REG_INTCTL    0x03
#define REG_CSC       0x04
#define REG_CSCINT    0x05
#define REG_WINEN     0x06
#define REG_IOCTL     0x07 /* I/O window control: data size per window  */
#define REG_IO_BASE   0x08 /* four registers per I/O window            */
#define REG_MEM_BASE  0x10 /* eight registers per memory window        */
#define REG_MISC1     0x16 /* 82365 "general control"                  */
#define REG_FIFO      0x17 /* CL-PD67xx FIFO control                   */
#define REG_MISC2     0x1e /* CL-PD67xx misc control 2 (one for all)   */
#define REG_GCTRL     0x1e /* 82092AA global control (one for all)     */
#define REG_CHIP_INFO 0x1f
#define REG_ATA       0x26 /* CL-PD67xx ATA control                    */
#define REG_CPAGE     0x26 /* 82092AA card memory page: A31-A24        */
#define REG_EXT_INDEX 0x2e
#define REG_GSCTRL    0x2e /* 82092AA global security control          */
#define REG_EXT_DATA  0x2f
#define REG_IO_OFFSET 0x36 /* CL-PD67xx: two per I/O window            */
#define REG_TIMING    0x3a /* CL-PD67xx: setup, command, recovery x 2  */

#define EXT_MASK0     0x01 /* data mask, I/O window 0 (1: window 1)    */
#define EXT_CTL1      0x03
#define EXT_DATA      0x0a /* external data; socket B's: VS1#/VS2#     */
#define EXT_CTL2      0x0b

#define CTL1_VCC_LOCK   0x01
#define CTL1_KEEP_VCC   0x02 /* auto power clear disable               */

#define MISC1_5V        0x01
#define MISC1_PULSE_CSC 0x04
#define MISC1_PULSE_IRQ 0x08

#define MISC2_BYPASS    0x01 /* internal clock = CLK, not CLK x 7/4    */
#define MISC2_LOWPOWER  0x02 /* its reset value                        */
#define MISC2_SUSPEND   0x04
#define MISC2_LED       0x10 /* IRQ12 is the LED output                */
#define MISC2_FLOAT_D7  0x20 /* bit 7 of 3F7h/377h not driven          */
#define MISC2_DMA       0x40 /* IRQ9/IRQ10 are DACK/DREQ               */
#define MISC2_RI_OUT    0x80 /* IRQ15 is the ring indicate output      */

#define FIFO_EMPTY      0x80
#define ATA_MODE        0x01

#define STATUS_BVD    0x03 /* BVD1/BVD2: battery good (STSCHG/SPKR idle) */
#define STATUS_CD     0x0c /* CD1/CD2: card fully inserted               */
#define STATUS_READY  0x20
#define STATUS_POWER  0x40

#define POWER_VCC     0x10
#define POWER_AUTO    0x20 /* 82092AA: VCC follows card detect           */
#define POWER_OUT     0x80

#define INTCTL_IRQ    0x0f
#define INTCTL_IOCARD 0x20
#define INTCTL_NRESET 0x40

#define CSC_DETECT    0x08
#define CSC_READY     0x04
#define CSC_EVENTS    0x0f

#define MISC1_SW_IRQ  0x20

#define GCTRL_EXPLICIT_ACK 0x04 /* 82092AA: changes cleared by writing 1s */

#define PD6722_IDENT  0x83
#define PD6722_INFO   0x20 /* dual socket, revision 0 */

#define I82092_IDENT  0x84 /* memory and I/O cards, 82365SL revision 4 */
#define I82092_SMSTH  0xa0 /* memory window stop high: timing 101      */

#define I82365_IDENT  0x82 /* memory and I/O cards, revision 0 (0010)  */

#define PD6729_IDENT  0x82 /* memory and I/O cards, revision 2 (0010)  */
#define PD6729_INFO   0x21 /* has the identification registers (34h-)  */

/* The Vadem VG-469's own (pcic_vg469.c). */
#define VG469_IDENT_B      0x83 /* 00h as the Intel B step, C step or Vadem's  */
#define VG469_IDENT_C      0x84
#define VG469_IDENT_VADEM  0x8d
#define VG469_IDENT_RW     0x08
#define REG_VG_VSENSE      0x1f /* card voltage sense                          */
#define REG_VG_VSEL        0x2f /* card voltage select                         */
#define REG_VG_UNIQUE      0x38 /* 38h-3Fh: locked after reset                 */
#define REG_VG_MISC        0x3a /* one for the chip, as 3Ch                    */
#define REG_VG_GPIO        0x3b
#define REG_VG_EXTMODE     0x3c
#define VG_MISC_VADEMREV   0x40
#define VG_MISC_UNLOCK     0x80
#define VG_EXTMODE_VSENSE  0x04
#define VG_EXTMODE_CSTEP   0x10
#define VG_VSEL_VCC        0x03
#define VG_VSEL_RESERVED   0x02 /* VCC stays off                               */
#define VG_VSEL_STICKY     0x0c /* voltage limits: until a card comes or goes  */
#define VG_VSEL_BITS       0xaf

/* The CL-PD6729's own (data sheet v2.0, chapters 7-10; pcic_pd6729.c). */
#define INTCTL_NO_MGMT   0x10 /* Manage Int Enable: no management interrupts */
#define CTL1_CARD_INV    0x08 /* the card IRQ output open-drain, active low  */
#define CTL1_MGMT_INV    0x10 /* the same, management IRQ                    */
#define CTL1_PULLUP_OFF  0x20 /* card detect and voltage sense pull-ups off  */
#define EXT_MEM_UPPER    0x05 /* 05h-09h: memory windows 0-4, A31-A24        */
#define EXT_MASK_REV     0x34
#define EXT_PRODUCT      0x35
#define EXT_CAP_A        0x36
#define EXT_CAP_B        0x37
#define EXT_IMPL_A       0x38 /* 38h-3Bh: Device Implementation, chip-wide   */
#define EXT_IMPL_D       0x3b

static const uint8_t pd6729_impl_reset[4] = { 0x09, 0x53, 0x04, 0x00 };

/* The CL-PD67xx's internal clock from the 14.318 MHz CLK: x 7/4 through
   the synthesizer (Tcp 40 ns), the CLK itself bypassing it (data sheet
   15.3.6).  The timing sets' reset values (setup 01h, command 06h/0Fh,
   recovery 03h) and the clocks set 0's make, an ISA bus cycle. */
#define PD67_TCP_NS        (4.0e9 / (7.0 * 14318180.0))
#define PD67_TCP_BYPASS_NS (1.0e9 / 14318180.0)
#define PD67_BASE_CLOCKS   (2 + 7 + 4)

static const uint8_t pd67_timing_reset[6] = { 0x01, 0x06, 0x03, 0x01, 0x0f, 0x03 };

#define POLL_US       10000.0   /* hot-plug requests, every 10 ms */

typedef struct {
    struct pcic_t *pcic;
    int            socket;
    int            win;
} pcic_win_t;

typedef struct {
    const pccard_t *card;    /* what the socket holds now                  */
    int             s;       /* which socket this is                       */
    int             live;    /* powered, outputs on and out of RESET       */
    int             ireq;    /* the card's interrupt request line          */
    int             sw_irq;  /* a software interrupt is pending            */
    int             csc_on;  /* its status change interrupt, as last seen   */
    int             card_on; /* its card's interrupt, as last seen          */
    uint16_t        io_base[PCIC_IOWIN];
    uint32_t        io_len[PCIC_IOWIN]; /* 0 = no handler installed  */
    mem_mapping_t   mem[PCIC_MEMWIN];
    pcic_win_t      mem_win[PCIC_MEMWIN];
} pcic_socket_t;

typedef struct pcic_t {
    int           chip;       /* PCIC_CHIP_*                           */
    int           nsock;      /* the sockets it has                    */
    uint16_t      base;       /* index port; data at base + 1          */
    int           ports_on;
    int           mem_on;     /* the memory windows answer             */
    int           io_on;      /* the I/O windows answer                */
    int           isa_pins;   /* CL-PD6729: its IRQ pins are ISA IRQs  */
    int           warned;     /* CL-PD6729: a wiring problem was logged */
    uint8_t       impl[4];    /* CL-PD6729 extended 38h-3Bh            */
    uint8_t       route;      /* 82092AA PPIRR: to INTA# instead       */
    void        (*inta)(void *priv, int level);
    void         *inta_priv;
    int           inta_level;
    int           enh_timing; /* 82092AA PCICON bit 5                  */
    uint8_t       gctrl;      /* 82092AA 1Eh and 2Eh, one for all; VG-469 1Eh */
    uint8_t       gsctrl;
    uint8_t       misc2;      /* CL-PD67xx 1Eh, one for all            */
    uint8_t       index;
    struct {                  /* the VG-469's own                      */
        int     valid;        /* an index was written since reset      */
        int     seq;          /* 0Eh was the last access               */
        int     unlocked;     /* 38h-3Fh accessible                    */
        uint8_t idrw;         /* 00h bit 3 as written while unlocked   */
        uint8_t vsel[2];
        uint8_t uniq[2][8];   /* 38h-3Fh, 78h-7Fh                      */
    } vg;
    uint8_t       reg[PCIC_SOCKETS][0x40];
    uint8_t       ext[PCIC_SOCKETS][0x40];
    uint8_t       info_toggle;
    uint16_t      irq_lines;  /* the ISA IRQs the controller is raising */
    int           running;    /* past power-on: cards coming and going are
                                 changes the guest is told about */
    pcic_socket_t sock[PCIC_SOCKETS];
    pc_timer_t    poll_timer;
} pcic_t;

/* One controller per machine; the cards in its sockets, whether the
   controller exists yet or not. */
static pcic_t         *pcic_inst;
static const pccard_t *pcic_fitted[PCIC_SOCKETS];

extern double cpuclock;

#ifdef ENABLE_PCIC_LOG
int pcic_do_log = ENABLE_PCIC_LOG;

static void
pcic_log(const char *fmt, ...)
{
    va_list ap;

    if (pcic_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pcic_log(fmt, ...)
#endif

/* --- Interrupts ----------------------------------------------------------- */

/* The IRQ pins there are: 3, 4, 5, 7, 9, 10, 11, 12, 14 and 15; codes 1, 2,
   6, 8 and 13 are reserved (CL-PD6710/'22 data sheet 6.4 and 6.6, i82365SL
   p. 21-22, 82092AA 3.2.2). */
static int
pcic_irq_valid(int irq)
{
    return (irq > 2) && (irq < 16) && (irq != 6) && (irq != 8) && (irq != 13);
}

/* An IRQ pin that carries interrupts now: on the CL-PD6722, Misc Control 2
   makes IRQ12 the LED output, IRQ15 the ring indicate output and IRQ9/IRQ10
   the DMA handshake (data sheet 9.3). */
static int
pcic_irq_pin(const pcic_t *dev, int irq)
{
    if (!pcic_irq_valid(irq))
        return 0;
    if (dev->chip == PCIC_CHIP_PD6722) {
        if ((irq == 12) && (dev->misc2 & MISC2_LED))
            return 0;
        if ((irq == 15) && (dev->misc2 & MISC2_RI_OUT))
            return 0;
        if (((irq == 9) || (irq == 10)) && (dev->misc2 & MISC2_DMA))
            return 0;
    }
    return 1;
}

/* One CL-PD6729 interrupt output: the pin its level selects, active or not,
   as an ISA IRQ (active high) or open-drain (active low) as Extension Control
   1 says.  On ISA wiring an open-drain pin drives nothing here; on PCI wiring
   IRQ3/INTA# is the only pin connected, and left active-high it holds INTA#
   low while inactive. */
static void
pcic_pd6729_output(pcic_t *dev, int s, const char *what, int irq, int on, int inverted, uint16_t *want, int *inta)
{
    if (!pcic_irq_valid(irq))
        return;

    if (dev->isa_pins) {
        if (!inverted)
            *want |= on ? (1 << irq) : 0;
        else if (!(dev->warned & 1)) {
            dev->warned |= 1;
            pclog("PCIC: CL-PD6729 socket %c %s IRQ %d is open-drain on an ISA line: not emulated\n", 'A' + s, what, irq);
        }
        return;
    }

    if (irq != 3)
        return;
    if (inverted)
        *inta |= on;
    else {
        *inta |= !on;
        if (!(dev->warned & 2)) {
            dev->warned |= 2;
            pclog("PCIC: CL-PD6729 socket %c %s IRQ on INTA# is active-high: INTA# held while inactive\n", 'A' + s, what);
        }
    }
}

/* Every IRQ line from everything that may drive one: each socket's status
   changes on its status change IRQ, each card's IREQ on the IRQ it is
   steered to -- or, where the 82092AA's PPIRR says so, on INTA#.  Only the
   lines that change are told to the PIC.  On the CL-PD6722 either may be
   pulsed instead (Misc Control 1 bits 2 and 3): the line is driven only
   for a moment when the interrupt comes, an edge for the PIC, and left
   free for others to share. */
static void
pcic_irq_refresh(pcic_t *dev)
{
    uint16_t want  = 0;
    uint16_t pulse = 0;
    int      inta  = 0;

    for (int s = 0; s < dev->nsock; s++) {
        pcic_socket_t *sock  = &dev->sock[s];
        const uint8_t  ctl   = dev->reg[s][REG_INTCTL];
        const uint8_t  misc1 = (dev->chip == PCIC_CHIP_PD6722) ? dev->reg[s][REG_MISC1] : 0;
        const int      cirq  = dev->reg[s][REG_CSCINT] >> 4;
        const int      csc   = sock->sw_irq || (dev->reg[s][REG_CSC] & dev->reg[s][REG_CSCINT] & CSC_EVENTS);
        const int      card  = sock->card && sock->live && sock->ireq && (ctl & INTCTL_IOCARD);

        if (dev->chip == PCIC_CHIP_PD6729) {
            const uint8_t ctl1 = dev->ext[s][EXT_CTL1];

            pcic_pd6729_output(dev, s, "card", ctl & INTCTL_IRQ, card, ctl1 & CTL1_CARD_INV, &want, &inta);
            pcic_pd6729_output(dev, s, "management", cirq, csc && !(ctl & INTCTL_NO_MGMT), ctl1 & CTL1_MGMT_INV, &want, &inta);
            sock->csc_on  = csc;
            sock->card_on = card;
            continue;
        }

        if (dev->route & (1 << (s << 1)))
            inta |= csc;
        else if (csc && pcic_irq_pin(dev, cirq)) {
            if (!(misc1 & MISC1_PULSE_CSC))
                want |= 1 << cirq;
            else if (!sock->csc_on)
                pulse |= 1 << cirq;
        }
        if (dev->route & (2 << (s << 1)))
            inta |= card;
        else if (card && pcic_irq_pin(dev, ctl & INTCTL_IRQ)) {
            if (!(misc1 & MISC1_PULSE_IRQ))
                want |= 1 << (ctl & INTCTL_IRQ);
            else if (!sock->card_on)
                pulse |= 1 << (ctl & INTCTL_IRQ);
        }
        sock->csc_on  = csc;
        sock->card_on = card;
    }

    for (int irq = 0; irq < 16; irq++) {
        const uint16_t bit = 1 << irq;
        if ((want ^ dev->irq_lines) & bit) {
            if (want & bit)
                picint(bit);
            else
                picintc(bit);
        }
        /* A pulse: the edge latches in the PIC, the line is not held. */
        if ((pulse & bit) && !(want & bit))
            picint(bit);
    }
    dev->irq_lines = want;

    if (dev->inta && (inta != dev->inta_level))
        dev->inta(dev->inta_priv, inta);
    dev->inta_level = inta;
}

/* A status change on a socket: latched in 0x04, an interrupt if 0x05
   enables it. */
static void
pcic_status_change(pcic_t *dev, int s, uint8_t bits)
{
    dev->reg[s][REG_CSC] |= bits;
    pcic_irq_refresh(dev);
}

/* VCC is on: Power Control bit 4 (5 V or 3.3 V); on the 82092AA also with
   automatic power switching (bit 5, 3.2.1.3) and a card in the socket; on
   the VG-469 not with the reserved voltage selected. */
static int
pcic_vcc_on(const pcic_t *dev, int s)
{
    const uint8_t power = dev->reg[s][REG_POWER];

    if ((dev->chip == PCIC_CHIP_VG469) && ((dev->vg.vsel[s] & VG_VSEL_VCC) == VG_VSEL_RESERVED))
        return 0;
    if (power & POWER_VCC)
        return 1;
    return (dev->chip == PCIC_CHIP_I82092AA) && (power & POWER_AUTO) && dev->sock[s].card;
}

/* The card is live when powered, its outputs enabled and RESET released;
   going live or dropping out of it resets the card.  Live, its READY comes
   up: a ready change. */
static void
pcic_card_power_update(pcic_t *dev, int s)
{
    pcic_socket_t *sock = &dev->sock[s];
    const int      live = sock->card && pcic_vcc_on(dev, s) && (dev->reg[s][REG_POWER] & POWER_OUT) &&
                         (dev->reg[s][REG_INTCTL] & INTCTL_NRESET);

    if (live != sock->live) {
        pcic_log("PCIC: socket %c card %s\n", 'A' + s, live ? "live" : "off / in reset");
        sock->live = live;
        if (sock->card && sock->card->reset)
            sock->card->reset(sock->card->priv);
        if (live && !(dev->reg[s][REG_INTCTL] & INTCTL_IOCARD))
            dev->reg[s][REG_CSC] |= CSC_READY;
    }
    pcic_irq_refresh(dev);
}

/* --- I/O windows ---------------------------------------------------------- */

/* The CL-PD6722 in Suspend (Misc Control 2 bit 2) makes no card cycles. */
static int
pcic_suspended(const pcic_t *dev)
{
    return (dev->chip == PCIC_CHIP_PD6722) && (dev->misc2 & MISC2_SUSPEND);
}

static pcic_socket_t *
pcic_io_socket(void *priv)
{
    pcic_socket_t *sock = (pcic_socket_t *) priv;

    if (!sock->card || !sock->live || !(pcic_inst->reg[sock->s][REG_INTCTL] & INTCTL_IOCARD) || !sock->card->io_read ||
        pcic_suspended(pcic_inst))
        return NULL;
    return sock;
}

/* The I/O window a host port is in; -1 for none. */
static int
pcic_io_win(const pcic_socket_t *sock, uint16_t port)
{
    for (int w = 0; w < PCIC_IOWIN; w++)
        if (sock->io_len[w] && (port >= sock->io_base[w]) && ((uint32_t) (port - sock->io_base[w]) < sock->io_len[w]))
            return w;
    return -1;
}

/* --- Card cycle timing ---------------------------------------------------- */

/* The CPU held while a card cycle takes longer than the bus cycle it is
   charged as anyway. */
static void
pcic_wait_ns(double ns)
{
    if (ns > 0.0)
        sub_cycles((int) (ns * cpuclock / 1.0e9));
}

/* CL-PD6722: a cycle with timing set 0 or 1 -- setup, command and recovery,
   each (prescaler x value) + 1 internal clocks (data sheet chapter 10,
   15.3.6) -- beyond set 0's reset timing, which is an ISA bus cycle's. */
static double
pcic_pd67_extra_ns(const pcic_t *dev, int s, int set)
{
    static const int pres[4] = { 1, 16, 256, 8192 };
    const uint8_t   *t       = &dev->reg[s][REG_TIMING + (set ? 3 : 0)];
    const double     tcp     = (dev->misc2 & MISC2_BYPASS) ? PD67_TCP_BYPASS_NS : PD67_TCP_NS;
    int              clocks  = 0;

    for (int i = 0; i < 3; i++)
        clocks += (pres[t[i] >> 6] * (t[i] & 0x3f)) + 1;
    return (clocks * tcp) - (PD67_BASE_CLOCKS * PD67_TCP_NS);
}

/* 82365SL: additional wait states, each an ISA clock (SYSCLK). */
static void
pcic_wait_states(int n)
{
    if (n > 0)
        sub_cycles((int) (n * isa_timing));
}

/* --- I/O windows (continued) ---------------------------------------------- */

/* The card's address for a host port: on the CL-PD67xx plus the window's
   offset, 36h-37h for window 0, 38h-39h for window 1, bit 0 always 0
   (CL-PD6710 data sheet 7.6, 7.7).  The 82092AA has no offsets (its I/O
   mapping registers are 07h-0Fh, 3.2.3), nor the 82365SL (36h-39h are
   reserved): the host port is the card's. */
static uint16_t
pcic_io_card_port(const pcic_socket_t *sock, uint16_t port)
{
    const int w = pcic_io_win(sock, port);

    if (((pcic_inst->chip != PCIC_CHIP_PD6722) && (pcic_inst->chip != PCIC_CHIP_PD6729)) || (w < 0))
        return port;
    const uint8_t *off = &pcic_inst->reg[sock->s][REG_IO_OFFSET + (w << 1)];
    return (uint16_t) (port + ((off[0] & 0xfe) | (off[1] << 8)));
}

/* Whether a 16-bit host cycle reaches the card as one 16-bit cycle: I/O
   Window Control (07h) bit 0/4 the window's data size, or with bit 1/5 the
   card's -IOIS16 (a card with 16-bit I/O asserts it); an 8-bit path splits
   it into two 8-bit cycles (CL-PD6710 data sheet 7.1, i82365SL p. 26;
   82092AA 3.2.3.1: the data size only, the other bits are reserved).  On
   the CL-PD6722 a window with a data mask (extended 01h/02h) is 8-bit on
   the ISA side whatever 07h says (9.7.1). */
static int
pcic_io_wide(const pcic_socket_t *sock, uint16_t port, int card_16)
{
    const int w = pcic_io_win(sock, port);

    if (w < 0)
        return card_16;

    const uint8_t ctl = pcic_inst->reg[sock->s][REG_IOCTL] >> (w << 2);

    if (pcic_inst->chip == PCIC_CHIP_I82092AA)
        return card_16 && (ctl & 0x01);
    if ((pcic_inst->chip == PCIC_CHIP_PD6722) && pcic_inst->ext[sock->s][EXT_MASK0 + w])
        return 0;
    return card_16 && ((ctl & 0x02) || (ctl & 0x01));
}

/* What a card I/O cycle through the window at port costs: on the CL-PD6722
   its timing set (07h bit 3/7); on the 82365SL one more wait state for a
   16-bit cycle with 07h bit 3/7 set (the 8-bit zero wait state bits 2/6
   leave a standard cycle, which is not charged). */
static void
pcic_io_wait(const pcic_socket_t *sock, uint16_t port, int wide)
{
    const int     w   = pcic_io_win(sock, port);
    const uint8_t ctl = (w < 0) ? 0 : (pcic_inst->reg[sock->s][REG_IOCTL] >> (w << 2));

    if (pcic_inst->chip == PCIC_CHIP_PD6722)
        pcic_wait_ns(pcic_pd67_extra_ns(pcic_inst, sock->s, ctl & 0x08));
    else if ((pcic_inst->chip == PCIC_CHIP_I82365SL) && wide && (ctl & 0x08))
        pcic_wait_states(1);
}

/* The read data bits the CL-PD6722 does not drive -- read as 1s here, so
   another device's answer at the same port shows through (the ISA bus
   ANDs them): the window's data mask, and bit 7 at 3F7h/377h with Misc
   Control 2 bit 5 (the floppy disk change bit beside an ATA card's
   registers, 9.3, 9.7.1). */
static uint8_t
pcic_io_float(const pcic_socket_t *sock, uint16_t port)
{
    const int w = pcic_io_win(sock, port);
    uint8_t   m = 0;

    if (pcic_inst->chip != PCIC_CHIP_PD6722)
        return 0;
    if (w >= 0)
        m = pcic_inst->ext[sock->s][EXT_MASK0 + w];
    if ((pcic_inst->misc2 & MISC2_FLOAT_D7) && ((port == 0x3f7) || (port == 0x377)))
        m |= 0x80;
    return m;
}

static uint8_t
pcic_io_readb(uint16_t port, void *priv)
{
    const pcic_socket_t *sock = pcic_io_socket(priv);

    if (!sock)
        return 0xff;
    pcic_io_wait(sock, port, pcic_io_wide(sock, port, sock->card->io_readw != NULL));
    return sock->card->io_read(pcic_io_card_port(sock, port), sock->card->priv) | pcic_io_float(sock, port);
}

static uint16_t
pcic_io_readw(uint16_t port, void *priv)
{
    const pcic_socket_t *sock = pcic_io_socket(priv);
    uint16_t             mask;
    uint16_t             cport;

    if (!sock)
        return 0xffff;
    mask  = pcic_io_float(sock, port) | (pcic_io_float(sock, port + 1) << 8);
    cport = pcic_io_card_port(sock, port);
    if (pcic_io_wide(sock, port, sock->card->io_readw != NULL)) {
        pcic_io_wait(sock, port, 1);
        return sock->card->io_readw(cport, sock->card->priv) | mask;
    }
    pcic_io_wait(sock, port, 0);
    pcic_io_wait(sock, port, 0);
    /* Two card cycles, the low byte first. */
    const uint8_t lo = sock->card->io_read(cport, sock->card->priv);
    return (lo | (sock->card->io_read(cport + 1, sock->card->priv) << 8)) | mask;
}

static void
pcic_io_writeb(uint16_t port, uint8_t val, void *priv)
{
    const pcic_socket_t *sock = pcic_io_socket(priv);

    if (sock && sock->card->io_write) {
        pcic_io_wait(sock, port, pcic_io_wide(sock, port, sock->card->io_writew != NULL));
        sock->card->io_write(pcic_io_card_port(sock, port), val, sock->card->priv);
    }
}

static void
pcic_io_writew(uint16_t port, uint16_t val, void *priv)
{
    const pcic_socket_t *sock = pcic_io_socket(priv);

    if (!sock || !sock->card->io_write)
        return;
    if (pcic_io_wide(sock, port, sock->card->io_writew != NULL)) {
        pcic_io_wait(sock, port, 1);
        sock->card->io_writew(pcic_io_card_port(sock, port), val, sock->card->priv);
    } else {
        pcic_io_wait(sock, port, 0);
        pcic_io_wait(sock, port, 0);
        port = pcic_io_card_port(sock, port);
        sock->card->io_write(port, val & 0xff, sock->card->priv);
        sock->card->io_write(port + 1, val >> 8, sock->card->priv);
    }
}

static void
pcic_io_remap(pcic_t *dev, int s, int w)
{
    pcic_socket_t *sock  = &dev->sock[s];
    const uint8_t *r     = &dev->reg[s][REG_IO_BASE + (w << 2)];
    const uint16_t start = r[0] | (r[1] << 8);
    const uint16_t stop  = r[2] | (r[3] << 8);
    const int      on    = sock->card && dev->io_on && (dev->reg[s][REG_WINEN] & (0x40 << w)) && (stop >= start);

    if (sock->io_len[w]) {
        io_removehandler(sock->io_base[w], sock->io_len[w],
                         pcic_io_readb, pcic_io_readw, NULL, pcic_io_writeb, pcic_io_writew, NULL, sock);
        sock->io_len[w] = 0;
        /* The other window keeps the ports the two shared. */
        if (sock->io_len[w ^ 1])
            io_sethandler(sock->io_base[w ^ 1], sock->io_len[w ^ 1],
                          pcic_io_readb, pcic_io_readw, NULL, pcic_io_writeb, pcic_io_writew, NULL, sock);
    }
    if (on) {
        sock->io_base[w] = start;
        sock->io_len[w]  = stop - start + 1;
        io_sethandler(sock->io_base[w], sock->io_len[w],
                      pcic_io_readb, pcic_io_readw, NULL, pcic_io_writeb, pcic_io_writew, NULL, sock);
        pcic_log("PCIC: socket %c I/O window %d = %04X-%04X\n", 'A' + s, w, start, stop);
    }
}

/* --- Memory windows ------------------------------------------------------- */

/* The card address behind a host address: 1 for attribute memory, 0 for
   common memory, -1 when the card is not answering. */
static int
pcic_mem_card_addr(const pcic_win_t *win, uint32_t addr, uint32_t *caddr)
{
    const pcic_t  *dev = win->pcic;
    const uint8_t *r   = &dev->reg[win->socket][REG_MEM_BASE + (win->win << 3)];
    const uint32_t off = (r[4] | ((r[5] & 0x3f) << 8)) << 12;

    if (!dev->sock[win->socket].card || !dev->sock[win->socket].live)
        return -1;
    /* The CL-PD6722 suspended, or its socket in ATA mode, which makes no
       memory cycles (data sheet 9.3, chapter 11). */
    if (pcic_suspended(dev) || ((dev->chip == PCIC_CHIP_PD6722) && (dev->reg[win->socket][REG_ATA] & ATA_MODE)))
        return -1;
    *caddr = (addr + off) & 0x3ffffff;
    return !!(r[5] & 0x40);
}

/* What a card memory cycle through the window costs: on the CL-PD6722 its
   timing set (stop high bits 7:6, 00 set 0, else set 1; 8.4), but for
   writes, which the write FIFO takes at once (15.3, note 3); on the
   82365SL, in a 16-bit window (start high bit 7), the 0-3 wait states of
   stop high bits 7:6 (p. 3-156).  n cycles at once. */
static void
pcic_mem_wait(const pcic_win_t *win, int write, int n)
{
    const pcic_t  *dev = win->pcic;
    const uint8_t *r   = &dev->reg[win->socket][REG_MEM_BASE + (win->win << 3)];

    if ((dev->chip == PCIC_CHIP_PD6722) && !write)
        pcic_wait_ns(n * pcic_pd67_extra_ns(dev, win->socket, r[3] & 0xc0));
    else if ((dev->chip == PCIC_CHIP_I82365SL) && (r[1] & 0x80))
        pcic_wait_states(n * (r[3] >> 6));
}

/* A 16-bit host cycle is one card cycle through a 16-bit window (start high
   bit 7), two through an 8-bit one. */
static int
pcic_mem_cycles(const pcic_win_t *win)
{
    return (win->pcic->reg[win->socket][REG_MEM_BASE + (win->win << 3) + 1] & 0x80) ? 1 : 2;
}

static uint8_t
pcic_mem_rb(const pcic_win_t *win, uint32_t addr)
{
    const pccard_t *card;
    uint32_t        caddr;

    switch (pcic_mem_card_addr(win, addr, &caddr)) {
        case 1:
            card = win->pcic->sock[win->socket].card;
            return card->attr_read ? card->attr_read(caddr, card->priv) : 0xff;
        case 0:
            card = win->pcic->sock[win->socket].card;
            return card->common_read ? card->common_read(caddr, card->priv) : 0xff;
        default:
            return 0xff;
    }
}

static uint8_t
pcic_mem_readb(uint32_t addr, void *priv)
{
    const pcic_win_t *win = (pcic_win_t *) priv;
    uint32_t          caddr;

    if (pcic_mem_card_addr(win, addr, &caddr) >= 0)
        pcic_mem_wait(win, 0, 1);
    return pcic_mem_rb(win, addr);
}

static uint16_t
pcic_mem_readw(uint32_t addr, void *priv)
{
    const pcic_win_t *win = (pcic_win_t *) priv;
    uint32_t          caddr;

    if (pcic_mem_card_addr(win, addr, &caddr) >= 0)
        pcic_mem_wait(win, 0, pcic_mem_cycles(win));
    /* Two card cycles, the low byte first. */
    const uint8_t lo = pcic_mem_rb(win, addr);
    return lo | (pcic_mem_rb(win, addr + 1) << 8);
}

static void
pcic_mem_wb(const pcic_win_t *win, uint32_t addr, uint8_t val)
{
    const uint8_t    *r   = &win->pcic->reg[win->socket][REG_MEM_BASE + (win->win << 3)];
    const pccard_t   *card;
    uint32_t          caddr;

    if (r[5] & 0x80) /* write-protected window */
        return;
    switch (pcic_mem_card_addr(win, addr, &caddr)) {
        case 1:
            card = win->pcic->sock[win->socket].card;
            if (card->attr_write)
                card->attr_write(caddr, val, card->priv);
            break;
        case 0:
            card = win->pcic->sock[win->socket].card;
            if (card->common_write)
                card->common_write(caddr, val, card->priv);
            break;
        default:
            break;
    }
}

static void
pcic_mem_writeb(uint32_t addr, uint8_t val, void *priv)
{
    const pcic_win_t *win = (pcic_win_t *) priv;
    uint32_t          caddr;

    if (pcic_mem_card_addr(win, addr, &caddr) >= 0)
        pcic_mem_wait(win, 1, 1);
    pcic_mem_wb(win, addr, val);
}

static void
pcic_mem_writew(uint32_t addr, uint16_t val, void *priv)
{
    const pcic_win_t *win = (pcic_win_t *) priv;
    uint32_t          caddr;

    if (pcic_mem_card_addr(win, addr, &caddr) >= 0)
        pcic_mem_wait(win, 1, pcic_mem_cycles(win));
    pcic_mem_wb(win, addr, val & 0xff);
    pcic_mem_wb(win, addr + 1, val >> 8);
}

/* A window from its start to its stop, 4 KB granules within a 16 MB page:
   ISA's on the CL-PD6722, the socket's Card Memory Page (26h, A31-A24) on
   the 82092AA (3.2.1.9), the window's own extended register (05h-09h) on the
   CL-PD6729; both also need memory space enabled. */
static void
pcic_mem_remap(pcic_t *dev, int s, int w)
{
    pcic_socket_t *sock  = &dev->sock[s];
    const uint8_t *r     = &dev->reg[s][REG_MEM_BASE + (w << 3)];
    const uint32_t page  = (dev->chip == PCIC_CHIP_I82092AA) ? ((uint32_t) dev->reg[s][REG_CPAGE] << 24)
                         : ((dev->chip == PCIC_CHIP_PD6729) ? ((uint32_t) dev->ext[s][EXT_MEM_UPPER + w] << 24) : 0);
    const uint32_t start = page | ((uint32_t) (r[0] | ((r[1] & 0x0f) << 8)) << 12);
    const uint32_t stop  = page | ((uint32_t) (r[2] | ((r[3] & 0x0f) << 8)) << 12) | 0xfff;

    if (sock->card && dev->mem_on && (dev->reg[s][REG_WINEN] & (1 << w)) && (stop > start)) {
        mem_mapping_set_addr(&sock->mem[w], start, stop - start + 1);
        pcic_log("PCIC: socket %c memory window %d = %08X-%08X, %s memory\n", 'A' + s, w, start, stop,
                 (r[5] & 0x40) ? "attribute" : "common");
    } else
        mem_mapping_disable(&sock->mem[w]);
}

static void
pcic_remap_all(pcic_t *dev, int s)
{
    for (int w = 0; w < PCIC_IOWIN; w++)
        pcic_io_remap(dev, s, w);
    for (int w = 0; w < PCIC_MEMWIN; w++)
        pcic_mem_remap(dev, s, w);
}

/* --- Registers ------------------------------------------------------------ */

static uint8_t
pcic_status_read(const pcic_t *dev, int s)
{
    const pcic_socket_t *sock = &dev->sock[s];
    const uint8_t        set  = ((dev->chip == PCIC_CHIP_PD6729) || (dev->chip == PCIC_CHIP_VG469)) ? 0x80 : 0x00; /* bit 7 always reads 1 */
    uint8_t              ret;

    /* No card: both card-detect bits clear, no power, not ready. */
    if (!sock->card)
        return set;
    ret = set | STATUS_CD | STATUS_BVD;
    if (pcic_vcc_on(dev, s))
        ret |= STATUS_POWER;
    if (sock->live)
        ret |= STATUS_READY;
    return ret;
}

/* The 82092AA's reads where they differ from the CL-PD6722's (data sheet
   3.2); -1 for the others. */
static int
pcic_reg_read_i82092(pcic_t *dev, int s, int r)
{
    uint8_t ret;

    switch (r) {
        /* Card Status Change (3.2.1.4): a bit reads 0 while 05h does not
           enable it; a read clears them all, unless they are acknowledged
           by writing 1s (Global Control bit 2). */
        case REG_CSC:
            ret = dev->reg[s][r] & dev->reg[s][REG_CSCINT] & CSC_EVENTS;
            if (!(dev->gctrl & GCTRL_EXPLICIT_ACK)) {
                dev->reg[s][r] = 0x00;
                pcic_irq_refresh(dev);
            }
            return ret;

        /* One Global Control and one Global Security Control, whichever
           socket's index reaches them (3.2.1.6, 3.2.1.7); HOLDLED (bit 0)
           is inactive. */
        case REG_GCTRL:
            return dev->gctrl;
        case REG_GSCTRL:
            return dev->gsctrl | 0x01;

        /* Card Detect and General Control (3.2.1.8): VS1/VS2 read high, as
           with a 5 V card or none; the software interrupt bit reads 0. */
        case REG_MISC1:
            return (dev->reg[s][r] & 0x02) | 0xc0;

        case REG_STATUS:
            return pcic_status_read(dev, s);

        default:
            return -1;
    }
}

/* The 82365SL's reserved registers (data sheet, PCIC Registers Table): the
   ones the CL-PD67xx made its extensions.  They read 00h and keep nothing. */
static int
pcic_i82365_reserved(int r)
{
    switch (r) {
        case REG_MISC1:
        case REG_FIFO:
        case REG_MISC2:
        case REG_CHIP_INFO:
        case REG_ATA:
        case REG_ATA + 1:
        case REG_EXT_INDEX:
        case REG_EXT_DATA:
            return 1;
        default:
            return r >= REG_IO_OFFSET;
    }
}

/* The CL-PD6722's extended registers (2Fh, by 2Eh): kept and read back,
   but socket B's External Data, whose bits 3:0 are the sockets' VS1#/VS2#
   levels (9.7.5, chapter 13) while its GPSTB is not a write port -- all
   high, as a 5 V card or an empty socket leaves them. */
static uint8_t
pcic_ext_read(const pcic_t *dev, int s, int x)
{
    if ((s == 1) && (x == EXT_DATA) && !(dev->ext[1][EXT_CTL2] & 0x10))
        return (dev->ext[1][EXT_DATA] & 0xf0) | 0x0f;
    return dev->ext[s][x];
}

/* The CL-PD6729's (its index is 8 bits, 40h and up is not there): socket B's
   External Data has the voltage sense pins, bits 3:2 its own and 1:0 socket
   A's, high for a 5 V card or an empty socket unless the pull-ups are off. */
static uint8_t
pcic_ext_read_pd6729(const pcic_t *dev, int s, int x)
{
    uint8_t ret;

    switch (x) {
        case EXT_DATA:
            if (s == 0)
                break;
            ret = dev->ext[1][EXT_DATA] & 0xf0;
            if (!(dev->ext[0][EXT_CTL1] & CTL1_PULLUP_OFF))
                ret |= 0x03;
            if (!(dev->ext[1][EXT_CTL1] & CTL1_PULLUP_OFF))
                ret |= 0x0c;
            return ret;
        case EXT_MASK_REV:
            return PD6729_REVISION;
        case EXT_PRODUCT:
            return 0x20;
        case EXT_CAP_A:
            return 0x21;
        case EXT_CAP_B:
            return 0x00;
        case EXT_IMPL_A ... EXT_IMPL_D:
            return dev->impl[x - EXT_IMPL_A];
        default:
            if (x >= 0x40)
                return 0xff;
            break;
    }
    return dev->ext[s][x];
}

static void
pcic_ext_write_pd6729(pcic_t *dev, int s, int x, uint8_t val)
{
    if ((x >= 0x40) || ((x >= EXT_MASK_REV) && (x <= EXT_CAP_B)))
        return;
    if ((x >= EXT_IMPL_A) && (x <= EXT_IMPL_D)) {
        dev->impl[x - EXT_IMPL_A] = val;
        return;
    }
    dev->ext[s][x] = val;
    if (x == EXT_CTL1)
        pcic_irq_refresh(dev);
    else if ((x >= EXT_MEM_UPPER) && (x < (EXT_MEM_UPPER + PCIC_MEMWIN)))
        pcic_mem_remap(dev, s, x - EXT_MEM_UPPER);
}

/* The VG-469's reads that are its own; -1 for the 82365SL's. */
static int
pcic_reg_read_vg469(const pcic_t *dev, int s, int r)
{
    const uint8_t misc = dev->vg.uniq[0][REG_VG_MISC - REG_VG_UNIQUE];
    const uint8_t ext  = dev->vg.uniq[0][REG_VG_EXTMODE - REG_VG_UNIQUE];

    switch (r) {
        case REG_IDENT:
            if (dev->vg.unlocked && (misc & VG_MISC_VADEMREV))
                return VG469_IDENT_VADEM;
            return ((ext & VG_EXTMODE_CSTEP) ? VG469_IDENT_C : VG469_IDENT_B) | (dev->vg.unlocked ? dev->vg.idrw : 0);

        case REG_CSC: /* cleared by writing 1s instead */
            return (dev->gctrl & GCTRL_EXPLICIT_ACK) ? dev->reg[s][r] : -1;

        case REG_GCTRL:
            return dev->gctrl;
        case REG_VG_VSENSE:
            return (ext & VG_EXTMODE_VSENSE) ? 0x0f : 0x00;
        case REG_VG_VSEL:
            return dev->vg.vsel[s];

        case REG_STATUS:
            return -1;

        default:
            if (r < REG_VG_UNIQUE)
                return dev->reg[s][r];
            if (!dev->vg.unlocked)
                return 0xff;
            return (r == REG_VG_MISC) ? (misc | VG_MISC_UNLOCK) : dev->vg.uniq[s][r - REG_VG_UNIQUE];
    }
}

static uint8_t
pcic_reg_read(pcic_t *dev, int s, int r)
{
    uint8_t ret;

    if (dev->chip == PCIC_CHIP_VG469) {
        const int v = pcic_reg_read_vg469(dev, s, r);

        if (v >= 0)
            return v;
    }
    if (dev->chip == PCIC_CHIP_I82092AA) {
        const int v = pcic_reg_read_i82092(dev, s, r);

        return (v >= 0) ? v : dev->reg[s][r];
    }
    if ((dev->chip == PCIC_CHIP_I82365SL) && pcic_i82365_reserved(r))
        return 0x00;

    switch (r) {
        case REG_IDENT:
            if (dev->chip == PCIC_CHIP_PD6729)
                return PD6729_IDENT;
            return (dev->chip == PCIC_CHIP_I82365SL) ? I82365_IDENT : PD6722_IDENT;

        case REG_MISC1:
            if (dev->chip == PCIC_CHIP_PD6729)
                return dev->reg[s][r];
            return dev->reg[s][r] | MISC1_5V;

        case REG_FIFO:
            return dev->reg[s][r] | FIFO_EMPTY;

        case REG_MISC2:
            return dev->misc2;

        case REG_STATUS:
            return pcic_status_read(dev, s);

        case REG_CSC:
            ret                       = dev->reg[s][r];
            dev->reg[s][r]            = 0x00;
            dev->sock[s].sw_irq       = 0;
            pcic_irq_refresh(dev);
            return ret;

        case REG_CHIP_INFO:
            ret = (dev->info_toggle ? 0x00 : 0xc0) | ((dev->chip == PCIC_CHIP_PD6729) ? PD6729_INFO : PD6722_INFO);
            dev->info_toggle ^= 1;
            return ret;

        case REG_EXT_DATA:
            if (dev->chip == PCIC_CHIP_PD6729)
                return pcic_ext_read_pd6729(dev, s, dev->reg[s][REG_EXT_INDEX]);
            return pcic_ext_read(dev, s, dev->reg[s][REG_EXT_INDEX] & 0x3f);

        default:
            return dev->reg[s][r];
    }
}

/* The windows a write to register r changes. */
static void
pcic_reg_remap(pcic_t *dev, int s, int r)
{
    if ((r >= REG_IO_BASE) && (r < REG_MEM_BASE))
        pcic_io_remap(dev, s, (r - REG_IO_BASE) >> 2);
    else if ((r >= REG_MEM_BASE) && (r < (REG_MEM_BASE + (PCIC_MEMWIN << 3))) && (((r - REG_MEM_BASE) & 7) < 6))
        pcic_mem_remap(dev, s, (r - REG_MEM_BASE) >> 3);
}

/* The 82092AA's writes where they differ from the CL-PD6722's (data sheet
   3.2): 1 when done here. */
static int
pcic_reg_write_i82092(pcic_t *dev, int s, int r, uint8_t val)
{
    switch (r) {
        /* Identification (3.2.1.1): the interface type (memory and I/O) is
           fixed, the 82365SL revision bits are the software's. */
        case REG_IDENT:
            dev->reg[s][r] = 0x80 | (val & 0x3f);
            return 1;

        /* Explicit write-back acknowledge: a 1 clears that change. */
        case REG_CSC:
            if (dev->gctrl & GCTRL_EXPLICIT_ACK) {
                dev->reg[s][r] &= ~val;
                pcic_irq_refresh(dev);
            }
            return 1;

        case REG_GCTRL:
            dev->gctrl = val & 0x7e;
            return 1;
        case REG_GSCTRL:
            dev->gsctrl = val & 0x06;
            return 1;

        /* The software card detect interrupt: a card detect change like a
           card going in or out, only while 05h enables those (3.2.1.8).
           Bit 1 (reset the card's configuration registers when it goes) is
           kept: a card taken out here is gone anyway. */
        case REG_MISC1:
            dev->reg[s][r] = val & 0x02;
            if ((val & MISC1_SW_IRQ) && (dev->reg[s][REG_CSCINT] & CSC_DETECT)) {
                pcic_log("PCIC: socket %c software interrupt\n", 'A' + s);
                pcic_status_change(dev, s, CSC_DETECT);
            }
            return 1;

        case REG_CPAGE:
            dev->reg[s][r] = val;
            for (int w = 0; w < PCIC_MEMWIN; w++)
                pcic_mem_remap(dev, s, w);
            return 1;

        default:
            /* Memory window stop high (3.2.4.4): the timing bits stay 101
               until PCICON enables the enhanced timing. */
            if ((r >= REG_MEM_BASE) && (r < (REG_MEM_BASE + (PCIC_MEMWIN << 3))) && (((r - REG_MEM_BASE) & 7) == 3)) {
                if (!dev->enh_timing)
                    val = (val & 0x1f) | (dev->reg[s][r] & 0xe0);
                dev->reg[s][r] = val;
                pcic_mem_remap(dev, s, (r - REG_MEM_BASE) >> 3);
                return 1;
            }
            return 0;
    }
}

/* The CL-PD67xx's registers beyond the 82365SL's that do something when
   written (CL-PD6710/'22 data sheet chapters 9 and 10): 1 when done here. */
static int
pcic_reg_write_pd6722(pcic_t *dev, int s, int r, uint8_t val)
{
    switch (r) {
        /* One Misc Control 2 for the chip, whichever socket's index reaches
           it: suspend, the clock, and which IRQ pins stay IRQs. */
        case REG_MISC2:
            dev->misc2 = val;
            pcic_irq_refresh(dev);
            return 1;

        /* FIFO Control: a 1 in bit 7 flushes the write FIFO, which is always
           empty here; bits 6:0 are scratchpad. */
        case REG_FIFO:
            dev->reg[s][r] = val & 0x7f;
            return 1;

        /* VCC Power locked by Extension Control 1 bit 0 (9.7.2). */
        case REG_POWER:
            if (dev->ext[s][EXT_CTL1] & CTL1_VCC_LOCK)
                val = (val & ~POWER_VCC) | (dev->reg[s][r] & POWER_VCC);
            dev->reg[s][r] = val;
            pcic_card_power_update(dev, s);
            return 1;

        default:
            return 0;
    }
}

/* The VG-469's writes that are its own: 1 when done here. */
static int
pcic_reg_write_vg469(pcic_t *dev, int s, int r, uint8_t val)
{
    switch (r) {
        case REG_IDENT:
            if (dev->vg.unlocked)
                dev->vg.idrw = val & VG469_IDENT_RW;
            return 1;

        case REG_CSC:
            if (dev->gctrl & GCTRL_EXPLICIT_ACK) {
                dev->reg[s][r] &= ~val;
                if (!(dev->reg[s][r] & CSC_DETECT))
                    dev->sock[s].sw_irq = 0;
                pcic_irq_refresh(dev);
            }
            return 1;

        case REG_GCTRL:
            dev->gctrl = val & 0x0f;
            return 1;
        case REG_VG_VSENSE:
            return 1;
        case REG_VG_VSEL:
            dev->vg.vsel[s] = (val & VG_VSEL_BITS) | (dev->vg.vsel[s] & VG_VSEL_STICKY);
            pcic_card_power_update(dev, s);
            return 1;

        default:
            if (r < REG_VG_UNIQUE)
                return 0;
            if (!dev->vg.unlocked)
                return 1;
            if (r == REG_VG_MISC) {
                dev->vg.uniq[0][r - REG_VG_UNIQUE] = val;
                if (!(val & VG_MISC_UNLOCK))
                    dev->vg.unlocked = 0;
            } else   /* 3Bh bit 0, Plug and Play: not there */
                dev->vg.uniq[s][r - REG_VG_UNIQUE] = (r == REG_VG_GPIO) ? (val & 0xfe) : val;
            return 1;
    }
}

static void
pcic_reg_write(pcic_t *dev, int s, int r, uint8_t val)
{
    if (dev->chip == PCIC_CHIP_VG469) {
        if (pcic_reg_write_vg469(dev, s, r, val))
            return;
        /* The software card detect interrupt needs 05h to enable those. */
        if ((r == REG_MISC1) && !(dev->reg[s][REG_CSCINT] & CSC_DETECT))
            val &= ~MISC1_SW_IRQ;
    }
    if ((dev->chip == PCIC_CHIP_I82092AA) && pcic_reg_write_i82092(dev, s, r, val))
        return;
    if ((dev->chip == PCIC_CHIP_I82365SL) && pcic_i82365_reserved(r))
        return;
    if (((dev->chip == PCIC_CHIP_PD6722) || (dev->chip == PCIC_CHIP_PD6729)) && pcic_reg_write_pd6722(dev, s, r, val))
        return;

    switch (r) {
        case REG_IDENT:
        case REG_STATUS:
        case REG_CSC:
            break;

        case REG_CHIP_INFO:
            if ((dev->chip == PCIC_CHIP_PD6722) || (dev->chip == PCIC_CHIP_PD6729))
                dev->info_toggle = 0;
            else
                dev->reg[s][r] = val;
            break;

        case REG_EXT_DATA:
            if (dev->chip == PCIC_CHIP_PD6729)
                pcic_ext_write_pd6729(dev, s, dev->reg[s][REG_EXT_INDEX], val);
            else if (dev->chip == PCIC_CHIP_PD6722)
                dev->ext[s][dev->reg[s][REG_EXT_INDEX] & 0x3f] = val;
            else
                dev->reg[s][r] = val;
            break;

        case REG_MISC1:
            /* The software interrupt fires once per write that sets it; the
               bit does not stay set, so the next probe can fire it again.
               On the CL-PD6729 the bit is scratchpad. */
            if ((val & MISC1_SW_IRQ) && (dev->chip != PCIC_CHIP_PD6729)) {
                val &= ~MISC1_SW_IRQ;
                dev->reg[s][REG_CSC] |= CSC_DETECT;
                dev->sock[s].sw_irq = 1;
                pcic_log("PCIC: socket %c software interrupt on IRQ %d\n", 'A' + s, dev->reg[s][REG_CSCINT] >> 4);
            }
            dev->reg[s][r] = val;
            pcic_irq_refresh(dev);
            break;

        case REG_CSCINT:
            dev->reg[s][r] = val;
            pcic_irq_refresh(dev);
            break;

        case REG_POWER:
        case REG_INTCTL:
            dev->reg[s][r] = val;
            pcic_card_power_update(dev, s);
            break;

        case REG_WINEN:
            dev->reg[s][r] = val;
            pcic_remap_all(dev, s);
            break;

        default:
            dev->reg[s][r] = val;
            pcic_reg_remap(dev, s, r);
            break;
    }
}

static uint8_t
pcic_read(uint16_t port, void *priv)
{
    pcic_t *dev = (pcic_t *) priv;

    dev->vg.seq = 0;
    if ((dev->chip == PCIC_CHIP_VG469) && !dev->vg.valid)
        return 0xff;
    if (!(port & 1))
        return dev->index;
    if ((dev->index >> 6) >= dev->nsock)
        return 0xff;
    return pcic_reg_read(dev, dev->index >> 6, dev->index & 0x3f);
}

static void
pcic_write(uint16_t port, uint8_t val, void *priv)
{
    pcic_t *dev = (pcic_t *) priv;

    if (!(port & 1)) {
        /* The VG-469 unlocks 38h-3Fh at 0Eh and 37h in a row. */
        if (dev->vg.seq && (val == 0x37))
            dev->vg.unlocked = 1;
        dev->vg.seq   = (val == 0x0e);
        dev->vg.valid = 1;
        dev->index    = val;
        return;
    }
    dev->vg.seq = 0;
    if ((dev->chip == PCIC_CHIP_VG469) && !dev->vg.valid)
        return;
    if ((dev->index >> 6) < dev->nsock)
        pcic_reg_write(dev, dev->index >> 6, dev->index & 0x3f, val);
}

/* --- Cards ---------------------------------------------------------------- */

/* Put what socket s should hold into it.  A different card from before --
   one in, one out, or one for another -- is a card detect change. */
static void
pcic_socket_set(pcic_t *dev, int s)
{
    pcic_socket_t  *sock = &dev->sock[s];
    const pccard_t *card = pcic_fitted[s];

    if (sock->card == card)
        return;
    pcic_log("PCIC: socket %c %s\n", 'A' + s, card ? "card inserted" : "card removed");
    if (sock->live && sock->card && sock->card->reset)
        sock->card->reset(sock->card->priv);   /* power gone from the old one */
    /* The CL-PD67xx clears VCC Power when a card is taken out, unless
       Extension Control 1 bit 1 says not to (9.7.2). */
    if (((dev->chip == PCIC_CHIP_PD6722) || (dev->chip == PCIC_CHIP_PD6729)) && sock->card && !card && !(dev->ext[s][EXT_CTL1] & CTL1_KEEP_VCC))
        dev->reg[s][REG_POWER] &= ~POWER_VCC;
    if (dev->chip == PCIC_CHIP_VG469)
        dev->vg.vsel[s] &= ~VG_VSEL_STICKY;
    sock->card = card;
    sock->live = 0;
    sock->ireq = 0;
    pcic_remap_all(dev, s);
    pcic_card_power_update(dev, s);
    if (dev->running)
        pcic_status_change(dev, s, CSC_DETECT);
}

void
pcmcia_insert(int socket, const pccard_t *card)
{
    if ((socket < 0) || (socket >= PCIC_SOCKETS))
        return;
    pcic_fitted[socket] = card;
    if (pcic_inst && (socket < pcic_inst->nsock))
        pcic_socket_set(pcic_inst, socket);
}

void
pcmcia_card_irq(int socket, int level)
{
    pcic_t *dev = pcic_inst;

    if (!dev || (socket < 0) || (socket >= dev->nsock))
        return;
    dev->sock[socket].ireq = !!level;
    pcic_irq_refresh(dev);
}

const char *
pcmcia_socket_card_name(int socket)
{
    if ((socket < 0) || (socket >= PCIC_SOCKETS) || !pcic_fitted[socket])
        return NULL;
    return pcic_fitted[socket]->name ? pcic_fitted[socket]->name : "PC Card";
}

int
pcmcia_controller_present(void)
{
    return pcic_inst != NULL;
}

int
pcmcia_controller_socket_count(void)
{
    return pcic_inst ? pcic_inst->nsock : 0;
}

/* --- The core ------------------------------------------------------------- */

/* The UI's hot-plug requests, on the emulation thread. */
static void
pcic_poll(void *priv)
{
    pcic_t *dev = (pcic_t *) priv;

    timer_on_auto(&dev->poll_timer, POLL_US);
    dev->running = 1;
    pcmcia_slots_poll();
}

void
pcic_regs_reset(pcic_t *dev)
{
    memset(dev->reg, 0, sizeof(dev->reg));
    memset(dev->ext, 0, sizeof(dev->ext));
    memset(&dev->vg, 0, sizeof(dev->vg));
    dev->index       = 0;
    dev->info_toggle = 0;
    dev->gctrl       = 0;
    dev->gsctrl      = 0;
    dev->misc2       = 0;
    memcpy(dev->impl, pd6729_impl_reset, sizeof(dev->impl));
    if ((dev->chip == PCIC_CHIP_PD6722) || (dev->chip == PCIC_CHIP_PD6729)) {
        /* Low-power dynamic mode on, the timing sets an ISA bus cycle and
           one with a wait state more (data sheet 9.3, chapter 10). */
        dev->misc2 = MISC2_LOWPOWER;
        for (int s = 0; s < dev->nsock; s++)
            memcpy(&dev->reg[s][REG_TIMING], pd67_timing_reset, sizeof(pd67_timing_reset));
    }
    if (dev->chip == PCIC_CHIP_I82092AA) {
        for (int s = 0; s < dev->nsock; s++) {
            dev->reg[s][REG_IDENT] = I82092_IDENT;
            for (int w = 0; w < PCIC_MEMWIN; w++)
                dev->reg[s][REG_MEM_BASE + (w << 3) + 3] = I82092_SMSTH;
        }
    }

    /* Power off, RESET asserted, every window closed, nothing pending. */
    for (int s = 0; s < dev->nsock; s++) {
        dev->sock[s].ireq    = 0;
        dev->sock[s].sw_irq  = 0;
        dev->sock[s].csc_on  = 0;
        dev->sock[s].card_on = 0;
        pcic_remap_all(dev, s);
        pcic_card_power_update(dev, s);
    }
    pcic_irq_refresh(dev);
}

void
pcic_set_ports(pcic_t *dev, uint16_t base, int on)
{
    on = !!on;
    if (dev->ports_on && (!on || (base != dev->base)))
        io_removehandler(dev->base, 2, pcic_read, NULL, NULL, pcic_write, NULL, NULL, dev);
    if (on && (!dev->ports_on || (base != dev->base)))
        io_sethandler(base, 2, pcic_read, NULL, NULL, pcic_write, NULL, NULL, dev);
    dev->base     = base;
    dev->ports_on = on;
}

void
pcic_set_mem_enable(pcic_t *dev, int on)
{
    if (dev->mem_on == !!on)
        return;
    dev->mem_on = !!on;
    for (int s = 0; s < dev->nsock; s++)
        for (int w = 0; w < PCIC_MEMWIN; w++)
            pcic_mem_remap(dev, s, w);
}

void
pcic_set_io_enable(pcic_t *dev, int on)
{
    if (dev->io_on == !!on)
        return;
    dev->io_on = !!on;
    for (int s = 0; s < dev->nsock; s++)
        for (int w = 0; w < PCIC_IOWIN; w++)
            pcic_io_remap(dev, s, w);
}

void
pcic_set_pd6729_wiring(pcic_t *dev, int isa, void (*inta)(void *priv, int level), void *priv)
{
    dev->isa_pins  = isa;
    dev->inta      = inta;
    dev->inta_priv = priv;
    pcic_irq_refresh(dev);
}

void
pcic_set_pci_route(pcic_t *dev, uint8_t route, void (*inta)(void *priv, int level), void *priv)
{
    dev->route     = route;
    dev->inta      = inta;
    dev->inta_priv = priv;
    pcic_irq_refresh(dev);
}

void
pcic_set_enhanced_timing(pcic_t *dev, int on)
{
    dev->enh_timing = !!on;
}

pcic_t *
pcic_create(int chip, int sockets)
{
    pcic_t *dev;

    if (pcic_inst)
        return NULL;
    dev         = (pcic_t *) calloc(1, sizeof(pcic_t));
    dev->chip   = chip;
    dev->nsock  = (sockets < 1) ? 1 : ((sockets > PCIC_SOCKETS) ? PCIC_SOCKETS : sockets);
    dev->mem_on = 1;
    dev->io_on  = 1;

    for (int s = 0; s < dev->nsock; s++) {
        /* A card fitted at power-on is simply there: no change to report. */
        dev->sock[s].card = pcic_fitted[s];
        dev->sock[s].s    = s;
        for (int w = 0; w < PCIC_MEMWIN; w++) {
            dev->sock[s].mem_win[w] = (pcic_win_t) { .pcic = dev, .socket = s, .win = w };
            mem_mapping_add(&dev->sock[s].mem[w], 0, 0,
                            pcic_mem_readb, pcic_mem_readw, NULL,
                            pcic_mem_writeb, pcic_mem_writew, NULL,
                            NULL, MEM_MAPPING_EXTERNAL, &dev->sock[s].mem_win[w]);
            mem_mapping_disable(&dev->sock[s].mem[w]);
        }
        if (dev->sock[s].card)
            pcic_log("PCIC: socket %c holds a card\n", 'A' + s);
    }

    timer_add(&dev->poll_timer, pcic_poll, dev, 1);
    timer_on_auto(&dev->poll_timer, POLL_US);
    pcic_inst = dev;
    pcic_regs_reset(dev);
    return dev;
}

void
pcic_destroy(pcic_t *dev)
{
    timer_stop(&dev->poll_timer);
    pcic_set_ports(dev, dev->base, 0);
    for (int s = 0; s < dev->nsock; s++) {
        /* Close the windows before the card goes away. */
        dev->sock[s].card   = NULL;
        dev->sock[s].sw_irq = 0;
        dev->reg[s][REG_CSC]    = 0;
        dev->reg[s][REG_CSCINT] = 0;
        dev->reg[s][REG_INTCTL] = 0;
        pcic_remap_all(dev, s);
    }
    pcic_irq_refresh(dev);   /* every line down */
    pcic_inst = NULL;
    free(dev);
}

/* --- The CL-PD6722 -------------------------------------------------------- */

static void
pd6722_reset(void *priv)
{
    pcic_regs_reset((pcic_t *) priv);
}

static void *
pd6722_init(UNUSED(const device_t *info))
{
    pcic_t *dev = pcic_create(PCIC_CHIP_PD6722, 2);

    pcic_set_ports(dev, PCIC_BASE, 1);
    return dev;
}

static void
pd6722_close(void *priv)
{
    pcic_destroy((pcic_t *) priv);
}

/* The plain Intel 82365SL, revision 0, at the same port: a PCMCIA settings
   choice of its own, for software that wants the original chip. */
static void *
i82365sl_init(UNUSED(const device_t *info))
{
    pcic_t *dev = pcic_create(PCIC_CHIP_I82365SL, 2);

    if (dev)
        pcic_set_ports(dev, PCIC_BASE, 1);
    return dev;
}

const device_t pcic_i82365sl_device = {
    .name          = "Intel 82365SL PC Card controller",
    .internal_name = "pcic_i82365sl",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = i82365sl_init,
    .close         = pd6722_close,
    .reset         = pd6722_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_t pcic_pd6722_device = {
    .name          = "Cirrus Logic CL-PD6722 PC Card controller",
    .internal_name = "pcic_pd6722",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = pd6722_init,
    .close         = pd6722_close,
    .reset         = pd6722_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

/* One controller per machine, whoever asks for it first: the PCMCIA settings
   or an I/O board with PC Card slots. */
void
pcmcia_controller_add(void)
{
    if (pcic_inst == NULL)
        device_add(&pcic_pd6722_device);
}
