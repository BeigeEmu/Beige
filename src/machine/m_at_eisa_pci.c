/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Machines with both PCI and EISA.
 *
 *          The combination was never common and did not last: EISA was
 *          the server bus of the early nineties and PCI replaced it from
 *          underneath, so the boards that carried both were built in the
 *          few years when a buyer might already own EISA cards worth
 *          keeping. The AIR 54TDP is one of them -- a 430HX Socket 7
 *          board, dual capable, with four EISA slots, four PCI slots, no
 *          ISA at all, and an Adaptec AIC-7880 soldered on.
 *
 *          What makes it unusual to emulate is that it has no PIIX. The
 *          430HX's normal partner is the 82371SB, but this board pairs
 *          the 82439HX with Intel's PCI-EISA bridge instead, and so the
 *          ESC is the south bridge outright: the interrupt controllers,
 *          the DMA controllers, the timers and the PCI interrupt routing
 *          are all in it.
 *
 * Authors: Michael Pratte, <mpratte@makefox.group>
 *
 *          Copyright 2026 Michael Pratte.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/flash.h>
#include <beige/pci.h>
#include <beige/timer.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/fdc_ext.h>
#include <beige/hdc.h>
#include <beige/sio.h>
#include <beige/chipset.h>
#include <beige/eisa.h>
#include <beige/esc.h>
#include <beige/scsi_aic7xxx.h>
#include <beige/alr_panel.h>
#include <beige/machine.h>
#include <beige/video.h>
#include <beige/hwm.h>
#include <beige/plat_unused.h>
#include <stdlib.h>
#include <beige/rom.h>
#include <beige/keyboard.h>
#include <beige/thread.h>
#include <beige/network.h>
#include <beige/scsi.h>
#include "cpu.h"
#include "cpu_smp.h"

static const device_config_t at_54tdp_config[] = {
    // clang-format off
    /* Beige: AIR built the same AMI BIOS twice, 1.03 for one processor
       and 1.51 for two (POST IDs ...-1MW_10_AIR54TDP and
       ...-1MW_15_AIR54TDP, both dated 07/15/95). AIR's download page gives
       1.51 for PCB revisions 1.1 and 1.2. 1.03 stays the default, so a
       saved machine keeps the BIOS it had. */
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "54tdp103",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AMIBIOS 1.03 (one processor)",
                .internal_name = "54tdp103",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/54tdp/54tdp103.rom", "" }
            },
            {
                .name          = "AMIBIOS 1.51 (dual processor)",
                .internal_name = "54tdp151",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/54tdp/54tdp151.rom", "" }
            },
            { .files_no = 0 }
        }
    },
    /* Whether a machine that has never had the configuration utility run
       on it starts with an empty but well formed EISA store, the way one
       off a factory line does, or with nothing at all, the way one whose
       battery has been out does. Either way what the utility writes is
       kept: this decides the starting point and nothing else. */
    {
        .name           = "auto_eisa_config",
        .description    = "Initialize EISA configuration store",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t at_54tdp_device = {
    .name          = "AIR 54TDP",
    .internal_name = "54tdp_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = at_54tdp_config
};

int
machine_at_54tdp_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    /* No ROMs available */
    if (!device_available(model->device))
        return ret;

    /* Beige: 1.03 for one processor, 1.51 for two (the config above). */
    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000e0000, 131072, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    /* The bridge sits where a south bridge would, because on this board
       it is one. */
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    /* The on-board SCSI, then the four slots. */
    /* The BIOS only ever routes PIRQC and PIRQD, and it programs them
       the other way round from what this table used to assume: PIRQC to
       IRQ 11 and PIRQD to IRQ 10 (the ESC's route registers in a POST
       trace read 60h..63h = 80 80 0B 0A). The on-board SCSI is on IRQ 10
       on the real board -- lspci shows 00:08.0 at irq 10 -- and the BIOS
       tells the operating system so, so its INTA is PIRQD. With it on
       PIRQC the chip raised IRQ 11 while Windows 2000 had its handler on
       IRQ 10: every command on the on-board bus completed unnoticed and
       was reset after the driver's timeout, eight seconds at a time. */
    /* The rest is what the BIOS itself reports through its PCI IRQ
       routing table (INT 1Ah, B10Eh, as PCIREG prints it): the on-board
       SCSI at 08h with INTA alone, and four slots at 09h to 0Ch -- slot 4
       down to slot 1 -- each one a rotation of the last. There is no
       device 0Dh on this board: a card put there had no routing at all. */
    pci_register_slot(0x08, PCI_CARD_SCSI,   4, 0, 0, 0); /* Onboard */
    pci_register_slot(0x09, PCI_CARD_NORMAL, 2, 3, 4, 1); /* Slot 4 */
    pci_register_slot(0x0a, PCI_CARD_NORMAL, 3, 4, 1, 2); /* Slot 3 */
    pci_register_slot(0x0b, PCI_CARD_NORMAL, 4, 1, 2, 3); /* Slot 2 */
    pci_register_slot(0x0c, PCI_CARD_NORMAL, 1, 2, 3, 4); /* Slot 1 */

    /* Four EISA slots. */
    eisa_init(4);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    device_add(&i430hx_device);
    device_add(&pceb_device);
    device_add(&esc_device);
    device_add(&fdc37c669_device);

    /* The board identifier the BIOS reads out of the ESC. */
    esc_set_board_id("AIR", 0x0901, 0);
    /* The Adaptec soldered to the board, as the firmware records it. */
    esc_set_embedded_id("ADP", 0x7880, 0);

    /* The Adaptec is not optional on this board: it is soldered to it,
       and the system BIOS carries its option ROM. */
    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));

    /* This board takes two processors and its firmware says so, but the
       APIC in the ESC has nowhere to deliver a message: there is no local
       APIC here. An operating system that believes the table and routes
       its interrupts through the APIC therefore loses them -- the mouse
       first, because nothing else needs IRQ 12. Blanking the table is what
       the other dual-capable Socket 7 boards do. The firmware is AMI, whose
       last POST code before booting is 00, not Award's FF. */
    device_add(&ioapic_ami_device);

    /* The firmware lives in a Winbond W29C011A, and some of what setup
       stores goes back into it rather than into CMOS. Without a flash part
       here those writes land on read-only memory and are lost. */
    device_add(&winbond_flash_w29c011a_device);

    return ret;
}

static const device_config_t d823_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "d823_112",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "PhoenixBIOS 4.0 - Revision 1.12.823",
                .internal_name = "d823_112",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/d823/d823_112.bin", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t d823_device = {
    .name          = "Siemens-Nixdorf D823",
    .internal_name = "d823_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = d823_config
};

/* The Siemens-Nixdorf D823: a 430NX board with the PCEB and ESC, two
   Socket 5s, four EISA slots, three PCI and one ISA, and a PC Technology
   RZ1000 for its IDE. Everything below is what the technical manual
   (A26361-D823-Z120-1-7619) and the v1.12 firmware say:

   - The firmware reaches PCI configuration space by mechanism #2 (ports
     C000h up) and names three on-board functions there: the PCMC at 0,
     the PCEB at 1 and the IDE chip at 2, whose table (F000:24F9) sets its
     BARs to the compatibility addresses, 1F0h, 3F4h, 170h and 374h, and its
     timing registers at 40h-4Fh -- the RZ1000's layout.
   - It runs empty initialisation tables against devices 0Dh, 0Eh and 0Fh,
     the three slots, with INTA, INTB and INTC the primary pin of slots 1,
     2 and 3 (manual, PCI Device Configuration).
   - It writes the ESC's EISA identifier itself (table at F000:2445,
     50h-53h = 4D C9 EE 11, "SNI" EE1 revision 1), and points general
     purpose chip select 0 at 0C90h, where the board's switch block S500
     answers: bit 0 of 0C91h is switch 1, recovery mode, and an open
     switch reads as one. */
int
machine_at_d823_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000e0000, 131072, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_2);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x02, PCI_CARD_IDE,         0, 0, 0, 0); /* Onboard RZ1000 */
    /* The BIOS's routing table (F000:346E) and the SNI configuration file's
       slot list put PCI slot 1 at device 0Fh and slot 3 at device 0Dh. */
    pci_register_slot(0x0f, PCI_CARD_NORMAL,      1, 2, 3, 4); /* Slot 1 */
    pci_register_slot(0x0e, PCI_CARD_NORMAL,      2, 3, 4, 1); /* Slot 2 */
    pci_register_slot(0x0d, PCI_CARD_NORMAL,      3, 4, 1, 2); /* Slot 3 */

    /* Four EISA slots, and the one ISA slot beside them. */
    eisa_init(4);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    device_add(&i430nx_device);
    device_add(&pceb_device);
    device_add(&esc_device);
    /* Beige: the BIOS's MP floating pointer (FEF70h) declares MPS default
       configuration 6 -- EISA + PCI, the ESC's I/O APIC, two processors --
       and POST starts the second CPU itself ("Second CPU installed"). The
       ESC's I/O APIC only with two: one processor keeps the board as it
       was (the ESC's own register file, no APIC path). */
    if (cpu_smp_count > 1)
        esc_set_ioapic(device_add(&ioapic_esc_device));
    device_add_params(&fdc37c6xx_device, (void *) FDC37C665);
    device_add(machine_get_ide_device(machine));

    /* What the firmware writes into the ESC's identifier registers anyway,
       so that anything reading the slots before it has run sees the board. */
    esc_set_board_id("SNI", 0xee11, 0);

    /* 128 KB of flash with a boot block at the top: switch 1 of S500 runs
       a "second, non-erasable rudimentary BIOS" from it. The part is the
       28F001BX-T, the first of the devices Siemens's FLASHBIO knows. It is
       also where the EISA configuration lives: the firmware keeps it in the
       second 4 KB parameter block, at FFFFD000h, erasing and programming it
       itself with the BIOS write enable in ESC register 43h bit 3. It never
       touches the ESC's configuration RAM (no access to 0C00h), so this
       board has no EISA configuration store option; the CMOS is the plain
       128-byte AT one, with the EISA status in byte 33h. */
    device_add(&intel_flash_bxt_device);

    return ret;
}

static const device_config_t td3_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "td3",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "AMI WinBIOS (081594) - Revision 5890G",
                .internal_name = "td3_g",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/td3/5890G.ROM", "" }
            },
            {
                .name          = "AMI WinBIOS (081594) - Revision 5890H",
                .internal_name = "td3",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/td3/5890H.ROM", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t td3_device = {
    .name          = "Intergraph TD-3",
    .internal_name = "td3_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = td3_config
};

int
machine_at_td3_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_2);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x05, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x08, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x09, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x06, PCI_CARD_SCSI,        4, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_NETWORK,     1, 0, 0, 0);

    eisa_init(1);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    device_add(&i430nx_device);
    device_add(&pceb_device);
    device_add(&esc_device);
    /* Beige: as on the D823, the BIOS's MP floating pointer (FBAB0h)
       declares MPS default configuration 6; the ESC's I/O APIC with two
       processors only, so one keeps the board as it was. */
    if (cpu_smp_count > 1)
        esc_set_ioapic(device_add(&ioapic_esc_device));
    device_add_params(&fdc37c6xx_device, (void *) FDC37C665);
    device_add(&intel_flash_bxt_device);

    /* For some odd reason, the 90 and 100 MHz CPU board variants use different identifiers. 
       Perhaps they use different variants of the same board with different supported bus
       speeds. Although, for the sake of simplicity, it is probably a better idea to support
       both variants under a single TD-3 entry, with the statement below to ensure the
       identifiers are accurate for the selected CPU. */
    if (cpu_busspeed <= 60000000) /* for 60 MHz and lower bus speeds (90 MHz CPU) */
        esc_set_board_id("ING", 0x2850, 0);
    else /* for 66 MHz and all other bus speeds (100 MHz CPU) */
        esc_set_board_id("ING", 0x2920, 0);   

    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));

    if ((net_cards_conf[0].device_num == NET_INTERNAL) && machine_get_net_device(machine))
        device_add(machine_get_net_device(machine));

    return ret;
}

/* Beige: the Acer AcerAltos 19000Pro4's "X3" system board -- four Pentium
   Pros on an Intel 450GX with both 82454GX PCI bridges, an 82375SB PCEB and
   82374SB ESC (EISA), two AIC-7880s and an ATI 264VT on board, an SMC
   FDC37C935 and Acer's ASM Pro / RDM server management at 4A0h-4AFh. From
   its service guide (Info\Multi-CPU Boards\Acer X3 Motherboard): PCI slots
   1-4, the 264VT and the PCEB behind the compatibility PB (bus 0), slots 5-7
   and the SCSI behind the auxiliary PB. The device numbers are the BIOS's,
   which addresses the PCEB, the 264VT and the two 7880s by number (the
   guide's schematics are not legible enough for their IDSELs). The BIOS (256 KB, Acer's own)
   holds the video and SCSI BIOSes and builds its MP table at POST, "ACER"
   "X3", PCI interrupts as EISA level IRQs. */

/* Beige: the X3's server management as its BIOS uses it. 4A0h is "on board
   peripherals control" (service guide Table 1-10), a latch the BIOS
   read-modify-writes. Two LM78 hardware monitors sit at 4A8h and 4B0h
   (their address and data ports at base + 5 and + 6: the BIOS programs
   registers 40h, 48h and 49h there and halts with POST code 78h while
   either one's busy bit stays up). The front panel's LCD microcontroller
   is at 4B1h (status: bits 0 and 3 set when it can take a byte, bit 2 when
   it has one for the host) and 4B7h (data); the BIOS writes each POST code
   to it as A0h, "Check Point XX", 00h and waits for 06h, and after code B0h
   sends AFh and waits for 06h again. The rest of ASM Pro and the RDM
   module (4A1h-4A7h) read 00h: the RDM handshake at 4A6h then times out,
   as with no RDM fitted. BEIGE_ACERX3_LOG=1 logs the panel's messages and
   every access to the ports nothing else models. 4A0h bit 5 swaps the
   flash's halves (below); bit 6 is set while the BIOS sets the 264VT up
   and tested afterwards (E000:3101h). */
typedef struct acerx3_asm_t {
    uint8_t       latch;
    /* 4A0h bit 5 swaps the flash's halves: while it is set, E0000h-FFFFFh
       shows the lower 128 KB (the compressed video BIOS at offset 8000h,
       the SCSI BIOS at 10000h) instead of the upper. The BIOS copies its
       own code to RAM first (2000:30ADh), sets the bit, decompresses the
       video BIOS from E800:0000h into shadow RAM at C000:0000h, clears it
       and jumps back (POST checkpoint 50h, E000:3065h). */
    mem_mapping_t low_half;
    /* The interrupt steering of the bus behind the auxiliary PB: links 5-9
       of the BIOS's routing table (E000:9500h), a nibble each -- 4ABh bits
       7:4 and 3:0, 4AFh bits 7:4 and 3:0, 4A9h bits 3:0 -- holding 8h-Fh for
       IRQ 3, 4, 9, 10, 11, 12, 14, 15 (E000:94C4h) or 0 for none. Links 1-4
       are the ESC's PIRQ A-D. */
    uint8_t steer[3]; /* 4A9h, 4ABh, 4AFh */
    uint8_t msg[64];
    uint8_t msg_len;
    uint8_t in_msg;
    uint8_t out;
    uint8_t out_full;
    int     log;
} acerx3_asm_t;

static void
acerx3_asm_byte(acerx3_asm_t *dev, uint8_t val)
{
    if (dev->in_msg) {
        if (val == 0x00) {
            dev->msg[dev->msg_len] = 0;
            if (dev->log)
                pclog("X3 LCD: %s\n", (char *) dev->msg);
            dev->in_msg   = 0;
            dev->out      = 0x06;
            dev->out_full = 1;
        } else if (dev->msg_len < (sizeof(dev->msg) - 1))
            dev->msg[dev->msg_len++] = val;
        return;
    }
    if (val == 0xa0) {
        dev->in_msg  = 1;
        dev->msg_len = 0;
        return;
    }
    if (dev->log)
        pclog("X3 LCD: command %02X\n", val);
    dev->out      = 0x06;
    dev->out_full = 1;
}

static uint8_t
acerx3_low_half_read(uint32_t addr, UNUSED(void *priv))
{
    return rom[(addr - 0x000e0000) & 0x0001ffff];
}

static uint16_t
acerx3_low_half_readw(uint32_t addr, void *priv)
{
    return acerx3_low_half_read(addr, priv) | (acerx3_low_half_read(addr + 1, priv) << 8);
}

static uint32_t
acerx3_low_half_readl(uint32_t addr, void *priv)
{
    return acerx3_low_half_readw(addr, priv) | (acerx3_low_half_readw(addr + 2, priv) << 16);
}

static void
acerx3_latch_write(acerx3_asm_t *dev, uint8_t val)
{
    if ((dev->latch ^ val) & 0x20) {
        if (val & 0x20)
            mem_mapping_enable(&dev->low_half);
        else
            mem_mapping_disable(&dev->low_half);
        flushmmucache_nopc();
    }
    dev->latch = val;
}

static int
acerx3_steer_irq(uint8_t code)
{
    static const int8_t irqs[16] = { -1, -1, -1, -1, -1, -1, -1, -1, 3, 4, 9, 10, 11, 12, 14, 15 };

    return irqs[code & 0x0f];
}

static void
acerx3_steer_update(acerx3_asm_t *dev)
{
    const uint8_t codes[5] = { dev->steer[1] >> 4, dev->steer[1] & 0x0f, dev->steer[2] >> 4,
                               dev->steer[2] & 0x0f, dev->steer[0] & 0x0f };

    for (int i = 0; i < 5; i++) {
        const int irq = acerx3_steer_irq(codes[i]);

        pci_set_irq_routing(PCI_INTA + 4 + i, (irq < 0) ? PCI_IRQ_DISABLED : irq);
    }
}

static int
acerx3_steer_index(uint16_t port)
{
    switch (port) {
        case 0x4a9:
            return 0;
        case 0x4ab:
            return 1;
        case 0x4af:
            return 2;
        default:
            return -1;
    }
}

static uint8_t
acerx3_asm_read(uint16_t port, void *priv)
{
    acerx3_asm_t *dev = (acerx3_asm_t *) priv;
    uint8_t       ret = 0x00;

    switch (port) {
        case 0x4a0:
            ret = dev->latch;
            break;
        case 0x4a9:
        case 0x4ab:
        case 0x4af:
            ret = dev->steer[acerx3_steer_index(port)];
            break;
        case 0x4b1:
            ret = 0x09 | (dev->out_full ? 0x04 : 0x00);
            break;
        case 0x4b7:
            ret           = dev->out;
            dev->out_full = 0;
            break;
        default:
            if (dev->log)
                pclog("X3 ASM: read %03X = %02X (%04X:%08X)\n", port, ret, CS, cpu_state.pc);
            break;
    }
    return ret;
}

static void
acerx3_asm_write(uint16_t port, uint8_t val, void *priv)
{
    acerx3_asm_t *dev = (acerx3_asm_t *) priv;

    switch (port) {
        case 0x4a0:
            acerx3_latch_write(dev, val);
            break;
        case 0x4a9:
        case 0x4ab:
        case 0x4af:
            dev->steer[acerx3_steer_index(port)] = val;
            acerx3_steer_update(dev);
            break;
        case 0x4b1: /* the strobes around each byte */
            break;
        case 0x4b7:
            acerx3_asm_byte(dev, val);
            break;
        default:
            if (dev->log)
                pclog("X3 ASM: write %03X = %02X (%04X:%08X)\n", port, val, CS, cpu_state.pc);
            break;
    }
}

static void *
acerx3_asm_init(UNUSED(const device_t *info))
{
    acerx3_asm_t *dev = (acerx3_asm_t *) calloc(1, sizeof(acerx3_asm_t));
    const char   *env = getenv("BEIGE_ACERX3_LOG");

    dev->log = (env != NULL) && (env[0] == '1');
    /* 4A0h-4A7h; 4ADh/4AEh and 4B5h/4B6h are the LM78s'. */
    io_sethandler(0x04a0, 0x0008, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);
    /* 4A9h, 4ABh and 4AFh share the first LM78's block (it answers at
       4ADh/4AEh alone; reads are ANDed with its FFh). */
    io_sethandler(0x04a9, 0x0001, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);
    io_sethandler(0x04ab, 0x0001, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);
    io_sethandler(0x04af, 0x0001, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);
    io_sethandler(0x04b1, 0x0001, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);
    io_sethandler(0x04b7, 0x0001, acerx3_asm_read, NULL, NULL, acerx3_asm_write, NULL, NULL, dev);

    mem_mapping_add(&dev->low_half, 0x000e0000, 0x20000,
                    acerx3_low_half_read, acerx3_low_half_readw, acerx3_low_half_readl,
                    NULL, NULL, NULL, rom, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM | MEM_MAPPING_ROMCS, dev);
    /* The direct pointer too, or reads that take the fast path (and code
       fetches) keep finding the upper half the flash maps there. */
    mem_mapping_disable(&dev->low_half);
    return dev;
}

static void
acerx3_asm_close(void *priv)
{
    free(priv);
}

static const device_t acerx3_asm_device = {
    .name          = "Acer X3 server management",
    .internal_name = "acerx3_asm",
    .flags         = DEVICE_ISA16,
    .local         = 0,
    .init          = acerx3_asm_init,
    .close         = acerx3_asm_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_config_t acerx3_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "x3r1b3",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "Acer R1B3 (07/07/98)",
                .internal_name = "x3r1b3",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/acerx3/X3_R1B3.BIN", "" }
            },
            {
                .name          = "Acer R1B1 (03/26/98)",
                .internal_name = "x3r1b1",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/acerx3/X3R1B1.BIN", "" }
            },
            {
                .name          = "Acer R03A3 RDM5 (09/25/97)",
                .internal_name = "x3r03a3",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/acerx3/X3_R03A3_RDM5.BIN", "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "auto_eisa_config",
        .description    = "Initialize EISA configuration store",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t acerx3_device = {
    .name          = "Acer AcerAltos 19000Pro4",
    .internal_name = "acerx3_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = acerx3_config
};

int
machine_at_acerx3_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    uint8_t     bus;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    /* Bus 0, behind the compatibility PB (19h); the MC at 14h and the
       auxiliary PB at 1Ah answer there too. */
    pci_register_slot(0x19, PCI_CARD_NORTHBRIDGE,     0, 0, 0, 0);
    pci_register_slot(0x14, PCI_CARD_NORTHBRIDGE_SEC, 0, 0, 0, 0);
    pci_register_slot(0x1a, PCI_CARD_NORTHBRIDGE_SEC, 0, 0, 0, 0);
    /* The PCEB is device 0: the BIOS writes its MEMCS and region registers
       (44h, 54h-56h, 60h-6Fh) there by number. */
    pci_register_slot(0x00, PCI_CARD_SOUTHBRIDGE,     0, 0, 0, 0);
    /* The BIOS looks for the 264VT at bus 0, device 0Ch (devfn 60h) by
       number and decompresses its video BIOS for it there. */
    pci_register_slot(0x0c, PCI_CARD_VIDEO,           0, 0, 0, 0);
    /* The slots and their interrupt links are the BIOS's routing table's
       (E000:9410h): links 1-4 the ESC's PIRQs, 5-9 the board's steering
       (acerx3_asm). The 264VT has no interrupt. */
    pci_register_slot(0x04, PCI_CARD_NORMAL,          1, 2, 3, 4); /* Slot 1 */
    pci_register_slot(0x05, PCI_CARD_NORMAL,          2, 3, 4, 1); /* Slot 2 */
    pci_register_slot(0x06, PCI_CARD_NORMAL,          3, 4, 1, 2); /* Slot 3 */
    pci_register_slot(0x07, PCI_CARD_NORMAL,          4, 1, 2, 3); /* Slot 4, shared with EISA */
    /* The bus behind the auxiliary PB: the on-board SCSI and slots 5-7. */
    bus = pci_register_bus();
    /* The BIOS starts its AIC-7880 BIOS for bus PBNUM, devices 0Bh and 0Ch
       (E000:5890h, E000:58E6h): the two 7880s, on links 8 and 9. */
    pci_register_bus_slot(bus, 0x0b, PCI_CARD_SCSI,   8, 0, 0, 0);
    pci_register_bus_slot(bus, 0x0c, PCI_CARD_SCSI,   9, 0, 0, 0);
    pci_register_bus_slot(bus, 0x04, PCI_CARD_NORMAL, 5, 6, 7, 8); /* Slot 5 */
    pci_register_bus_slot(bus, 0x05, PCI_CARD_NORMAL, 6, 7, 8, 5); /* Slot 6 */
    pci_register_bus_slot(bus, 0x06, PCI_CARD_NORMAL, 7, 8, 5, 6); /* Slot 7 */

    /* Three EISA slots, the third shared with PCI slot 4. */
    eisa_init(3);

    /* I450_GX | I450_GX_AUX_PB, and the index of the auxiliary PB's bus. */
    device_add_params(&i450gx_device, (void *) (uintptr_t) (0x03 | (bus << 8)));
    device_add(&pceb_device);
    device_add(&esc_device);
    esc_set_ioapic(device_add(&ioapic_esc_device));
    esc_set_board_id("ACR", 0x1d51, 0);
    esc_set_embedded_id("ADP", 0x7880, 0);

    device_add_params(&fdc37c93x_device, (void *) (FDC37XXX5 | FDC37C93X_NORMAL));
    /* The board's one IDE channel, at the primary address (the CFG's "IDE HDD
       Interface", 1F0h-1F7h and 3F6h-3F7h). */
    device_add(&ide_isa_device);

    if (gfxcard[0] == VID_INTERNAL)
        device_add(machine_get_vid_device(machine));

    /* The two AIC-7880s are soldered on, and the system BIOS carries their
       BIOS. Each has a SCSI bus of its own (the first and the second). */
    device_add_inst(machine_get_scsi_device(machine), 1);
    device_add_inst(machine_get_scsi_device(machine), 2);

    device_add(&intel_flash_bxt_device);

    device_add(&acerx3_asm_device);
    device_add_inst_params(&lm78_isa_device, 1, (void *) (uintptr_t) 0x04a8);
    device_add_inst_params(&lm78_isa_device, 2, (void *) (uintptr_t) 0x04b0);

    return ret;
}

/*
 * Beige: the ALR Revolution 6X6 tower, system board 10140 (Phase 3 of
 * Info\Multi-CPU boards - feasibility report.md; the board as wired is in
 * Info\Multi-CPU Boards\ALR 6X6 - emulation spec.md).
 *
 * The board's own logic that software sees: the mailbox to its PIC16C74, the
 * server health monitor (InforManager, the LCD panel, ActiveCPR), at C10h
 * (data) and C11h (status, bit 0 busy), and a board register at 105h.
 *
 * The mailbox protocol is ALR's LFLASH's (its symbols name every call): the
 * host waits for C11h bit 0 clear before each byte, writes the target (00h
 * the monitor itself, else a device on its I2C bus), the command, and for
 * commands 03h, 0Dh-10h parameters framed as [n][n bytes][sum]; it reads back
 * [n][n bytes][sum of n and the bytes], or one status byte: 00h done with no
 * data, bit 7 set an error (80h: resynchronise and retry). The BIOS's
 * handshake is NoOp (00h, 00h -> 02h 55h AAh 01h); Identify answers DEADBEEF.
 * The answers are the panel's (alr6x6_shm_payload(), alr_panel.c): the
 * monitor gives the host and the panel the same data. Target 19h is the
 * panel (its I2C slave address): the message goes to it ([command] for
 * Identify, else [command][n][bytes][sum]) and its reply comes back, C11h
 * busy meanwhile (alr_panel_host_send()). Other targets answer 81h (no such
 * device). BEIGE_ALR_SHM_LOG=1 logs each
 * exchange. 105h reads 00h (its bit 0 and bits 7:4, a revision or ID, are
 * tested; meaning unknown).
 */
typedef struct alr6x6_pic_t {
    int     phase; /* 0 target, 1 command, 2 parameter count, 3 parameters, 4 their sum */
    uint8_t target;
    uint8_t cmd;
    uint8_t params[64];
    int     nparams;
    int     got;
    uint8_t out[80];
    int     out_n;
    int     out_pos;
    int     panel_wait; /* polls of C11h while the panel's reply is awaited, 0 none */
    int     log;
} alr6x6_pic_t;

static int
alr6x6_shm_has_params(uint8_t cmd)
{
    /* InforManager's SHMLIB.DLL's table (SHM_SendCommand, at 1520h). */
    switch (cmd) {
        case 0x03: /* SetStatic */
        case 0x0d: /* SysFault */
        case 0x0e: /* SysPower */
        case 0x0f: /* PassWR */
        case 0x10: /* PassRD */
        case 0x11: /* SysIndicator */
        case 0x12: /* SetVRM */
        case 0x14: /* SysReset2 */
        case 0x15: /* SysClearLockUp */
        case 0x16: /* SetDriver */
        case 0x19: /* SetSysRam */
        case 0x1d: /* ProcData2 */
        case 0x20: /* PCIHotPlugIdentify */
        case 0x22: /* PCIHotPlugGetID */
        case 0x23: /* PCIHotPlugReadSlot */
        case 0x24: /* PCIHotPlugSetSlot, PCIBusUtilization */
        case 0x25:
            return 1;
        default:
            return 0;
    }
}

static void
alr6x6_shm_log(alr6x6_pic_t *dev)
{
    char line[512];
    int  len;

    if (!dev->log)
        return;
    len = snprintf(line, sizeof(line), "ALR SHM: target %02X command %02X", dev->target, dev->cmd);
    for (int i = 0; (i < dev->nparams) && (len < 400); i++)
        len += snprintf(line + len, sizeof(line) - len, i ? " %02X" : " params %02X", dev->params[i]);
    len += snprintf(line + len, sizeof(line) - len, " ->");
    for (int i = 0; (i < dev->out_n) && (len < 500); i++)
        len += snprintf(line + len, sizeof(line) - len, " %02X", dev->out[i]);
    pclog("%s\n", line);
}

/* The panel's reply, once it is there (polled from C11h/C10h reads). */
static void
alr6x6_panel_collect(alr6x6_pic_t *dev)
{
    int n = alr_panel_host_reply(dev->out, sizeof(dev->out));

    if (n == -1) {
        if (++dev->panel_wait < 1000000)
            return;
        dev->out[0] = 0x80; /* never answered: an error */
        n           = 1;
    } else if (n < 1) {
        dev->out[0] = 0x81;
        n           = 1;
    }
    dev->panel_wait = 0;
    dev->out_n      = n;
    dev->out_pos    = 0;
    alr6x6_shm_log(dev);
}

static void
alr6x6_shm_execute(alr6x6_pic_t *dev)
{
    uint8_t data[72];
    int     n;
    uint8_t sum;

    dev->out_pos = 0;
    /* 00h is the monitor itself, and so is its own I2C address, 01h (the panel
       talks to it there): InforManager probes 01h, 09h, 11h, 19h, 21h with
       Identify and knows a device by the ID its static information gives. */
    if (dev->target == 0x19) {
        uint8_t msg[72];
        int     len = 0;

        msg[len++] = dev->cmd;
        if (dev->cmd != 0x01) {
            uint8_t s2 = dev->nparams;

            msg[len++] = dev->nparams;
            for (int i = 0; i < dev->nparams; i++) {
                msg[len++] = dev->params[i];
                s2 += dev->params[i];
            }
            msg[len++] = (s2 == 0xff) ? 0x00 : s2; /* the panel's sum (07E5h) */
        }
        dev->out_n = 0;
        dev->phase = 0;
        if (alr_panel_host_send(msg, len) == 0) {
            dev->panel_wait = 1;
            return;
        }
        dev->out[0] = alr_panel_present() ? 0x80 : 0x81;
        dev->out_n  = 1;
    } else if ((dev->target != 0x00) && (dev->target != 0x01)) {
        dev->out[0] = 0x81;
        dev->out_n  = 1;
    } else {
        n = alr6x6_shm_payload(dev->cmd, dev->params, dev->nparams, data, 1);
        if (n < 0) {
            dev->out[0] = 0x82; /* not ready (an error status; its value is a guess) */
            dev->out_n  = 1;
        } else if (n == 0) {
            dev->out[0] = 0x00;
            dev->out_n  = 1;
        } else {
            dev->out[0] = n;
            sum         = n;
            for (int i = 0; i < n; i++) {
                dev->out[1 + i] = data[i];
                sum += data[i];
            }
            dev->out[1 + n] = sum;
            dev->out_n      = n + 2;
        }
    }
    alr6x6_shm_log(dev);
    dev->phase = 0;
}

static void
alr6x6_pic_write(uint16_t port, uint8_t val, void *priv)
{
    alr6x6_pic_t *dev = (alr6x6_pic_t *) priv;

    if (dev->log > 1)
        pclog("ALR SHM: out %03X <- %02X (phase %d) at %04X:%04X\n", port, val, dev->phase, CS, cpu_state.pc);
    if (port != 0x0c10)
        return;
    switch (dev->phase) {
        case 0:
            dev->target  = val;
            dev->nparams = 0;
            dev->out_n   = 0;
            dev->phase   = 1;
            break;
        case 1:
            dev->cmd = val;
            if (alr6x6_shm_has_params(val))
                dev->phase = 2;
            else
                alr6x6_shm_execute(dev);
            break;
        case 2:
            dev->nparams = (val > sizeof(dev->params)) ? sizeof(dev->params) : val;
            dev->got     = 0;
            if (val == 0)
                alr6x6_shm_execute(dev);
            else
                dev->phase = 3;
            break;
        case 3:
            dev->params[dev->got++] = val;
            if (dev->got >= dev->nparams)
                dev->phase = 4;
            break;
        default: /* their sum; a bad one is not refused (nothing checks it here) */
            alr6x6_shm_execute(dev);
            break;
    }
}

static uint8_t
alr6x6_pic_read(uint16_t port, void *priv)
{
    alr6x6_pic_t *dev = (alr6x6_pic_t *) priv;

    if (dev->panel_wait && (port != 0x0105))
        alr6x6_panel_collect(dev);
    switch (port) {
        case 0x0c10:
            if (dev->log > 1)
                pclog("ALR SHM: in  C10 -> %02X at %04X:%04X\n",
                      (dev->out_pos < dev->out_n) ? dev->out[dev->out_pos] : 0, CS, cpu_state.pc);
            if (dev->out_pos < dev->out_n)
                return dev->out[dev->out_pos++];
            return 0x00;
        case 0x0c11:
            return dev->panel_wait ? 0x01 : 0x00; /* busy only while the panel answers */
        case 0x0105:
            return 0x00;
        default:
            return 0xff;
    }
}

static void
alr6x6_pic_close(void *priv)
{
    free(priv);
}

static void *
alr6x6_pic_init(UNUSED(const device_t *info))
{
    alr6x6_pic_t *dev = (alr6x6_pic_t *) calloc(1, sizeof(alr6x6_pic_t));
    const char   *log = getenv("BEIGE_ALR_SHM_LOG");

    dev->log = log ? atoi(log) : 0; /* 1 the exchanges, 2 every byte too */
    alr6x6_shm_reset();

    io_sethandler(0x0c10, 2, alr6x6_pic_read, NULL, NULL, alr6x6_pic_write, NULL, NULL, dev);
    io_sethandler(0x0105, 1, alr6x6_pic_read, NULL, NULL, NULL, NULL, NULL, dev);
    return dev;
}

static const device_t alr6x6_pic_device = {
    .name          = "ALR 6X6 system board controller",
    .internal_name = "alr6x6_pic",
    .flags         = 0,
    .local         = 0,
    .init          = alr6x6_pic_init,
    .close         = alr6x6_pic_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};

static const device_config_t alr6x6_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "alr51013",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "ALR 5.10.13 (11/09/98)",
                .internal_name = "alr51013",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/alr6x6/10140_51013.BIN", "" }
            },
            {
                .name          = "ALR 5.10.11 (05/19/98)",
                .internal_name = "alr51011",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/alr6x6/10140_51011.BIN", "" }
            },
            {
                /* Beige: the rack model's system board, 10290 ("ALRID 10290"):
                   the same release, built three weeks later. */
                .name          = "ALR 5.10.13 rack, board 10290 (11/20/98)",
                .internal_name = "alr51013r",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/alr6x6/10290_51013.BIN", "" }
            },
            {
                .name          = "Unisys Aquanta HS6 5.16.11 (05/19/98)",
                .internal_name = "hs651611",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 262144,
                .files         = { "roms/machines/alr6x6/10140-02_51611.BIN", "" }
            },
            { .files_no = 0 }
        }
    },
    {
        .name           = "auto_eisa_config",
        .description    = "Initialize EISA configuration store",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t alr6x6_device = {
    .name          = "ALR Revolution 6X6",
    .internal_name = "alr6x6_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = alr6x6_config
};

int
machine_at_alr6x6_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;
    uint8_t     bus;
    int         n;
    uint8_t     ids[6];
    int         k = 0;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear(fn, 0x000c0000, 262144, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    /* The local APIC IDs: two TRI-P6 cards of three, each card's sockets C,
       B, A agents 0-2; card B (filled once card A is) on APIC cluster 1
       through the board's own A11# line for card A (EPM7032 U35), so 4-6.
       "The highest ID is assigned to the sixth processor", which, the
       highest present, is the boot processor: processor 0 here. */
    n = cpu_smp_requested;
    if (n < 1)
        n = 1;
    if (n > 6)
        n = 6;
    ids[k++] = (n > 3) ? (uint8_t) (4 + n - 4) : (uint8_t) (n - 1);
    for (int i = 0; i < n; i++) {
        const uint8_t id = (i < 3) ? (uint8_t) i : (uint8_t) (4 + i - 3);

        if (id != ids[0])
            ids[k++] = id;
    }
    cpu_smp_set_apic_ids(ids, n);

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    /* Bus 0, behind the compatibility PB (19h); the MC at 14h and the
       auxiliary PB at 1Ah answer there too. */
    pci_register_slot(0x19, PCI_CARD_NORTHBRIDGE,     0, 0, 0, 0);
    pci_register_slot(0x14, PCI_CARD_NORTHBRIDGE_SEC, 0, 0, 0, 0);
    pci_register_slot(0x1a, PCI_CARD_NORTHBRIDGE_SEC, 0, 0, 0, 0);
    /* The PCEB: its device number is not known yet (a free one). */
    pci_register_slot(0x02, PCI_CARD_SOUTHBRIDGE,     0, 0, 0, 0);
    /* The on-board IDE, a Winbond W83769F (U58, "SONATA" on the schematic;
       read off a photo of the board), at the device the routing table
       gives it, with no link: its channels use IRQ14/15 themselves. */
    pci_register_slot(0x03, PCI_CARD_IDE,             0, 0, 0, 0);
    /* The BIOS's routing table (main module FA2Eh): primary slots 1-4 at
       devices 0Fh-0Ch, INTA on PIRQ0-3 rotating; the same on bus 1. */
    pci_register_slot(0x0f, PCI_CARD_NORMAL,          1, 2, 3, 4); /* Primary slot 1 */
    pci_register_slot(0x0e, PCI_CARD_NORMAL,          2, 3, 4, 1); /* Primary slot 2 */
    pci_register_slot(0x0d, PCI_CARD_NORMAL,          3, 4, 1, 2); /* Primary slot 3 */
    pci_register_slot(0x0c, PCI_CARD_NORMAL,          4, 1, 2, 3); /* Primary slot 4 */
    bus = pci_register_bus();
    /* The on-board AIC-7880 on the auxiliary bus, device 0Bh, INTA on PIRQ3. */
    pci_register_bus_slot(bus, 0x0b, PCI_CARD_SCSI,   4, 0, 0, 0);
    pci_register_bus_slot(bus, 0x0f, PCI_CARD_NORMAL, 1, 2, 3, 4); /* Secondary slot 1 */
    pci_register_bus_slot(bus, 0x0e, PCI_CARD_NORMAL, 2, 3, 4, 1); /* Secondary slot 2 */
    pci_register_bus_slot(bus, 0x0d, PCI_CARD_NORMAL, 3, 4, 1, 2); /* Secondary slot 3 */
    pci_register_bus_slot(bus, 0x0c, PCI_CARD_NORMAL, 4, 1, 2, 3); /* Secondary slot 4 */

    /* Five EISA slots, one shared with a PCI slot. */
    eisa_init(5);

    /* I450_GX | I450_GX_AUX_PB, and the index of the auxiliary PB's bus. */
    device_add_params(&i450gx_device, (void *) (uintptr_t) (0x03 | (bus << 8)));
    device_add(&pceb_device);
    device_add(&esc_device);
    esc_set_ioapic(device_add(&ioapic_esc_device));
    esc_set_board_id("ALR", 0xa441, 0);

    /* The PC87306 has the FDC, the UARTs, the parallel port, the keyboard
       controller and the RTC; its index/data pair at 398h. */
    device_add_params(&pc87306_device, (void *) (uintptr_t) (PCX730X_PHOENIX_42I | PCX730X_398 | PCX730X_BASE_STRAP));
    /* The PCI IDE: the W83769F, bus 0 device 03h, both channels at the
       legacy addresses on IRQ14/15. */
    device_add(machine_get_ide_device(machine));

    /* The AIC-7880 reads its BIOS, through its expansion ROM BAR, from the
       system flash at 10000h, where the image holds it uncompressed: the
       BIOS sizes and maps the BAR and copies what it finds there. */
    /* Its serial EEPROM is a 93C46: the BIOS clocks six address bits. */
    aic7xxx_onboard_seeprom_93c46();
    aic7xxx_set_board_rom(device_add_inst(machine_get_scsi_device(machine), 1), fn, 0x10000);

    device_add(&intel_flash_bxt_device);

    device_add(&alr6x6_pic_device);
    /* The touch LCD front panel ("InforManager"), on the board's I2C bus. */
    device_add(&alr6x6_panel_device);

    return ret;
}

static const device_config_t m5pe_config[] = {
    // clang-format off
    {
        .name           = "bios",
        .description    = "BIOS Version",
        .type           = CONFIG_BIOS,
        .default_string = "m5pe",
        .default_int    = 0,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = {
            {
                .name          = "PhoenixBIOS for Pentium 1.00 - Revision M5PE-01 (No PS/2 mouse support)",
                .internal_name = "m5pe_01",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/m5pe/M5PE_01.BIN", "" }
            },
            {
                .name          = "PhoenixBIOS for Pentium 1.00 - Revision M5PE-03 (No PS/2 mouse support)",
                .internal_name = "m5pe_03",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/m5pe/M5PE_03.BIN", "" }
            },
            {
                .name          = "PhoenixBIOS for Pentium 1.00 - Revision M5PE-06 (No PS/2 mouse support)",
                .internal_name = "m5pe",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/m5pe/M5PE_06.BIN", "" }
            },
            {
                .name          = "PhoenixBIOS for Pentium 1.00 - Revision M5PE-T53 (IBM)",
                .internal_name = "m5pe_t53",
                .bios_type     = BIOS_NORMAL,
                .files_no      = 1,
                .local         = 0,
                .size          = 131072,
                .files         = { "roms/machines/m5pe/M5PE_T53.BIN", "" }
            },
            { .files_no = 0 }
        }
    },
    { .name = "", .description = "", .type = CONFIG_END }
    // clang-format on
};

const device_t m5pe_device = {
    .name          = "Micronics M5Pe",
    .internal_name = "m5pe_device",
    .flags         = 0,
    .local         = 0,
    .init          = NULL,
    .close         = NULL,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = m5pe_config
};

int
machine_at_m5pe_init(const machine_t *model)
{
    int         ret = 0;
    const char *fn;

    if (!device_available(model->device))
        return ret;

    device_context(model->device);
    fn  = device_get_bios_file(machine_get_device(machine), device_get_config_bios("bios"), 0);
    ret = bios_load_linear_inverted(fn, 0x000e0000, 131072, 0);
    device_context_restore();

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    device_add(&ide_pci_device);

    pci_init(PCI_CONFIG_TYPE_2 | PCI_NO_IRQ_STEERING);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x0f, PCI_CARD_NORMAL,      1, 2, 3, 4);
    pci_register_slot(0x0c, PCI_CARD_NORMAL,      2, 3, 4, 1);
    pci_register_slot(0x0b, PCI_CARD_NORMAL,      3, 4, 1, 2);
    pci_register_slot(0x01, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);

    eisa_init(6);

    device_add(&i430lx_device);
    device_add(&pceb_device);
    device_add(&esc_device);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);
    device_add_params(&fdc37c6xx_device, (void *) (FDC37C665 | FDC37C6XX_IDE_PRI));
    device_add(&intel_flash_bxt_device);

    esc_set_board_id("MIC", 0x0005, 0);

    return ret;
}

int
machine_at_p6ndp_init(const machine_t *model)
{
    int ret;

    ret = bios_load_linear("roms/machines/p6ndp/p6ndp103.rom",
                           0x000e0000, 131072, 0);

    if (bios_only || !ret)
        return ret;

    machine_at_common_init(model);

    pci_init(PCI_CONFIG_TYPE_1);
    pci_register_slot(0x00, PCI_CARD_NORTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x07, PCI_CARD_SOUTHBRIDGE, 0, 0, 0, 0);
    pci_register_slot(0x08, PCI_CARD_SCSI,   2, 0, 0, 0); /* Onboard */
    pci_register_slot(0x09, PCI_CARD_NORMAL, 2, 3, 4, 1); /* Slot 4 */
    pci_register_slot(0x0a, PCI_CARD_NORMAL, 3, 4, 1, 2); /* Slot 3 */
    pci_register_slot(0x0b, PCI_CARD_NORMAL, 4, 1, 2, 3); /* Slot 2 */
    pci_register_slot(0x0c, PCI_CARD_NORMAL, 1, 2, 3, 4); /* Slot 1 */
    pci_register_slot(0x0d, PCI_CARD_NORMAL, 1, 2, 3, 4); /* Slot 5 */

    /* Four EISA slots. */
    eisa_init(4);

    device_add_params(machine_get_kbc_device(machine), (void *) model->kbc_params);

    device_add(&i440fx_device);
    device_add(&pceb_device);
    device_add(&esc_device);
    device_add(&fdc37c669_device);

    /* Beige: the ESC's own I/O APIC, as on the other Pentium Pro EISA boards. */
    esc_set_ioapic(device_add(&ioapic_esc_device));
    esc_set_board_id("AIR", 0x1001, 0);
    /* The Adaptec soldered to the board, as the firmware records it. */
    esc_set_embedded_id("ADP", 0x7880, 0);

    /* The Adaptec is not optional on this board: it is soldered to it,
       and the system BIOS carries its option ROM. */
    if ((scsi_card_current[0] == SCSI_CARD_INTERNAL) && machine_get_scsi_device(machine))
        device_add(machine_get_scsi_device(machine));

    device_add(&winbond_flash_w29c011a_device);

    return ret;
}
