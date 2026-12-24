/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The Sega/IBM Teradrive's "bus switch", the IBM 79F2661: ports
 *          1160h-1167h and an 8 KB window that shows the PC either a page
 *          of the 512 KB ROM (Kanji font, ROM disk, Mega Drive firmware) or
 *          of the 68000's address space.
 *
 *          Registers after Michael Pavone's hardware notes
 *          (retrodev.com/blastem, TeradriveHardwareNotes) and the BIOS.
 *
 *          The Mega Drive is not emulated yet.  Until it is, giving the bus
 *          to the 68000 returns at once, with what its firmware leaves
 *          behind for the PC (tera_firmware()), and its address space reads
 *          as a machine with no cartridge and nobody at the pads.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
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
#include <beige/rom.h>
#include <beige/teradrive.h>
#include <beige/plat_unused.h>

#define TERA_ROM_SIZE     0x80000
#define TERA_WINDOW_SIZE  0x2000

/* 1163h */
#define TERA_CTL_WINDOW   0x01 /* the window is there */
#define TERA_CTL_68K      0x02 /* it shows the 68000's side, not the ROM */
#define TERA_CTL_RO       0x30 /* the 68000's two handshake bits */

/* 1164h */
#define TERA_SW_68K       0x01 /* the 68000 has the bus */
#define TERA_SW_CART      0x02 /* its cartridge is at 0, not the firmware */
#define TERA_SW_BOTH      0x08 /* with the bit above: both processors run */
#define TERA_SW_TOP       0x80 /* the PC cannot clear it */

/* 1165h */
#define TERA_ST_PC_BOOT   0x01 /* the front panel's MD/PC switch */
#define TERA_ST_RGB       0x04 /* the VIDEO/RGB switch */
#define TERA_ST_UNLOCKED  0x20 /* the 68000 wrote 'SEGA' to A14000h */

typedef struct tera_bus_t {
    uint8_t rom_page; /* 1160h */
    uint8_t win_seg;  /* 1162h: 110xxxx0, the window's address >> 12 */
    uint8_t ctl;      /* 1163h */
    uint8_t sw;       /* 1164h */
    uint8_t md_page[2]; /* 1166h, 1167h: 68000 address >> 12 */
    uint8_t unlocked;

    uint8_t rom[TERA_ROM_SIZE];

    mem_mapping_t window;
} tera_bus_t;

#ifdef ENABLE_TERADRIVE_LOG
int teradrive_do_log = ENABLE_TERADRIVE_LOG;

static void
tera_log(const char *fmt, ...)
{
    va_list ap;

    if (teradrive_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define tera_log(fmt, ...)
#endif

static uint32_t
tera_md_addr(const tera_bus_t *dev, uint32_t addr)
{
    return ((uint32_t) dev->md_page[1] << 20) | ((uint32_t) dev->md_page[0] << 12) | (addr & (TERA_WINDOW_SIZE - 1));
}

static uint8_t
tera_md_read(uint32_t addr)
{
    if (addr == 0xa10001)
        return 0x20; /* Japanese, 60 Hz, no Mega-CD, first version */
    if ((addr >= 0xa10002) && (addr <= 0xa10007))
        return 0x7f; /* no button pressed */
    if ((addr & 0xffff00) == 0xa11100)
        return 0x00; /* the Z80's bus is granted */
    if ((addr & 0xffe000) == 0xa04000)
        return 0x00; /* the YM3438 is not busy */

    return 0xff;
}

static uint8_t
tera_window_read(uint32_t addr, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;
    uint8_t           ret;

    if (!(dev->ctl & TERA_CTL_68K))
        return dev->rom[((dev->rom_page << 13) | (addr & (TERA_WINDOW_SIZE - 1))) & (TERA_ROM_SIZE - 1)];

    ret = tera_md_read(tera_md_addr(dev, addr));
    tera_log("Teradrive: 68000 side read %06X = %02X\n", tera_md_addr(dev, addr), ret);

    return ret;
}

static void
tera_window_write(uint32_t addr, uint8_t val, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;

    if (dev->ctl & TERA_CTL_68K)
        tera_log("Teradrive: 68000 side write %06X = %02X\n", tera_md_addr(dev, addr), val);
}

static void
tera_window_recalc(tera_bus_t *dev)
{
    if (dev->ctl & TERA_CTL_WINDOW)
        mem_mapping_set_addr(&dev->window, (uint32_t) dev->win_seg << 12, TERA_WINDOW_SIZE);
    else
        mem_mapping_disable(&dev->window);
}

/* The PC asks for the Mega Drive by giving the address of Sega's licence text
   in its own memory, >> 12.  The firmware looks at every even address from
   there: 640 KB from 0, 8 KB below A0000h and FE0000h, otherwise 16 KB. */
static int
tera_licensed(uint16_t page)
{
    static const char text[] = "PRODUCED BY OR UNDER LICENSE FROM SEGA ENTERPRISES Ltd.";
    uint32_t          base   = (uint32_t) page << 12;
    uint32_t          len    = 0x4000;

    if (page == 0x000)
        len = 0xa0000;
    else if ((page == 0x09e) || (page == 0xfde))
        len = 0x2000;

    for (uint32_t i = 0; i < len; i += 2) {
        uint32_t c = 0;

        while ((c < sizeof(text)) && (mem_readb_phys(base + i + c) == (uint8_t) text[c]))
            c++;
        if (c == sizeof(text))
            return 1;
    }

    return 0;
}

/* The 68000 started from the ROM's page 21h, for as long as there is none:
   what its firmware does for the PC before it gives the bus back. */
static void
tera_firmware(tera_bus_t *dev)
{
    uint16_t page = ((dev->md_page[1] << 8) | dev->md_page[0]) & 0x0ffe;

    /* A0h-FEh and FE0h-FFEh are commands: reset the hardware, show the logo,
       run a program in work RAM.  They all leave it locked. */
    if ((page < 0x0a0) || ((page >= 0x100) && (page < 0xfe0)))
        dev->unlocked = tera_licensed(page);
    else
        dev->unlocked = 0;

    tera_log("Teradrive: 68000 started with %03X, %s\n", page, dev->unlocked ? "unlocked" : "locked");
}

static uint8_t
tera_bus_in(uint16_t port, void *priv)
{
    const tera_bus_t *dev = (tera_bus_t *) priv;

    switch (port & 7) {
        case 0:
            return dev->rom_page;
        case 2:
            return dev->win_seg;
        case 3:
            return dev->ctl;
        case 4:
            return dev->sw;
        case 5:
            return TERA_ST_PC_BOOT | TERA_ST_RGB | (dev->unlocked ? TERA_ST_UNLOCKED : 0);
        case 6:
        case 7:
            return dev->md_page[port & 1];
        default:
            return 0xff;
    }
}

static void
tera_bus_out(uint16_t port, uint8_t val, void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    tera_log("Teradrive: out %04X = %02X\n", port, val);

    switch (port & 7) {
        case 0:
            dev->rom_page = val;
            break;
        case 2:
            dev->win_seg = (val & 0x1e) | 0xc0;
            tera_window_recalc(dev);
            break;
        case 3:
            dev->ctl = (val & ~TERA_CTL_RO) | (dev->ctl & TERA_CTL_RO);
            tera_window_recalc(dev);
            break;
        case 4:
            dev->sw = val | (dev->sw & TERA_SW_TOP);
            /* With the cartridge at 0 and none in the slot nothing gives the
               bus back; the BIOS waits for ever after asking for that. */
            if ((dev->sw & (TERA_SW_68K | TERA_SW_CART)) == TERA_SW_68K) {
                tera_firmware(dev);
                dev->sw &= ~TERA_SW_68K;
            }
            break;
        case 6:
            dev->md_page[0] = val & 0xfe;
            break;
        case 7:
            dev->md_page[1] = val & 0x0f;
            break;
        default:
            break;
    }
}

static void
tera_bus_reset(void *priv)
{
    tera_bus_t *dev = (tera_bus_t *) priv;

    dev->rom_page   = 0x00;
    dev->win_seg    = 0xce;
    dev->ctl        = 0x00;
    dev->sw         = TERA_SW_TOP;
    dev->md_page[0] = 0x00;
    dev->md_page[1] = 0x00;
    dev->unlocked   = 0;

    tera_window_recalc(dev);
}

static void
tera_bus_close(void *priv)
{
    free(priv);
}

static void *
tera_bus_init(UNUSED(const device_t *info))
{
    tera_bus_t *dev = (tera_bus_t *) calloc(1, sizeof(tera_bus_t));
    FILE       *fp  = rom_fopen(TERADRIVE_ROM, "rb");

    /* The chip on the board holds 512 KB; the image is a 1 MB one, of which
       the lower half is the chip's. */
    memset(dev->rom, 0xff, sizeof(dev->rom));
    if (fp != NULL) {
        if (fread(dev->rom, 1, sizeof(dev->rom), fp) != sizeof(dev->rom))
            pclog("Teradrive: %s is too short\n", TERADRIVE_ROM);
        fclose(fp);
    }

    mem_mapping_add(&dev->window, 0xce000, TERA_WINDOW_SIZE,
                    tera_window_read, NULL, NULL,
                    tera_window_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, dev);

    tera_bus_reset(dev);

    io_sethandler(0x1160, 0x0008, tera_bus_in, NULL, NULL, tera_bus_out, NULL, NULL, dev);

    return dev;
}

const device_t teradrive_bus_switch_device = {
    .name          = "IBM 79F2661 (Teradrive bus switch)",
    .internal_name = "teradrive_bus_switch",
    .flags         = 0,
    .local         = 0,
    .init          = tera_bus_init,
    .close         = tera_bus_close,
    .reset         = tera_bus_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
