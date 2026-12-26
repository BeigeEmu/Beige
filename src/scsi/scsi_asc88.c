/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Advanced Storage Concepts ASC-88 8-bit ISA SCSI host adapter.
 *
 *          The card (1985, rev. A board, BIOS "SCSIBIOS 4.0N" of 14-Nov-91)
 *          is an NCR 5380 with an 8 KB BIOS ROM, a 2 KB 6116 SRAM, a 74LS273
 *          control latch and an NMC9306 (93C06, 16 x 16 bits) serial EEPROM
 *          that holds the card's settings. Everything lives in one 16 KB
 *          memory window whose base is set by jumpers A14-A16:
 *
 *            0000h-1FFFh  BIOS ROM
 *            3800h-3FEFh  SRAM (the BIOS's data and stack)
 *            3FF0h-3FF7h  NCR 5380 registers
 *            3FF8h        latch (write) / EEPROM DO in bit 0 (read):
 *                           bit 0 EEPROM DI, bit 1 SK, bit 2 CS,
 *                           bits 3/4/5 route the 5380's IRQ to IRQ 2/3/5,
 *                           bits 6/7 route its DRQ/DACK to DMA channel 1/3.
 *
 *          Data phases use real 8237 DMA (channel 1 or 3), never PIO. The
 *          settings (host ID, boot target/LUN, IRQ, DMA channel, serial
 *          number) are read by the BIOS from the EEPROM; ASC_MODE.EXE wrote
 *          them. The memory map and EEPROM layout come from the BIOS:
 *          Reports\ASC-88 SCSI host adapter.md.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdbool.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/dma.h>
#include <beige/pic.h>
#include <beige/mem.h>
#include <beige/rom.h>
#include <beige/device.h>
#include <beige/nvr.h>
#include <beige/plat.h>
#include <beige/nmc93cxx.h>
#include <beige/scsi.h>
#include <beige/scsi_device.h>
#include <beige/scsi_ncr5380.h>
#include "cpu.h"

#define ASC88_ROM "roms/scsi/ncr5380/asc88_bios_v4.0n.bin"

/* Bytes moved per timer tick and the tick: about 1.6 MB/s, an 8-bit ISA DMA channel's pace. */
#define ASC88_DMA_CHUNK  16
#define ASC88_DMA_PERIOD 10.0

typedef struct asc88_t {
    ncr_t              ncr;
    rom_t              bios_rom;
    mem_mapping_t      mapping;
    pc_timer_t         timer;
    nmc93cxx_eeprom_t *eeprom;

    uint32_t base;
    uint8_t  ram[0x800];
    uint8_t  latch;

    /* Initiator receive stopped by the 8237's terminal count with the
       target still sending: the 5380 has latched the next byte and holds
       ACK until DMA mode is turned off (the BIOS reads that byte from the
       Input Data register; see the report). */
    int      ack_held;
    uint8_t  held_byte;

    /* Loss of BSY with Monitor Busy set has raised its interrupt. */
    int      busy_int_done;

    uint8_t  eeprom_default[32];
} asc88_t;

#ifdef ENABLE_ASC88_LOG
int asc88_do_log = ENABLE_ASC88_LOG;

static void
asc88_log(const char *fmt, ...)
{
    va_list ap;

    if (asc88_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define asc88_log(fmt, ...)
#endif

static int
asc88_dma_channel(const asc88_t *dev)
{
    if (dev->latch & 0x40)
        return 1;
    if (dev->latch & 0x80)
        return 3;
    return -1;
}

static int
asc88_irq_line(const asc88_t *dev)
{
    if (dev->latch & 0x08)
        return 2;
    if (dev->latch & 0x10)
        return 3;
    if (dev->latch & 0x20)
        return 5;
    return -1;
}

static void
asc88_update_irq(asc88_t *dev)
{
    ncr_t *ncr = &dev->ncr;
    int    irq = asc88_irq_line(dev);

    if ((ncr->irq != -1) && (ncr->irq != irq))
        picintc(1 << ncr->irq);
    ncr->irq = irq;

    if (irq != -1) {
        if (ncr->irq_state)
            picint(1 << irq);
        else
            picintc(1 << irq);
    }
}

static int
asc88_irq_enable(void *priv, void *ext_priv, int state)
{
    asc88_t *dev = (asc88_t *) ext_priv;
    ncr_t   *ncr = (ncr_t *) priv;

    if (ncr->irq_state != state) {
        ncr->irq_state = state;
        asc88_update_irq(dev);
    }
    return 1;
}

static void
asc88_dma_end(asc88_t *dev)
{
    ncr_t      *ncr      = &dev->ncr;
    scsi_bus_t *scsi_bus = &ncr->scsibus;

    ncr->isr |= STATUS_END_OF_DMA;
    if (ncr->mode & MODE_ENA_EOP_INT) {
        asc88_irq_enable(ncr, dev, 1);
        ncr->isr |= STATUS_INT;
    }
    scsi_bus->tx_mode = PIO_TX_BUS;
    timer_stop(&dev->timer);
}

/* Waits (as the 5380 does) for the target's REQ; the bus model raises it
   after a few reads. */
static int
asc88_wait_req(scsi_bus_t *scsi_bus)
{
    for (int c = 0; c < 10; c++) {
        if (scsi_bus_read(scsi_bus) & BUS_REQ)
            return 1;
    }
    return 0;
}

static int
asc88_phase_matches(asc88_t *dev, int bus)
{
    int phase = 0;

    if (bus & BUS_IO)
        phase |= TCR_IO;
    if (bus & BUS_CD)
        phase |= TCR_CD;
    if (bus & BUS_MSG)
        phase |= TCR_MSG;

    return (dev->ncr.tcr & 7) == phase;
}

static void
asc88_callback(void *priv)
{
    asc88_t        *dev      = (asc88_t *) priv;
    ncr_t          *ncr      = &dev->ncr;
    scsi_bus_t     *scsi_bus = &ncr->scsibus;
    int             ch       = asc88_dma_channel(dev);
    int             bus;
    int             val;
    uint8_t         data;

    if (scsi_bus->data_wait & 1) {
        scsi_bus->clear_req = 3;
        scsi_bus->data_wait &= ~1;
    }

    if ((scsi_bus->tx_mode == PIO_TX_BUS) || !(ncr->mode & MODE_DMA))
        return;

    timer_on_auto(&dev->timer, ASC88_DMA_PERIOD);

    /* No DRQ routed to a channel: nothing moves. */
    if (ch == -1)
        return;

    for (int n = 0; n < ASC88_DMA_CHUNK; n++) {
        if (!asc88_wait_req(scsi_bus))
            return;

        bus = scsi_bus_read(scsi_bus);
        if (!asc88_phase_matches(dev, bus)) {
            /* The target left the data phase: phase mismatch interrupt. */
            ncr->isr |= STATUS_INT;
            asc88_irq_enable(ncr, dev, 1);
            scsi_bus->tx_mode = PIO_TX_BUS;
            timer_stop(&dev->timer);
            return;
        }

        if (scsi_bus->tx_mode == DMA_OUT_TX_BUS) {
            val = dma_channel_read(ch);
            if (val == DMA_NODATA)
                return; /* channel masked: try again later */

            data = val & 0xff;
            bus  = ncr5380_get_bus_host(ncr) & ~BUS_DATAMASK;
            bus |= BUS_SETDATA(data);
            scsi_bus_update(scsi_bus, bus | BUS_ACK);
            scsi_bus_update(scsi_bus, bus & ~BUS_ACK);

            if (val & DMA_OVER) {
                ncr->tcr |= TCR_LAST_BYTE_SENT;
                asc88_dma_end(dev);
                return;
            }
        } else {
            if (!dma_channel_writable(ch))
                return;

            data = BUS_GETDATA(bus);
            val  = dma_channel_write(ch, data);
            if (val == DMA_NODATA)
                return;

            bus = ncr5380_get_bus_host(ncr);
            scsi_bus_update(scsi_bus, bus | BUS_ACK);
            scsi_bus_update(scsi_bus, bus & ~BUS_ACK);

            if (val & DMA_OVER) {
                /* More data coming: the 5380 takes the next byte into its
                   input latch and holds ACK. */
                if ((scsi_bus->state == STATE_DATAIN) && (scsi_bus->bus_phase == SCSI_PHASE_DATA_IN) &&
                    asc88_wait_req(scsi_bus)) {
                    bus = scsi_bus_read(scsi_bus);
                    if (asc88_phase_matches(dev, bus)) {
                        /* The handshake completes when DMA mode goes off
                           (asc88_dma_mode_ext()); the target waits until then. */
                        dev->held_byte = BUS_GETDATA(bus);
                        dev->ack_held  = 1;
                    }
                }
                asc88_dma_end(dev);
                return;
            }
        }
    }
}

static void
asc88_timer_on_auto(void *ext_priv, double period)
{
    asc88_t *dev = (asc88_t *) ext_priv;

    if (period <= 0.0)
        timer_stop(&dev->timer);
    else if (!timer_is_enabled(&dev->timer))
        timer_on_auto(&dev->timer, period);
}

static void
asc88_dma_mode_ext(void *priv, void *ext_priv, uint8_t val)
{
    asc88_t    *dev      = (asc88_t *) ext_priv;
    ncr_t      *ncr      = (ncr_t *) priv;
    scsi_bus_t *scsi_bus = &ncr->scsibus;

    if (!(val & MODE_MONITOR_BUSY))
        dev->busy_int_done = 0;

    if (!(val & MODE_DMA)) {
        ncr->tcr &= ~TCR_LAST_BYTE_SENT;
        ncr->isr &= ~STATUS_END_OF_DMA;
        scsi_bus->tx_mode = PIO_TX_BUS;
        timer_stop(&dev->timer);
        if (dev->ack_held) {
            int bus = ncr5380_get_bus_host(ncr);

            dev->ack_held = 0;
            scsi_bus_update(scsi_bus, bus | BUS_ACK);
            scsi_bus_update(scsi_bus, bus & ~BUS_ACK);
        }
    }
}

static int
asc88_dma_start(void *priv, void *ext_priv)
{
    asc88_t *dev = (asc88_t *) ext_priv;
    ncr_t   *ncr = (ncr_t *) priv;

    if (ncr->mode & MODE_DMA) {
        ncr->isr &= ~STATUS_END_OF_DMA;
        dev->ack_held = 0;
        timer_on_auto(&dev->timer, ASC88_DMA_PERIOD);
    }
    return 1;
}

static void
asc88_write_latch(asc88_t *dev, uint8_t val)
{
    dev->latch = val;
    nmc93cxx_eeprom_write(dev->eeprom, !!(val & 0x04), !!(val & 0x02), !!(val & 0x01));
    asc88_update_irq(dev);
}

static uint8_t
asc88_read(uint32_t addr, void *priv)
{
    asc88_t *dev = (asc88_t *) priv;
    ncr_t   *ncr = &dev->ncr;
    uint8_t  ret = 0xff;

    addr &= 0x3fff;

    if (addr < 0x2000)
        ret = dev->bios_rom.rom[addr];
    else if (addr < 0x3800)
        ret = 0xff;
    else if (addr < 0x3ff0)
        ret = dev->ram[addr & 0x7ff];
    else if (addr < 0x3ff8) {
        switch (addr & 7) {
            case NCR_BUSANDSTAT:
                ret = ncr5380_read(addr & 7, ncr);
                if (dev->ack_held)
                    ret |= STATUS_ACK;
                /* The 5380 interrupts when BSY goes away with Monitor Busy
                   on (the BIOS waits for it after Command Complete); the
                   common core only shows the Busy Error bit. */
                if ((ret & STATUS_BUSY_ERROR) && !dev->busy_int_done) {
                    /* NCR 5380 design manual 6.5/8.6: the loss of BSY also
                       resets DMA MODE and the ICR's lower six bits. */
                    dev->busy_int_done = 1;
                    ncr->icr &= 0xc0;
                    if (ncr->mode & MODE_DMA)
                        asc88_dma_mode_ext(ncr, dev, ncr->mode & ~MODE_DMA);
                    ncr->mode &= ~MODE_DMA;
                    ncr->isr |= STATUS_INT;
                    asc88_irq_enable(ncr, dev, 1);
                    ret |= STATUS_INT;
                }
                break;
            case NCR_BUSSTATUS:
                ret = ncr5380_read(addr & 7, ncr);
                /* ACK held: the target has dropped REQ and waits. */
                if (dev->ack_held)
                    ret &= ~BUS_REQ;
                break;
            case NCR_INPUTDATA:
                if (dev->ack_held)
                    ret = dev->held_byte;
                else
                    ret = ncr5380_read(addr & 7, ncr);
                break;
            default:
                ret = ncr5380_read(addr & 7, ncr);
                break;
        }
    } else
        ret = (dev->latch & 0xfe) | (nmc93cxx_eeprom_read(dev->eeprom) ? 0x01 : 0x00);

    return ret;
}

static void
asc88_write(uint32_t addr, uint8_t val, void *priv)
{
    asc88_t *dev = (asc88_t *) priv;

    addr &= 0x3fff;

    if (addr < 0x3800)
        return;
    else if (addr < 0x3ff0)
        dev->ram[addr & 0x7ff] = val;
    else if (addr < 0x3ff8)
        ncr5380_write(addr & 7, val, &dev->ncr);
    else
        asc88_write_latch(dev, val);
}

/* The settings a freshly set up card would have: installed, DMA 3,
   IRQ 5 for function 92h, host ID 7, boot from ID 0 LUN 0, serial 000001. */
static void
asc88_eeprom_defaults(asc88_t *dev)
{
    uint8_t *e = dev->eeprom_default;

    memset(e, 0, sizeof(dev->eeprom_default));
    e[0x00] = 0x0f;                         /* installed signature */
    e[0x01] = 0x80 | 0x20 | 0x01;           /* DMA 3, IRQ 5, latch idle */
    e[0x05] = (7 << 4) | 0;                 /* host ID 7, boot target 0 */
    e[0x06] = 0;                            /* boot LUN 0 */
    e[0x16] = 0x00;                         /* serial: shown less 788h */
    e[0x17] = 0x07;
    e[0x18] = 0x89;
}

static void *
asc88_init(const device_t *info)
{
    asc88_t                 *dev = calloc(1, sizeof(asc88_t));
    ncr_t                   *ncr = &dev->ncr;
    scsi_bus_t              *scsi_bus;
    nmc93cxx_eeprom_params_t params;
    char                     filename[1024];

    ncr->bus  = scsi_get_bus();
    scsi_bus  = &ncr->scsibus;
    dev->base = device_get_config_hex20("bios_addr");

    rom_init(&dev->bios_rom, ASC88_ROM, dev->base, 0x2000, 0x1fff, 0, MEM_MAPPING_EXTERNAL);
    mem_mapping_disable(&dev->bios_rom.mapping);
    mem_mapping_add(&dev->mapping, dev->base, 0x4000,
                    asc88_read, NULL, NULL,
                    asc88_write, NULL, NULL,
                    dev->bios_rom.rom, MEM_MAPPING_EXTERNAL, dev);

    asc88_eeprom_defaults(dev);
    params.type            = NMC_93C06_x16_16;
    params.default_content = dev->eeprom_default;
    params.filename        = filename;
    snprintf(filename, sizeof(filename), "asc88_%05X.nvr", dev->base >> 4);
    dev->eeprom = device_add_inst_params(&nmc93cxx_device, device_get_instance(), &params);

    ncr->irq                       = -1;
    ncr->priv                      = dev;
    ncr->dma_mode_ext              = asc88_dma_mode_ext;
    ncr->dma_send_ext              = asc88_dma_start;
    ncr->dma_initiator_receive_ext = asc88_dma_start;
    ncr->timer                     = asc88_timer_on_auto;
    ncr->irq_ena                   = asc88_irq_enable;
    scsi_bus->bus_device           = ncr->bus;
    scsi_bus->timer                = ncr->timer;
    scsi_bus->priv                 = ncr->priv;

    timer_add(&dev->timer, asc88_callback, dev, 0);

    scsi_bus_set_speed(ncr->bus, 5000000.0);
    scsi_bus->speed   = 0.2;
    scsi_bus->divider = 1.0;
    scsi_bus->multi   = 1.0;

    asc88_write_latch(dev, 0x01);

    for (int i = 0; i < 8; i++)
        scsi_device_reset(&scsi_devices[ncr->bus][i]);

    return dev;
}

static void
asc88_close(void *priv)
{
    asc88_t *dev = (asc88_t *) priv;

    if (dev) {
        timer_stop(&dev->timer);
        free(dev);
    }
}

static int
asc88_available(void)
{
    return rom_present(ASC88_ROM);
}

// clang-format off
static const device_config_t asc88_config[] = {
    {
        .name           = "bios_addr",
        .description    = "Memory address (A14-A16)",
        .type           = CONFIG_HEX20,
        .default_string = NULL,
        .default_int    = 0xc8000,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = {
            { .description = "C800H", .value = 0xc8000 },
            { .description = "CC00H", .value = 0xcc000 },
            { .description = "D000H", .value = 0xd0000 },
            { .description = "D400H", .value = 0xd4000 },
            { .description = "D800H", .value = 0xd8000 },
            { .description = "DC00H", .value = 0xdc000 },
            { .description = "E000H", .value = 0xe0000 },
            { .description = "E400H", .value = 0xe4000 },
            { .description = ""                        }
        },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t scsi_asc88_device = {
    .name          = "Advanced Storage Concepts ASC-88",
    .internal_name = "asc88",
    .flags         = DEVICE_ISA,
    .local         = 0,
    .init          = asc88_init,
    .close         = asc88_close,
    .reset         = NULL,
    .available     = asc88_available,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = asc88_config,
    .short_name    = "ASC-88"
};
