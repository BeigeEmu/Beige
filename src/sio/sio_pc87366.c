/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Emulation of the National Semiconductor PC87366 LPC Super I/O
 *          (preliminary data sheet, 1999-01-11): configuration at 2Eh/2Fh
 *          or 4Eh/4Fh (BADDR strap), SID E9h; logical devices FDC (0),
 *          parallel port (1), serial ports 2 and 1 (2, 3), System Wake-Up
 *          Control (4), mouse and keyboard (5, 6), GPIO (7), ACCESS.bus (8),
 *          Fan Speed Control and Monitor (9), WATCHDOG (0Ah), game port
 *          (0Bh), MIDI (0Ch), Voltage Level Monitor (0Dh) and Temperature
 *          Sensor (0Eh).
 *
 *          The legacy devices are Beige's own FDC, UARTs, parallel port
 *          and KBC. The hardware monitor (VLM, TMS, fan monitor) reads
 *          steady healthy values: the machine gives the VLM its inputs
 *          (pc87366_set_vlm_input()) in millivolts at the pins. GPIO,
 *          ACCESS.bus, SWC, WATCHDOG, game port and MIDI are register files
 *          (the bus has nothing on it, the watchdog never fires, the game
 *          and MIDI ports read FFh).
 *
 * Authors: Miran Grca, <mgrca8@gmail.com> (the PC87309 this follows)
 *
 *          Copyright 2020-2025 Miran Grca.
 *          Copyright 2026      Beige contributors.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/io.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/lpt.h>
#include <beige/machine.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/serial.h>
#include <beige/fdd.h>
#include <beige/fdc.h>
#include <beige/keyboard.h>
#include <beige/hwm.h>
#include <beige/sio.h>
#include <beige/plat_fallthrough.h>
#include "cpu.h"

enum {
    LD_FDC = 0,
    LD_PP,
    LD_SP2,
    LD_SP1,
    LD_SWC,
    LD_MOUSE,
    LD_KBD,
    LD_GPIO,
    LD_ACB,
    LD_FSCM,
    LD_WDT,
    LD_GMP,
    LD_MIDI,
    LD_VLM,
    LD_TMS,
    LD_NUM
};

#define VLM_CHANNELS 14
#define TMS_CHANNELS 3

typedef struct pc87366_t {
    uint8_t   cur_reg;
    uint8_t   regs[0x30];
    uint8_t   ld_regs[LD_NUM][256];
    uint8_t   locked;      /* SIOCF1 bit 7: pin function bits read only */

    uint16_t  cfg_base;
    uint16_t  io_base[LD_NUM]; /* runtime spaces we decode ourselves */
    uint16_t  io_size[LD_NUM];

    /* GPIO: pin configuration (F1h) per port/pin, event routing (F2h). */
    uint8_t   gpio_cfg[4][8];
    uint8_t   gpio_route[2][8];
    uint8_t   gpio_rt[16];

    uint8_t   swc[32];
    uint8_t   acb[8];
    uint8_t   fscm[16];
    uint8_t   wdt[4];

    /* VLM: common registers 00h-09h, per channel 0Ah-0Eh. */
    uint8_t   vlm[10];
    uint8_t   vlm_ch[VLM_CHANNELS][5];
    uint16_t  vlm_mv[VLM_CHANNELS]; /* input at the pin, mV */
    uint8_t   vid;

    /* TMS: common registers 00h-09h, per channel 0Ah-0Eh. */
    uint8_t   tms[10];
    uint8_t   tms_ch[TMS_CHANNELS][5];
    int8_t    tms_temp[TMS_CHANNELS];

    uint16_t  fan_rpm[3];
    int       probe;

    void     *kbc;
    fdc_t    *fdc;
    serial_t *uart[2];
    lpt_t    *lpt;
} pc87366_t;

/* BEIGE_PC87366_LOG=1 logs every configuration and runtime access. */
static int pc87366_do_log = -1;

static void
pc87366_log(const char *fmt, ...)
{
    va_list ap;

    if (pc87366_do_log < 0) {
        const char *e = getenv("BEIGE_PC87366_LOG");
        pc87366_do_log = (e && (e[0] == '1')) ? 1 : 0;
    }

    if (pc87366_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}

static void    pc87366_write(uint16_t port, uint8_t val, void *priv);
static uint8_t pc87366_read(uint16_t port, void *priv);

static int
ld_active(pc87366_t *dev, int ld)
{
    /* SIOCF1 bit 0 disables every logical device but the SWC, VLM and TMS. */
    if (!(dev->regs[0x21] & 0x01) && (ld != LD_SWC) && (ld != LD_VLM) && (ld != LD_TMS))
        return 0;

    return dev->ld_regs[ld][0x30] & 0x01;
}

static uint16_t
ld_base(pc87366_t *dev, int ld, int desc)
{
    return (dev->ld_regs[ld][0x60 + (desc << 1)] << 8) | dev->ld_regs[ld][0x61 + (desc << 1)];
}

/* ---- Legacy devices ------------------------------------------------------ */

static void
fdc_handler(pc87366_t *dev)
{
    uint16_t addr = ld_base(dev, LD_FDC, 0) & 0xfff8;

    fdc_remove(dev->fdc);

    if (ld_active(dev, LD_FDC) && addr) {
        pc87366_log("PC87366: FDC on %04X, IRQ %i, DMA %i\n", addr,
                    dev->ld_regs[LD_FDC][0x70] & 0x0f, dev->ld_regs[LD_FDC][0x74] & 0x07);
        fdc_set_base(dev->fdc, addr);
        fdc_set_irq(dev->fdc, dev->ld_regs[LD_FDC][0x70] & 0x0f);
        fdc_set_dma_ch(dev->fdc, dev->ld_regs[LD_FDC][0x74] & 0x07);
    }
}

static void
lpt_handler(pc87366_t *dev)
{
    uint16_t addr = ld_base(dev, LD_PP, 0) & 0xfffc;
    uint8_t  irq  = dev->ld_regs[LD_PP][0x70] & 0x0f;
    uint8_t  dma  = dev->ld_regs[LD_PP][0x74] & 0x07;

    lpt_port_remove(dev->lpt);

    /* The mode is the ECR's (Extended Control, base + 402h): every
       IEEE 1284 mode is there; EPP needs an 8-byte aligned base. */
    lpt_set_ext(dev->lpt, 0);
    lpt_set_ecp(dev->lpt, 1);
    lpt_set_epp(dev->lpt, !(addr & 0x0004));
    lpt_set_cfg_regs_enabled(dev->lpt, !!(dev->ld_regs[LD_PP][0xf0] & 0x10));

    if (ld_active(dev, LD_PP) && addr) {
        pc87366_log("PC87366: LPT on %04X, IRQ %i\n", addr, irq);
        lpt_port_setup(dev->lpt, addr);
    } else
        lpt_port_setup(dev->lpt, 0xffff);

    lpt_port_irq(dev->lpt, (irq && (irq < 16)) ? irq : 0xff);
    lpt_port_dma(dev->lpt, (dma < 4) ? dma : 0xff);
}

static void
serial_handler(pc87366_t *dev, int uart)
{
    int      ld   = uart ? LD_SP2 : LD_SP1;
    uint16_t addr = ld_base(dev, ld, 0) & 0xfff8;
    uint8_t  irq  = dev->ld_regs[ld][0x70] & 0x0f;

    serial_remove(dev->uart[uart]);

    if (ld_active(dev, ld) && addr) {
        pc87366_log("PC87366: COM%i on %04X, IRQ %i\n", uart + 1, addr, irq);
        serial_setup(dev->uart[uart], addr, irq);
    } else
        serial_setup(dev->uart[uart], 0x0000, irq);
}

static void
kbc_handler(pc87366_t *dev)
{
    uint8_t  active   = ld_active(dev, LD_KBD);
    uint8_t  active_2 = ld_active(dev, LD_MOUSE);
    uint16_t addr     = ld_base(dev, LD_KBD, 0) & 0xfff8;
    uint16_t addr_2   = (ld_base(dev, LD_KBD, 1) & 0xfff8) | 0x0004;
    uint8_t  irq      = dev->ld_regs[LD_KBD][0x70] & 0x0f;
    uint8_t  irq_2    = dev->ld_regs[LD_MOUSE][0x70] & 0x0f;

    kbc_at_port_handler(0, active, addr, dev->kbc);
    kbc_at_port_handler(1, active, addr_2, dev->kbc);

    kbc_at_set_irq(0, (active && irq) ? irq : 0xffff, dev->kbc);
    kbc_at_set_irq(1, (active && active_2 && irq_2) ? irq_2 : 0xffff, dev->kbc);
}

/* ---- Hardware monitor ---------------------------------------------------- */

static uint8_t
vlm_reading(pc87366_t *dev, int ch)
{
    /* Vi = 2.45 x VREF x RDCHV / 256: VREF is the VREF pin's 1.235 V
       (VLMCFG bit 1, the default) or the internal 1.211 V (TMSCFG bit 1
       clear selects it too), so full scale is 3.026 V or 2.967 V. VSB (7),
       VDD (8) and AVDD (10) are read halved by the chip. */
    uint32_t mv = dev->vlm_mv[ch];
    uint32_t fs = ((dev->vlm[8] & 0x02) && (dev->tms[8] & 0x02)) ? 3026 : 2967;
    uint32_t val;

    if ((ch == 7) || (ch == 8) || (ch == 10))
        mv >>= 1;

    val = (mv * 256 + (fs >> 1)) / fs;
    return (val > 255) ? 255 : val;
}

static uint8_t
fscm_speed(pc87366_t *dev, int fan)
{
    /* NCBTP = clock x 60 / (RPM x 2 pulses per turn), clock 16/8/4/2 kHz. */
    uint32_t clk = 16000 >> ((dev->fscm[8 + fan * 3] >> 5) & 0x03);
    uint32_t rpm = dev->fan_rpm[fan];
    uint32_t val;

    if (!rpm)
        return 0x00;

    val = (clk * 60) / (rpm * 2);
    return (val > 255) ? 0x00 : val;
}

/* ---- Runtime register spaces we decode ourselves ------------------------- */

static uint8_t
pc87366_rt_read(uint16_t port, void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;
    uint8_t    ret = 0xff;
    int        ld;
    uint8_t    off;

    for (ld = 0; ld < LD_NUM; ld++) {
        if (dev->io_size[ld] && (port >= dev->io_base[ld]) &&
            (port < (dev->io_base[ld] + dev->io_size[ld])))
            break;
    }
    if (ld >= LD_NUM)
        return ret;

    off = port - dev->io_base[ld];

    switch (ld) {
        case LD_SWC:
            ret = dev->swc[off];
            break;
        case LD_GPIO:
            switch (off) {
                case 0x01: case 0x05: case 0x09: case 0x0b:
                    /* Data in: an output reads what it drives; inputs are
                       pulled up (nothing is wired in the emulation). */
                    {
                        int     p  = (off == 0x01) ? 0 : ((off == 0x05) ? 1 : ((off == 0x09) ? 2 : 3));
                        uint8_t do_reg = dev->gpio_rt[(p < 2) ? (p * 4) : (8 + (p - 2) * 2)];
                        ret = 0;
                        for (int i = 0; i < 8; i++) {
                            if (dev->gpio_cfg[p][i] & 0x01)
                                ret |= do_reg & (1 << i);
                            else
                                ret |= (1 << i);
                        }
                        if (p == 3)
                            ret &= 0x1f;
                    }
                    break;
                case 0x0c ... 0x0f:
                    ret = 0xff;
                    break;
                default:
                    ret = dev->gpio_rt[off];
                    break;
            }
            break;
        case LD_ACB:
            ret = (off < 6) ? dev->acb[off] : 0xff;
            break;
        case LD_FSCM:
            switch (off) {
                case 0x07: case 0x0a: case 0x0d:
                    {
                        int fan = (off - 0x07) / 3;
                        /* Enabled monitors only (F0h bits 2/5, F1h bit 2 for fan 2). */
                        int en  = (fan == 0) ? (dev->ld_regs[LD_FSCM][0xf0] & 0x04) :
                                  ((fan == 1) ? (dev->ld_regs[LD_FSCM][0xf0] & 0x20) :
                                                (dev->ld_regs[LD_FSCM][0xf1] & 0x04));
                        ret = en ? fscm_speed(dev, fan) : 0x00;
                    }
                    break;
                case 0x08: case 0x0b: case 0x0e:
                    ret = dev->fscm[off] | 0x01; /* a new reading is always ready */
                    break;
                default:
                    ret = dev->fscm[off];
                    break;
            }
            break;
        case LD_WDT:
            ret = dev->wdt[off];
            break;
        case LD_GMP:
        case LD_MIDI:
            ret = 0xff;
            break;
        case LD_VLM:
            if (off < 0x0a) {
                if (off == 0x06)
                    ret = (dev->vlm[6] & 0xc0) | (dev->vid & 0x1f);
                else
                    ret = dev->vlm[off];
            } else if (off < 0x0f) {
                int ch = dev->vlm[9] & 0x1f;
                if (ch >= VLM_CHANNELS)
                    ret = 0x00;
                else if (off == 0x0b)
                    ret = (dev->vlm_ch[ch][0] & 0x01) ? vlm_reading(dev, ch) : dev->vlm_ch[ch][1];
                else if (off == 0x0a)
                    /* End of Conversion once enabled and measuring. */
                    ret = dev->vlm_ch[ch][0] |
                          (((dev->vlm_ch[ch][0] & 0x01) && !(dev->vlm[8] & 0x01)) ? 0x80 : 0x00);
                else
                    ret = dev->vlm_ch[ch][off - 0x0a];
            } else
                ret = 0x00;
            break;
        case LD_TMS:
            if (off < 0x0a)
                ret = dev->tms[off];
            else if (off < 0x0f) {
                int ch = dev->tms[9] & 0x0f;
                if (ch >= TMS_CHANNELS)
                    ret = 0x00;
                else if (off == 0x0b)
                    ret = (dev->tms_ch[ch][0] & 0x01) ? (uint8_t) dev->tms_temp[ch] : dev->tms_ch[ch][1];
                else if (off == 0x0a)
                    ret = dev->tms_ch[ch][0] |
                          (((dev->tms_ch[ch][0] & 0x01) && !(dev->tms[8] & 0x01)) ? 0x80 : 0x00);
                else
                    ret = dev->tms_ch[ch][off - 0x0a];
            } else
                ret = 0x00;
            break;
        default:
            break;
    }

    pc87366_log("PC87366: [%04X:%08X] LD %02X +%02X read %02X\n", CS, cpu_state.pc, ld, off, ret);

    return ret;
}

static void
pc87366_rt_write(uint16_t port, uint8_t val, void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;
    int        ld;
    uint8_t    off;

    for (ld = 0; ld < LD_NUM; ld++) {
        if (dev->io_size[ld] && (port >= dev->io_base[ld]) &&
            (port < (dev->io_base[ld] + dev->io_size[ld])))
            break;
    }
    if (ld >= LD_NUM)
        return;

    off = port - dev->io_base[ld];

    pc87366_log("PC87366: [%04X:%08X] LD %02X +%02X write %02X\n", CS, cpu_state.pc, ld, off, val);

    switch (ld) {
        case LD_SWC:
            dev->swc[off] = val;
            break;
        case LD_GPIO:
            switch (off) {
                case 0x03: case 0x07:
                    dev->gpio_rt[off] &= ~val; /* event status, write 1 to clear */
                    break;
                case 0x01: case 0x05: case 0x09: case 0x0b:
                case 0x0c ... 0x0f:
                    break;
                default:
                    dev->gpio_rt[off] = val;
                    break;
            }
            break;
        case LD_ACB:
            switch (off) {
                case 0x01: /* ACBST: write 1 to clear the status bits */
                    dev->acb[1] &= ~(val & 0xbc);
                    break;
                case 0x02: /* ACBCST: BB and TGSCL */
                    dev->acb[2] &= ~(val & 0x02);
                    break;
                case 0x03:
                    /* START: no other master, and nothing answers on the
                       bus: the address byte gets a negative acknowledge. */
                    dev->acb[3] = val & 0xf7;
                    if (val & 0x01) {
                        dev->acb[1] |= 0x02 | 0x40; /* MASTER, SDAST */
                        dev->acb[2] |= 0x02;        /* BB */
                    }
                    if (val & 0x02) {               /* STOP */
                        dev->acb[1] &= ~0x42;
                        dev->acb[2] &= ~0x02;
                    }
                    break;
                case 0x00:
                    dev->acb[0] = val;
                    if (dev->acb[1] & 0x02)
                        dev->acb[1] |= 0x10;        /* NEGACK */
                    break;
                default:
                    if (off < 6)
                        dev->acb[off] = val;
                    break;
            }
            break;
        case LD_FSCM:
            switch (off) {
                case 0x07: case 0x0a: case 0x0d:
                    break;
                case 0x08: case 0x0b: case 0x0e:
                    dev->fscm[off] = (dev->fscm[off] & 0x06 & ~val) | (val & 0x78);
                    break;
                default:
                    dev->fscm[off] = val;
                    break;
            }
            break;
        case LD_WDT:
            switch (off) {
                case 0x00:
                    dev->wdt[0] = val;
                    dev->wdt[2] |= 0x01; /* WDO inactive */
                    break;
                case 0x01:
                    dev->wdt[1] = val;
                    break;
                default:
                    break;
            }
            break;
        case LD_VLM:
            if (off < 0x0a) {
                if ((off == 0x00) || (off == 0x01))
                    break; /* RO status */
                dev->vlm[off] = val;
            } else if (off < 0x0f) {
                int ch = dev->vlm[9] & 0x1f;
                if (ch >= VLM_CHANNELS)
                    break;
                if (off == 0x0a)
                    dev->vlm_ch[ch][0] = (dev->vlm_ch[ch][0] & 0x0e & ~val) | (val & 0x11);
                else if (off != 0x0b)
                    dev->vlm_ch[ch][off - 0x0a] = val;
            }
            break;
        case LD_TMS:
            if (off < 0x0a) {
                if (off == 0x00)
                    break;
                dev->tms[off] = val;
            } else if (off < 0x0f) {
                int ch = dev->tms[9] & 0x0f;
                if (ch >= TMS_CHANNELS)
                    break;
                if (off == 0x0a)
                    dev->tms_ch[ch][0] = (dev->tms_ch[ch][0] & 0x4e & ~val) | (val & 0x31);
                else if (off != 0x0b)
                    dev->tms_ch[ch][off - 0x0a] = val;
            }
            break;
        default:
            break;
    }
}

static void
rt_handler(pc87366_t *dev, int ld)
{
    static const uint16_t sizes[LD_NUM] = {
        [LD_SWC] = 32, [LD_GPIO] = 16, [LD_ACB] = 8, [LD_FSCM] = 16,
        [LD_WDT] = 4, [LD_GMP] = 8, [LD_MIDI] = 2, [LD_VLM] = 16, [LD_TMS] = 16
    };
    uint16_t size = sizes[ld];
    uint16_t addr = ld_base(dev, ld, 0) & ~(size - 1);

    if (!size)
        return;

    if (dev->io_size[ld]) {
        io_removehandler(dev->io_base[ld], dev->io_size[ld],
                         pc87366_rt_read, NULL, NULL, pc87366_rt_write, NULL, NULL, dev);
        dev->io_size[ld] = 0;

        /* Beige: BIOSes size and place one unit at the address of another
           that is on (the Biostar M6TSL's, at 0800h): that one keeps its ports. */
        for (int o = 0; o < LD_NUM; o++) {
            if (dev->io_size[o])
                io_sethandler(dev->io_base[o], dev->io_size[o],
                              pc87366_rt_read, NULL, NULL, pc87366_rt_write, NULL, NULL, dev);
        }
    }

    if (ld_active(dev, ld) && addr) {
        pc87366_log("PC87366: LD %02X runtime registers at %04X\n", ld, addr);
        dev->io_base[ld] = addr;
        dev->io_size[ld] = size;
        io_sethandler(addr, size, pc87366_rt_read, NULL, NULL, pc87366_rt_write, NULL, NULL, dev);
    }
}

static void
ld_handler(pc87366_t *dev, int ld)
{
    switch (ld) {
        case LD_FDC:
            fdc_handler(dev);
            break;
        case LD_PP:
            lpt_handler(dev);
            break;
        case LD_SP2:
            serial_handler(dev, 1);
            break;
        case LD_SP1:
            serial_handler(dev, 0);
            break;
        case LD_MOUSE:
        case LD_KBD:
            kbc_handler(dev);
            break;
        default:
            rt_handler(dev, ld);
            break;
    }
}

static void
all_handlers(pc87366_t *dev)
{
    for (int ld = 0; ld < LD_NUM; ld++)
        ld_handler(dev, ld);
}

/* ---- Configuration ------------------------------------------------------- */

static void
pc87366_ld_write(pc87366_t *dev, uint8_t ld, uint8_t reg, uint8_t val)
{
    uint8_t *r = dev->ld_regs[ld];

    switch (reg) {
        case 0x30:
            r[reg] = val & 0x01;
            ld_handler(dev, ld);
            break;
        case 0x60: case 0x61:
            /* Base address: A15-A11 read 0 on the legacy devices (FDC,
               parallel and serial ports, KBC; not the SWC); the low bits of
               each device's range read 0 (the FDC keeps A1, the KBC's
               command port A2). */
            if (reg == 0x60) {
                if ((ld <= LD_SP1) || (ld == LD_KBD))
                    val &= 0x07;
            } else switch (ld) {
                case LD_FDC:  val = (val & 0xfa); break;
                case LD_PP:   val &= 0xfc; break;
                case LD_SP1: case LD_SP2: case LD_KBD: case LD_ACB:
                    val &= 0xf8; break;
                case LD_SWC:  val &= 0xe0; break;
                case LD_GPIO: case LD_FSCM: case LD_VLM: case LD_TMS:
                    val &= 0xf0; break;
                case LD_WDT:  val &= 0xfc; break;
                case LD_GMP:  val &= 0xf8; break;
                case LD_MIDI: val &= 0xfe; break;
                default: break;
            }
            if ((ld == LD_MOUSE) || (ld > LD_TMS))
                break;
            r[reg] = val;
            ld_handler(dev, ld);
            break;
        case 0x62: case 0x63:
            if (ld == LD_KBD) {
                r[reg] = (reg == 0x62) ? (val & 0x07) : ((val & 0xf8) | 0x04);
                kbc_handler(dev);
            }
            break;
        case 0x70:
            r[reg] = val & 0x1f;
            ld_handler(dev, ld);
            break;
        case 0x71:
            if ((ld == LD_KBD) || (ld == LD_MOUSE))
                r[reg] = val & 0x03;
            else
                r[reg] = (r[reg] & 0x01) | (val & 0x02);
            break;
        case 0x74:
            if ((ld == LD_FDC) || (ld == LD_PP) || (ld == LD_SP2)) {
                r[reg] = val & 0x07;
                ld_handler(dev, ld);
            }
            break;
        case 0x75:
            if (ld == LD_SP2)
                r[reg] = val & 0x07;
            break;
        case 0xf0 ... 0xf2:
            switch (ld) {
                case LD_FDC:
                    if (reg == 0xf0) {
                        r[reg] = val & 0x6d;
                        fdc_update_densel_polarity(dev->fdc, (val & 0x20) ? 1 : 0);
                        fdc_update_enh_mode(dev->fdc, (val & 0x40) ? 1 : 0);
                        fdc_toggle_flag(dev->fdc, FDC_FLAG_PS2_MCA, !(val & 0x04));
                    } else if (reg == 0xf1)
                        r[reg] = val & 0x0f;
                    break;
                case LD_PP:
                    if (reg == 0xf0) {
                        r[reg] = (val & 0x13) | 0xe0;
                        lpt_handler(dev);
                    }
                    break;
                case LD_SP1: case LD_SP2:
                    if (reg == 0xf0)
                        r[reg] = (r[reg] & 0x04) | (val & 0x83);
                    break;
                case LD_KBD:
                    if (reg == 0xf0)
                        r[reg] = val & 0xc1;
                    break;
                case LD_GPIO:
                    if (reg == 0xf0)
                        r[reg] = val & 0x77;
                    else {
                        int port = (r[0xf0] >> 4) & 0x07;
                        int pin  = r[0xf0] & 0x07;
                        if (port > 3)
                            break;
                        if (reg == 0xf1) {
                            uint8_t *c = &dev->gpio_cfg[port][pin];
                            if (*c & 0x08)
                                break; /* locked */
                            *c = val & ((port < 2) ? 0x7f : 0x0f);
                        } else if (port < 2)
                            dev->gpio_route[port][pin] = val & 0x07;
                    }
                    break;
                case LD_ACB: case LD_WDT: case LD_GMP: case LD_MIDI:
                    if (reg == 0xf0)
                        r[reg] = val;
                    break;
                case LD_FSCM:
                    r[reg] = val;
                    break;
                default:
                    break;
            }
            break;
        default:
            break;
    }
}

static uint8_t
pc87366_ld_read(pc87366_t *dev, uint8_t ld, uint8_t reg)
{
    if (ld >= LD_NUM)
        return 0x00;

    switch (reg) {
        case 0x74: case 0x75:
            return dev->ld_regs[ld][reg] ? dev->ld_regs[ld][reg] : 0x04;
        case 0xf0 ... 0xf2:
            if (ld == LD_GPIO) {
                int port = (dev->ld_regs[ld][0xf0] >> 4) & 0x07;
                int pin  = dev->ld_regs[ld][0xf0] & 0x07;
                if (reg == 0xf0)
                    return dev->ld_regs[ld][0xf0];
                if (port > 3)
                    return 0x00;
                if (reg == 0xf1)
                    return dev->gpio_cfg[port][pin];
                return (port < 2) ? dev->gpio_route[port][pin] : 0x00;
            }
            if (((ld == LD_SP1) || (ld == LD_SP2)) && (reg == 0xf0))
                return dev->ld_regs[ld][reg] & ~0x04; /* Busy: idle */
            return dev->ld_regs[ld][reg];
        default:
            return dev->ld_regs[ld][reg];
    }
}

static void
pc87366_soft_reset(pc87366_t *dev, int hard);

static void
pc87366_write(uint16_t port, uint8_t val, void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;
    uint8_t    ld  = dev->regs[0x07];

    if (!(port & 1)) {
        dev->cur_reg = val;
        return;
    }

    pc87366_log("PC87366: [%04X:%08X] write %02X:%02X = %02X\n", CS, cpu_state.pc,
                (dev->cur_reg >= 0x30) ? ld : 0xff, dev->cur_reg, val);

    if (dev->cur_reg >= 0x30) {
        if (ld < LD_NUM)
            pc87366_ld_write(dev, ld, dev->cur_reg, val);
        return;
    }

    switch (dev->cur_reg) {
        case 0x07:
            dev->regs[0x07] = val;
            break;
        case 0x21:
            if (val & 0x02) {
                pc87366_soft_reset(dev, 0);
                break;
            }
            if (dev->locked)
                val = (val & 0x7f) | 0x80;
            dev->regs[0x21] = (dev->regs[0x21] & 0x40) | (val & 0xbd);
            if (val & 0x80)
                dev->locked = 1;
            all_handlers(dev);
            break;
        case 0x22: case 0x23: case 0x24: case 0x25:
        case 0x2a: case 0x2b:
            if (dev->locked)
                break;
            if (dev->cur_reg == 0x23)
                val = (val & 0xe7);
            else if (dev->cur_reg == 0x2b) {
                /* bit 5 intrusion level (pin), bit 4 status: write 0 to clear */
                val = (val & 0xcf) | (dev->regs[0x2b] & 0x20) |
                      ((val & 0x10) ? (dev->regs[0x2b] & 0x10) : 0x00);
            }
            dev->regs[dev->cur_reg] = val;
            break;
        case 0x28: case 0x2c:
            dev->regs[dev->cur_reg] = val;
            break;
        case 0x2d:
            /* bit 6 last PSON state and bit 5 polarity strap read only;
               bit 1 (power supply off) always reads 0. */
            dev->regs[0x2d] = (dev->regs[0x2d] & 0x60) | (val & 0x9d);
            break;
        default:
            break;
    }
}

static uint8_t
pc87366_read(uint16_t port, void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;
    uint8_t    ld  = dev->regs[0x07];
    uint8_t    ret;

    if (!(port & 1))
        return dev->cur_reg;

    if (dev->cur_reg >= 0x30)
        ret = pc87366_ld_read(dev, ld, dev->cur_reg);
    else if (dev->cur_reg == 0x07)
        ret = dev->regs[0x07];
    else if ((dev->cur_reg >= 0x20) && (dev->cur_reg <= 0x2d))
        ret = dev->regs[dev->cur_reg];
    else
        ret = 0x00;

    pc87366_log("PC87366: [%04X:%08X] read  %02X:%02X = %02X\n", CS, cpu_state.pc,
                (dev->cur_reg >= 0x30) ? ld : 0xff, dev->cur_reg, ret);

    return ret;
}

static void
ld_defaults(pc87366_t *dev)
{
    for (int ld = 0; ld < LD_NUM; ld++) {
        memset(dev->ld_regs[ld], 0x00, 256);
        dev->ld_regs[ld][0x71] = 0x03;
        dev->ld_regs[ld][0x74] = 0x04;
        dev->ld_regs[ld][0x75] = 0x04;
    }

    dev->ld_regs[LD_FDC][0x60] = 0x03;
    dev->ld_regs[LD_FDC][0x61] = 0xf2;
    dev->ld_regs[LD_FDC][0x70] = 0x06;
    dev->ld_regs[LD_FDC][0x71] = 0x03;
    dev->ld_regs[LD_FDC][0x74] = 0x02;
    dev->ld_regs[LD_FDC][0xf0] = 0x24;

    dev->ld_regs[LD_PP][0x60] = 0x02;
    dev->ld_regs[LD_PP][0x61] = 0x78;
    dev->ld_regs[LD_PP][0x70] = 0x07;
    dev->ld_regs[LD_PP][0x71] = 0x02;
    dev->ld_regs[LD_PP][0xf0] = 0xf2;

    dev->ld_regs[LD_SP2][0x60] = 0x02;
    dev->ld_regs[LD_SP2][0x61] = 0xf8;
    dev->ld_regs[LD_SP2][0x70] = 0x03;
    dev->ld_regs[LD_SP2][0xf0] = 0x02;

    dev->ld_regs[LD_SP1][0x60] = 0x03;
    dev->ld_regs[LD_SP1][0x61] = 0xf8;
    dev->ld_regs[LD_SP1][0x70] = 0x04;
    dev->ld_regs[LD_SP1][0xf0] = 0x02;

    dev->ld_regs[LD_MOUSE][0x70] = 0x0c;
    dev->ld_regs[LD_MOUSE][0x71] = 0x02;

    dev->ld_regs[LD_KBD][0x30] = 0x01;
    dev->ld_regs[LD_KBD][0x61] = 0x60;
    dev->ld_regs[LD_KBD][0x63] = 0x64;
    dev->ld_regs[LD_KBD][0x70] = 0x01;
    dev->ld_regs[LD_KBD][0x71] = 0x02;
    dev->ld_regs[LD_KBD][0xf0] = 0x40;

    dev->ld_regs[LD_WDT][0xf0] = 0x02;
    dev->ld_regs[LD_GMP][0x60]  = 0x02;  /* 200h */
    dev->ld_regs[LD_MIDI][0x60] = 0x03;  /* 330h */
    dev->ld_regs[LD_MIDI][0x61] = 0x30;

    for (int p = 0; p < 4; p++)
        for (int i = 0; i < 8; i++)
            dev->gpio_cfg[p][i] = (p < 2) ? 0x44 : 0x04;
    memset(dev->gpio_route, 0x01, sizeof(dev->gpio_route));
    memset(dev->gpio_rt, 0x00, sizeof(dev->gpio_rt));

    memset(dev->swc, 0x00, sizeof(dev->swc));
    memset(dev->acb, 0x00, sizeof(dev->acb));

    memset(dev->fscm, 0x00, sizeof(dev->fscm));
    for (int f = 0; f < 3; f++) {
        dev->fscm[6 + f * 3] = 0xff; /* threshold */
        dev->fscm[8 + f * 3] = 0x20; /* 8 kHz */
    }

    memset(dev->wdt, 0x00, sizeof(dev->wdt));
    dev->wdt[2] = 0x01;

    /* VLM: monitoring in standby, external VREF; limits wide open. */
    memset(dev->vlm, 0x00, sizeof(dev->vlm));
    dev->vlm[8] = 0x03;
    for (int c = 0; c < VLM_CHANNELS; c++) {
        dev->vlm_ch[c][0] = 0x00;
        dev->vlm_ch[c][1] = 0x00;
        dev->vlm_ch[c][2] = 0xff;
        dev->vlm_ch[c][3] = 0x00;
        dev->vlm_ch[c][4] = 0xff;
    }

    /* TMS: 127 C high and overtemperature limits, -55 C low. */
    memset(dev->tms, 0x00, sizeof(dev->tms));
    dev->tms[8] = 0x03;
    for (int c = 0; c < TMS_CHANNELS; c++) {
        dev->tms_ch[c][0] = 0x00;
        dev->tms_ch[c][1] = 0x00;
        dev->tms_ch[c][2] = 0x7f;
        dev->tms_ch[c][3] = 0xc9;
        dev->tms_ch[c][4] = 0x7f;
    }
}

static void
pc87366_soft_reset(pc87366_t *dev, int hard)
{
    uint8_t keep_a = dev->regs[0x2a], keep_b = dev->regs[0x2b];
    uint8_t keep_c = dev->regs[0x2c], keep_d = dev->regs[0x2d];

    for (int ld = 0; ld < LD_NUM; ld++) {
        if (dev->io_size[ld]) {
            io_removehandler(dev->io_base[ld], dev->io_size[ld],
                             pc87366_rt_read, NULL, NULL, pc87366_rt_write, NULL, NULL, dev);
            dev->io_size[ld] = 0;
        }
    }

    memset(dev->regs, 0x00, sizeof(dev->regs));
    dev->regs[0x20] = 0xe9;          /* SID */
    dev->regs[0x21] = 0x11;          /* 2 DMA wait states, global enable */
    dev->regs[0x23] = 0x03;          /* pins 8/9 KBRST, GA20 */
    dev->regs[0x27] = 0x01;          /* SRID */
    if (hard) {
        /* Battery-backed: power-up defaults. */
        dev->regs[0x2a] = 0x00;
        dev->regs[0x2b] = 0x00;      /* no intrusion */
        dev->regs[0x2c] = 0x38;      /* LED2 on */
        dev->regs[0x2d] = 0x18;
        dev->locked     = 0;
    } else {
        dev->regs[0x2a] = keep_a;
        dev->regs[0x2b] = keep_b;
        dev->regs[0x2c] = keep_c;
        dev->regs[0x2d] = keep_d;
        if (dev->locked)
            dev->regs[0x21] |= 0x80;
    }

    ld_defaults(dev);

    fdc_reset(dev->fdc);
    fdc_toggle_flag(dev->fdc, FDC_FLAG_PS2_MCA, 0);

    all_handlers(dev);
}

static void
pc87366_reset(void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;

    dev->cur_reg = 0x00;
    pc87366_soft_reset(dev, 1);
}

void
pc87366_set_vlm_input(void *priv, int channel, uint16_t mv)
{
    pc87366_t *dev = (pc87366_t *) priv;

    if (dev && dev->probe)
        return;

    if (dev && (channel >= 0) && (channel < VLM_CHANNELS))
        dev->vlm_mv[channel] = mv;
}

void
pc87366_set_vid(void *priv, uint8_t vid)
{
    pc87366_t *dev = (pc87366_t *) priv;

    if (dev && dev->probe)
        return;

    if (dev)
        dev->vid = vid & 0x1f;
}

void
pc87366_set_temperature(void *priv, int channel, int8_t temp)
{
    pc87366_t *dev = (pc87366_t *) priv;

    if (dev && dev->probe)
        return;

    if (dev && (channel >= 0) && (channel < TMS_CHANNELS))
        dev->tms_temp[channel] = temp;
}

void
pc87366_set_fan(void *priv, int fan, uint16_t rpm)
{
    pc87366_t *dev = (pc87366_t *) priv;

    if (dev && dev->probe)
        return;

    if (dev && (fan >= 0) && (fan < 3))
        dev->fan_rpm[fan] = rpm;
}

static void
pc87366_close(void *priv)
{
    pc87366_t *dev = (pc87366_t *) priv;

    free(dev);
}

static void *
pc87366_init(const device_t *info)
{
    pc87366_t *dev = (pc87366_t *) calloc(1, sizeof(pc87366_t));

    dev->fdc = device_add_params(&fdc_at_nsc_device, (void *) FDC_FLAG_PNP);

    dev->uart[0] = device_add_inst(&ns16550_device, 1);
    dev->uart[1] = device_add_inst(&ns16550_device, 2);

    dev->lpt = device_add_inst(&lpt_port_device, 1);
    lpt_set_cnfga_readout(dev->lpt, 0x14);

    dev->kbc = device_add_params(&kbc_at_device, (void *) (KBC_VEN_AMI | 0x00003500));

    /* Default readings: a 3.3 V supply and 25-40 C; the machine sets its
       own inputs. */
    for (int c = 0; c < VLM_CHANNELS; c++)
        dev->vlm_mv[c] = 0;
    dev->vlm_mv[7]  = 3300; /* VSB */
    dev->vlm_mv[8]  = 3300; /* VDD */
    dev->vlm_mv[9]  = 3000; /* VBAT */
    dev->vlm_mv[10] = 3300; /* AVDD */
    dev->tms_temp[0] = 40;
    dev->tms_temp[1] = 30;
    dev->tms_temp[2] = 30;
    dev->fan_rpm[0]  = 3000;
    dev->fan_rpm[1]  = 3000;
    dev->fan_rpm[2]  = 0;

    /* BEIGE_PC87366_PROBE=<mV>,<mV>,... puts those inputs on VLM channels
       0-13 and fixed readings elsewhere, ignoring the machine's: for working
       out which channel a BIOS shows where, and with what divider. */
    if (getenv("BEIGE_PC87366_PROBE")) {
        const char *p = getenv("BEIGE_PC87366_PROBE");
        dev->probe = 1;
        for (int c = 0; c < VLM_CHANNELS; c++) {
            dev->vlm_mv[c] = 200 * (c + 1);
            if (p && *p) {
                dev->vlm_mv[c] = (uint16_t) strtoul(p, NULL, 10);
                p = strchr(p, ',');
                if (p)
                    p++;
            }
        }
        dev->tms_temp[0] = 41;
        dev->tms_temp[1] = 42;
        dev->tms_temp[2] = 43;
        dev->fan_rpm[0]  = 3000;
        dev->fan_rpm[1]  = 3600;
        dev->fan_rpm[2]  = 4200;
    }

    dev->cfg_base = (info->local & PC87366_BADDR_4E) ? 0x004e : 0x002e;
    io_sethandler(dev->cfg_base, 0x0002,
                  pc87366_read, NULL, NULL, pc87366_write, NULL, NULL, dev);

    pc87366_reset(dev);

    return dev;
}

const device_t pc87366_device = {
    .name          = "National Semiconductor PC87366 Super I/O",
    .internal_name = "pc87366",
    .flags         = 0,
    .local         = 0,
    .init          = pc87366_init,
    .close         = pc87366_close,
    .reset         = pc87366_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
