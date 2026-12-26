/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          ACPI emulation.
 *
 * Authors: Miran Grca, <mgrca8@gmail.com>
 *
 *          Copyright 2020 Miran Grca.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdbool.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include "cpu.h"
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/io.h>
#include <beige/pci.h>
#include <beige/pic.h>
#include <beige/plat.h>
#include <beige/runctl.h>
#include <beige/timer.h>
#include <beige/keyboard.h>
#include <beige/nvr.h>
#include <beige/pit.h>
#include <beige/apm.h>
#include <beige/acpi.h>
#include <beige/dma.h>
#include <beige/machine.h>
#include <beige/sound.h>
#include <beige/i2c.h>
#include <beige/video.h>
#include <beige/smbus.h>
#include <beige/flash.h>
#include <beige/hdc.h>
#include <beige/hdc_ide.h>
#include <beige/hdc_ide_sff8038i.h>
#include <beige/sis_55xx.h>
#include <beige/usb_next.h>
#include <beige/nmi.h>

int        acpi_rtc_status     = 0;
const acpi_board_hooks_t *acpi_board_hooks = NULL;
atomic_int acpi_pwrbut_pressed = 0;
int        acpi_enabled        = 0;
int        acpi_sleeping       = 0;
/* Beige: set while acpi_wake_now() resets the devices on the way out of a
   sleep state, so a southbridge can keep its resume and RTC well registers. */
int        acpi_wake_resetting = 0;

/* Beige: the machine's ACPI device, for the global power button, sleep and
   GPE calls; a hold request from another thread. */
static acpi_t    *acpi_active          = NULL;
static atomic_int acpi_pwrbut_hold_req = 0;
/* pause_on_sleep (upstream PR 9056): the emulator pauses while the guest
   sleeps (RUN_PAUSE_SLEEP, runctl.h), unless an RTC alarm is armed (Beige).
   ACPI_SLEEP_PAUSED while that pause is ours: running again after it is a
   wake event (acpi_sleep_run()). */
#define ACPI_SLEEP_PAUSED 2
static atomic_int acpi_sleep_pause = 0;

/* Ends our pause_on_sleep pause, if any (a reset, a wake). */
static void
acpi_sleep_pause_clear(void)
{
    if (atomic_exchange(&acpi_sleep_pause, 0))
        runctl_resume(RUN_PAUSE_SLEEP);
}

/* RTC_STS is set by the RTC's interrupt and stays set until software writes
   1 to it (ACPI 1.0 Table 4-9). The PIIX4 sets it only while RTC_EN is set
   (specification update, clarification 10, p. 42). */
void
acpi_rtc_irq(void)
{
    const acpi_t *dev = acpi_active;

    if ((dev != NULL) && (dev->vendor == VEN_INTEL) && !(dev->regs.pmen & RTC_EN))
        return;

    acpi_rtc_status = 1;
}

/* How long the power button must be held for the override (ACPI 1.0
   4.7.2.2.1.3, p. 4-49), and how long a hold lasts where the chip has the
   override turned off. */
#define ACPI_PWRBTN_OVERRIDE_MS 4000
#define ACPI_PWRBTN_HOLD_MS     5000

static double cpu_to_acpi;
static int    acpi_pmtmr_read_cycles;

#ifdef ENABLE_ACPI_LOG
int acpi_do_log = ENABLE_ACPI_LOG;

static void
acpi_log(const char *fmt, ...)
{
    va_list ap;

    if (acpi_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define acpi_log(fmt, ...)
#endif

static void acpi_ich_smi_update(acpi_t *dev);
static uint16_t acpi_ich_gpi_route(const acpi_t *dev, int route);
static uint32_t acpi_sis_gpe(const acpi_t *dev);
static uint32_t acpi_sis_gpe_events(const acpi_t *dev);
static int      acpi_smi_level(const acpi_t *dev);
static void     acpi_smi_edge(acpi_t *dev, int old_level);

static uint64_t
acpi_clock_get(void)
{
    return tsc * cpu_to_acpi;
}

/* The PM timer's own count: the ACPI clock, less the time the SMC's timer
   was off (TMR_ON_OFF, FDC37C93xAPM p. 172 and Table 87). */
static uint64_t
acpi_pm_clock_get(const acpi_t *dev)
{
    if (dev->pmtmr_stopped)
        return dev->pmtmr_hold;

    return acpi_clock_get() - dev->pmtmr_offset;
}

static uint32_t
acpi_timer_get(acpi_t *dev)
{
    uint64_t clock = acpi_pm_clock_get(dev);
    if (dev->regs.timer32)
        return clock & 0xffffffff;
    else
        return clock & 0xffffff;
}

/* The SiS general purpose timer: an 8-bit down counter ticking every 1 us,
   or every minute, as 5582 ACPI 1Ch bit 12 or 5595 ACPI 2Ah bit 8 selects
   (SiS 5581/5582 p. 167; SiS 5595 p. 145 and 147 / PDF 151 and 153). */
static double
acpi_sis_gp_tick_us(const acpi_t *dev)
{
    const int minute = (dev->vendor == VEN_SIS_5582) ? (dev->regs.reg_1c & 0x1000) : (dev->regs.gpe_ctl & 0x0100);

    return minute ? 60000000.0 : 1.0;
}

/* A read gives the current count while it counts down, else the value
   last loaded (0 once it has run out). */
static uint8_t
acpi_gp_timer_get(acpi_t *dev)
{
    const uint8_t stored = (dev->vendor == VEN_SIS_5582) ? dev->regs.reg_13 : dev->regs.gp_tmr;
    const double  tick   = acpi_sis_gp_tick_us(dev);
    uint64_t      left;

    if (!timer_is_enabled(&dev->gp_timer))
        return stored;

    left = timer_get_remaining_us(&dev->gp_timer);
    left = (uint64_t) (((double) left + tick - 1.0) / tick);
    return (left > (uint64_t) dev->gp_count) ? (uint8_t) dev->gp_count : (uint8_t) left;
}

/* Time to the next change of the counter's top bit (bit 23, or bit 31 with
   the 32-bit timer), when TMR_STS is set (ACPI 1.0 Table 4-9). */
static double
acpi_get_overflow_period(acpi_t *dev)
{
    uint64_t timer = acpi_pm_clock_get(dev);
    uint64_t half  = dev->regs.timer32 ? 0x80000000ULL : 0x00800000ULL;
    uint64_t next  = (timer | (half - 1)) + 1;

    /* A callback that runs a hair before the toggle it was set for has
       already reported it: aim for the next one. */
    if ((next - timer) < 0x100)
        next += half;

    return ((double) (next - timer) / (double) ACPI_TIMER_FREQ) * 1000000.0;
}

static void
acpi_timer_update(acpi_t *dev, bool enable)
{
    if (enable && !dev->pmtmr_stopped)
        timer_on_auto(&dev->timer, acpi_get_overflow_period(dev));
    else
        timer_stop(&dev->timer);
}

/* TMR_STS is set at every change of the top bit, whatever TMR_EN says; the
   enable only decides whether it raises SCI. So the timer always runs. */
static void
acpi_timer_overflow(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    dev->regs.pmsts |= TMROF_STS;
    acpi_update_irq(dev);
    acpi_timer_update(dev, true);
}

/* Writing a count starts the timer (SiS 5595 ACPI 1Fh; 5582 ACPI 13h). */
static void
acpi_gp_timer_update(acpi_t *dev, bool enable, int count)
{
    if (enable && count) {
        dev->gp_last_clock = acpi_clock_get();
        dev->gp_count      = count;
        timer_on_auto(&dev->gp_timer, acpi_sis_gp_tick_us(dev) * (double) count);
    } else
        timer_stop(&dev->gp_timer);
}

void
acpi_sis5595_smi_raise(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    /* SMI_STS remains set until acknowledged by the SMI handler.
       Do not queue another SMI while the previous one is pending. */
    if ((dev->regs.leg_en & 0x20) && !(dev->regs.leg_sts & 0x20)) {
        dev->regs.leg_sts |= 0x20;
        smi_raise();
    }
}

/* The count reaches zero: GPTMR_STS is set and, with GPTMR_EN, raises SCI,
   or SMI# while SCI_EN is clear (SiS 5595 3.2, p. 28 / PDF 34; SiS
   5581/5582 Figure 3-28, p. 60). It does not restart. */
static void
acpi_gp_timer(void *priv)
{
    acpi_t   *dev = (acpi_t *) priv;
    const int old = acpi_smi_level(dev);

    dev->gp_count = 0;
    if (dev->vendor == VEN_SIS_5595_1997) {
        dev->regs.gp_tmr = 0x00;
        dev->regs.gpe_sts |= 0x20000000;
    } else if (dev->vendor == VEN_SIS_5595) {
        dev->regs.gp_tmr = 0x00;
        dev->regs.gpe_sts |= 0x00000400;
    } else {
        dev->regs.reg_13 = 0x00;
        dev->regs.reg_14 |= 0x2000;
    }
    acpi_update_irq(dev);
    acpi_smi_edge(dev, old);
}

static void
acpi_per_timer(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    if (dev->vendor >= VEN_SIS_5595_1997) {
        dev->regs.leg_sts |= 0x04;
        acpi_sis5595_smi_raise(dev);
    } else {
        dev->regs.reg_25 |= 0x04;
        smi_raise();
    }
    timer_on_auto(&dev->per_timer, 16000000.0);
}

void
acpi_update_irq(acpi_t *dev)
{
    uint16_t pmsts     = dev->regs.pmsts | (acpi_rtc_status ? RTC_STS : 0);
    int      sci_level = (pmsts & dev->regs.pmen) & (RTC_EN | PWRBTN_EN | GBL_EN | TMROF_EN);
    /* Beige: sources that raise SCI whatever SCI_EN says: the PIIX4's
       TMROF and GBL (PIIX4/4E/4M specification update, clarification 11,
       p. 42), VIA's TMR and GBL and its general-purpose events, which have
       SCI enables of their own (VT82C586B p. 44 and 47 / PDF 50 and 53;
       VT82C596B p. 71 / PDF 77). */
    int      always    = 0;
    sis_55xx_common_t *sis = (sis_55xx_common_t *) dev->priv;

    switch (dev->vendor) {
        case VEN_SMC:
            /* BM_STS raises SCI only with BM_RLD (FDC37C93xAPM Table 76,
               PDF 171); SCI_STS with SCI_EN (Tables 82-85). */
            sci_level |= ((dev->regs.pmsts & BM_STS) && (dev->regs.pmcntrl & 0x0002)) ||
                         !!(dev->regs.gpscists & dev->regs.gpscien & 0x3fff);
            break;
        case VEN_SIS_5582:
            sci_level |= !!(acpi_sis_gpe(dev) & acpi_sis_gpe_events(dev));
            break;
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            /* A PMU event enabled for SCI in PMU 80h-83h with its status in
               PMU 64h-67h; on the November 1998 5595 it sets PMU_STS (GPE
               bit 12), which raises SCI with PMU_EN (SiS 5595 p. 132 and
               141 / PDF 138 and 147). */
            if ((sis != NULL) && (sis->pmu_regs != NULL) &&
                ((sis->pmu_regs[0x64] & sis->pmu_regs[0x80]) | (sis->pmu_regs[0x65] & sis->pmu_regs[0x81]) |
                 (sis->pmu_regs[0x66] & sis->pmu_regs[0x82]) | (sis->pmu_regs[0x67] & sis->pmu_regs[0x83]))) {
                if (dev->vendor == VEN_SIS_5595)
                    dev->regs.gpe_sts |= 0x00001000;
                else
                    sci_level |= 1;
            }
            sci_level |= !!(acpi_sis_gpe(dev) & acpi_sis_gpe_events(dev));
            break;
        case VEN_INTEL:
            /* RTC_STS is a resume event only: the SCI sources are PWRBTN, LID,
               THRM and GPI with SCI_EN, and BIOS_RLS and TMROF (PIIX4 11.6.1,
               p. 268; specification update, clarification 11, p. 42). */
            sci_level &= ~RTC_EN;
            /* Beige: THRM_STS, GPI_STS and LID_STS raise SCI with their GPEN
               bits; RI_STS and USB_STS only resume the system (PIIX4 7.2.5-
               7.2.6, p. 139-140, and 11.6.1, p. 268). */
            sci_level |= !!(dev->regs.gpsts & dev->regs.gpen & 0x0a01);
            /* The PIIX4E/4M add RI_STS and USB_STS (specification update,
               change 15, p. 18). */
            if (!dev->piix4_ab)
                sci_level |= !!(dev->regs.gpsts & dev->regs.gpen & 0x0500);
            always = !!(pmsts & dev->regs.pmen & (GBL_EN | TMROF_EN));
            break;
        case VEN_INTEL_ICH2:
            /* Beige: a GPE0_STS or GPE1_STS bit with its enable (ICH4
               datasheet 9.8.3.7-8; the ICH2's GPE0/GPE1 are its 16-bit
               halves). */
            sci_level |= !!(dev->regs.gpsts & dev->regs.gpen);
            /* A GPE1 bit raises SCI or SMI# as GPI_ROUT routes it, whatever
               SCI_EN says (ICH2 9.8.1.4 and 9.8.3.11, pp. 289 and 333). */
            always = !!(dev->regs.gpsts1 & dev->regs.gpen1 & acpi_ich_gpi_route(dev, 2));
            break;
        case VEN_VIA:
        case VEN_VIA_596B:
            /* Beige: a GP_STS bit raises SCI with its bit in the General
               Purpose SCI Enable register (VT82C586B p. 48 / PDF 54;
               VT82C596B p. 73 / PDF 79). */
            always = !!(pmsts & dev->regs.pmen & (GBL_EN | TMROF_EN)) ||
                     !!(dev->regs.gpsts & dev->regs.gpscien);
            break;
        case VEN_ALI:
            /* Beige: a GPE0_STS bit with its GPE0_EN bit, and on the M1543C
               the EGPI1-7 bits of GPE1. */
            sci_level |= !!(dev->regs.gpsts & dev->regs.gpen) ||
                         (dev->ali_m1543c && (dev->regs.gpsts1 & dev->regs.gpen1 & 0x00fe));
            break;
        default:
            break;
    }

    /* The southbridge's view of SCI, apart from the line it is steered to
       (acpi_set_sci_hook). */
    sci_level = ((dev->regs.pmcntrl & 0x01) && sci_level) || always;

    if (dev->sci_hook)
        dev->sci_hook(dev->sci_hook_priv, sci_level);

    if (sci_level)  switch (dev->irq_mode) {
        default:
            if (dev->irq_line != 0)
                picintlevel(1 << dev->irq_line, &dev->irq_state);
            else
                dev->irq_state = 1;
            break;
        case 1:
            pci_set_irq(dev->slot, dev->irq_pin, &dev->irq_state);
            break;
        case 2:
            pci_set_mirq(5, dev->mirq_is_level, &dev->irq_state);
            break;
        case -1:
            break;
    } else  switch (dev->irq_mode) {
        default:
            if (dev->irq_line != 0)
                picintclevel(1 << dev->irq_line, &dev->irq_state);
            else
                dev->irq_state = 0;
            break;
        case 1:
            pci_clear_irq(dev->slot, dev->irq_pin, &dev->irq_state);
            break;
        case 2:
            pci_clear_mirq(5, dev->mirq_is_level, &dev->irq_state);
            break;
        case -1:
            break;
    }
}

void
acpi_raise_smi(void *priv, int do_smi)
{
    acpi_t *dev = (acpi_t *) priv;

    if (do_smi) {
        dev->last_smi_tsc  = tsc + 1; /* 0: none yet */
        dev->slp_defer_smi = 1;
    }

    if (dev->regs.glbctl & 0x01) {
        if ((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B)) {
            if (!dev->regs.smi_lock || !dev->regs.smi_active) {
                if (do_smi)
                    smi_raise();
                dev->regs.smi_active = 1;
            } else if (do_smi)
                dev->smi_held = 1;
        } else if (dev->vendor == VEN_INTEL) {
            /* SMI# only while EOS (GLBCTL bit 16) is set -- or for the first
               SMI# after reset, as the ICH2 documents (5.12.4) and the PIIX4's
               SMI state machine starts armed (Figure 31) -- it clears as SMI#
               goes active. With EOS clear only the status is set, and the
               handler's write of EOS asserts SMI# again for a status still
               set (PIIX4 11.5.1, p. 262; acpi_reg_write_intel()). */
            if (do_smi) {
                if ((dev->regs.glbctl & 0x00010000) || dev->ich_smi_free) {
                    smi_raise();
                    dev->regs.glbctl &= ~0x00010000;
                    dev->ich_smi_free = 0;
                    dev->smi_held = 0;
                } else
                    dev->smi_held = 1;
            }
        } else if (dev->vendor == VEN_ALI) {
            if (do_smi) {
                smi_raise();
                dev->regs.ali_soft_smi = 1;
            }
        } else if (dev->vendor == VEN_SMC) {
            if (do_smi)
                smi_raise();
        }
    }
}

/* Beige: whether the guest armed a timed wake, so that pause_on_sleep must
   not pause: the RTC alarm with RTC_EN and the alarm interrupt on in the RTC
   needs emulated time to pass, and so does a network card in D1-D3 with PME#
   enabled, which waits for a packet. Not the GPEs: guests arm them as a matter of
   course (Linux sets the PIIX4's USB and GPI enables before every sleep), so
   checking them would keep a machine from ever pausing. A GPE event raised
   while the machine is paused (automation or debug_cmd "acpi gpe", or the
   power button) unpauses it and wakes it (acpi_sleep_unpause()); devices
   whose events need the machine running (a modem's ring, a USB remote
   wakeup) cannot raise one while it is paused. */
extern uint32_t net_wake_armed; /* network.c */

static int
acpi_wake_armed(const acpi_t *dev)
{
    if (net_wake_armed)
        return 1;
    return (dev->regs.pmen & RTC_EN) && (dev->nvr != NULL) && (dev->nvr->regs[0x0b] & 0x20);
}

/* Beige: the machine sleeps: from the end of this block of CPU time, the CPU
   no longer runs and the timers, RTC and devices do, until a wake event
   (acpi_sleep_run()). The resets the sleeping state implies happen on the
   way out (acpi_wake_now()). With pause_on_sleep, and no wake event armed
   that needs time to pass (acpi_wake_armed()), the emulator pauses instead;
   resuming it, or the power button, wakes the machine. */
static void
acpi_enter_sleep(acpi_t *dev, int typ, int sus_typ)
{
    if (sus_typ & SUS_NVR) {
        /* Suspend to RAM. Beige: nothing is written to the RTC's shutdown
           byte (0Fh) any more. Upstream's FFh there dates from when S3 was a
           reset with a shutdown code; the chipset writes no CMOS, and a BIOS
           finds the resume in SLP_TYP, which the wake keeps. The Gainward
           3IWM-E's Award BIOS (82801AA) never clears it, so a warm reset after
           the wake took FFh for a shutdown code and hung in POST. */
        /* The ICH2's TCO timer and SMI timers are in the core well, which
           is off from S3 on: they must not count (two TCO time-outs would
           reboot the machine out of S3). The wake's reset starts them. */
        if (dev->vendor == VEN_INTEL_ICH2) {
            timer_disable(&dev->ich_tco_timer);
            timer_disable(&dev->ich_swsmi_timer);
            timer_disable(&dev->ich_per_timer);
        }
    }

    dev->sleeping     = 1;
    dev->sleep_typ    = typ;
    dev->sleep_flags  = sus_typ;
    dev->wake_pending = 0;
    acpi_sleeping     = sus_typ;
    if (sus_typ & SUS_SOFT_OFF)
        pclog("ACPI: soft off (SLP_TYP %i), waiting for a wake event\n", dev->sleep_typ);
    else
        pclog("ACPI: sleeping (SLP_TYP %i)\n", dev->sleep_typ);

    /* If the user wants it, pause the emulator while the machine sleeps; the
       user resuming it is a wake event (acpi_sleep_run()). From the end of
       this block of CPU time (runctl parks the CPU thread between blocks). */
    if (pause_on_sleep && !acpi_wake_armed(dev)) {
        pclog("ACPI: pausing the emulator while the machine sleeps\n");
        atomic_store(&acpi_sleep_pause, ACPI_SLEEP_PAUSED);
        runctl_pause(RUN_PAUSE_SLEEP);
    } else
        acpi_sleep_pause_clear();
}

/* A reserved SLP_TYP held back (VIA, acpi_reg_write_common_regs()): no SMI
   came, so no BIOS trap took it -- Power On Suspend, as before. */
static void
acpi_slp_defer_timer(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     typ = dev->slp_defer_typ;

    dev->slp_defer_typ = -1;
    if ((typ < 0) || dev->sleeping || dev->slp_defer_smi || in_smm)
        return;
    if (dev->suspend_types[typ] & SUS_SUSPEND)
        acpi_enter_sleep(dev, typ, dev->suspend_types[typ]);
}

/* The ICH2's GPIs that GPI_ROUT sends to SMI# (route 1) or SCI (route 2). */
static uint16_t
acpi_ich_gpi_route(const acpi_t *dev, int route)
{
    uint16_t mask = 0x0000;

    for (int i = 0; i < 16; i++) {
        if (((dev->ich_gpi_rout >> (i << 1)) & 3) == (uint32_t) route)
            mask |= (1 << i);
    }

    return mask;
}

/* SiS: the GPE status bits with their enables: 5582 ACPI 14h and 16h, 5595
   ACPI 14h and 18h. */
static uint32_t
acpi_sis_gpe(const acpi_t *dev)
{
    if (dev->vendor == VEN_SIS_5582)
        return dev->regs.reg_14 & dev->regs.reg_16;

    return dev->regs.gpe_sts & dev->regs.gpe_en;
}

/* SiS: the GPE events that raise SCI, or SMI# while SCI_EN is clear; each
   "raises SMI#, SCI or WAKE". Not the wake IRQ (wake only), the serial IRQ
   (SMI# only, not emulated) or reserved bits:
   - 5582 (14h): RI 0, HOTKEY 1, GPIO0-2 2-4, GPIO5 7, GPIO7-10 9-12,
     GPTIMER 13, USB 14 (SiS 5581/5582 p. 163-165).
   - 5595 December 1997: GPIO 5:0, 11:7, GPI 15:12, GPIO 17:16, DAM 24, RI 25,
     HOTKEY 26, EXT 28, GPTMR 29, USB 30 (p. 115-116).
   - 5595 November 1998: EXT 0, RI 1, GPIO 2-5, DAM 4, HOTKEY 6, USB 8,
     GPTMR 10, SMB 11, PMU 12, GPIO 13-17 and 23-31 (p. 140-142 /
     PDF 146-148). */
static uint32_t
acpi_sis_gpe_events(const acpi_t *dev)
{
    switch (dev->vendor) {
        case VEN_SIS_5582:
            return 0x00007e9f;
        case VEN_SIS_5595_1997:
            return 0x7703ffbf;
        case VEN_SIS_5595:
            return 0xff83fd7f;
        default:
            return 0;
    }
}

/* Beige: the enabled events that assert SMI# instead of SCI, chiefly while
   SCI_EN is clear (legacy mode):
   - PIIX4: PWRBTN_STS, and THRM_STS, GPI_STS and LID_STS ("The SMI# or SCI is
     selectable with the [SCI_EN] bit", PIIX4 11.5.2, p. 263, and 11.6.1,
     p. 268).
   - VIA: PB_STS, RTC_STS and SB_STS; TMR_STS and GBL_STS always raise SCI
     (VT82C586B p. 43 and 47 / PDF 49 and 53; VT82C596B p. 71 / PDF 77). The
     GP_STS bits have their own SMI enables, whatever SCI_EN says (VT82C596B
     p. 73 / PDF 79).
   - ALi M7101: PWRBTN_STS, RTC_STS and the GPE0_STS bits.
   - SiS: PWRBTN_STS, RTC_STS and TMR_STS, and the GPE events (SiS 5595
     p. 26 and 140-142 / PDF 32 and 146-148; SiS 5581/5582 p. 51 and 163-165
     / PDF 51 and 163-165). */
static int
acpi_legacy_pending(const acpi_t *dev)
{
    const int      legacy = !(dev->regs.pmcntrl & 0x0001);
    const uint16_t pm     = (dev->regs.pmsts | (acpi_rtc_status ? RTC_STS : 0)) & dev->regs.pmen;

    switch (dev->vendor) {
        case VEN_INTEL:
            return legacy && ((pm & PWRBTN_EN) || (dev->regs.gpsts & dev->regs.gpen & 0x0a01));
        case VEN_INTEL_ICH2:
            return (legacy && ((pm & (RTC_EN | PWRBTN_EN | TMROF_EN)) || (dev->regs.gpsts & dev->regs.gpen))) ||
                   (dev->regs.gpsts1 & dev->regs.gpen1 & acpi_ich_gpi_route(dev, 1));
        case VEN_VIA:
        case VEN_VIA_596B:
            return (legacy && (pm & (RTC_EN | 0x0200 | PWRBTN_EN))) ||
                   (dev->regs.gpsts & dev->regs.gpsmien);
        case VEN_ALI:
            return legacy && ((pm & (RTC_EN | PWRBTN_EN)) || (dev->regs.gpsts & dev->regs.gpen) ||
                              (dev->ali_m1543c && (dev->regs.gpsts1 & dev->regs.gpen1 & 0x00fe)));
        case VEN_SIS_5582:
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            /* TMR_EN and the GPE events too ("SMI# or SCI"). PMU_STS not:
               the PMU raises its own SMI# (acpi_sis5595_pmu_event()). */
            return legacy && ((pm & (RTC_EN | PWRBTN_EN | TMROF_EN)) ||
                              (acpi_sis_gpe(dev) & acpi_sis_gpe_events(dev) & ~0x00001000));
        default:
            return 0;
    }
}

/* The VIA blocks generate SMI# from the Global Status bits, not from the
   events: SMI_EN set and a status bit set with its Global Enable bit
   (VT82C586B p. 50-51 / PDF 56-57). A status left pending while SMI_EN or
   its enable was clear raises SMI# as soon as both are set again. Beige:
   the PM1 and GP events routed to SMI# count too. */
static int
acpi_via_smi_level(const acpi_t *dev)
{
    return (dev->regs.glbctl & 0x0001) &&
           ((dev->regs.glbsts & dev->regs.glben & 0xffff) || acpi_legacy_pending(dev));
}

/* Beige: whether an event routed to SMI# is pending, VIA's whole SMI# level. */
static int
acpi_smi_level(const acpi_t *dev)
{
    if ((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B))
        return acpi_via_smi_level(dev);

    return acpi_legacy_pending(dev);
}

/* Beige: asserts SMI# when an event routed to it became pending, each chip
   through its own SMI# enables. */
static void
acpi_smi_edge(acpi_t *dev, int old_level)
{
    if (old_level || !acpi_smi_level(dev))
        return;

    switch (dev->vendor) {
        case VEN_INTEL:
        case VEN_VIA:
        case VEN_VIA_596B:
            acpi_raise_smi(dev, 1);
            break;
        case VEN_ALI:
            if (dev->event_hook != NULL)
                dev->event_hook(dev->event_hook_priv, ACPI_HOOK_SMI);
            break;
        case VEN_SIS_5582:
            smi_raise();
            break;
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            acpi_sis5595_smi_raise(dev);
            break;
        case VEN_INTEL_ICH2:
            acpi_ich_smi_update(dev);
            break;
        default:
            break;
    }
}

/* Beige: sets PM1 status bits, then raises SCI or SMI# as the chip routes
   them. */
static void
acpi_pm1_event(acpi_t *dev, uint16_t sts)
{
    const int old = acpi_smi_level(dev);

    dev->regs.pmsts |= sts;
    acpi_update_irq(dev);
    acpi_smi_edge(dev, old);
}

/* Beige: the status bit each chip has for a general-purpose event source,
   0 for one it lacks:
   - PIIX4 GPSTS: THRM_STS 0, USB_STS 8, GPI_STS 9, RI_STS 10, LID_STS 11
     (PIIX4 7.2.5, p. 139-140).
   - VT82C586B GP_STS: RI_STS 8, USB_STS 9 (p. 48 / PDF 54); VT82C596B adds
     THRM_STS 10, LID_STS 11 and PME_STS 1 (p. 73 / PDF 79).
   - M7101 GPE0_STS: THER_STS 0, USBE_STS 2, RING_STS 11.
   - SiS 5595: RI_STS bit 1 (November 1998, p. 141 / PDF 147). */
static uint32_t
acpi_gpe_bit(const acpi_t *dev, int source)
{
    static const uint16_t intel[ACPI_GPE_MAX]  = { 0x0400, 0x0100, 0x0800, 0x0001, 0x0200 };
    static const uint16_t via[ACPI_GPE_MAX]    = { 0x0100, 0x0200, 0x0000, 0x0000, 0x0000 };
    static const uint16_t via596[ACPI_GPE_MAX] = { 0x0100, 0x0200, 0x0800, 0x0400, 0x0002 };
    static const uint16_t ali[ACPI_GPE_MAX]    = { 0x0800, 0x0004, 0x0000, 0x0001, 0x0000 };
    static const uint16_t ich[ACPI_GPE_MAX]    = { 0x0100, 0x0008, 0x0000, 0x0001, 0x0800 };

    if ((source < 0) || (source >= ACPI_GPE_MAX))
        return 0;

    switch (dev->vendor) {
        case VEN_INTEL:
            return intel[source];
        case VEN_VIA:
            return via[source];
        case VEN_VIA_596B:
            return via596[source];
        case VEN_ALI:
            return ali[source];
        case VEN_INTEL_ICH2:
            return ich[source];
        case VEN_SIS_5582:
            return (source == ACPI_GPE_RI) ? 0x00000001 : 0;
        case VEN_SIS_5595_1997:
            return (source == ACPI_GPE_RI) ? 0x02000000 : 0;
        case VEN_SIS_5595:
            return (source == ACPI_GPE_RI) ? 0x00000002 : 0;
        default:
            return 0;
    }
}

/* An unmasked interrupt request on IRQ 1, 3-7 or 9-15 (PIIX4E 11.4.2). */
static int
acpi_irq_resume_pending(void)
{
    return !!(pic.irr & ~pic.imr & 0xfa) || !!(pic2.irr & ~pic2.imr & 0xfe);
}

/* Beige: an enabled event that resumes the system from a sleeping state:
   - RTC_STS with RTC_EN (ACPI 1.0 4.7.2.4, p. 4-52).
   - PIIX4: LID, RI, GPI and USB with their GPEN bits; THRM_STS does not
     resume (PIIX4 7.2.6, p. 140, and Table 36, p. 230).
   - VIA: a GP_STS bit enabled for SCI or SMI# (VT82C586B Table 7, p. 43 /
     PDF 49).
   - ALi: RING, ACPWR, DOCK and USBE with their GPE0_EN bits.
   - SiS 5595: a GPE_STS bit with its GPE_EN bit.
   The power button always wakes the machine (acpi_pwrbtn_press()). */
static int
acpi_wake_source(const acpi_t *dev)
{
    if (acpi_rtc_status && (dev->regs.pmen & RTC_EN))
        return 1;

    switch (dev->vendor) {
        case VEN_INTEL:
            /* GPI, RI and LID are in the suspend well and resume from every
               state; USB and an unmasked IRQ 1, 3-15 (IRQ_RSM_EN, GLBEN
               bit 11) are main-well events, Powered On Suspend only (PIIX4
               Table 36, p. 230; PIIX4E 7.2.12). */
            if (dev->regs.gpsts & dev->regs.gpen & 0x0e00)
                return 1;
            if (dev->sleep_flags & SUS_NVR)
                return 0;
            return !!(dev->regs.gpsts & dev->regs.gpen & 0x0100) ||
                   ((dev->regs.glben & 0x0800) && acpi_irq_resume_pending());
        case VEN_VIA:
        case VEN_VIA_596B: {
            uint16_t gp = dev->regs.gpsts & (dev->regs.gpscien | dev->regs.gpsmien);

            /* From Suspend to RAM only the VCCS-well events: USB resume
               (USB_STS) is a VCC event, Power On Suspend only (VT82C596B
               p. 80 / PDF 86). There the PM timer resumes too (TMR_STS
               with TMR_EN; VT82C586B Table 7, p. 44 / PDF 50). */
            if (dev->sleep_flags & SUS_NVR)
                gp &= (dev->vendor == VEN_VIA_596B) ? ~0x0200 : 0xffff;
            else if (dev->regs.pmsts & dev->regs.pmen & TMROF_EN)
                return 1;
            return !!gp;
        }
        case VEN_ALI:
            /* The IRQ resume: GPE1 bits 15-8 on the M1543C, 11-10 on the
               M1543, only in the sleeping state (acpi_ali_irq_resume()). */
            return !!(dev->regs.gpsts & dev->regs.gpen & 0x0d04) ||
                   !!(dev->regs.gpsts1 & dev->regs.gpen1 & (dev->ali_m1543c ? 0xff00 : 0x0c00));
        case VEN_INTEL_ICH2:
            /* Every GPE0 bit but THRM_STS and TCOSCI_STS wakes, and the
               GPIs; from S3-S5 only the resume-well GPIs, GPI[7:0]: GPI[15:8]
               are in the core well, S1 only (Table 5-43). */
            return !!(dev->regs.gpsts & dev->regs.gpen & 0x09b8) ||
                   !!(dev->regs.gpsts1 & dev->regs.gpen1 & ((dev->sleep_flags & SUS_NVR) ? 0x00ff : 0xffff));
        case VEN_SIS_5582:
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            return !!acpi_sis_gpe(dev);
        default:
            return 0;
    }
}

void
acpi_gp_timer_timeout(void *priv, int n)
{
    acpi_t *dev = (acpi_t *) priv;

    /* GP0 bit 2, GP1 bit 3; GP2 bit 12, GP3 bit 13 (VT82C596B p. 73 /
       PDF 79). */
    const uint32_t bit = (n < 2) ? (0x0004 << n) : (0x1000 << (n - 2));

    dev->regs.glbsts |= bit;
    if (dev->regs.glben & bit)
        acpi_raise_smi(dev, 1);
}

/* Beige: processor clock control (ACPI 1.0 4.7.2.6, p. 4-54).  P_CNT is
   the processor control register (ACPI 1.0 4.7.3.5.1, p. 4-64): THT_EN
   (bit 4) modulates STPCLK# with the duty cycle in its CLK_VAL field. */
static uint32_t
acpi_p_cnt(const acpi_t *dev)
{
    switch (dev->vendor) {
        case VEN_INTEL:
        case VEN_INTEL_ICH2:
        case VEN_ALI:
        case VEN_VIA:
        case VEN_VIA_596B:
            return dev->regs.pcntrl;
        case VEN_SIS_5582:
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            return dev->regs.reg_0c;
        default:
            /* The SMC has no processor block. */
            return 0x00000000;
    }
}

/* The PIIX4's and the M7101's CC_EN/CLK_EN (P_CNT bit 9): without it neither
   throttling nor a P_LVL2/P_LVL3 read do anything (PIIX4 7.2.7, p. 141).  The
   VIA and SiS chips have no such bit. */
static int
acpi_clock_control_enabled(const acpi_t *dev)
{
    if ((dev->vendor == VEN_INTEL) || (dev->vendor == VEN_ALI))
        return !!(dev->regs.pcntrl & 0x00000200);

    return 1;
}

/* Throttling: the share of the time the processor runs.  THT_EN on, or, on
   the PIIX4 before the PIIX4E, a P_LVL2 read with THT_EN on (start), starts
   it.  The duty field is CLK_VAL bits 3:1 (bits 3:0 on the VT82C596B), and
   what it means differs:
   - PIIX4E, M7101, SiS 5595: the running share, as ACPI has it
     ("%Performance = Dutyset / 2^dutywidth"; PIIX4 specification update
     no. 13, p. 16; SiS 5595 ACPI 0Ch, pp. 137-138);
   - PIIX4, VT82C586B, VT82C596B, SiS 5582: the share STPCLK# is asserted
     (PIIX4 7.2.7, p. 141; VT82C586B p. 48 / PDF 54; VT82C596B p. 72 /
     PDF 78), or STPCLK# high : low = 7 : 1 for 001 (SiS 5582 ACPI 0Ch,
     p. 162).
   The PIIX4 ends it at a break event; the PIIX4E throttles until THT_EN or
   CC_EN is cleared (specification update no. 14, p. 17). */
static void
acpi_throttle_update(acpi_t *dev, int start)
{
    uint32_t p_cnt  = acpi_p_cnt(dev);
    int      width  = (dev->vendor == VEN_VIA_596B) ? 4 : 3;
    int      period = 1 << width;
    int      duty   = (dev->vendor == VEN_VIA_596B) ? (p_cnt & 0x0f) : ((p_cnt >> 1) & 0x07);
    int      run;

    /* The ICH2's THTL_DTY 000b is 50%, like 100b (ICH4 datasheet 9.8.3.5). */
    if ((dev->vendor == VEN_INTEL_ICH2) && (duty == 0))
        duty = 4;

    if (!(p_cnt & 0x10) || !acpi_clock_control_enabled(dev) || (duty == 0)) {
        /* Off, or the reserved duty value 0 (100% on the SiS 5595). */
        cpu_throttle_run = 0;
        return;
    }

    if (dev->piix4_ab && !start && !cpu_throttle_run)
        return;

    if ((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B) ||
        (dev->vendor == VEN_SIS_5582) || dev->piix4_ab)
        run = period - duty;
    else
        run = duty;

    cpu_throttle_period = period;
    cpu_throttle_break  = dev->piix4_ab;
    cpu_throttle_run    = run;
    acpi_log("ACPI: throttling, running %i/%i\n", run, period);
}

/* A byte read of P_LVL2 (c3 = 0) or P_LVL3 (c3 = 1): STPCLK# is asserted
   and the processor stops until a break event (ACPI 1.0 4.7.3.5.2-3, p. 4-65;
   PIIX4 7.2.8-9 and 11.2.1, pp. 142 and 204; VT82C586B p. 48 / PDF 54;
   VT82C596B p. 72 / PDF 78; SiS 5582 ACPI 10h-11h, p. 163; SiS 5595 ACPI
   10h-11h, p. 138).  The read returns 00h.  C3 differs from C2 in the bus
   masters the processor cannot snoop; the emulated one needs no snooping.
   With BM_RLD a bus master request ends C3 (acpi_bus_master_request()). */
static int acpi_in_c3 = 0;

static void
acpi_enter_cx(acpi_t *dev, int c3)
{
    if (!acpi_clock_control_enabled(dev))
        return;

    /* The VIA chips with the SMI lock (SMIIG, GLBCTL bit 4, on by default)
       hold SMI# low from the SMI until the handler writes INSMI ("SMI low to
       gate for the next SMI", VT82C686B p. 94; VT82C596B p. 75 / PDF 81).
       SMI# is a break event (P_LVL2: "Wake up from Stop Grant state is by
       interrupt (INTR, SMI, and SCI)", VT82C686B p. 91), so a read in the
       SMI handler finds one already there: STPCLK# is negated at once.
       Award's 686B BIOSes save PM registers 00h-4Fh with byte reads in their
       ACPI-enable (SMI_CMD A1h) handler, P_LVL2 and P_LVL3 included; with
       the 8259 masked -- ArcaOS's ACPI.PSD enables ACPI so -- nothing else
       came, and the ABIT VP6 stopped in SMM for good. */
    if (((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B)) && dev->regs.smi_lock && dev->regs.smi_active)
        return;

    /* The PIIX4 before the PIIX4E: a P_LVL2 read with THT_EN on throttles
       instead, until a break event (PIIX4 11.2.1, p. 204; specification
       update no. 14, p. 17). */
    if (!c3 && dev->piix4_ab && (dev->regs.pcntrl & 0x10)) {
        acpi_throttle_update(dev, 1);
        if (cpu_throttle_run)
            return;
    }

    acpi_in_c3 = c3;
    cpu_stpclk = 1;
    cpu_stpclk_count[c3]++;
}

/* A bus master asked for the bus: a PCI bus master's memory access
   (dma_bm_read()/dma_bm_write(): IDE, SCSI, USB and other PCI masters) or an
   8237 transfer (dma_channel_read()/dma_channel_write(), the south bridge's
   PHOLD#).
   - BM_STS (PM1_STS bit 4) is set (PIIX4 7.2.1, p. 137: "PCIREQ[0:3] or PHOLD#
     has been asserted"; ACPI 1.0 4.7.3.1.1 for the other chips); the OS reads
     it to choose between C2 and C3.
   - PIIX4: BM_TRP_EN (GLBEN bit 3) makes its setting an SMI# (7.2.12,
     p. 148).
   - BM_RLD (PM1_CNT bit 1) makes the request a break event for a processor in
     C3 (ACPI 1.0 4.7.2.2.1; PIIX4 BRLD_EN_BM, 7.2.3).
   The arbiter's ARB_DIS (the 82443BX's PM2_CTL at 22h, the M7101's PM2_CNTRL
   30h) is not modelled as a hold: Beige's bus masters move their data at once
   and cannot be held off; the request still sets BM_STS and with BM_RLD wakes
   the processor, which then clears ARB_DIS, as on hardware.
   The SMC FDC37C93xAPM is not the bus arbiter: its BM_STS follows its own
   BM_CNTRL bit only. */
void
acpi_bus_master_request(void)
{
    acpi_t *dev = acpi_active;

    if ((dev == NULL) || (dev->vendor == VEN_SMC))
        return;

    if (!(dev->regs.pmsts & BM_STS)) {
        dev->regs.pmsts |= BM_STS;
        if ((dev->vendor == VEN_INTEL) && (dev->regs.glben & 0x0008))
            acpi_raise_smi(dev, 1);
    }

    if (cpu_stpclk && acpi_in_c3 && (dev->regs.pmcntrl & 0x0002)) {
        cpu_stpclk = 0;
        acpi_in_c3 = 0;
    }
}

static uint32_t
acpi_reg_read_common_regs(UNUSED(int size), uint16_t addr, void *priv)
{
    acpi_t  *dev = (acpi_t *) priv;
    uint32_t ret = 0x00000000;
    int      shift16;
    int      shift32;

    addr &= 0x3f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x00:
        case 0x01:
            /* PMSTS - Power Management Status Register (IO) */
            ret = (dev->regs.pmsts >> shift16) & 0xff;
            if (addr == 0x01)
                ret |= (acpi_rtc_status << 2);
            break;
        case 0x02:
        case 0x03:
            /* PMEN - Power Management Resume Enable Register (IO) */
            ret = (dev->regs.pmen >> shift16) & 0xff;
            break;
        case 0x04:
        case 0x05:
            /* PMCNTRL - Power Management Control Register (IO) */
            ret = (dev->regs.pmcntrl >> shift16) & 0xff;
            if (addr == 0x05)
                ret = (ret & 0xdf); /* Bit 5 is write-only. */
            else if (dev->vendor == VEN_VIA_596B)
                ret &= ~0x04; /* GBL_RLS is write-only (VT82C596B p. 71 / PDF 77). */
            break;
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
            /* PMTMR - Power Management Timer Register (IO) */
            ret = (dev->pmtmr_latch >> shift32) & 0xff;
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
            break;

        default:
            break;
    }

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_ali(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0x3f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO); THRO_STS (bit 17)
               while throttling. */
            ret = ((dev->regs.pcntrl | (cpu_throttle_run ? 0x00020000 : 0)) >> shift32) & 0xff;
            break;
        case 0x14:
        case 0x15:
            /* LVL2/LVL3 - Processor Level 2/3 Register: read only, a read
               enters C2/C3. */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, addr & 1);
            break;
        case 0x18:
        case 0x19:
            /* GPE0_STS - General Purpose Event0 Status Register */
            ret = (dev->regs.gpsts >> shift16) & 0xff;
            break;
        case 0x1a:
        case 0x1b:
            /* GPE0_EN - General Purpose Event0 Enable Register */
            ret = (dev->regs.gpen >> shift16) & 0xff;
            break;
        case 0x1d:
        case 0x1c:
            /* GPE1_STS - General Purpose Event1 Status Register */
            ret = (dev->regs.gpsts1 >> shift16) & 0xff;
            break;
        case 0x1f:
        case 0x1e:
            /* GPE1_EN - General Purpose Event1 Enable Register */
            ret = (dev->regs.gpen1 >> shift16) & 0xff;
            break;
        case 0x20 ... 0x27:
            /* GPE1_CTL / BIOS Release Control: BIOS_RLS (bit 1) always reads 0,
               the rest is reserved. */
            ret = 0x00;
            break;
        case 0x30:
            /* PM2_CNTRL - Power Management 2 Control Register */
            ret = dev->regs.pm2_cntrl;
            break;
        default:
            ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_intel(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0x3f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
            /* GPSTS - General Purpose Status Register (IO) */
            ret = (dev->regs.gpsts >> shift16) & 0xff;
            break;
        case 0x0e:
        case 0x0f:
            /* GPEN - General Purpose Enable Register (IO) */
            ret = (dev->regs.gpen >> shift16) & 0xff;
            break;
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO); CC_STS (bit 17), clock
               control active: throttling, or STPCLK# asserted for C2/C3
               (PIIX4 7.2.7, p. 141). */
            ret = ((dev->regs.pcntrl | ((cpu_throttle_run || cpu_stpclk) ? 0x00020000 : 0)) >> shift32) & 0xff;
            break;
        case 0x14:
        case 0x15:
            /* PLVL2/PLVL3 - Processor Level 2/3 Register (IO): byte
               readable only, 00h, a read enters C2/C3 (PIIX4 7.2.8-9,
               p. 142). */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, addr & 1);
            break;
        case 0x18:
        case 0x19:
            /* GLBSTS - Global Status Register (IO) */
            ret = (dev->regs.glbsts >> shift16) & 0xff;
            if (addr == 0x18) {
                ret &= 0x27;
                if (dev->regs.gpsts != 0x0000)
                    ret |= 0x80;
                if ((dev->regs.pmsts != 0x0000) || acpi_rtc_status)
                    ret |= 0x40;
                if (dev->regs.devsts != 0x00000000)
                    ret |= 0x10;
            }
            break;
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case 0x1f:
            /* DEVSTS - Device Status Register (IO) */
            ret = (dev->regs.devsts >> shift32) & 0xff;
            break;
        case 0x20:
        case 0x21:
            /* GLBEN - Global Enable Register (IO) */
            ret = (dev->regs.glben >> shift16) & 0xff;
            break;
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
            /* GLBCTL - Global Control Register (IO) */
            ret = (dev->regs.glbctl >> shift32) & 0xff;
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* DEVCTL - Device Control Register (IO) */
            ret = (dev->regs.devctl >> shift32) & 0xff;
            break;
        case 0x30:
        case 0x31:
        case 0x32:
            /* GPIREG - General Purpose Input Register (IO) */
            ret = dev->regs.gpireg[addr & 3];
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* GPOREG - General Purpose Output Register (IO) */
            ret = dev->regs.gporeg[addr & 3];
            break;
        default:
            ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
        // if (size != 1)
        // acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

/* Beige: the ICH2's power management I/O space, PMBASE + 00h-7Fh (ICH2
   datasheet 290687-002, 9.8.3 and 9.9; first written from the ICH4's):
   GPE0 at 28h and GPE1 at 2Ch, 16-bit status and enable halves each.
   SMI_EN is kept in glbctl, SMI_STS in glbsts, DEVACT_STS in devsts,
   DEVTRAP_EN in devctl. */
#define ICH_SMI_GBL_SMI_EN 0x00000001
#define ICH_SMI_EOS        0x00000002
#define ICH_SMI_BIOS_RLS   0x00000080

/* SMI_STS's read-only bits, ORs of other registers (ICH2 9.8.3.14,
   pp. 335-337): LEGACY_USB_STS (3) from both UHCIs' LEGSUP, PM1_STS_REG (8)
   and GPE0_STS (9) for the events routed to SMI# while SCI_EN is clear,
   GPE1_STS (10) for the GPIs GPI_ROUT sends to SMI#, DEVMON_STS (12) from
   the device traps, TCO_STS (13) from TCO1_STS and TCO2_STS. Bits 31:17 are
   reserved: the ICH4's LEGACY_USB2_STS (17) and ALT_GP_SMI are not there. */
static uint32_t
acpi_ich_smi_sts(const acpi_t *dev)
{
    const int      legacy = !(dev->regs.pmcntrl & 0x0001);
    const uint16_t pm     = (dev->regs.pmsts | (acpi_rtc_status ? RTC_STS : 0)) & dev->regs.pmen;
    uint32_t       sts    = dev->regs.glbsts;

    if (dev->ich_usb_legacy & 0x03)
        sts |= 0x00000008;
    /* TMROF_EN with SCI_EN clear gives SMI# too (9.8.3.2). */
    if (legacy && (pm & (RTC_EN | PWRBTN_EN | TMROF_EN)))
        sts |= 0x00000100;
    if (legacy && (dev->regs.gpsts & dev->regs.gpen))
        sts |= 0x00000200;
    if (dev->regs.gpsts1 & dev->regs.gpen1 & acpi_ich_gpi_route(dev, 1))
        sts |= 0x00000400;
    /* DEVMON_STS: a device trap (DEVACT_STS with DEVTRAP_EN) or a monitor 4-7
       trap (MON_SMI 15:12). */
    if ((dev->regs.devsts & dev->regs.devctl & 0x3c2f) || (dev->regs.mon_smi & 0xf000))
        sts |= 0x00001000;
    /* Beige: the ICH/ICH0's DEVMON_STS is its two I/O monitors' status
       (IOMON_STS_EN 13:12, 290655 8.8.3.15); DEVTRAP_EN is not there. */
    /* SMBUS_SMI_STS: the SMBus controller's SMI# (HOSTC SMB_SMI_EN), held
       until its own status is cleared (9.8.3.14). */
    if (dev->ich_smbus_smi)
        sts |= 0x00010000;
    /* TCO_STS: the TCO SMI causes only -- NMI2SMI, SW_TCO_SMI, TIMEOUT,
       NEWCENTURY, BIOSWR and HUBSMI in TCO1_STS, and INTRD_DET with INTRD_SEL
       10b (Table 5-39). TCO_INT_STS, HUBSCI/HUBNMI/HUBSERR, SECOND_TO_STS
       and BOOT_STS are not SMI causes (SECOND_TO_STS survives a reset). */
    if (((dev->regs.tco[0x04] | (dev->regs.tco[0x05] << 8)) & 0x058b) ||
        ((dev->regs.tco[0x06] & 0x01) && (((dev->regs.tco[0x0a] >> 1) & 3) == 2)))
        sts |= 0x00002000;

    return sts;
}

/* The SMI# causes pending: each status bit with its SMI_EN bit, and those
   that are ORs of enabled status elsewhere. */
static uint32_t
acpi_ich_smi_pending(const acpi_t *dev)
{
    const uint32_t sts = acpi_ich_smi_sts(dev);
    const uint32_t en  = dev->regs.glbctl;

    /* Beige: the ICH/ICH0 have no MCSMI (bit 11; 290655 8.8.3.13). Their
       SMBus SMI# shows in no SMI_STS bit (16 is the ICH2's SMBUS_SMI_STS):
       the handler finds it in HST_STA, so it is still a cause here. */
    if (dev->ich_type != ACPI_ICH_82801BA)
        return (sts & en & 0x0000607c) | (sts & 0x00011700);
    return (sts & en & 0x0000687c) | (sts & 0x00011700);
}

void
acpi_ich_set_type(acpi_t *dev, int type)
{
    if (dev != NULL)
        dev->ich_type = type;
}

/* SMI# is asserted while GBL_SMI_EN is set and a cause is pending, once EOS
   allows it: EOS is cleared as SMI# goes active, and the handler sets it
   again on its way out -- with a cause still pending, SMI# goes active
   again. The first SMI# after reset needs no EOS (ICH2 5.12.4; ICH2/ICH2-M
   specification update 298242-027, clarification 22). */
static void
acpi_ich_smi_update(acpi_t *dev)
{
    if (!(dev->regs.glbctl & ICH_SMI_GBL_SMI_EN) || !acpi_ich_smi_pending(dev))
        return;
    if (!(dev->regs.glbctl & ICH_SMI_EOS) && !dev->ich_smi_free)
        return;

    dev->ich_smi_free = 0;
    dev->regs.glbctl &= ~ICH_SMI_EOS;
    acpi_log("ACPI: ICH2 SMI# (SMI_STS %08X)\n", acpi_ich_smi_sts(dev));
    smi_raise();
}

void
acpi_ich_usb_legacy(acpi_t *dev, int ctrl, int level)
{
    const int bit = 1 << (ctrl & 1);

    if (dev == NULL)
        return;

    if (level) {
        dev->ich_usb_legacy |= bit;
        acpi_ich_smi_update(dev);
    } else
        dev->ich_usb_legacy &= ~bit;
}

/* The TCO timer (ICH2 9.9.1-2 and 9.9.8, pp. 375-379; 5.13.2): from
   TCO_TMR (4 at reset, values 0 and 1 ignored) it counts down every 0.6 s
   unless TCO_TMR_HLT (TCO1_CNT bit 11) is set, and TCO_RLD reads the count;
   a write to TCO_RLD reloads it. At zero it sets TIMEOUT (TCO1_STS bit 3),
   an SMI# through TCO_STS with TCO_EN, and reloads. Reaching zero again with
   TIMEOUT still set sets SECOND_TO_STS (TCO2_STS bit 1) and reboots the
   machine (PCIRST#), unless NO_REBOOT (D31:F0 D4h bit 1) is set. */
#define ICH_TCO_TICK_US 600000.0

static void
acpi_ich_tco_start(acpi_t *dev)
{
    if (dev->regs.tco[0x09] & 0x08)
        timer_disable(&dev->ich_tco_timer);
    else if (!timer_is_enabled(&dev->ich_tco_timer))
        timer_on_auto(&dev->ich_tco_timer, ICH_TCO_TICK_US);
}

static void
acpi_ich_tco_tick(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    if (dev->regs.tco[0x09] & 0x08)
        return;

    if (dev->ich_tco_count > 0)
        dev->ich_tco_count--;

    if (dev->ich_tco_count == 0) {
        if (dev->regs.tco[0x04] & 0x08) {
            dev->regs.tco[0x06] |= 0x02;
            if (!dev->ich_no_reboot) {
                pclog("ACPI: ICH2 TCO timer: second time-out, rebooting\n");
                pci_write(0xcf9, 0x00, NULL);
                pci_write(0xcf9, 0x06, NULL);
                return;
            }
        } else {
            dev->regs.tco[0x04] |= 0x08;
            acpi_ich_smi_update(dev);
        }
        dev->ich_tco_count = dev->regs.tco[0x01] & 0x3f;
    }

    timer_on_auto(&dev->ich_tco_timer, ICH_TCO_TICK_US);
}

void
acpi_ich_set_no_reboot(acpi_t *dev, int no_reboot)
{
    if (dev != NULL)
        dev->ich_no_reboot = !!no_reboot;
}

void
acpi_ich_set_gpi_rout(acpi_t *dev, uint32_t gpi_rout)
{
    if (dev == NULL)
        return;

    dev->ich_gpi_rout = gpi_rout;
    acpi_update_irq(dev);
    acpi_ich_smi_update(dev);
}

/* PER_SMI_SEL (GEN_PMCON_1 1:0) and SWSMI_RATE_SEL (GEN_PMCON_1 bit 10,
   A1h bit 2): 64 ms by default, 1.5 ms when set (9.8.1.1). */
void
acpi_ich_set_rates(acpi_t *dev, int per_smi_sel, int swsmi_fast)
{
    static const double per[4] = { 60.0, 32.0, 16.0, 8.0 };

    if (dev == NULL)
        return;

    dev->ich_per_us   = per[per_smi_sel & 3] * 1000000.0;
    dev->ich_swsmi_us = swsmi_fast ? 1500.0 : 64000.0;
}

/* The TCO interrupt: TCO_INT_STS (TCO1_STS bit 2, set by a TCO_DAT_OUT
   write) raises SCI with TCOSCI_STS while TCOSCI_EN (GPE0_EN bit 6) is set,
   else the IRQ TCO_CNTL selects (9.1.13), through intel_ich2.c's hook. */
static void
acpi_ich_tco_int_update(acpi_t *dev)
{
    const int level  = !!(dev->regs.tco[0x04] & 0x04);
    const int to_sci = !!(dev->regs.gpen & 0x0040);

    if (level && to_sci) {
        dev->regs.gpsts |= 0x0040;
        acpi_update_irq(dev);
    }
    if (dev->ich_tco_hook)
        dev->ich_tco_hook(dev->ich_tco_priv, level && !to_sci);
}

void
acpi_ich_set_tco_hook(acpi_t *dev, void (*hook)(void *priv, int level), void *priv)
{
    if (dev == NULL)
        return;
    dev->ich_tco_hook = hook;
    dev->ich_tco_priv = priv;
}

/* The device activity monitors (9.8.3.15-18): which = a DEVACT_STS bit
   (0-13) or 16 + a monitor 4-7. A trap is worth having while it can trap
   (DEVTRAP_EN, MON_SMI's enable) or while the periodic SMI runs, whose
   handler reads DEVACT_STS for legacy idle detection. */
int
acpi_ich_trap_wanted(const acpi_t *dev, int which)
{
    if (dev == NULL)
        return 0;
    /* Beige: the ICH2's monitors 4-7 (MON_SMI 11:8), the ICH/ICH0's I/O
       monitors 1-2 (IOMON_STS_EN 9:8), which = 16 + monitor. */
    if (which >= 16)
        return !!(dev->regs.mon_smi & (0x0100 << (which - 16 - ((dev->ich_type == ACPI_ICH_82801BA) ? 4 : 1))));
    return !!(dev->regs.devctl & (1 << which)) || !!(dev->regs.glbctl & 0x00004000);
}

static void acpi_sleep_unpause(void);

/* Beige: the GPIs at their active level (intel_ich2.c works it out from
   the pins, GPIO_USE_SEL, GP_IO_SEL and GPI_INV). GPE1_STS is level
   sensitive: set while the input is active, and a status write cannot
   clear it until the input goes inactive (9.8.3.11). The status raises
   SMI#, SCI or a wake as GPE1_EN and GPI_ROUT say. */
void
acpi_ich_set_gpi(acpi_t *dev, uint16_t active)
{
    if (dev == NULL)
        return;
    active &= 0xffdb;
    if (active == dev->ich_gpi_active)
        return;
    dev->ich_gpi_active = active;
    if (!(active & ~dev->regs.gpsts1))
        return;
    dev->regs.gpsts1 |= active;
    acpi_update_irq(dev);
    acpi_ich_smi_update(dev);
    if (dev->sleeping && acpi_wake_source(dev)) {
        dev->wake_pending = 1;
        acpi_sleep_unpause();
    }
}

/* Beige: DEVACT_STS PIRQ[A-D or E-H]_ACT_STS (bits 6-9), set as a PCI
   interrupt line goes active (9.8.3.16); no SMI# of their own, they are
   read with the periodic SMI for legacy power management. */
void
acpi_ich_set_gpi_pin_hook(acpi_t *dev, void (*hook)(void *priv, int n, int level), void *priv)
{
    if (dev == NULL)
        return;
    dev->ich_gpi_pin      = hook;
    dev->ich_gpi_pin_priv = priv;
}

void
acpi_ich_pirq_activity(acpi_t *dev, int pirq)
{
    if (dev == NULL)
        return;
    dev->regs.devsts |= 0x0040 << (pirq & 3);
}

/* Beige: SLP_EN with an S4/S5 type. The power goes off, but the resume well
   stays powered and its wake events (Table 5-42: the power button always,
   the RTC alarm, the resume-well GPIs, PME#, RI#, USB, AC'97, SMBus) turn
   it back on; the BIOS then boots (PM1_CNT still says S5). With none of
   them armed but the power button, the emulator ends, as it always did. */
static int
acpi_ich_soft_off(acpi_t *dev, int typ)
{
    const int armed = acpi_wake_armed(dev) || (dev->regs.gpen & 0x09b8) || (dev->regs.gpen1 & 0x00db);

    if (!armed)
        return 0;
    acpi_enter_sleep(dev, typ, SUS_SUSPEND | SUS_SOFT_OFF | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI);
    return 1;
}

void
acpi_ich_device_trap(acpi_t *dev, int which, uint16_t port, uint8_t write, uint8_t size)
{
    int smi;

    if (dev == NULL)
        return;
    if (which >= 16) {
        const int m = which - 16 - ((dev->ich_type == ACPI_ICH_82801BA) ? 4 : 1);

        smi = !!(dev->regs.mon_smi & (0x0100 << m));
        if (smi)
            dev->regs.mon_smi |= 0x1000 << m;
    } else {
        dev->regs.devsts |= 1 << which;
        smi = !!(dev->regs.devctl & (1 << which));
    }
    if (smi) {
        /* The bus trackers latch the cycle that caused the SMI#: AD[15:0],
           then C/BE#[3:0] (active low) over the I/O read (2) or write (3)
           command. */
        const uint8_t be = (size >= 4) ? 0x0f : (((size == 2) ? 3 : 1) << (port & 3));

        dev->ich_bus_addr = port;
        dev->ich_bus_cyc  = ((~be & 0x0f) << 4) | (write ? 0x03 : 0x02);
        acpi_ich_smi_update(dev);
    }
}

void
acpi_ich_smbus_smi(acpi_t *dev, int level)
{
    if (dev == NULL)
        return;
    dev->ich_smbus_smi = !!level;
    acpi_ich_smi_update(dev);
}

/* BIOSWE set while BLE is (BIOS_CNTL, 9.1.12): BIOSWR_STS (TCO1_STS bit 8)
   and an SMI#, for the handler to decide whether the write may go on. */
void
acpi_ich_bios_write(acpi_t *dev)
{
    if (dev == NULL)
        return;
    dev->regs.tco[0x05] |= 0x01;
    acpi_ich_smi_update(dev);
}

/* SWSMI_TMR_STS when the software SMI timer runs out, once per start. */
static void
acpi_ich_swsmi_timer(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    if (dev->regs.glbctl & 0x00000040) {
        dev->regs.glbsts |= 0x00000040;
        acpi_ich_smi_update(dev);
    }
}

/* PERIODIC_STS at the PER_SMI_SEL rate while PERIODIC_EN is set. */
static void
acpi_ich_per_timer(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    if (dev->regs.glbctl & 0x00004000) {
        dev->regs.glbsts |= 0x00004000;
        acpi_ich_smi_update(dev);
        timer_on_auto(&dev->ich_per_timer, dev->ich_per_us);
    }
}

static uint32_t
acpi_reg_read_ich2(int size, uint16_t addr, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;
    uint32_t      ret = 0x00000000;
    int           shift16;
    int           shift32;

    addr &= 0x7f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PROC_CNT: THTL_STS (bit 17) while throttling. */
            ret = ((dev->regs.pcntrl | (cpu_throttle_run ? 0x00020000 : 0)) >> shift32) & 0xff;
            break;
        case 0x14:
            /* LV2: reads 00h, a read enters C2 (9.8.3.6). */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, 0);
            break;
        case 0x28:
        case 0x29:
            ret = (dev->regs.gpsts >> shift16) & 0xff;
            break;
        case 0x2a:
        case 0x2b:
            ret = (dev->regs.gpen >> shift16) & 0xff;
            break;
        case 0x2c:
        case 0x2d:
            ret = (dev->regs.gpsts1 >> shift16) & 0xff;
            break;
        case 0x2e:
        case 0x2f:
            ret = (dev->regs.gpen1 >> shift16) & 0xff;
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            /* SMI_EN: BIOS_RLS (bit 7) reads 0. */
            ret = ((dev->regs.glbctl & ~ICH_SMI_BIOS_RLS) >> shift32) & 0xff;
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* Beige: 16-bit on the ICH/ICH0 (290655 8.8.3.14). */
            ret = ((acpi_ich_smi_sts(dev) & ((dev->ich_type == ACPI_ICH_82801BA) ? 0xffffffff : 0x0000ffff)) >> shift32) & 0xff;
            break;
        case 0x38 ... 0x3f:
            /* Reserved, 00h: the ICH4's ALT_GP_SMI is not on the ICH2
               (Table 9-10, p. 323). */
            break;
        case 0x40:
        case 0x41:
        case 0x42:
        case 0x43:
            ret = (dev->regs.mon_smi >> shift32) & 0xff;
            break;
        case 0x44:
        case 0x45:
        case 0x46:
        case 0x47:
            ret = (dev->regs.devsts >> shift32) & 0xff;
            break;
        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b:
            /* Beige: DEVTRAP_EN is the ICH2's alone. */
            if (dev->ich_type == ACPI_ICH_82801BA)
                ret = (dev->regs.devctl >> shift32) & 0xff;
            break;
        case 0x4c:
        case 0x4d:
            /* BUS_ADDR_TRACK (9.8.3.18). */
            ret = (dev->ich_bus_addr >> ((addr & 1) << 3)) & 0xff;
            break;
        case 0x4e:
            ret = dev->ich_bus_cyc; /* BUS_CYC_TRACK */
            break;
        case 0x60 ... 0x7f:
            /* TCO registers (9.9); TCO_RLD reads the timer's count. */
            if ((addr & 0x1f) == 0x00)
                ret = dev->ich_tco_count & 0x3f;
            else
                ret = dev->regs.tco[addr & 0x1f];
            break;
        default:
            ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

    return ret;
}

static uint32_t
acpi_reg_read_via_common(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0xff;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO) */
            ret = (dev->regs.pcntrl >> shift32) & 0xff;
            break;
        case 0x14:
        case 0x15:
            /* P_LVL2/P_LVL3 - Processor Level 2/3: always 00h, a read
               enters C2/C3 (VT82C586B p. 48 / PDF 54; VT82C596B p. 72 /
               PDF 78). */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, addr & 1);
            break;
        case 0x20:
        case 0x21:
            /* GPSTS - General Purpose Status Register (IO) */
            ret = (dev->regs.gpsts >> shift16) & 0xff;
            break;
        case 0x22:
        case 0x23:
            /* General Purpose SCI Enable */
            ret = (dev->regs.gpscien >> shift16) & 0xff;
            break;
        case 0x24:
        case 0x25:
            /* General Purpose SMI Enable */
            ret = (dev->regs.gpsmien >> shift16) & 0xff;
            break;
        case 0x26:
        case 0x27:
            /* Power Supply Control (586B only) */
            if (dev->vendor == VEN_VIA)
                ret = (dev->regs.pscntrl >> shift16) & 0xff;
            break;
        case 0x28:
        case 0x29:
            /* GLBSTS - Global Status Register (IO) */
            ret = (dev->regs.glbsts >> shift16) & 0xff;
            break;
        case 0x2a:
        case 0x2b:
            /* GLBEN - Global Enable Register (IO) */
            ret = (dev->regs.glben >> shift16) & 0xff;
            break;
        case 0x2c:
        case 0x2d:
            /* GLBCTL - Global Control Register (IO) */
            /* Beige: SMIIG is bit 4, INSMI bit 8, bits 15-12 read 0 (VT82C586B
               p. 51 / PDF 57; VT82C596B p. 75 / PDF 81): INSMI was ORed into
               bit 0, SMI_EN, so a handler's read-modify-write of 2Ch turned
               SMI_EN on, and SMIIG into bit 12. */
            ret = ((dev->regs.glbctl & 0x0eef) | (dev->regs.smi_lock ? 0x0010 : 0x0000) |
                   (dev->regs.smi_active ? 0x0100 : 0x0000)) >> shift16;
            ret &= 0xff;
            break;
        case 0x2f:
            /* SMI Command */
            if (size == 1)
                ret = dev->regs.smicmd & 0xff;
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            /* Primary Activity Detect Status */
            ret = (dev->regs.padsts >> shift32) & 0xff;
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* Primary Activity Detect Enable */
            ret = (dev->regs.paden >> shift32) & 0xff;
            break;
        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
            /* GP Timer Reload Enable */
            ret = (dev->regs.gptren >> shift32) & 0xff;
            break;
        default:
            /* Beige: only offsets 00h-3Fh are the ACPI registers; the common
               code masks with 3Fh, so an offset from 40h up that the chip's
               own function did not decode read PM1_CNT and its neighbours. */
            if (addr < 0x40)
                ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_via(int size, uint16_t addr, void *priv)
{
    acpi_t  *dev = (acpi_t *) priv;
    uint32_t ret = 0x00000000;
    int      shift16;

    addr &= 0xff;
    shift16 = (addr & 1) << 3;

    switch (addr) {
        case 0x40:
            /* GPIO Direction Control */
            if (size == 1)
                ret = dev->regs.gpio_dir & 0xff;
            break;
        case 0x42:
            /* GPIO port Output Value: bits 4-0 read back on the 586B
               (VT82C586B p. 53 / PDF 59); 2-3 are not outputs on the others. */
            if (size == 1)
                ret = dev->regs.gpio_val & ((dev->vendor == VEN_VIA) ? 0x1f : 0x13);
            break;
        case 0x44:
            /* GPIO port Input Value */
            if (size == 1) {
                ret = dev->regs.extsmi_val & 0xff;

                if (dev->i2c) {
                    ret &= 0xf9;
                    if (!(dev->regs.gpio_dir & 0x02) && i2c_gpio_get_scl(dev->i2c))
                        ret |= 0x02;
                    if (!(dev->regs.gpio_dir & 0x04) && i2c_gpio_get_sda(dev->i2c))
                        ret |= 0x04;
                }
            }
            break;
        case 0x46:
        case 0x47:
            /* GPO Port Output Value */
            ret = (dev->regs.gpo_val >> shift16) & 0xff;
            break;
        case 0x48:
        case 0x49:
            /* GPO Port Input Value */
            ret = (dev->regs.gpi_val >> shift16) & 0xff;
            break;
        default:
            ret = acpi_reg_read_via_common(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_via_596b(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0x7f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x40: /* Extended I/O Trap Status (686A/B) */
            ret = dev->regs.extiotrapsts;
            break;
        case 0x42: /* Extended I/O Trap Enable (686A/B) */
            ret = dev->regs.extiotrapen;
            break;
        case 0x44:
        case 0x45:
            /* External SMI Input Value */
            ret = (dev->regs.extsmi_val >> shift16) & 0xff;
            break;
        case 0x48:
        case 0x49:
        case 0x4a:
        case 0x4b:
            /* GPI Port Input Value */
            ret = (dev->regs.gpi_val >> shift32) & 0xff;
            break;
        case 0x4c:
        case 0x4d:
        case 0x4e:
        case 0x4f:
            /* GPO Port Output Value */
            ret = (dev->regs.gpo_val >> shift32) & 0xff;
            break;
        default:
            ret = acpi_reg_read_via_common(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_smc(int size, uint16_t addr, void *priv)
{
    uint32_t ret = 0x00000000;

    addr &= 0x0f;

    ret = acpi_reg_read_common_regs(size, addr, priv);

#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_aux_reg_read_smc(UNUSED(int size), uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;

    addr &= 0x07;
    shift16 = (addr & 1) << 3;

    switch (addr) {
        case 0x00:
        case 0x01:
            /* SCI Status Register (Tables 82-83, PDF 181; no SCI source of
               the Super I/O's is modelled: only the latched IRINT/BINT). */
            ret = (dev->regs.gpscists >> shift16) & 0xff;
            break;
        case 0x02:
        case 0x03:
            /* SCI Enable Register */
            ret = (dev->regs.gpscien >> shift16) & 0xff;
            break;
        case 0x04:
        case 0x05:
            /* Miscellaneous Status Register */
            ret = (dev->regs.glbsts >> shift16) & 0xff;
            break;
        case 0x06:
            /* Miscellaneous Enable Register */
            ret = dev->regs.glben & 0xff;
            break;
        case 0x07:
            /* Miscellaneous Control Register */
            ret = dev->regs.glbctl & 0xff;
            break;

        default:
            break;
    }

    acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
    return ret;
}

static uint32_t
acpi_reg_read_sis_5582(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0x3f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
            ret = (dev->regs.reg_0c >> shift32) & 0xff;
            break;
        case 0x10:
        case 0x11:
            /* P_LVL2/P_LVL3: 00h, a read enters C2/C3 (SiS 5582 p. 163;
               SiS 5595 p. 138). */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, addr & 1);
            break;
        case 0x12:
            ret = dev->regs.reg_12;
            break;
        case 0x13:
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
            ret = acpi_gp_timer_get((acpi_t *) dev) & 0xff;
            break;
        case 0x14:
        case 0x15:
            ret = (dev->regs.reg_14 >> shift16) & 0xff;
            break;
        case 0x16:
        case 0x17:
            ret = (dev->regs.reg_16 >> shift16) & 0xff;
            break;
        case 0x18:
        case 0x19:
            ret = (dev->regs.reg_18 >> shift16) & 0xff;
            break;
        case 0x1a:
        case 0x1b:
            ret = (dev->regs.reg_1a >> shift16) & 0xff;
            break;
        case 0x1c:
        case 0x1d:
            ret = (dev->regs.reg_1c >> shift16) & 0xff;
            break;
        case 0x20:
            ret = dev->regs.smi_cmd;
            break;
        case 0x24:
            ret = dev->regs.reg_24;
            break;
        case 0x25:
            ret = dev->regs.reg_25;
            break;
        case 0x26:
            ret = dev->regs.reg_26;
            break;
        case 0x28:
            ret = dev->regs.smi_en_val;
            break;
        case 0x29:
            ret = dev->regs.smi_dis_val;
            break;
        case 0x2a:
            ret = dev->regs.mail_box;
            break;
        case 0x2b:
            ret = dev->regs.reg_2b;
            break;
        default:
            ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
        // if (size != 1)
        // acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static uint32_t
acpi_reg_read_sis_5595(int size, uint16_t addr, void *priv)
{
    const acpi_t  *dev = (acpi_t *) priv;
    uint32_t       ret = 0x00000000;
    int            shift16;
    int            shift32;

    addr &= 0x3f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
            ret = (dev->regs.reg_0c >> shift32) & 0xff;
            break;
        case 0x10:
        case 0x11:
            /* P_LVL2/P_LVL3: 00h, a read enters C2/C3 (SiS 5582 p. 163;
               SiS 5595 p. 138). */
            if (size == 1)
                acpi_enter_cx((acpi_t *) dev, addr & 1);
            break;
        case 0x12:
            ret = dev->regs.reg_12;
            break;
        case 0x13:
            ret = dev->regs.reg_13;
            break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            ret = (dev->regs.gpe_sts >> shift32) & 0xff;
            break;
        case 0x18:
        case 0x19:
        case 0x1a:
        case 0x1b:
            ret = (dev->regs.gpe_en >> shift32) & 0xff;
            break;
        case 0x1c:
        case 0x1d:
        case 0x1e:
            ret = (dev->regs.gpe_pin >> shift32) & 0xff;
            break;
        case 0x1f:
#ifdef USE_DYNAREC
            if (cpu_use_dynarec)
                update_tsc();
#endif
            ret = acpi_gp_timer_get((acpi_t *) dev) & 0xff;
            break;
        case 0x20:
        case 0x21:
        case 0x22:
        case 0x23:
            ret = (dev->regs.gpe_io >> shift32) & 0xff;
            break;
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
            ret = (dev->regs.gpe_pol >> shift32) & 0xff;
            break;
        case 0x28:
        case 0x29:
            ret = (dev->regs.gpe_mul >> shift16) & 0xff;
            break;
        case 0x2a:
        case 0x2b:
            ret = (dev->regs.gpe_ctl >> shift16) & 0xff;
            break;
        case 0x2c:
        case 0x2d:
            ret = (dev->regs.gpe_smi >> shift16) & 0xff;
            break;
        case 0x2e:
        case 0x2f:
            ret = (dev->regs.gpe_rl >> shift16) & 0xff;
            break;
        case 0x30:
            ret = dev->regs.leg_sts;
            break;
        case 0x31:
            ret = dev->regs.leg_en;
            break;
        case 0x32:
            if (dev->vendor == VEN_SIS_5595_1997)
                ret = dev->regs.smi_cmd;
            else
                ret = 0x00;
            break;
        case 0x33:
            ret = dev->regs.tst_ctl;
            break;
        case 0x34:
            if (dev->vendor == VEN_SIS_5595_1997)
                ret = dev->regs.smi_en_val;
            else
                ret = dev->regs.reg_34;
            break;
        case 0x35:
            if (dev->vendor == VEN_SIS_5595_1997)
                ret = dev->regs.smi_dis_val;
            else
                ret = dev->regs.smi_cmd;
            break;
        case 0x36:
            ret = dev->regs.mail_box;
            break;
        case 0x38:
            if (dev->vendor == VEN_SIS_5595)
                ret = smbus_sis5595_read_index(dev->smbus);
            break;
        case 0x39:
            if (dev->vendor == VEN_SIS_5595)
                ret = smbus_sis5595_read_data(dev->smbus);
            break;
        default:
            ret = acpi_reg_read_common_regs(size, addr, priv);
            break;
    }

#ifdef ENABLE_ACPI_LOG
        // if (size != 1)
        // acpi_log("(%i) ACPI Read  (%i) %02X: %02X\n", in_smm, size, addr, ret);
#endif
    return ret;
}

static void
acpi_reg_write_common_regs(UNUSED(int size), uint16_t addr, uint8_t val, void *priv)
{
    acpi_t   *dev     = (acpi_t *) priv;
    const int smi_old = acpi_smi_level(dev);
    int       shift16;
    int       sus_typ;
    uint8_t   old;

    addr &= 0x3f;
#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
#endif
    shift16 = (addr & 1) << 3;

    switch (addr) {
        case 0x00:
        case 0x01:
            /* PMSTS - Power Management Status Register (IO) */
            /* Beige: the VT82C596B/686's SLP_BTN_STS, bit 9 (VT82C596B p. 70 /
               PDF 76), clears too. */
            dev->regs.pmsts &= ~((val << shift16) & ((dev->vendor == VEN_VIA_596B) ? 0x8f31 : 0x8d31));
            if ((addr == 0x01) && (val & 0x04))
                acpi_rtc_status = 0;
            /* Beige: a chip whose power button status has a legacy twin (the
               M7101's 42h bit 2) may clear that too. */
            if ((addr == 0x01) && (val & 0x01) && (dev->event_hook != NULL))
                dev->event_hook(dev->event_hook_priv, ACPI_HOOK_PWRBTN_CLEARED);
            acpi_update_irq(dev);
            break;
        case 0x02:
        case 0x03:
            /* PMEN - Power Management Resume Enable Register (IO) */
            dev->regs.pmen = ((dev->regs.pmen & ~(0xff << shift16)) | (val << shift16)) &
                             ((dev->vendor == VEN_VIA_596B) ? 0x0721 : 0x0521); /* and its SLP_BTN_EN */
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x04:
        case 0x05:
            /* PMCNTRL - Power Management Control Register (IO) */
            old = dev->regs.pmcntrl & 0xff;
            if ((addr == 0x05) && (val & 0x20)) {
                sus_typ = dev->suspend_types[(val >> 2) & 7];
                acpi_log("ACPI suspend type %d flags %02X\n", (val >> 2) & 7, sus_typ);

                if (sus_typ & SUS_POWER_OFF) {
                    /* Soft power off: on the ICH2, with a wake event armed,
                       the machine stays off until it comes. */
                    if ((dev->vendor == VEN_INTEL_ICH2) && acpi_ich_soft_off(dev, (val >> 2) & 7)) {
                        dev->regs.pmcntrl = ((dev->regs.pmcntrl & ~(0xff << shift16)) | (val << shift16)) & 0x3f07;
                        return;
                    }
                    pclog("ACPI: SLP_EN with SLP_TYP %d, soft off\n", (val >> 2) & 7);
                    plat_power_off();
                    return;
                }

                /* Beige: SLP_TYP 3 is reserved on the VT82C596B and 686A/B
                   (datasheets, PM I/O 04h): it starts no sleep, and Award's
                   BIOSes for them put 3 in their DSDTs' sleep packages (the
                   ASUS P3V4X's _S1_, the CUV4X-LS's _S1_ and _S3_) and trap
                   the PM1_CNT write with a GPIO range trap (PCS), whose SMI
                   handler writes the real type -- on the CUV4X-LS 1 (STR) for
                   S3, which only it can tell from S1.  So the write waits a
                   moment: with an SMI raised meanwhile (or by the same write)
                   the BIOS decides; with none, the old behaviour: Power On
                   Suspend. */
                if ((dev->vendor == VEN_VIA_596B) && (((val >> 2) & 7) == 3)) {
                    dev->slp_defer_typ = 3;
                    dev->slp_defer_smi = dev->last_smi_tsc && ((tsc + 1 - dev->last_smi_tsc) < 1000); /* by the same instruction */
                    timer_set_delay_u64(&dev->slp_defer_timer, 20 * TIMER_USEC);
                } else if (sus_typ & SUS_SUSPEND)
                    acpi_enter_sleep(dev, (val >> 2) & 7, sus_typ);
            }
            dev->regs.pmcntrl = ((dev->regs.pmcntrl & ~(0xff << shift16)) | (val << shift16)) & 0x3f07 /* 0x3c07 */;
            if ((addr == 0x04) && ((old ^ val) & 0x01)) {
                acpi_update_irq(dev);
                acpi_smi_edge(dev, smi_old);
            }
            break;

        default:
            break;
    }
}

static void
acpi_reg_write_ali(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;
    int     shift32;
    int     smi_old;

    addr &= 0x3f;
#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
#endif
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO): CLK_EN (9), THRO_EN
               (4), THRO_DTY (3-1); THRO_STS (17) is read-only, the rest
               reserved. */
            dev->regs.pcntrl = ((dev->regs.pcntrl & ~(0xff << shift32)) | (val << shift32)) & 0x0000021e;
            acpi_throttle_update(dev, 0);
            break;
        case 0x14:
        case 0x15:
            /* LVL2/LVL3 - Processor Level 2/3 Register: read only. */
            break;
        case 0x18:
        case 0x19:
            /* GPE0_STS - General Purpose Event0 Status Register: the M1543C
               adds EGPI8-11 in bits 7-4 (M1543 PDF 119). */
            dev->regs.gpsts &= ~((val << shift16) & (dev->ali_m1543c ? 0x0df7 : 0x0d07));
            acpi_update_irq(dev);
            break;
        case 0x1a:
        case 0x1b:
            /* GPE0_EN - General Purpose Event0 Enable Register */
            smi_old        = acpi_smi_level(dev);
            dev->regs.gpen = ((dev->regs.gpen & ~(0xff << shift16)) | (val << shift16)) &
                             (dev->ali_m1543c ? 0x0df7 : 0x0d07);
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x1d:
        case 0x1c:
            /* GPE1_STS - General Purpose Event1 Status Register: on the
               M1543C BIOS_STS (0), EGPI1-7 (7-1) and the IRQ resume status
               (15-8). */
            dev->regs.gpsts1 &= ~((val << shift16) & (dev->ali_m1543c ? 0xffff : 0x0c01));
            acpi_update_irq(dev);
            break;
        case 0x1f:
        case 0x1e:
            /* GPE1_EN - General Purpose Event1 Enable Register */
            smi_old         = acpi_smi_level(dev);
            dev->regs.gpen1 = ((dev->regs.gpen1 & ~(0xff << shift16)) | (val << shift16)) &
                              (dev->ali_m1543c ? 0xffff : 0x0c01);
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x20 ... 0x27:
            /* GPE1_CTL / BIOS Release Control: a 1 written to BIOS_RLS (20h
               bit 1) sets GBL_STS, an SCI if GBL_EN is set; nothing is
               stored. */
            if ((addr == 0x20) && (val & 0x02)) {
                dev->regs.pmsts |= GBL_STS;
                acpi_update_irq(dev);
            }
            break;
        case 0x30:
            /* PM2_CNTRL - Power Management 2 Control Register: ARB_DIS */
            dev->regs.pm2_cntrl = val & 0x01;
            break;
        default:
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* Setting GBL_RLS also sets BIOS_STS and, with BIOS_EN, generates
               SMI. Beige: as the M7101's other SMI# sources, through the 77h
               bit 3 gate (ACPI_HOOK_SMI): acpi_raise_smi() needs a GLBCTL
               SMI_EN the M7101 does not have, so it never fired. The bit is
               taken as write-only, as the SiS 5595's: stored, a
               read-modify-write of PM1_CNT raised the SMI again. */
            if ((addr == 0x04) && (dev->regs.pmcntrl & 0x0004)) {
                dev->regs.pmcntrl &= ~0x0004;
                dev->regs.gpsts1 |= 0x01;
                if (dev->regs.gpen1 & 0x01) {
                    if (dev->event_hook != NULL)
                        dev->event_hook(dev->event_hook_priv, ACPI_HOOK_SMI);
                    else
                        smi_raise();
                }
            }
    }
}

static void
acpi_reg_write_intel(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t  *dev = (acpi_t *) priv;
    int      shift16;
    int      shift32;
    int      smi_old;

    addr &= 0x3f;
#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
#endif
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
            /* GPSTS - General Purpose Status Register (IO) */
            dev->regs.gpsts &= ~((val << shift16) & 0x0f81);
            acpi_update_irq(dev);
            break;
        case 0x0e:
        case 0x0f:
            /* GPEN - General Purpose Enable Register (IO) */
            smi_old        = acpi_smi_level(dev);
            dev->regs.gpen = ((dev->regs.gpen & ~(0xff << shift16)) | (val << shift16)) & 0x0f01;
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x10:
        case 0x11:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO) */
            dev->regs.pcntrl = ((dev->regs.pcntrl & ~(0xff << shift32)) | (val << shift32)) & 0x00023e1e;
            acpi_throttle_update(dev, 0);
            break;
        case 0x12:
            /* PCNTRL - Processor Control Register (IO): CC_STS (bit 17) is
               read-only (PIIX4 7.2.7, p. 141 / PDF 141). */
            dev->regs.pcntrl = ((dev->regs.pcntrl & ~(0xfd << shift32)) | ((val & 0xfd) << shift32)) & 0x00023e1e;
            acpi_throttle_update(dev, 0);
            break;
        case 0x18:
        case 0x19:
            /* GLBSTS - Global Status Register (IO) */
            /* On the PIIX4, LEGACY_USB_STS (bit 1) clears only through its
               child status bits (PIIX4 7.2.10, p. 143 / PDF 143). On the
               SLC90E66 the same bit, USB_STS, is write-1-to-clear (SMSC
               SLC90E66 7.3.10, p. 143 / PDF 143). */
            /* Beige: on the PIIX4 it follows the USB function's LEGSUP
               (intel_piix.c).  The Phoenix BIOSes of Intel's boards clear
               GLBSTS wholesale at the end of an SMI and then found a pending
               USB SMI unclaimed. */
            dev->regs.glbsts &= ~((val << shift16) & (dev->usb_sts_w1c ? 0x0d27 : 0x0d25));
            break;
        case 0x1c:
        case 0x1d:
        case 0x1e:
        case 0x1f:
            /* DEVSTS - Device Status Register (IO) */
            dev->regs.devsts &= ~((val << shift32) & 0x3fff0fff);
            break;
        case 0x20:
        case 0x21:
            /* GLBEN - Global Enable Register (IO) */
            dev->regs.glben = ((dev->regs.glben & ~(0xff << shift16)) | (val << shift16)) & 0x8d1f;
            break;
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
            /* GLBCTL - Global Control Register (IO) */
            /* BIOS_RLS (bit 1) always reads 0 (PIIX4 7.2.13, p. 145 / PDF 145). */
            dev->regs.glbctl = ((dev->regs.glbctl & ~(0xff << shift32)) | (val << shift32)) & 0x0701ff05;
            /* Check if there's anything still pending and re-assert SMI# if it is. */
            /* A pending legacy USB status needs its GLBEN bit 0 only on the
               SLC90E66; the PIIX4 model raises it without LEGACY_USB_EN, as
               in intel_piix.c. */
            /* Beige: so does an event routed to SMI# (acpi_legacy_pending()). */
            if ((dev->regs.glbctl & 0x00000001) && ((dev->regs.glbctl & 0x00010000) || dev->ich_smi_free) &&
                (dev->smi_held ||
                 ((dev->regs.glbsts & 0x20) && dev->apm->do_smi) ||
                 ((dev->regs.glbsts & 0x01) && (dev->regs.glben & 0x02)) ||
                 ((dev->regs.glbsts & 0x02) && (!dev->usb_sts_w1c || (dev->regs.glben & 0x01))) ||
                 ((dev->vendor == VEN_INTEL) && (dev->regs.pmsts & BM_STS) && (dev->regs.glben & 0x08)) ||
                 acpi_legacy_pending(dev)))
                acpi_raise_smi(dev, 1);
            /* A 1 written to BIOS_RLS sets GBL_STS, an SCI if GBL_EN is set. */
            if ((addr == 0x28) && (val & 0x02)) {
                dev->regs.pmsts |= GBL_STS;
                acpi_update_irq(dev);
            }
            break;
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x2f:
            /* DEVCTL - Device Control Register (IO) */
            dev->regs.devctl = ((dev->regs.devctl & ~(0xff << shift32)) | (val << shift32)) & 0x0fffffff;
            if (dev->trap_update)
                dev->trap_update(dev->trap_priv);
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* GPOREG - General Purpose Output Register (IO) */
            {
                const uint8_t old = dev->regs.gporeg[addr & 3];

                dev->regs.gporeg[addr & 3] = val;
                if ((acpi_board_hooks != NULL) && (acpi_board_hooks->gpo_write != NULL))
                    acpi_board_hooks->gpo_write(dev, addr, old, val);
            }
            break;
        default:
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* A 1 written to GBL_RLS sets BIOS_STS and generates SMI; the bit
               reads back (PIIX4 7.2.3, p. 139 / PDF 139). */
            if ((addr == 0x04) && (dev->regs.pmcntrl & 0x0004)) {
                dev->regs.glbsts |= 0x01;
                if (dev->regs.glben & 0x02)
                    acpi_raise_smi(dev, 1);
            }
            break;
    }
}

static void
acpi_reg_write_ich2(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t  *dev = (acpi_t *) priv;
    int      shift16;
    int      shift32;
    uint32_t old;

    addr &= 0x7f;
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x05:
            /* SLP_EN with SLP_SMI_EN set: an SMI# instead of the sleeping
               state, SLP_SMI_STS set (9.8.3.9). */
            if ((val & 0x20) && (dev->regs.glbctl & 0x00000010)) {
                dev->regs.pmcntrl = ((dev->regs.pmcntrl & 0x00ff) | ((val & 0xdf) << 8)) & 0x3f07;
                dev->regs.glbsts |= 0x00000010;
                acpi_ich_smi_update(dev);
                break;
            }
            acpi_reg_write_common_regs(size, addr, val, priv);
            break;
        case 0x04:
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* GBL_RLS (bit 2), write-only: BIOS_STS, an SMI# with BIOS_EN. */
            if (dev->regs.pmcntrl & 0x0004) {
                dev->regs.pmcntrl &= ~0x0004;
                dev->regs.glbsts |= 0x00000004;
                acpi_ich_smi_update(dev);
            }
            break;
        case 0x10:
        case 0x11:
            /* PROC_CNT: THTL_DTY/THTL_EN (bits 4:1), FORCE_THTL (8), and
               THRM_DTY (7:5), which takes only its first write after a reset
               (ICH2 9.8.3.5, p. 328). */
            {
                const uint32_t old_dty = dev->regs.pcntrl & 0x000000e0;

                /* Beige: no FORCE_THTL on the ICH/ICH0 (290655 8.8.3.5). */
                dev->regs.pcntrl = ((dev->regs.pcntrl & ~(0xff << shift32)) | (val << shift32)) &
                                   ((dev->ich_type == ACPI_ICH_82801BA) ? 0x000001fe : 0x000000fe);
                if (addr == 0x10) {
                    if (dev->ich_thrm_dty_locked)
                        dev->regs.pcntrl = (dev->regs.pcntrl & ~0x000000e0) | old_dty;
                    dev->ich_thrm_dty_locked = 1;
                }
            }
            acpi_throttle_update(dev, 0);
            break;
        case 0x28:
        case 0x29:
            /* GPE0_STS: THRM 0, USB1 3, USB2 4, AC97 5, TCOSCI 6, SMB_WAK 7,
               RI 8, PME 11. */
            /* Beige: the ICH/ICH0: one USB (3), THRMOR_STS (1), no USB2
               (290655 8.8.3.10). */
            dev->regs.gpsts &= ~((val << shift16) & ((dev->ich_type == ACPI_ICH_82801BA) ? 0x09f9 : 0x09eb));
            acpi_update_irq(dev);
            break;
        case 0x2a:
        case 0x2b:
            /* GPE0_EN: bit 2 is THRM#_POL, bit 7 reserved: SMB_WAK_STS has
               no enable (ICH2 9.8.3.10, p. 332). */
            /* Beige: the ICH/ICH0 have SMB_WAK_EN (7) and no USB2_EN
               (290655 8.8.3.11). */
            dev->regs.gpen = ((dev->regs.gpen & ~(0xff << shift16)) | (val << shift16)) &
                             ((dev->ich_type == ACPI_ICH_82801BA) ? 0x097d : 0x09ed);
            acpi_ich_tco_int_update(dev);
            acpi_update_irq(dev);
            acpi_ich_smi_update(dev);
            break;
        case 0x2c:
        case 0x2d:
            /* GPE1_STS/EN: bits 2 and 5 are not implemented (9.8.3.11-12,
               p. 333). */
            /* Beige: the ICH/ICH0's GPI 0, 1, 5-9, 11-13 (290655 8.8.3.12). */
            dev->regs.gpsts1 &= ~((val << shift16) & ((dev->ich_type == ACPI_ICH_82801BA) ? 0xffdb : 0x3be3));
            /* "The status bit cannot be cleared while the corresponding
               signal is still active" (9.8.3.11). */
            dev->regs.gpsts1 |= dev->ich_gpi_active;
            acpi_update_irq(dev);
            acpi_ich_smi_update(dev);
            break;
        case 0x2e:
        case 0x2f:
            dev->regs.gpen1 = ((dev->regs.gpen1 & ~(0xff << shift16)) | (val << shift16)) &
                              ((dev->ich_type == ACPI_ICH_82801BA) ? 0xffdb : 0x3be3);
            acpi_update_irq(dev);
            acpi_ich_smi_update(dev);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            /* SMI_EN. */
            old              = dev->regs.glbctl;
            /* Bits 31:15, 12 and 10:8 are reserved (9.8.3.13, p. 334). */
            /* Beige: the ICH/ICH0's is 16-bit, without MCSMI_EN; its bit 14
               is the 1-minute timer's enable (290655 8.8.3.13), which runs
               as the ICH2's periodic SMI at PER_SMI_SEL's 60 s. */
            dev->regs.glbctl = ((dev->regs.glbctl & ~(0xff << shift32)) | (val << shift32)) &
                               ((dev->ich_type == ACPI_ICH_82801BA) ? 0x000068ff : 0x000060ff);
            /* BIOS_RLS: GBL_STS, an SCI with GBL_EN. */
            if (dev->regs.glbctl & ICH_SMI_BIOS_RLS) {
                dev->regs.glbctl &= ~ICH_SMI_BIOS_RLS;
                dev->regs.pmsts |= GBL_STS;
                acpi_update_irq(dev);
            }
            /* SWSMI_TMR_EN starts the timer; cleared, it resets it. */
            if ((dev->regs.glbctl ^ old) & 0x00000040) {
                if (dev->regs.glbctl & 0x00000040)
                    timer_on_auto(&dev->ich_swsmi_timer, dev->ich_swsmi_us);
                else
                    timer_disable(&dev->ich_swsmi_timer);
            }
            if ((dev->regs.glbctl ^ old) & 0x00004000) {
                if (dev->regs.glbctl & 0x00004000)
                    timer_on_auto(&dev->ich_per_timer, dev->ich_per_us);
                else
                    timer_disable(&dev->ich_per_timer);
                /* The activity monitors run while the periodic SMI does. */
                if (dev->trap_update)
                    dev->trap_update(dev->trap_priv);
            }
            acpi_ich_smi_update(dev);
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* SMI_STS: BIOS 2, SLP_SMI 4, APM 5, SWSMI_TMR 6, MCSMI 11,
               PERIODIC 14 and SMBUS_SMI 16 are write-1-to-clear; TCO 13 is
               the read-only OR of the TCO status (9.8.3.14, p. 336). */
            /* Beige: the ICH/ICH0: 1MIN_STS (14), no MCSMI or SMBUS_SMI_STS
               (290655 8.8.3.14). */
            dev->regs.glbsts &= ~((val << shift32) & ((dev->ich_type == ACPI_ICH_82801BA) ? 0x00014874 : 0x00004074));
            acpi_ich_smi_update(dev);
            break;
        case 0x40:
        case 0x41:
        case 0x42:
        case 0x43:
            /* MON_SMI: DEV[7:4]_TRAP_STS (15:12) are write-1-to-clear,
               DEV[7:4]_TRAP_EN (11:8) read/write (ICH2 9.8.3.15, p. 337). */
            /* 7:0 and 42h-43h are reserved. */
            /* Beige: the ICH/ICH0's IOMON_STS_EN: IOMON[2:1]_STS (13:12)
               write-1-to-clear, IOMON[2:1]_EN (9:8) (290655 8.8.3.15). */
            if ((addr == 0x41) && (dev->ich_type != ACPI_ICH_82801BA)) {
                dev->regs.mon_smi = ((dev->regs.mon_smi & 0x3000) & ~((val << 8) & 0x3000)) | ((val << 8) & 0x0300);
                if (dev->trap_update)
                    dev->trap_update(dev->trap_priv);
                acpi_ich_smi_update(dev);
            } else if (addr == 0x41) {
                dev->regs.mon_smi = (dev->regs.mon_smi & ~0xff00) |
                                    ((dev->regs.mon_smi & 0xf000) & ~((val << 8) & 0xf000)) | ((val << 8) & 0x0f00);
                if (dev->trap_update)
                    dev->trap_update(dev->trap_priv);
                acpi_ich_smi_update(dev);
            }
            break;
        case 0x44:
        case 0x45:
            /* DEVACT_STS: write-1-to-clear; 4 and 15:14 reserved. */
            dev->regs.devsts &= ~((val << shift32) & 0x3fef);
            acpi_ich_smi_update(dev);
            break;
        case 0x48:
        case 0x49:
            /* DEVTRAP_EN: ADLIB, KBC, MIDI, AUDIO, LEG_IO, the four IDE
               drives (9.8.3.17). Beige: not on the ICH/ICH0. */
            if (dev->ich_type != ACPI_ICH_82801BA)
                break;
            dev->regs.devctl = (dev->regs.devctl & ~(0xff << shift32)) | ((val << shift32) & 0x3c2f);
            if (dev->trap_update)
                dev->trap_update(dev->trap_priv);
            acpi_ich_smi_update(dev);
            break;
        case 0x46:
        case 0x47:
        case 0x4a ... 0x4f:
            break; /* reserved; 4Ch-4Eh are the read-only bus trackers */
        case 0x60 ... 0x7f:
            /* TCO (9.9): TCO1_STS and TCO2_STS write-1-to-clear, TCO_TMR
               6 bits; the timer (acpi_ich_tco_tick()). */
            switch (addr & 0x1f) {
                case 0x00:
                    /* TCO_RLD: reload the timer. */
                    dev->ich_tco_count = dev->regs.tco[0x01] & 0x3f;
                    break;
                case 0x09: {
                    /* TCO1_CNT high byte (ICH2 9.9.8, ICH 290655 8.9.8):
                       TCO_TMR_HLT (bit 11), SENDNOW (10: no SMLINK here, so
                       the message is sent at once and the bit reads 0; the
                       ICH0 has no Alert On LAN, reserved), NMI2SMI_EN (9),
                       NMI_NOW (8, R/WC: a 1 sets it and raises an NMI --
                       or, with NMI2SMI_EN, NMIs enabled at port 70h and
                       GBL_SMI_EN, an SMI# with NMI2SMI_STS -- and a 1 while
                       set clears it). Beige: these were one bit too high. */
                    const uint8_t was = dev->regs.tco[0x09];

                    dev->regs.tco[0x09] = (val & 0x0a) | (was & 0x01);
                    if (val & 0x01) {
                        if (was & 0x01) {
                            dev->regs.tco[0x09] &= ~0x01;
                            dev->regs.tco[0x04] &= ~0x01;
                        } else {
                            dev->regs.tco[0x09] |= 0x01;
                            if ((val & 0x02) && nmi_mask && (dev->regs.glbctl & ICH_SMI_GBL_SMI_EN)) {
                                dev->regs.tco[0x04] |= 0x01;
                                acpi_ich_smi_update(dev);
                            } else if (nmi_mask)
                                nmi_raise();
                        }
                    }
                    acpi_ich_tco_start(dev);
                    break;
                }
                case 0x08:
                    break; /* reserved */
                case 0x03:
                    /* TCO_DAT_OUT: TCO_INT_STS and the TCO interrupt. */
                    dev->regs.tco[0x03] = val;
                    dev->regs.tco[0x04] |= 0x04;
                    acpi_ich_tco_int_update(dev);
                    break;
                case 0x04:
                    /* TCO1_STS 7:0: NMI2SMI_STS is read-only, 6:4 reserved. */
                    dev->regs.tco[0x04] &= ~(val & 0x8e);
                    acpi_ich_tco_int_update(dev);
                    acpi_ich_smi_update(dev);
                    break;
                case 0x05:
                    /* TCO1_STS 15:8: BIOSWR, HUBSCI, HUBSMI, HUBNMI, HUBSERR. */
                    dev->regs.tco[0x05] &= ~(val & 0x1f);
                    acpi_ich_smi_update(dev);
                    break;
                case 0x06:
                    /* TCO2_STS: INTRD_DET, SECOND_TO_STS, BOOT_STS. */
                    dev->regs.tco[0x06] &= ~(val & 0x07);
                    acpi_ich_smi_update(dev);
                    break;
                case 0x07:
                    break; /* reserved */
                case 0x0a:
                    /* TCO2_CNT: INTRD_SEL (2:1). */
                    dev->regs.tco[0x0a] = val & 0x06;
                    acpi_ich_smi_update(dev);
                    break;
                case 0x0b:
                case 0x0f:
                case 0x11 ... 0x1f:
                    break; /* reserved */
                case 0x10:
                    /* SW_IRQ_GEN: IRQ12_CAUSE, IRQ1_CAUSE. Beige: the
                       ICH2's alone (not in 290655 8.9). */
                    if (dev->ich_type == ACPI_ICH_82801BA)
                        dev->regs.tco[0x10] = val & 0x03;
                    break;
                case 0x0c ... 0x0e:
                    /* TCO_MESSAGE1/2, TCO_WDSTATUS: Alert On LAN, not on
                       the ICH0 (290655 8.9.10-11). */
                    if (dev->ich_type != ACPI_ICH_82801AB)
                        dev->regs.tco[addr & 0x1f] = val;
                    break;
                case 0x01:
                    /* TCO_TMR: values 0 and 1 are ignored (specification
                       update, correction 34; the datasheet said 0-3). */
                    if ((val & 0x3f) >= 2)
                        dev->regs.tco[0x01] = val & 0x3f;
                    break;
                case 0x02:
                    /* TCO_DAT_IN: an SMI# with OS_TCO_SMI (TCO1_STS bit 1). */
                    dev->regs.tco[0x02] = val;
                    dev->regs.tco[0x04] |= 0x02;
                    acpi_ich_smi_update(dev);
                    break;
                default:
                    dev->regs.tco[addr & 0x1f] = val;
                    break;
            }
            break;
        default:
            acpi_reg_write_common_regs(size, addr, val, priv);
            break;
    }
}

static void
acpi_reg_write_via_common(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t  *dev = (acpi_t *) priv;
    int      shift16;
    int      shift32;
    int      level;
    uint32_t old;
    /* Beige: the VT82C596B's GP_STS also has THRM_STS, LID_STS, BL_STS and
       UW_STS (VT82C596B p. 73 / PDF 79); the VT82C586B's stops at bit 9
       (p. 48 / PDF 54). */
    /* The 686A/B add AWAK (bit 13; VT82C686A p. 92-93 / PDF 98-99). */
    const uint16_t gp_mask = (dev->vendor == VEN_VIA_596B) ? (dev->via_686 ? 0x7fff : 0x5fff) : 0x03ff;

    addr &= 0xff;
    acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
            /* PCNTRL - Processor Control Register (IO): bits 4-1 on the
               VT82C586B (p. 48 / PDF 54), 11-8 and 4-0 on the VT82C596B
               (p. 72 / PDF 78). */
            dev->regs.pcntrl = ((dev->regs.pcntrl & ~(0xff << shift32)) | (val << shift32)) &
                               ((dev->vendor == VEN_VIA_596B) ? 0x00000f1f : 0x0000001e);
            acpi_throttle_update(dev, 0);
            break;
        case 0x20:
        case 0x21:
            /* GPSTS - General Purpose Status Register (IO) */
            dev->regs.gpsts &= ~((val << shift16) & gp_mask);
            acpi_update_irq(dev);
            break;
        case 0x22:
        case 0x23:
            /* General Purpose SCI Enable */
            dev->regs.gpscien = ((dev->regs.gpscien & ~(0xff << shift16)) | (val << shift16)) & gp_mask;
            acpi_update_irq(dev);
            break;
        case 0x24:
        case 0x25:
            /* General Purpose SMI Enable */
            level             = acpi_via_smi_level(dev);
            dev->regs.gpsmien = ((dev->regs.gpsmien & ~(0xff << shift16)) | (val << shift16)) & gp_mask;
            acpi_smi_edge(dev, level);
            break;
        case 0x26:
        case 0x27:
            /* Power Supply Control: the 586B's; the 596B has no register
               here (VT82C586B p. 49 / PDF 55). */
            if (dev->vendor == VEN_VIA)
                dev->regs.pscntrl = ((dev->regs.pscntrl & ~(0xff << shift16)) | (val << shift16)) & 0x0701;
            break;
        case 0x2c:
            /* GLBCTL - Global Control Register (IO) */
            level              = acpi_via_smi_level(dev);
            old                = dev->regs.glbctl;
            dev->regs.glbctl   = (dev->regs.glbctl & ~0xff) | (val & 0xff);
            dev->regs.smi_lock = !!(dev->regs.glbctl & 0x0010);
            if (!level && acpi_via_smi_level(dev))
                acpi_raise_smi(dev, 1);
            /* Setting BIOS_RLS sets GBL_STS (an SCI if GBL_EN is set); it stays
               set until GBL_STS is cleared (VT82C586B p. 51 / PDF 57). */
            if (!(old & 0x0002) && (dev->regs.glbctl & 0x0002)) {
                dev->regs.pmsts |= GBL_STS;
                acpi_update_irq(dev);
            }
            break;
        case 0x2d:
            /* GLBCTL - Global Control Register (IO) */
            dev->regs.glbctl &= ~((val << 8) & 0x0100);
            /* Writing 1 to INSMI ends the SMI#'s lock; an SMI# that came
               while it held, its cause still pending, follows now. */
            if (val & 0x01) {
                dev->regs.smi_active = 0;
                if (dev->smi_held) {
                    dev->smi_held = 0;
                    if (acpi_via_smi_level(dev))
                        acpi_raise_smi(dev, 1);
                }
            }
            break;
        case 0x2f:
            /* SMI Command */
            if (size == 1) {
                dev->regs.smicmd = val & 0xff;
                dev->regs.glbsts |= 0x40;
                if (dev->regs.glben & 0x40)
                    acpi_raise_smi(dev, 1);
            }
            break;
        case 0x38:
        case 0x39:
        case 0x3a:
        case 0x3b:
            /* GP Timer Reload Enable: bits 2-1 (GP3/GP2 on GPIO range
               access) on the 596B and 686A/B (VT82C586B p. 52 / PDF 58;
               VT82C596B p. 76 / PDF 82). Used by via_pipc.c. */
            dev->regs.gptren = ((dev->regs.gptren & ~(0xff << shift32)) | (val << shift32)) &
                               ((dev->vendor == VEN_VIA_596B) ? 0x000000df : 0x000000d9);
            break;
        default:
            /* Beige: offsets from 40h up that the chip's own function does
               not decode are nothing: the common code masks with 3Fh, so a
               write there reached PM1_CNT and its neighbours.  The ASUS
               CUV4X-LS's S3 resume code writes FFFFh to the 686B's read-only
               SMI/Resume Status at 45h, which became SLP_EN with SLP_TYP 7 --
               a soft off at every resume. */
            if (addr >= 0x40)
                break;
            old = dev->regs.pmcntrl;
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* Clearing GBL_STS clears BIOS_RLS. Setting GBL_RLS sets BIOS_STS
               and, with BIOS_EN, generates SMI; it stays set until BIOS_STS is
               cleared, so writing it back set raises nothing (VT82C586B p. 47
               and 50 / PDF 53 and 56). */
            if ((addr == 0x00) && !(dev->regs.pmsts & GBL_STS))
                dev->regs.glbctl &= ~0x0002;
            else if ((addr == 0x04) && !(old & 0x0004) && (dev->regs.pmcntrl & 0x0004)) {
                dev->regs.glbsts |= 0x20;
                if (dev->regs.glben & 0x20)
                    acpi_raise_smi(dev, 1);
            }
            break;
    }
}

/* Clearing BIOS_STS clears GBL_RLS (VT82C586B p. 50 / PDF 56). */
static void
acpi_via_bios_sts_cleared(acpi_t *dev)
{
    if (!(dev->regs.glbsts & 0x20))
        dev->regs.pmcntrl &= ~0x0004;
}

static void
acpi_i2c_set(acpi_t *dev)
{
    if (dev->i2c)
        i2c_gpio_set(dev->i2c, !(dev->regs.gpio_dir & 0x02) || (dev->regs.gpio_val & 0x02), !(dev->regs.gpio_dir & 0x04) || (dev->regs.gpio_val & 0x04));
}

static void
acpi_reg_write_via(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;
    int     shift32;
    int     level;

    addr &= 0xff;
    acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x28:
        case 0x29:
            /* GLBSTS - Global Status Register (IO); bit 7 is PIRSM_STS, as
               on the VT82C596B (acpi_irq_resume()). */
            dev->regs.glbsts &= ~((val << shift16) & 0x00ff);
            acpi_via_bios_sts_cleared(dev);
            break;
        case 0x2a:
        case 0x2b:
            /* GLBEN - Global Enable Register (IO) */
            level           = acpi_via_smi_level(dev);
            /* Bit 7 is PIRSM_EN, as on the VT82C596B (acpi_irq_resume()). */
            dev->regs.glben = ((dev->regs.glben & ~(0xff << shift16)) | (val << shift16)) & 0x00ff;
            if (!level && acpi_via_smi_level(dev))
                acpi_raise_smi(dev, 1);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            /* Primary Activity Detect Status */
            dev->regs.padsts &= ~((val << shift32) & 0x000000fd);
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* Primary Activity Detect Enable */
            dev->regs.paden = ((dev->regs.paden & ~(0xff << shift32)) | (val << shift32)) & 0x000000fd;
            if (dev->trap_update)
                dev->trap_update(dev->trap_priv);
            break;
        case 0x40:
            /* GPIO Direction Control */
            if (size == 1) {
                dev->regs.gpio_dir = val & 0x7f;
                acpi_i2c_set(dev);
            }
            break;
        case 0x42:
            /* GPIO port Output Value */
            if (size == 1) {
                int old = dev->regs.gpio_val;

                dev->regs.gpio_val = val & 0x1f; /* GPIO0-4 on the 586B */
                acpi_i2c_set(dev);

                if ((acpi_board_hooks != NULL) && (acpi_board_hooks->gpo_write != NULL))
                    acpi_board_hooks->gpo_write(dev, addr, old, dev->regs.gpio_val);
            }
            break;
        case 0x46:
        case 0x47:
            /* GPO Port Output Value */
            dev->regs.gpo_val = ((dev->regs.gpo_val & ~(0xff << shift16)) | (val << shift16)) & 0xffff;
            break;
        default:
            acpi_reg_write_via_common(size, addr, val, priv);
            break;
    }
}

static void
acpi_reg_write_via_596b(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;
    int     shift32;
    int     level;

    addr &= 0x7f;
    acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x05:
            /* The 686B: SLP_EN written with Global Enable bit 10 set sets
               SE_STS (Global Status bit 10) and raises SMI#; Beige takes it,
               as the ICH2's SLP_SMI_EN, instead of the sleeping state
               (VT82C686B PDF 100). */
            if ((dev->via_686 == 2) && (val & 0x20) && (dev->regs.glben & 0x0400)) {
                dev->regs.pmcntrl = ((dev->regs.pmcntrl & 0x00ff) | ((val & 0xdf) << 8)) & 0x3f07;
                dev->regs.glbsts |= 0x0400;
                acpi_raise_smi(dev, 1);
                break;
            }
            /* The 686B's bit 8, "STD Command Generates System Reset Only":
               SLP_EN with SLP_TYP 010b (STD, soft off) resets the system
               instead (VT82C686B PM I/O 04h-05h, PDF 96). */
            if ((dev->via_686 == 2) && (val & 0x20) && (((val >> 2) & 7) == 2) && (val & 0x01)) {
                dev->regs.pmcntrl = ((dev->regs.pmcntrl & 0x00ff) | ((val & 0xdf) << 8)) & 0xbf07;
                pclog("ACPI: STD with \"system reset only\": resetting\n");
                pci_write(0xcf9, 0x00, NULL);
                pci_write(0xcf9, 0x06, NULL);
                break;
            }
            acpi_reg_write_via_common(size, addr, val, priv);
            /* The 686A/B's bit 15, Soft Resume, is stored (VT82C686A p. 91 /
               PDF 97: named, not described). */
            if (dev->via_686 && !dev->sleeping)
                dev->regs.pmcntrl = (dev->regs.pmcntrl & 0x7fff) | ((val & 0x80) << 8);
            break;
        case 0x28:
        case 0x29:
            /* GLBSTS - Global Status Register (IO) */
            dev->regs.glbsts &= ~((val << shift16) & 0xfdff);
            acpi_via_bios_sts_cleared(dev);
            break;
        case 0x2a:
        case 0x2b:
            /* GLBEN - Global Enable Register (IO) */
            level           = acpi_via_smi_level(dev);
            dev->regs.glben = ((dev->regs.glben & ~(0xff << shift16)) | (val << shift16)) & 0xfdff;
            if (!level && acpi_via_smi_level(dev))
                acpi_raise_smi(dev, 1);
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            /* Primary Activity Detect Status */
            dev->regs.padsts &= ~((val << shift32) & 0x000007ff);
            break;
        case 0x34:
        case 0x35:
        case 0x36:
        case 0x37:
            /* Primary Activity Detect Enable */
            dev->regs.paden = ((dev->regs.paden & ~(0xff << shift32)) | (val << shift32)) & 0x000007ff;
            if (dev->trap_update)
                dev->trap_update(dev->trap_priv);
            break;
        case 0x40: /* Extended I/O Trap Status (686A/B) */
            dev->regs.extiotrapsts &= ~(val & 0x13);
            break;
        case 0x42: /* Extended I/O Trap Enable (686A/B) */
            dev->regs.extiotrapen = val & 0x13;
            break;
        case 0x4c:
        case 0x4d:
        case 0x4e:
        case 0x4f:
            /* GPO Port Output Value: 31 bits on the 596B, 26 on the 686A/B
               (VT82C596B p. 76 / PDF 82; VT82C686A p. 99 / PDF 105). */
            dev->regs.gpo_val = ((dev->regs.gpo_val & ~(0xff << shift32)) | (val << shift32)) &
                                (dev->via_686 ? 0x03ffffff : 0x7fffffff);
            break;
        default:
            acpi_reg_write_via_common(size, addr, val, priv);
            break;
    }
}

static void
acpi_reg_write_smc(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t        *dev = (acpi_t *) priv;
    const uint16_t old = dev->regs.pmcntrl;

    addr &= 0x0f;
    acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);

    acpi_reg_write_common_regs(size, addr, val, priv);
    /* Clearing GBL_STS clears BIOS_RLS, clearing BM_STS clears BM_CNTRL
       (FDC37C93xAPM Table 88, PDF 184). */
    if ((addr == 0x00) && !(dev->regs.pmsts & BM_STS))
        dev->regs.glbctl &= ~0x0002;
    if ((addr == 0x00) && !(dev->regs.pmsts & 0x20))
        dev->regs.glbctl &= ~0x0001;
    else if ((addr == 0x04) && !(old & 0x0004) && (dev->regs.pmcntrl & 0x0004)) {
        /* Beige: GBL_RLS stays set until BIOS_STS is cleared, so only its
           setting raises BIOS_STS, and BIOS_EN alone gates the SMI
           (FDC37C93xAPM p. 170 and Table 86 / PDF 170 and 183): through
           acpi_raise_smi() it needed BIOS_RLS (MSC_CNTRL bit 0) set too. */
        dev->regs.glbsts |= 0x01;
        if (dev->regs.glben & 0x01)
            smi_raise();
    }
}

static void
acpi_aux_reg_write_smc(UNUSED(int size), uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;

    addr &= 0x07;
    acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
    shift16 = (addr & 1) << 3;

    switch (addr) {
        case 0x00:
        case 0x01:
            /* SCI Status Register: only IRINT and BINT (SCI_STS2 bits 2-3)
               are write-1-to-clear (FDC37C93xAPM Tables 82-83, PDF 181). */
            dev->regs.gpscists &= ~((val << shift16) & 0x0c00);
            break;
        case 0x02:
        case 0x03:
            /* SCI Enable Register */
            dev->regs.gpscien = ((dev->regs.gpscien & ~(0xff << shift16)) | (val << shift16)) & 0x3fff;
            break;
        case 0x04:
        case 0x05:
            /* Miscellanous Status Register: clearing BIOS_STS clears GBL_RLS
               (Table 86, PDF 183). */
            dev->regs.glbsts &= ~((val << shift16) & 0x001f);
            if ((addr == 0x04) && (val & 0x01))
                dev->regs.pmcntrl &= ~0x0004;
            break;
        case 0x06:
            /* Miscellaneous Enable Register: BIOS_EN (bit 0), TMR_ON_OFF
               (bit 1) runs the PM timer, off by default (Table 87, PDF 183;
               p. 172). */
            if ((val ^ dev->regs.glben) & 0x02) {
                if (val & 0x02) {
                    dev->pmtmr_offset  = acpi_clock_get() - dev->pmtmr_hold;
                    dev->pmtmr_stopped = 0;
                    acpi_timer_update(dev, true);
                } else {
                    dev->pmtmr_hold    = acpi_pm_clock_get(dev);
                    dev->pmtmr_stopped = 1;
                    acpi_timer_update(dev, false);
                }
            }
            dev->regs.glben = (uint16_t) (val & 0x03);
            break;
        case 0x07:
            /* Miscellaneous Control Register: BIOS_RLS and BM_CNTRL are set by
               writing 1, a 0 has no effect; each is cleared through its status
               bit (Table 88, PDF 184). BIOS_RLS sets GBL_STS (an SCI with
               GBL_EN), BM_CNTRL sets BM_STS (an SCI with BM_RLD:
               acpi_update_irq()). */
            dev->regs.glbctl |= (uint16_t) (val & 0x03);
            if (val & 0x01)
                dev->regs.pmsts |= 0x20;
            if (val & 0x02)
                dev->regs.pmsts |= BM_STS;
            acpi_update_irq(dev);
            break;

        default:
            break;
    }
}

void
acpi_sis5582_pmu_event(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    dev->regs.reg_25 |= 0x02;
    if (dev->regs.reg_26 & 0x02)
        smi_raise();
}

static void
acpi_reg_write_sis_5582(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;
    int     shift32;
    int     smi_old;
    uint8_t old;

    addr &= 0x3f;
#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
#endif
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
            /* P_CNT: bits 6-1 read/write (SiS 5582 ACPI 0Ch, p. 162). */
            dev->regs.reg_0c = ((dev->regs.reg_0c & ~(0xff << shift32)) | (val << shift32)) & 0x0000007e;
            acpi_throttle_update(dev, 0);
            break;
        case 0x10:
        case 0x11:
            /* P_LVL2/P_LVL3: writes have no effect. */
            break;
        case 0x12:
            dev->regs.reg_12 = val & 0x01;
            break;
        case 0x13:
            dev->regs.reg_13 = val;
            acpi_gp_timer_update(dev, val != 0x00, val);
            break;
        case 0x14:
        case 0x15:
            dev->regs.reg_14 &= ~((val << shift32) & 0xff9f);
            acpi_update_irq(dev);
            break;
        case 0x16:
        case 0x17:
            smi_old          = acpi_smi_level(dev);
            dev->regs.reg_16 = ((dev->regs.reg_16 & ~(0xff << shift16)) | (val << shift16)) & 0xff1f;
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x18:
        case 0x19:
            dev->regs.reg_18 = ((dev->regs.reg_18 & ~(0xff << shift16)) | (val << shift16)) & 0x07ff;
            break;
        case 0x1a:
        case 0x1b:
            dev->regs.reg_1a = ((dev->regs.reg_1a & ~(0xff << shift16)) | (val << shift16)) & 0x0387;
            break;
        case 0x1c:
        case 0x1d:
            dev->regs.reg_1c = ((dev->regs.reg_1c & ~(0xff << shift16)) | (val << shift16)) & 0x3f7f;
            /* Setting BIOS_RLS also sets GBL_STS and generates SMI. */
            if (dev->regs.reg_1c & 0x0400) {
                dev->regs.pmsts |= 0x20;
                if (dev->regs.pmen & 0x20)
                    acpi_update_irq(dev);
            }
            break;
        case 0x20:
            /* SMI Command Port */
            dev->regs.smi_cmd = val;
            if (val == dev->regs.smi_en_val) {
                dev->regs.reg_25 |= 0x08;
                if (dev->regs.reg_26 & 0x08)
                    smi_raise();
            } else if (val == dev->regs.smi_dis_val) {
                dev->regs.reg_25 |= 0x10;
                if (dev->regs.reg_26 & 0x10)
                    smi_raise();
            }
            break;
        case 0x24:
            dev->regs.reg_24 = val & 0x43;
            break;
        case 0x25:
            dev->regs.reg_25 &= ~(val & 0x1f);
            break;
        case 0x26:
            old = dev->regs.reg_26;
            dev->regs.reg_26 = val & 0x3f;
            if (!(old & 0x04) && (val & 0x04))
                timer_on_auto(&dev->per_timer, 16000000.0);
            else if ((old & 0x04) && !(val & 0x04))
                timer_stop(&dev->per_timer);
            break;
        case 0x28:
            dev->regs.smi_en_val = val;
            break;
        case 0x29:
            dev->regs.smi_dis_val = val;
            break;
        case 0x2a:
            dev->regs.mail_box = val;
            break;
        case 0x2b:
            dev->regs.reg_2b = val & 0x01;
            break;
        default:
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* Setting GBL_RLS also sets BIOS_STS and generates SMI. */
            if ((addr == 0x00) && !(dev->regs.pmsts & 0x20))
                dev->regs.reg_1c &= ~0x0400;
            else if ((addr == 0x04) && (dev->regs.pmcntrl & 0x0004)) {
                /* Beige: write-only, as on the 5595; BIOS_STS with BIOS_EN
                   raises SMI# (SiS 5581/5582 p. 61 and 170 / PDF 61 and 170):
                   acpi_raise_smi() needs a GLBCTL SMI_EN the SiS chips do not
                   have, so it never fired. */
                dev->regs.pmcntrl &= ~0x0004;
                dev->regs.reg_25 |= 0x01;
                if (dev->regs.reg_26 & 0x01)
                    smi_raise();
            }
            break;
    }
}

/* A PMU event enabled in PMU 60h-63h raises SMI# with only SMI_EN set (SiS
   5595 November 1998, p. 121 / PDF 127). PMU_EN, GPE_EN bit 12, gates the
   SCI side, from PMU 80h-83h (p. 141 and 143 / PDF 147 and 149). */
void
acpi_sis5595_pmu_event(void *priv)
{
    acpi_sis5595_smi_raise(priv);
}

/* USB_STS and USB_EN: ACPI 14h and 16h bit 14 on the 5582 (SiS 5581/5582
   p. 163 and 165 / PDF 163 and 165); GPE_STS and GPE_EN bit 30 in the
   December 1997 5595 data sheet (p. 115 and 117 / PDF 115 and 117), bit 8 in
   the November 1998 one (p. 141 and 143 / PDF 147 and 149). */
static uint32_t
acpi_sis_usb_pme_bit(const acpi_t *dev)
{
    switch (dev->vendor) {
        case VEN_SIS_5582:
            return 0x00004000;
        case VEN_SIS_5595_1997:
            return 0x40000000;
        case VEN_SIS_5595:
            return 0x00000100;
        default:
            return 0;
    }
}

/* The USB power-management event: an interrupt or SMI output of the USB
   function sets USB_STS, and with USB_EN set it raises SCI, or SMI# while
   SCI_EN is clear (SiS 5581/5582 p. 47 and 54 / PDF 47 and 54; SiS 5595
   November 1998, p. 26-27 / PDF 32-33). */
void
acpi_sis_usb_event(acpi_t *dev)
{
    uint32_t bit = acpi_sis_usb_pme_bit(dev);

    if (bit == 0)
        return;
    if (dev->vendor == VEN_SIS_5582) {
        dev->regs.reg_14 |= bit;
        if (!(dev->regs.reg_16 & bit))
            return;
    } else {
        dev->regs.gpe_sts |= bit;
        if (!(dev->regs.gpe_en & bit))
            return;
    }

    if (dev->regs.pmcntrl & 0x01)
        acpi_update_irq(dev);
    else if (dev->vendor == VEN_SIS_5582)
        smi_raise();
    else
        acpi_sis5595_smi_raise(dev);
}

/* USB SMI#: with USBSMI_EN (LEG_EN bit 6) set, a rising edge of the OHCI's
   SMI output sets USBSMI_STS (LEG_STS bit 6) and raises SMI#, subject to
   SMI_EN (LEG_EN bit 5) (SiS 5595 November 1998, p. 150-151 /
   PDF 156-157). */
void
acpi_sis5595_usb_smi(void *priv, int level)
{
    acpi_t *dev = (acpi_t *) priv;

    if (level && !dev->usb_smi_level && (dev->regs.leg_en & 0x40)) {
        dev->regs.leg_sts |= 0x40;
        acpi_sis5595_smi_raise(dev);
    }
    dev->usb_smi_level = !!level;
}

/* The OHCI holds its SMI output while an enabled event is pending (OpenHCI
   1.0a s6.5, p. 105 / PDF 119), and the handler clears USBSMI_STS before it
   exits (SiS 5595 November 1998, p. 150 / PDF 156). Clearing USBSMI_STS, or
   setting SMI_EN (LEG_EN bit 5), while the output is still high sets the
   status again and raises SMI#. */
static void
acpi_sis5595_usb_smi_held(acpi_t *dev, uint8_t old_en)
{
    if (!dev->usb_smi_level || !(dev->regs.leg_en & 0x40))
        return;
    if (!(dev->regs.leg_sts & 0x40) || !(old_en & 0x20)) {
        dev->regs.leg_sts |= 0x40;
        acpi_sis5595_smi_raise(dev);
    }
}

/* An SMBus controller interrupt sets SMB_STS whatever SMB_EN says; with
   SMB_EN it raises SCI, or SMI# while SCI_EN is clear (SiS 5595 November
   1998, p. 141 / PDF 147; the December 1997 5595 has no such bit). */
void
acpi_sis5595_smbus_event(void *priv)
{
    acpi_t   *dev = (acpi_t *) priv;
    const int old = acpi_smi_level(dev);

    if (dev->vendor != VEN_SIS_5595)
        return;

    dev->regs.gpe_sts |= 0x00000800;
    acpi_update_irq(dev);
    acpi_smi_edge(dev, old);
}

void
acpi_sis5595_software_smi(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    if (dev->regs.leg_en & 0x01) {
        dev->regs.leg_sts |= 0x01;
        acpi_sis5595_smi_raise(dev);
    }
}

static void
acpi_reg_write_sis_5595(int size, uint16_t addr, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;
    int     shift16;
    int     shift32;
    int     smi_old;
    uint8_t old;
    uint8_t do_smi = 0;

    addr &= 0x3f;
#ifdef ENABLE_ACPI_LOG
    if (size != 1)
        acpi_log("(%i) ACPI Write (%i) %02X: %02X\n", in_smm, size, addr, val);
#endif
    shift16 = (addr & 1) << 3;
    shift32 = (addr & 3) << 3;

    switch (addr) {
        case 0x0c:
        case 0x0d:
        case 0x0e:
        case 0x0f:
            /* P_CTL: bits 4-1 read/write (SiS 5595 ACPI 0Ch, pp. 137-138). */
            dev->regs.reg_0c = ((dev->regs.reg_0c & ~(0xff << shift32)) | (val << shift32)) & 0x0000001e;
            acpi_throttle_update(dev, 0);
            break;
        case 0x10:
        case 0x11:
            /* P_LVL2/P_LVL3: writes have no effect. */
            break;
        case 0x12:
            dev->regs.reg_12 = val & 0x01;
            break;
        case 0x13:
            /* BIOS_RLS (bit 1) is write-only: a 1 sets GBL_STS, an SCI with
               GBL_EN (SiS 5595 FIX_CTL, p. 139 / PDF 145). */
            dev->regs.reg_13 = val & ~0x02;
            if (val & 0x02) {
                dev->regs.pmsts |= 0x20;
                acpi_update_irq(dev);
            }
            break;
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
            if (dev->vendor == VEN_SIS_5595_1997)
                dev->regs.gpe_sts &= ~((val << shift32) & 0xff03ffbf);
            else
                dev->regs.gpe_sts &= ~((val << shift32) & 0xff83ffff);
            acpi_update_irq(dev);
            break;
        case 0x18:
        case 0x19:
        case 0x1a:
        case 0x1b:
            smi_old = acpi_smi_level(dev);
            if (dev->vendor == VEN_SIS_5595_1997)
                dev->regs.gpe_en = ((dev->regs.gpe_en & ~(0xff << shift32)) | (val << shift32));
            else
                dev->regs.gpe_en = ((dev->regs.gpe_en & ~(0xff << shift32)) |
                                   (val << shift32)) & 0xff83ffff;
            acpi_update_irq(dev);
            acpi_smi_edge(dev, smi_old);
            break;
        case 0x1c:
        case 0x1d:
            {
                const uint32_t old = dev->regs.gpe_pin;
                const uint8_t  m   = (addr == 0x1c) ? 0xff : 0x0f;

                dev->regs.gpe_pin = ((dev->regs.gpe_pin & ~(m << shift32)) | ((val & m) << shift32));
                if ((acpi_board_hooks != NULL) && (acpi_board_hooks->gpo_write != NULL))
                    acpi_board_hooks->gpo_write(dev, addr, old, val);
            }
            break;
        case 0x1e:
            dev->regs.gpe_pin = ((dev->regs.gpe_pin & ~(0x03 << shift32)) | ((val & 0x03) << shift32));
            break;
        case 0x1f:
            dev->regs.gp_tmr = val;
            acpi_gp_timer_update(dev, val != 0x00, val);
            break;
        case 0x20:
            dev->regs.gpe_io = ((dev->regs.gpe_io & ~(0x9f << shift32)) | ((val & 0x9f) << shift32));
            break;
        case 0x21:
            dev->regs.gpe_io = ((dev->regs.gpe_io & ~(0x0f << shift32)) | ((val & 0x0f) << shift32));
            break;
        case 0x22:
            dev->regs.gpe_io = ((dev->regs.gpe_io & ~(0x03 << shift32)) | ((val & 0x03) << shift32));
            break;
        case 0x24:
            dev->regs.gpe_pol = ((dev->regs.gpe_pol & ~(0xbf << shift32)) | ((val & 0xbf) << shift32));
            break;
        case 0x25:
            dev->regs.gpe_pol = ((dev->regs.gpe_pol & ~(0x0f << shift32)) | ((val & 0x0f) << shift32));
            break;
        case 0x26:
            dev->regs.gpe_pol = ((dev->regs.gpe_pol & ~(0x03 << shift32)) | ((val & 0x03) << shift32));
            break;
        case 0x27:
            dev->regs.gpe_pol = ((dev->regs.gpe_pol & ~(0x10 << shift32)) | ((val & 0x10) << shift32));
            break;
        case 0x28:
            dev->regs.gpe_mul = ((dev->regs.gpe_mul & ~(0xf9 << shift16)) | ((val & 0xf9) << shift16));
            break;
        case 0x29:
            dev->regs.gpe_mul = ((dev->regs.gpe_mul & ~(0x13 << shift16)) | ((val & 0x13) << shift16));
            break;
        case 0x2a:
        case 0x2b:
            dev->regs.gpe_ctl = ((dev->regs.gpe_ctl & ~(0xff << shift16)) | ((val & 0xff) << shift16));
            break;
        case 0x2c:
        case 0x2d:
            dev->regs.gpe_smi = ((dev->regs.gpe_smi & ~(0xff << shift16)) | ((val & 0xff) << shift16));
            break;
        case 0x2e:
        case 0x2f:
            dev->regs.gpe_rl = ((dev->regs.gpe_rl & ~(0xff << shift16)) | ((val & 0xff) << shift16));
            break;
        case 0x30:
            dev->regs.leg_sts &= ~val;
            acpi_sis5595_usb_smi_held(dev, dev->regs.leg_en);
            break;
        case 0x31:
            old = dev->regs.leg_en;
            dev->regs.leg_en = val;
            acpi_sis5595_usb_smi_held(dev, old);
            if (!(old & 0x04) && (val & 0x04))
                timer_on_auto(&dev->per_timer, 16000000.0);
            else if ((old & 0x04) && !(val & 0x04))
                timer_stop(&dev->per_timer);
            break;
        case 0x32:
            if (dev->vendor == VEN_SIS_5595_1997) {
                /* SMI Command Port */
                dev->regs.smi_cmd = val;
                if (val == dev->regs.smi_en_val) {
                    dev->regs.leg_sts |= 0x08;
                    if (dev->regs.leg_en & 0x08)
                        acpi_sis5595_smi_raise(dev);
                } else if (val == dev->regs.smi_dis_val) {
                    dev->regs.leg_sts |= 0x10;
                    if (dev->regs.leg_en & 0x10)
                        acpi_sis5595_smi_raise(dev);
                }
            }
            break;
        case 0x33:
            dev->regs.tst_ctl = val & 0x01;
            break;
        case 0x34:
            if (dev->vendor == VEN_SIS_5595_1997)
                dev->regs.smi_en_val = val;
            else
                dev->regs.reg_34 = val;
            break;
        case 0x35:
            if (dev->vendor == VEN_SIS_5595_1997)
                dev->regs.smi_dis_val = val;
            else {
                /* SMI Command Port */
                dev->regs.smi_cmd = val;
                dev->regs.leg_sts |= 0x10;
                if (dev->regs.leg_en & 0x10)
                    acpi_sis5595_smi_raise(dev);
            }
            break;
        case 0x36:
            dev->regs.mail_box = val;
            break;
        case 0x38:
            if (dev->vendor == VEN_SIS_5595) {
                dev->regs.index = val;
                smbus_sis5595_write_index(dev->smbus, val);
            }
            break;
        case 0x39:
            if (dev->vendor == VEN_SIS_5595) {
                dev->regs.reg_ff = val & 0x3f;
                smbus_sis5595_write_data(dev->smbus, val);
                if (val & 0x20) {           /* Set GPIO5_STS of GPE_STS */
                    dev->regs.gpe_sts |= 0x00000008;
                    do_smi |= (dev->regs.gpe_en & 0x00000004);
                } else if (val & 0x10) {    /* Set GPIO10_STS of GPE_STS */
                    dev->regs.gpe_sts |= 0x00000004;
                    do_smi |= (dev->regs.gpe_en & 0x00000008);
                } else if (val & 0x08) {    /* Set RI_STS in GPE_STS */
                    dev->regs.gpe_sts |= 0x00000002;
                    do_smi |= (dev->regs.gpe_en & 0x00000002);
                } else if (val & 0x04)      /* Set WAK_STS of PM1_STS */
                    dev->regs.pmsts |= 0x8000;
                else if (val & 0x02) {      /* Set RTC_STS of PM1_STS */
                    dev->regs.pmsts |= 0x0400;
                    do_smi |= (dev->regs.pmen & 0x0400);
                } else if (val & 0x01) {    /* Set PWRBTN_STS of PM1_STS */
                    dev->regs.pmsts |= 0x0100;
                    do_smi |= (dev->regs.pmen & 0x0100);
                }

                if (do_smi)
                    acpi_sis5595_smi_raise(dev);
            }
            break;
        default:
            acpi_reg_write_common_regs(size, addr, val, priv);
            /* Setting GBL_RLS also sets BIOS_STS and generates SMI. */
            if ((addr == 0x04) && (dev->regs.pmcntrl & 0x0004)) {
                /* Beige: GBL_RLS is write-only (SiS 5595 p. 137 / PDF 143):
                   stored, every later PM1_CNT write raised BIOS_STS again. */
                dev->regs.pmcntrl &= ~0x0004;
                dev->regs.leg_sts |= 0x01;
                if (dev->regs.leg_en & 0x01)
                    acpi_sis5595_smi_raise(dev);
            }
            break;
    }
}

static uint32_t
acpi_reg_read_common(int size, uint16_t addr, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;
    uint8_t ret = 0xff;

    switch (dev->vendor) {
        case VEN_ALI:
            ret = acpi_reg_read_ali(size, addr, priv);
            break;
        case VEN_VIA:
            ret = acpi_reg_read_via(size, addr, priv);
            break;
        case VEN_VIA_596B:
            ret = acpi_reg_read_via_596b(size, addr, priv);
            break;
        case VEN_INTEL:
            ret = acpi_reg_read_intel(size, addr, priv);
            break;
        case VEN_INTEL_ICH2:
            ret = acpi_reg_read_ich2(size, addr, priv);
            break;
        case VEN_SMC:
            ret = acpi_reg_read_smc(size, addr, priv);
            break;
        case VEN_SIS_5582:
            ret = acpi_reg_read_sis_5582(size, addr, priv);
            break;
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            ret = acpi_reg_read_sis_5595(size, addr, priv);
            break;
    }

    return ret;
}

static void
acpi_reg_write_common(int size, uint16_t addr, uint8_t val, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;

    switch (dev->vendor) {
        case VEN_ALI:
            acpi_reg_write_ali(size, addr, val, priv);
            break;
        case VEN_VIA:
            acpi_reg_write_via(size, addr, val, priv);
            break;
        case VEN_VIA_596B:
            acpi_reg_write_via_596b(size, addr, val, priv);
            break;
        case VEN_INTEL:
            acpi_reg_write_intel(size, addr, val, priv);
            break;
        case VEN_INTEL_ICH2:
            acpi_reg_write_ich2(size, addr, val, priv);
            break;
        case VEN_SMC:
            acpi_reg_write_smc(size, addr, val, priv);
            break;
        case VEN_SIS_5582:
            acpi_reg_write_sis_5582(size, addr, val, priv);
            break;
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            acpi_reg_write_sis_5595(size, addr, val, priv);
            break;
    }
}

static uint32_t
acpi_aux_reg_read_common(int size, uint16_t addr, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;
    uint8_t ret = 0xff;

    if (dev->vendor == VEN_SMC)
        ret = acpi_aux_reg_read_smc(size, addr, priv);

    return ret;
}

static void
acpi_aux_reg_write_common(int size, uint16_t addr, uint8_t val, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;

    if (dev->vendor == VEN_SMC)
        acpi_aux_reg_write_smc(size, addr, val, priv);
}

static void
acpi_latch_pmtmr(acpi_t *dev)
{
#ifdef USE_DYNAREC
    /* The compiled block's cycles so far reach the TSC only through
       update_tsc(): before the read, as RDTSC does. */
    if (cpu_use_dynarec)
        update_tsc();
#endif
    dev->pmtmr_latch = acpi_timer_get(dev);

    /* On real hardware, reading the timer takes longer than one of its ticks, so
       two reads never return the same value, which Windows Vista and 7 rely on to
       avoid a division by zero. Charge the read one tick, rather than returning the
       value plus one when it has not changed: that made the timer go backwards, on
       a third read within the same tick. */
    cycles -= acpi_pmtmr_read_cycles;
}

static uint32_t
acpi_reg_readl(uint16_t addr, void *priv)
{
    acpi_t *       dev = (acpi_t *) priv;
    const uint16_t reg = addr - dev->io_base;

    uint32_t       ret = 0x00000000;

    if ((reg >= 0x0008) && (reg <= 0x000b))
        acpi_latch_pmtmr(dev);

    ret = acpi_reg_read_common(4, addr, priv);
    ret |= (acpi_reg_read_common(4, addr + 1, priv) << 8);
    ret |= (acpi_reg_read_common(4, addr + 2, priv) << 16);
    ret |= (acpi_reg_read_common(4, addr + 3, priv) << 24);

    acpi_log("ACPI: Read L %08X from %04X\n", ret, addr);

    return ret;
}

static uint16_t
acpi_reg_readw(uint16_t addr, void *priv)
{
    acpi_t *       dev = (acpi_t *) priv;
    const uint16_t reg = addr - dev->io_base;

    uint16_t       ret = 0x0000;

    if ((reg >= 0x0008) && (reg <= 0x000b))
        acpi_latch_pmtmr(dev);

    ret = acpi_reg_read_common(2, addr, priv);
    ret |= (acpi_reg_read_common(2, addr + 1, priv) << 8);

    acpi_log("ACPI: Read W %08X from %04X\n", ret, addr);

    return ret;
}

static uint8_t
acpi_reg_read(uint16_t addr, void *priv)
{
    acpi_t *       dev = (acpi_t *) priv;
    const uint16_t reg = addr - dev->io_base;

    uint8_t        ret = 0x00;

    if ((reg >= 0x0008) && (reg <= 0x000b))
        acpi_latch_pmtmr(dev);

    ret = acpi_reg_read_common(1, addr, priv);

    acpi_log("ACPI: Read B %02X from %04X\n", ret, addr);

    return ret;
}

static uint32_t
acpi_aux_reg_readl(uint16_t addr, void *priv)
{
    uint32_t ret = 0x00000000;

    ret = acpi_aux_reg_read_common(4, addr, priv);
    ret |= (acpi_aux_reg_read_common(4, addr + 1, priv) << 8);
    ret |= (acpi_aux_reg_read_common(4, addr + 2, priv) << 16);
    ret |= (acpi_aux_reg_read_common(4, addr + 3, priv) << 24);

    acpi_log("ACPI: Read Aux L %08X from %04X\n", ret, addr);

    return ret;
}

static uint16_t
acpi_aux_reg_readw(uint16_t addr, void *priv)
{
    uint16_t ret = 0x0000;

    ret = acpi_aux_reg_read_common(2, addr, priv);
    ret |= (acpi_aux_reg_read_common(2, addr + 1, priv) << 8);

    acpi_log("ACPI: Read Aux W %04X from %04X\n", ret, addr);

    return ret;
}

static uint8_t
acpi_aux_reg_read(uint16_t addr, void *priv)
{
    uint8_t ret = 0x00;

    ret = acpi_aux_reg_read_common(1, addr, priv);

    acpi_log("ACPI: Read Aux B %02X from %04X\n", ret, addr);

    return ret;
}

static void
acpi_reg_writel(uint16_t addr, uint32_t val, void *priv)
{
    acpi_log("ACPI: Write L %08X to %04X\n", val, addr);

    acpi_reg_write_common(4, addr, val & 0xff, priv);
    acpi_reg_write_common(4, addr + 1, (val >> 8) & 0xff, priv);
    acpi_reg_write_common(4, addr + 2, (val >> 16) & 0xff, priv);
    acpi_reg_write_common(4, addr + 3, (val >> 24) & 0xff, priv);
}

static void
acpi_reg_writew(uint16_t addr, uint16_t val, void *priv)
{
    acpi_log("ACPI: Write W %04X to %04X\n", val, addr);

    acpi_reg_write_common(2, addr, val & 0xff, priv);
    acpi_reg_write_common(2, addr + 1, (val >> 8) & 0xff, priv);
}

static void
acpi_reg_write(uint16_t addr, uint8_t val, void *priv)
{
    acpi_log("ACPI: Write B %02X to %04X\n", val, addr);

    acpi_reg_write_common(1, addr, val, priv);
}

static void
acpi_aux_reg_writel(uint16_t addr, uint32_t val, void *priv)
{
    acpi_log("ACPI: Write Aux L %08X to %04X\n", val, addr);

    acpi_aux_reg_write_common(4, addr, val & 0xff, priv);
    acpi_aux_reg_write_common(4, addr + 1, (val >> 8) & 0xff, priv);
    acpi_aux_reg_write_common(4, addr + 2, (val >> 16) & 0xff, priv);
    acpi_aux_reg_write_common(4, addr + 3, (val >> 24) & 0xff, priv);
}

static void
acpi_aux_reg_writew(uint16_t addr, uint16_t val, void *priv)
{
    acpi_log("ACPI: Write Aux W %04X to %04X\n", val, addr);

    acpi_aux_reg_write_common(2, addr, val & 0xff, priv);
    acpi_aux_reg_write_common(2, addr + 1, (val >> 8) & 0xff, priv);
}

static void
acpi_aux_reg_write(uint16_t addr, uint8_t val, void *priv)
{
    acpi_log("ACPI: Write Aux B %02X to %04X\n", val, addr);

    acpi_aux_reg_write_common(1, addr, val, priv);
}

void
acpi_update_io_mapping(acpi_t *dev, uint32_t base, int chipset_en)
{
    int size;

    switch (dev->vendor) {
        default:
        case VEN_ALI:
        case VEN_INTEL:
        case VEN_SIS_5582:
        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            size = 0x040;
            break;
        case VEN_SMC:
            size = 0x010;
            break;
        case VEN_VIA:
            size = 0x100;
            break;
        case VEN_VIA_596B:
        case VEN_INTEL_ICH2:
            size = 0x080;
            break;
    }

    acpi_log("ACPI: Update I/O %04X to %04X (%sabled)\n", dev->io_base, base, chipset_en ? "en" : "dis");

    if (dev->io_base != 0x0000) {
        io_removehandler(dev->io_base, size,
                         acpi_reg_read, acpi_reg_readw, acpi_reg_readl,
                         acpi_reg_write, acpi_reg_writew, acpi_reg_writel, dev);
    }

    dev->io_base = base;

    if (chipset_en && (dev->io_base != 0x0000)) {
        io_sethandler(dev->io_base, size,
                      acpi_reg_read, acpi_reg_readw, acpi_reg_readl,
                      acpi_reg_write, acpi_reg_writew, acpi_reg_writel, dev);
    }
}

void
acpi_update_aux_io_mapping(acpi_t *dev, uint32_t base, int chipset_en)
{
    int size;

    switch (dev->vendor) {
        case VEN_SMC:
            size = 0x008;
            break;
        default:
            size = 0x000;
            break;
    }

    acpi_log("ACPI: Update Aux I/O %04X to %04X (%sabled)\n", dev->aux_io_base, base, chipset_en ? "en" : "dis");

    if (dev->aux_io_base != 0x0000) {
        io_removehandler(dev->aux_io_base, size,
                         acpi_aux_reg_read, acpi_aux_reg_readw, acpi_aux_reg_readl,
                         acpi_aux_reg_write, acpi_aux_reg_writew, acpi_aux_reg_writel, dev);
    }

    dev->aux_io_base = base;

    if (chipset_en && (dev->aux_io_base != 0x0000)) {
        io_sethandler(dev->aux_io_base, size,
                      acpi_aux_reg_read, acpi_aux_reg_readw, acpi_aux_reg_readl,
                      acpi_aux_reg_write, acpi_aux_reg_writew, acpi_aux_reg_writel, dev);
    }
}

static void
acpi_timer_resume(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    dev->regs.pmsts |= 0x8000;

    /* Nasty workaround for ASUS P2B-LS and potentially others, where the PMCNTRL
       SMI trap handler clears the resume bit before returning control to the OS. */
    if (in_smm)
        timer_set_delay_u64(&dev->resume_timer, 50 * TIMER_USEC);
}

void
acpi_init_gporeg(acpi_t *dev, uint8_t val0, uint8_t val1, uint8_t val2, uint8_t val3)
{
    dev->regs.gporeg[0] = dev->gporeg_default[0] = val0;
    dev->regs.gporeg[1] = dev->gporeg_default[1] = val1;
    dev->regs.gporeg[2] = dev->gporeg_default[2] = val2;
    dev->regs.gporeg[3] = dev->gporeg_default[3] = val3;
    acpi_log("acpi_init_gporeg(): %02X %02X %02X %02X\n", dev->regs.gporeg[0], dev->regs.gporeg[1], dev->regs.gporeg[2], dev->regs.gporeg[3]);
}

void
acpi_set_timer32(acpi_t *dev, uint8_t timer32)
{
    dev->regs.timer32 = timer32;
    /* The top bit moves: re-aim the TMR_STS timer. */
    if (timer_is_enabled(&dev->timer))
        acpi_timer_update(dev, true);
}

/* VIA: Rx41 bit 6, ACPI Timer Reset, holds the PM timer at 0 while set
   (VT82C586B p. 41 / PDF 47; VT82C686A p. 83 / PDF 89). */
void
acpi_pm_timer_hold(acpi_t *dev, int hold)
{
    if (dev == NULL)
        return;

    if (hold) {
        dev->pmtmr_hold    = 0;
        dev->pmtmr_stopped = 1;
        acpi_timer_update(dev, false);
    } else if (dev->pmtmr_stopped) {
        dev->pmtmr_offset  = acpi_clock_get() - dev->pmtmr_hold;
        dev->pmtmr_stopped = 0;
        acpi_timer_update(dev, true);
    }
}

/* ALi: the M7101 of the M1543C, whose GPE registers differ from the M1543's
   (M1543 PDF 119-121). */
void
acpi_set_ali_m1543c(acpi_t *dev, int m1543c)
{
    dev->ali_m1543c = !!m1543c;
}

/* VIA: the VT82C686A (1) or VT82C686B (2) behind the VT82C596B's block.
   Set once, after the reset at init: its reset values follow. */
void
acpi_set_via_686(acpi_t *dev, int model)
{
    dev->via_686 = model;
    if (model) {
        dev->regs.pmen &= ~PWRBTN_EN;
        dev->regs.gpo_val &= 0x03ffffff;
    }
}

void
acpi_set_piix4_ab(acpi_t *dev, int ab)
{
    dev->piix4_ab = ab;
}

/* The VIA Primary Interrupt Channel register (PCI Rx45-44), the IRQs that
   set PIRSM_STS (acpi_irq_resume()). */
void
acpi_set_via_pri_irq(acpi_t *dev, uint16_t irqs)
{
    dev->via_pri_irq = irqs;
}

void
acpi_set_slot(acpi_t *dev, int slot)
{
    dev->slot = slot;
}

void
acpi_set_irq_mode(acpi_t *dev, int irq_mode)
{
    dev->irq_mode = irq_mode;
}

void
acpi_set_irq_pin(acpi_t *dev, int irq_pin)
{
    dev->irq_pin = irq_pin;
}

void
acpi_set_irq_line(acpi_t *dev, int irq_line)
{
    dev->irq_line = irq_line;
}

void
acpi_set_mirq_is_level(acpi_t *dev, int mirq_is_level)
{
    dev->mirq_is_level = mirq_is_level;
}

void
acpi_set_usb_sts_w1c(acpi_t *dev, int w1c)
{
    dev->usb_sts_w1c = w1c;
}

void
acpi_set_gpireg2_default(acpi_t *dev, uint8_t gpireg2_default)
{
    dev->gpireg2_default = gpireg2_default;
    dev->regs.gpireg[2]  = dev->gpireg2_default;
}

void
acpi_set_nvr(acpi_t *dev, nvr_t *nvr)
{
    dev->nvr = nvr;
}

void
acpi_set_trap_update(acpi_t *dev, void (*update)(void *priv), void *priv)
{
    dev->trap_update = update;
    dev->trap_priv   = priv;
}

void
acpi_set_sci_hook(acpi_t *dev, void (*hook)(void *priv, int set), void *priv)
{
    dev->sci_hook      = hook;
    dev->sci_hook_priv = priv;
}

uint8_t
acpi_ali_soft_smi_status_read(acpi_t *dev)
{
    return dev->regs.ali_soft_smi;
}

void
acpi_ali_soft_smi_status_write(acpi_t *dev, uint8_t soft_smi)
{
    dev->regs.ali_soft_smi = soft_smi;
}

void
acpi_set_event_hook(acpi_t *dev, int (*hook)(void *priv, int event), void *priv)
{
    dev->event_hook      = hook;
    dev->event_hook_priv = priv;
}

/* Beige: a wake event (the power button, a GPE) unpauses a machine paused
   while it sleeps (pause_on_sleep); the event itself wakes it. */
static void
acpi_sleep_unpause(void)
{
    if (atomic_load(&acpi_sleep_pause) == ACPI_SLEEP_PAUSED)
        runctl_resume(RUN_PAUSE_SLEEP);
}

void
acpi_pwrbut_press(void)
{
    acpi_pwrbut_pressed = 1;
    acpi_sleep_unpause();
}

static void
acpi_power_button(UNUSED(void *priv))
{
    acpi_pwrbut_press();
}

void
acpi_pwrbut_hold(void)
{
    acpi_pwrbut_hold_req = 1;
    acpi_sleep_unpause();
}

/* Beige: a press of the power button. It always sets PWRBTN_STS; PWRBTN_EN
   only decides whether it raises SCI (ACPI 1.0 Table 4-9), or SMI# in legacy
   mode (acpi_legacy_pending()). While the machine sleeps a press wakes it,
   whatever PWRBTN_EN says (ACPI 1.0 4.7.2.2.1.1, p. 4-48; PIIX4 7.2.2,
   p. 138: "The PWRBTN# signal is always enabled to generate resume
   events"). */
static void
acpi_pwrbtn_press(acpi_t *dev)
{
    if (dev->event_hook != NULL)
        dev->event_hook(dev->event_hook_priv, ACPI_HOOK_PWRBTN);

    if (dev->sleeping) {
        dev->regs.pmsts |= PWRBTN_STS;
        dev->wake_pending = 1;
    } else
        acpi_pm1_event(dev, PWRBTN_STS);
}

/* Beige: the power button held for four seconds: the hardware clears
   PWRBTN_STS and goes to soft off whatever software does (ACPI 1.0
   4.7.2.2.1.3, p. 4-49). The PIIX4 always does this (PIIX4 7.2.1, p. 137,
   and specification update 9, p. 41) and sets PWRBTNOR_STS; the VT82C586B
   sets PBOR_STS (p. 46 / PDF 52), the VT82C596B bit 11 (PWR_STS, "set by
   abnormal power off", p. 70 / PDF 76). The M7101 has it turned off by
   B4h bit 2, the SiS 5595 on with ACPI 13h bit 5 (SiS 5595 p. 25 / PDF
   31). The state no one sees: soft off ends Beige. */
static int
acpi_pwrbtn_override(acpi_t *dev)
{
    if ((dev->event_hook != NULL) && !dev->event_hook(dev->event_hook_priv, ACPI_HOOK_OVERRIDE))
        return 0;
    if (((dev->vendor == VEN_SIS_5595_1997) || (dev->vendor == VEN_SIS_5595)) &&
        !(dev->regs.reg_13 & 0x20))
        return 0;
    /* The SMC's PWRBTNOR_EN, PM1_CNTRL2 bit 1 (FDC37C93xAPM Tables 73 and
       77, PDF 161). */
    if ((dev->vendor == VEN_SMC) && !(dev->regs.pmcntrl & 0x0200))
        return 0;

    dev->regs.pmsts &= ~PWRBTN_STS;
    if ((dev->vendor == VEN_INTEL) || (dev->vendor == VEN_INTEL_ICH2) ||
        (dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B) || (dev->vendor == VEN_SMC))
        dev->regs.pmsts |= PWRBTNOR_STS;
    acpi_update_irq(dev);

    pclog("ACPI: power button override, soft off\n");
    plat_power_off();
    return 1;
}

/* The M7101's IRQ resume status, set while sleeping by an asserted IRQ: on
   the M1543C GPE1 bits 15-8, one per group: IRQ0; 1/12; 3/4; 5/6; 7/9;
   10/11; 13; 14/15; on the M1543 bit 10 for IRQ 0 and bit 11 for IRQ 1,
   3-7 and 9-15 (M1543 p. 121; as upstream 86Box PR 8985). Not from Suspend
   to RAM, where the IRQ logic is off. */
static void
acpi_ali_irq_resume(acpi_t *dev)
{
    static const uint16_t groups[8] = { 0x0001, 0x1002, 0x0018, 0x0060, 0x0280, 0x0c00, 0x2000, 0xc000 };
    const uint16_t        irr       = pic.irr | (pic2.irr << 8);

    if (!dev->ali_m1543c) {
        if (irr & 0x0001)
            dev->regs.gpsts1 |= 0x0400;
        if (irr & 0xfefa)
            dev->regs.gpsts1 |= 0x0800;
        return;
    }

    for (int i = 0; i < 8; i++) {
        if (irr & groups[i])
            dev->regs.gpsts1 |= (0x0100 << i);
    }
}

void
acpi_pwrbtn_timer(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    timer_on_auto(&dev->pwrbtn_timer, 16. * 1000.);
    if (atomic_exchange(&acpi_pwrbut_hold_req, 0) && !dev->pwrbtn_held) {
        acpi_pwrbut_pressed = 0;
        dev->pwrbtn_held    = 1;
        acpi_pwrbtn_press(dev);
    } else if (acpi_pwrbut_pressed) {
        acpi_pwrbut_pressed = 0;
        acpi_pwrbtn_press(dev);
    }
    if (dev->pwrbtn_held) {
        dev->pwrbtn_held += 16;
        if (dev->pwrbtn_held >= ACPI_PWRBTN_OVERRIDE_MS) {
            if (acpi_pwrbtn_override(dev) || (dev->pwrbtn_held >= ACPI_PWRBTN_HOLD_MS))
                dev->pwrbtn_held = 0;
        }
    }
    /* RTC_STS is set from the PIC's IRQ 8 handling (pic.c), where raising
       SCI would re-enter the PIC: raise it here instead. */
    if (acpi_rtc_status != dev->rtc_sts_seen) {
        const int old = acpi_smi_level(dev);

        dev->rtc_sts_seen = acpi_rtc_status;
        acpi_update_irq(dev);
        acpi_smi_edge(dev, old);
    }
    if (dev->sleeping && !(dev->sleep_flags & SUS_NVR) && (dev->vendor == VEN_ALI))
        acpi_ali_irq_resume(dev);
    if (dev->sleeping && acpi_wake_source(dev))
        dev->wake_pending = 1;
}

/* Beige: leaves the sleeping state. WAK_STS is set and the system goes back
   to work (ACPI 1.0 4.7.2.3, p. 4-51); from the states that lost the CPU's
   context it starts at the reset vector, the BIOS's resume path, with the
   PCI bus reset as the state's suspend_types[] entry says. The power
   management registers are in the resume well and keep their values. */
static void
acpi_wake_now(acpi_t *dev)
{
    const int sus_typ = dev->sleep_flags;

    dev->sleeping     = 0;
    dev->wake_pending = 0;
    acpi_sleeping     = 0;
    acpi_sleep_pause_clear();

    /* Soft off (S5) left the machine without power but for the resume well:
       waking is a power-on. A reset of the devices alone is not one -- the
       CUSL2-C's BIOS took the warm path from what DOS left and ran into
       0000:0010 -- so the whole machine is made again (the run loop's hard
       reset), and the BIOS boots as from the power button. */
    if (sus_typ & SUS_SOFT_OFF) {
        pclog("ACPI: woke from soft off (SLP_TYP %i): power-on\n", dev->sleep_typ);
        pc_reset_hard();
        return;
    }

    if (sus_typ & SUS_RESET_PCI) {
        const acpi_regs_t regs    = dev->regs;
        const int         rtc_sts = acpi_rtc_status;

        /* DMA is part of the southbridge so it responds to PCI reset. */
        dma_reset();
        dma_set_at(1);

        /* The AGP slot shares the bus RST# signal. */
        acpi_wake_resetting = sus_typ;
        device_reset_all(DEVICE_PCI | DEVICE_AGP);
        /* Suspend to RAM (SUS_NVR) removes main power: the ISA/LPC devices
           (the Super I/O's floppy controller, serial and parallel ports,
           ISA cards) come back from reset too; the RTC is battery-backed
           and keeps its state (an RTC alarm wake still shows its AF). */
        if (sus_typ & SUS_NVR)
            device_reset_all_but(DEVICE_ISA | DEVICE_ISA16, &nvr_at_device);
        acpi_wake_resetting = 0;
        const acpi_regs_t rst = dev->regs;
        dev->regs       = regs;
        acpi_rtc_status = rtc_sts;
        /* Beige: the ICH/ICH2's SMI_EN, SMI_STS, MON_SMI, DEVACT_STS,
           DEVTRAP_EN, PROC_CNT and bits 7:0 of PM1_STS/PM1_EN/PM1_CNT are in
           the core well (290655 8.8.3, 290687 9.8.3: "Power Well: Core"),
           which S3 powers off: they come back at their defaults. Kept, the
           SLP_SMI_EN/SLP_SMI_STS of an Award BIOS's sleep trap (3IWM-E)
           raised an SMI# early in the resume path, before the BIOS had put
           its SMBASE relocation code at 38000h, and the machine ran zeros in
           SMM for good. */
        if ((dev->vendor == VEN_INTEL_ICH2) && (sus_typ & SUS_NVR)) {
            dev->regs.glbctl  = rst.glbctl;
            dev->regs.glbsts  = rst.glbsts;
            dev->regs.mon_smi = rst.mon_smi;
            dev->regs.devsts  = rst.devsts;
            dev->regs.devctl  = rst.devctl;
            dev->regs.pcntrl  = rst.pcntrl;
            dev->regs.pmsts   = (dev->regs.pmsts & 0xff00) | (rst.pmsts & 0x00ff);
            dev->regs.pmen    = (dev->regs.pmen & 0xff00) | (rst.pmen & 0x00ff);
            dev->regs.pmcntrl = (dev->regs.pmcntrl & 0xff00) | (rst.pmcntrl & 0x00ff);
        }
        /* The ICH2's TCO timer comes back counting from its reset value
           (core well), whatever the registers say it was doing. */
        if (dev->vendor == VEN_INTEL_ICH2) {
            dev->ich_tco_count = dev->regs.tco[0x01] & 0x3f;
            acpi_ich_tco_start(dev);
        }
    }

    /* The VIA's INSMI (Global Control bit 8, 0 at reset; VT82C686B p. 95):
       the BIOS sleeps from inside its PM1_CNT trap handler, and the wake's
       reset ends that SMI without the handler's write of INSMI. Kept set, it
       held off the first SMI after the wake (with SMIIG set), the one the
       CUV4X-LS's resume code raises to relocate SMBASE; its next SMI then ran
       the default handler at 38000h, which the code had already restored to
       what the OS left there. */
    if ((sus_typ & SUS_RESET_CPU) && ((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B))) {
        dev->regs.smi_active = 0;
        dev->smi_held        = 0;
    }

    if (sus_typ & SUS_RESET_CPU)
        cpu_alt_reset = 0;

    if (sus_typ & SUS_RESET_PCI) {
        pci_reset();

        mem_a20_alt = 0;
        mem_a20_recalc();
    }

    if (sus_typ & (SUS_RESET_CPU | SUS_RESET_CACHE))
        flushmmucache();

    if (sus_typ & SUS_RESET_CPU)
        resetx86();

    pclog("ACPI: woke from SLP_TYP %i (PM1 status %04X)\n", dev->sleep_typ,
          dev->regs.pmsts | (acpi_rtc_status ? RTC_STS : 0));

    dev->regs.pmsts |= WAK_STS;
    /* Nasty workaround for ASUS P2B-LS and potentially others, where the
       PMCNTRL SMI trap handler clears the resume bit before returning control
       to the OS: set it again once out of SMM (acpi_timer_resume()). */
    if (in_smm)
        timer_set_delay_u64(&dev->resume_timer, 50 * TIMER_USEC);

    acpi_update_irq(dev);
    acpi_smi_edge(dev, 0);
}

void
acpi_sleep_run(int32_t cycs)
{
    acpi_t        *dev = acpi_active;
    const uint64_t end = tsc + (uint64_t) ((cycs > 0) ? cycs : 0);

    /* Running again after the pause_on_sleep pause means the user resumed the
       emulator: wake the machine, unless a power button press is on its way
       to do it. */
    if ((dev != NULL) && dev->sleeping && (atomic_load(&acpi_sleep_pause) == ACPI_SLEEP_PAUSED)) {
        atomic_store(&acpi_sleep_pause, 0);
        if (!atomic_load(&acpi_pwrbut_pressed) && !atomic_load(&acpi_pwrbut_hold_req))
            dev->wake_pending = 1;
    }

    /* The CPU is stopped: time passes for the timers alone. */
    while ((dev != NULL) && dev->sleeping) {
        if (dev->wake_pending) {
            acpi_wake_now(dev);
            return;
        }
        if (TIMER_VAL_LESS_THAN_VAL(timer_target, end)) {
            if (!TIMER_VAL_LESS_THAN_VAL(timer_target, tsc))
                tsc = timer_target;
            timer_process();
        } else {
            tsc = end;
            break;
        }
    }

    if ((dev == NULL) || !dev->sleeping)
        acpi_sleeping = 0;
}

int
acpi_wake(void)
{
    acpi_t *dev = acpi_active;

    if ((dev == NULL) || !dev->sleeping)
        return 0;

    acpi_pwrbtn_press(dev);
    return 1;
}

int
acpi_sleep_state(void)
{
    const acpi_t *dev = acpi_active;

    return ((dev != NULL) && dev->sleeping) ? (dev->sleep_typ + 1) : 0;
}

/* An interrupt request while the machine sleeps (pic.c); lines is the set of
   IRQ inputs being raised and unmasked those of them the 8259s let through to
   the processor. In Power On Suspend (not Suspend to RAM, where the IRQ logic
   has no power), on VIA an IRQ enabled in the Primary Interrupt Channel
   register (PCI Rx45-44) sets PIRSM_STS (GLBSTS bit 7); PIRSM_EN (GLBEN bit 7)
   resumes the system on it, then raises SMI# (VT82C596B p. 74 / PDF 80;
   VT82C686A p. 95 / PDF 101). The VT82C586B datasheet has GLBEN bit 7
   reserved, but the AOpen AX59Pro ACPI _PTS sets it for S1 (after clearing
   the Primary Activity Detect Status); GPIO_DIR (I/O 40h) bit 5 turns
   interrupt resume from Power On Suspend off (VT82C586B p. 53 / PDF 59).
   Beige: the PIIX4's IRQ_RSM and the M7101's GPE1 IRQ resume bits are
   sampled from the 8259s' request registers instead (acpi_wake_source(),
   acpi_ali_irq_resume()). */
void
acpi_irq_resume(uint16_t lines, UNUSED(uint16_t unmasked))
{
    acpi_t *dev = acpi_active;

    if ((dev == NULL) || !dev->sleeping || (dev->sleep_flags & SUS_NVR))
        return;

    switch (dev->vendor) {
        case VEN_VIA:
        case VEN_VIA_596B:
            if (((dev->vendor == VEN_VIA) && (dev->regs.gpio_dir & 0x20)) || !(lines & dev->via_pri_irq))
                return;
            dev->regs.glbsts |= 0x0080;
            if (dev->regs.glben & 0x0080)
                dev->wake_pending = 1;
            break;
        default:
            break;
    }
}

/* Beige: an event on one of the chip's general-purpose inputs: its status
   bit is set, and SCI, SMI# or a wake follows as the enables say. */
void
acpi_gpe_event(int source)
{
    acpi_t  *dev = acpi_active;
    uint32_t bit;
    int      old;

    if (dev == NULL)
        return;

    /* Beige: the ALi M7101 also counts the ring as a standby-monitored event. */
    if ((source == ACPI_GPE_RI) && (dev->event_hook != NULL))
        dev->event_hook(dev->event_hook_priv, ACPI_HOOK_RING);

    if ((source == ACPI_GPE_USB) &&
        ((dev->vendor == VEN_SIS_5582) || (dev->vendor == VEN_SIS_5595_1997) || (dev->vendor == VEN_SIS_5595))) {
        acpi_sis_usb_event(dev);
        if (dev->sleeping && acpi_wake_source(dev)) {
            dev->wake_pending = 1;
            acpi_sleep_unpause();
        }
        return;
    }

    bit = acpi_gpe_bit(dev, source);
    if (bit == 0)
        return;

    old = acpi_smi_level(dev);
    if (dev->vendor == VEN_SIS_5582)
        dev->regs.reg_14 |= bit;
    else if ((dev->vendor == VEN_SIS_5595_1997) || (dev->vendor == VEN_SIS_5595))
        dev->regs.gpe_sts |= bit;
    else
        dev->regs.gpsts |= bit;

    if (dev->sleeping) {
        if (acpi_wake_source(dev)) {
            dev->wake_pending = 1;
            acpi_sleep_unpause();
        }
        return;
    }

    acpi_update_irq(dev);
    acpi_smi_edge(dev, old);
}

/* Beige: a remote wakeup on the southbridge's own USB ports. */
static void
acpi_usb_wake(void)
{
    acpi_gpe_event(ACPI_GPE_USB);
}

static const char *acpi_gpe_names[ACPI_GPE_MAX] = { "ring", "usb", "lid", "thermal", "gpi" };

/* Beige: "acpi tables": the BIOS's ACPI tables as an operating system
   finds them -- the RSDP in the EBDA's first kilobyte or E0000h-FFFFFh
   (ACPI 1.0 5.2.4.1), the RSDT's entries -- decoded into the log (FADT
   fields and flags, MADT entries, the DSDT's sleep objects and Processor
   objects), the table list into out. What a board's BIOS gives (or lacks,
   as a MADT) without booting anything. */
static uint32_t
acpi_tables_sum(uint32_t addr, uint32_t len)
{
    uint8_t sum = 0;

    for (uint32_t i = 0; i < len; i++)
        sum += mem_readb_phys(addr + i);
    return sum;
}

static int
acpi_tables_report(char *out, int out_len)
{
    static const char *fadt_flags[] = { "WBINVD", "WBINVD_FLUSH", "PROC_C1", "P_LVL2_UP", "PWR_BUTTON",
                                        "SLP_BUTTON", "FIX_RTC", "RTC_S4", "TMR_VAL_EXT", "DCK_CAP" };
    const uint32_t ebda = ((uint32_t) mem_readw_phys(0x040e)) << 4;
    uint32_t       rsdp = 0;
    uint32_t       rsdt;
    uint32_t       rsdt_len;
    int            pos;

    for (int r = 0; (r < 2) && !rsdp; r++) {
        const uint32_t base = r ? 0xe0000 : ebda;
        const uint32_t len  = r ? 0x20000 : 1024;

        if (!r && ((ebda < 0x400) || (ebda >= 0xa0000)))
            continue;
        for (uint32_t a = base; a < (base + len); a += 16) {
            if ((mem_readl_phys(a) == 0x20445352) && (mem_readl_phys(a + 4) == 0x20525450) &&
                (acpi_tables_sum(a, 20) == 0)) {
                rsdp = a;
                break;
            }
        }
    }
    if (!rsdp) {
        snprintf(out, out_len, "no RSDP: the BIOS has built no ACPI tables (yet)");
        return 1;
    }
    rsdt     = mem_readl_phys(rsdp + 16);
    rsdt_len = mem_readl_phys(rsdt + 4);
    pclog("ACPI tables: RSDP at %05X, revision %u, RSDT at %08X (%u bytes, checksum %s)\n", rsdp,
          mem_readb_phys(rsdp + 15), rsdt, rsdt_len, acpi_tables_sum(rsdt, rsdt_len) ? "BAD" : "ok");
    pos = snprintf(out, out_len, "RSDP %05X RSDT %08X:", rsdp, rsdt);
    if ((mem_readl_phys(rsdt) != 0x54445352) || (rsdt_len < 36) || (rsdt_len > 1024))
        return 1;
    for (uint32_t i = 36; (i + 4) <= rsdt_len; i += 4) {
        const uint32_t t   = mem_readl_phys(rsdt + i);
        const uint32_t len = mem_readl_phys(t + 4);
        char           sig[5];

        for (int k = 0; k < 4; k++) {
            const uint8_t c = mem_readb_phys(t + k);

            sig[k] = ((c >= 0x20) && (c < 0x7f)) ? (char) c : '?';
        }
        sig[4] = 0;
        if ((pos > 0) && (pos < out_len))
            pos += snprintf(out + pos, out_len - pos, " %s %08X", sig, t);
        pclog("ACPI tables: %s at %08X, %u bytes, revision %u, checksum %s\n", sig, t, len, mem_readb_phys(t + 8),
              ((len < 36) || (len > 0x100000) || acpi_tables_sum(t, len)) ? "BAD" : "ok");
        if (!strcmp(sig, "FACP") && (len >= 116)) {
            const uint32_t dsdt  = mem_readl_phys(t + 40);
            const uint32_t flags = mem_readl_phys(t + 112);
            const uint32_t dlen  = mem_readl_phys(dsdt + 4);
            char           names[160] = "";

            for (int k = 0; k < 10; k++) {
                if (flags & (1u << k)) {
                    strncat(names, " ", sizeof(names) - strlen(names) - 1);
                    strncat(names, fadt_flags[k], sizeof(names) - strlen(names) - 1);
                }
            }
            pclog("ACPI tables:   FACS %08X DSDT %08X, INT_MODEL %u, SCI_INT %u, SMI_CMD %X (enable %02X, disable %02X)\n",
                  mem_readl_phys(t + 36), dsdt, mem_readb_phys(t + 44), mem_readw_phys(t + 46),
                  mem_readl_phys(t + 48), mem_readb_phys(t + 52), mem_readb_phys(t + 53));
            pclog("ACPI tables:   PM1a_EVT %X PM1b_EVT %X PM1a_CNT %X PM1b_CNT %X PM2_CNT %X PM_TMR %X GPE0 %X/%u GPE1 %X/%u\n",
                  mem_readl_phys(t + 56), mem_readl_phys(t + 60), mem_readl_phys(t + 64), mem_readl_phys(t + 68),
                  mem_readl_phys(t + 72), mem_readl_phys(t + 76), mem_readl_phys(t + 80), mem_readb_phys(t + 92),
                  mem_readl_phys(t + 84), mem_readb_phys(t + 93));
            pclog("ACPI tables:   P_LVL2_LAT %u P_LVL3_LAT %u, DUTY_OFFSET %u DUTY_WIDTH %u, RTC alarm day %02X month %02X, flags %08X:%s\n",
                  mem_readw_phys(t + 96), mem_readw_phys(t + 98), mem_readb_phys(t + 104), mem_readb_phys(t + 105),
                  mem_readb_phys(t + 106), mem_readb_phys(t + 107), flags, names);
            if ((mem_readl_phys(dsdt) == 0x54445344) && (dlen >= 36) && (dlen <= 0x100000)) {
                int procs = 0;
                int s[6]  = { 0 };

                for (uint32_t o = 36; (o + 4) < dlen; o++) {
                    const uint8_t b0 = mem_readb_phys(dsdt + o);

                    if ((b0 == 0x5b) && (mem_readb_phys(dsdt + o + 1) == 0x83))
                        procs++;
                    else if ((b0 == '_') && (mem_readb_phys(dsdt + o + 1) == 'S') && (mem_readb_phys(dsdt + o + 3) == '_')) {
                        const uint8_t n = mem_readb_phys(dsdt + o + 2);

                        if ((n >= '0') && (n <= '5'))
                            s[n - '0'] = 1;
                    }
                }
                pclog("ACPI tables:   DSDT %u bytes, checksum %s, Processor objects %i, sleep objects%s%s%s%s%s%s\n", dlen,
                      acpi_tables_sum(dsdt, dlen) ? "BAD" : "ok", procs, s[0] ? " _S0_" : "", s[1] ? " _S1_" : "",
                      s[2] ? " _S2_" : "", s[3] ? " _S3_" : "", s[4] ? " _S4_" : "", s[5] ? " _S5_" : "");
            }
        } else if (!strcmp(sig, "APIC") && (len >= 44) && (len <= 4096)) {
            pclog("ACPI tables:   local APIC at %08X, flags %X\n", mem_readl_phys(t + 36), mem_readl_phys(t + 40));
            for (uint32_t p = t + 44; p < (t + len);) {
                const uint8_t type = mem_readb_phys(p);
                const uint8_t elen = mem_readb_phys(p + 1);

                if (type == 0)
                    pclog("ACPI tables:   processor %u, local APIC %u, flags %X\n", mem_readb_phys(p + 2),
                          mem_readb_phys(p + 3), mem_readl_phys(p + 4));
                else if (type == 1)
                    pclog("ACPI tables:   I/O APIC %u at %08X, GSI base %u\n", mem_readb_phys(p + 2),
                          mem_readl_phys(p + 4), mem_readl_phys(p + 8));
                else if (type == 2)
                    pclog("ACPI tables:   override: bus %u IRQ %u -> GSI %u, flags %X\n", mem_readb_phys(p + 2),
                          mem_readb_phys(p + 3), mem_readl_phys(p + 4), mem_readw_phys(p + 8));
                else if (type == 3)
                    pclog("ACPI tables:   NMI source: GSI %u, flags %X\n", mem_readl_phys(p + 4), mem_readw_phys(p + 2));
                else if (type == 4)
                    pclog("ACPI tables:   local APIC NMI: processor %02X, LINT%u, flags %X\n", mem_readb_phys(p + 2),
                          mem_readb_phys(p + 5), mem_readw_phys(p + 3));
                else
                    pclog("ACPI tables:   entry type %u, %u bytes\n", type, elen);
                if (elen < 2)
                    break;
                p += elen;
            }
        }
    }
    return 1;
}

/* Beige: the "acpi" debug command and automation request:
     acpi state           what the ACPI registers and sleeping state are
     acpi press           a press of the power button
     acpi hold            the power button held until the override
     acpi wake            wakes a sleeping machine (a power button press)
     acpi gpe <source>    ring, usb, lid, thermal or gpi on its GPE input
     acpi tables          the BIOS's ACPI tables: their list here, decoded
                          into the log (any machine) */
int
acpi_command(const char *args, char *out, int out_len)
{
    acpi_t *dev = acpi_active;
    char    verb[16] = "";
    char    arg[16]  = "";

    sscanf(args, "%15s %15s", verb, arg);
    if (!strcmp(verb, "tables"))
        return acpi_tables_report(out, out_len);

    if (dev == NULL) {
        snprintf(out, out_len, "no ACPI on this machine");
        return 0;
    }

    if (!strcmp(verb, "press"))
        acpi_pwrbut_press();
    else if (!strcmp(verb, "hold"))
        acpi_pwrbut_hold();
    else if (!strcmp(verb, "wake")) {
        if (!acpi_wake()) {
            snprintf(out, out_len, "not sleeping");
            return 0;
        }
    } else if (!strcmp(verb, "gpe")) {
        int src = -1;

        for (int i = 0; i < ACPI_GPE_MAX; i++) {
            if (!strcmp(arg, acpi_gpe_names[i]))
                src = i;
        }
        if (src < 0) {
            snprintf(out, out_len, "gpe takes ring, usb, lid, thermal or gpi");
            return 0;
        }
        if ((acpi_gpe_bit(dev, src) == 0) && (src != ACPI_GPE_USB)) {
            snprintf(out, out_len, "this chip has no %s input", arg);
            return 0;
        }
        acpi_gpe_event(src);
    } else if (!strcmp(verb, "gpi")) {
        /* ICH2: a GPI pin's level, "gpi <n> <0|1>" */
        int n     = -1;
        int level = -1;

        if ((dev->ich_gpi_pin == NULL) || (sscanf(args, "%*s %i %i", &n, &level) != 2) ||
            (n < 0) || (n > 31) || (level < 0) || (level > 1)) {
            snprintf(out, out_len, (dev->ich_gpi_pin == NULL) ? "this chip has no GPI pins to drive" : "gpi takes <pin 0-31> <0|1>");
            return 0;
        }
        dev->ich_gpi_pin(dev->ich_gpi_pin_priv, n, level);
        if (dev->sleeping && acpi_wake_source(dev)) {
            dev->wake_pending = 1;
            acpi_sleep_unpause();
        }
    } else if (strcmp(verb, "state") && verb[0]) {
        snprintf(out, out_len, "acpi takes state, press, hold, wake, gpe <source>, gpi <pin> <level> or tables");
        return 0;
    }

    snprintf(out, out_len, "sleeping %i (SLP_TYP %i), PM1 sts %04X en %04X cnt %04X, GP sts %04X en %04X, wake pending %i",
             dev->sleeping, dev->sleep_typ, dev->regs.pmsts | (acpi_rtc_status ? RTC_STS : 0),
             dev->regs.pmen, dev->regs.pmcntrl, dev->regs.gpsts,
             ((dev->vendor == VEN_VIA) || (dev->vendor == VEN_VIA_596B)) ? dev->regs.gpscien : dev->regs.gpen,
             dev->wake_pending);
    return 1;
}

static void
acpi_apm_out(uint16_t port, uint8_t val, void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    acpi_log("[%04X:%08X] APM write: %04X = %02X (AX = %04X, BX = %04X, CX = %04X)\n", CS, cpu_state.pc, port, val, AX, BX, CX);

    port &= (dev->vendor == VEN_ALI) ? 0x0003 : 0x0001;

    if (dev->vendor == VEN_ALI) {
        if (port == 0x0001) {
            acpi_log("ALi SOFT SMI# status set (%i)\n", dev->apm->do_smi);
            dev->apm->cmd = val;
#if 0
            acpi_raise_smi(dev, dev->apm->do_smi);
#endif
            /* Beige: the M7101 may delay it (77h bits 2-0). */
            if (dev->apm->do_smi &&
                ((dev->event_hook == NULL) || !dev->event_hook(dev->event_hook_priv, ACPI_HOOK_SOFT_SMI)))
                smi_raise();
            dev->regs.ali_soft_smi = 1;
        } else if (port == 0x0003)
            dev->apm->stat = val;
    } else {
        if (port == 0x0000) {
            dev->apm->cmd = val;
            if (dev->vendor == VEN_INTEL_ICH2) {
                /* APM_CNT: APM_STS and an SMI# with APMC_EN (9.8.3.9-10). */
                if (dev->regs.glbctl & 0x00000020) {
                    dev->regs.glbsts |= 0x00000020;
                    acpi_ich_smi_update(dev);
                }
                return;
            }
            /* APM_STS: a write to APMC that generates SMI#, with APMC_EN
               (PIIX4 7.2.10, p. 143). */
            if ((dev->vendor == VEN_INTEL) && dev->apm->do_smi)
                dev->regs.glbsts |= 0x20;
            acpi_raise_smi(dev, dev->apm->do_smi);
        } else
            dev->apm->stat = val;
    }
}

static uint8_t
acpi_apm_in(uint16_t port, void *priv)
{
    const acpi_t *dev = (acpi_t *) priv;
    uint8_t       ret = 0xff;

    port &= (dev->vendor == VEN_ALI) ? 0x0003 : 0x0001;

    if (dev->vendor == VEN_ALI) {
        if (port == 0x0001)
            ret = dev->apm->cmd;
        else if (port == 0x0003)
            ret = dev->apm->stat;
    } else {
        if (port == 0x0000)
            ret = dev->apm->cmd;
        else
            ret = dev->apm->stat;
    }

    acpi_log("[%04X:%08X] APM read: %04X = %02X\n", CS, cpu_state.pc, port, ret);

    return ret;
}

static void
acpi_reset(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    const uint8_t ich_second_to = dev->regs.tco[0x06] & 0x02;

    memset(&dev->regs, 0x00, sizeof(acpi_regs_t));
    dev->smi_held = 0;
    dev->slp_defer_typ = -1;
    timer_stop(&dev->slp_defer_timer);
    /* The SMC's PM timer is off until MSC_EN's TMR_ON_OFF turns it on. */
    dev->pmtmr_stopped = (dev->vendor == VEN_SMC);
    dev->pmtmr_hold    = 0;
    dev->pmtmr_offset  = 0;
    /* The general-purpose inputs read high unless a board's hooks say
       otherwise (machine_acpi.c). */
    dev->regs.gpireg[0] = 0xff;
    dev->regs.gpireg[1] = 0xff;
    dev->regs.gpireg[2] = dev->gpireg2_default;
    for (uint8_t i = 0; i < 4; i++)
        dev->regs.gporeg[i] = dev->gporeg_default[i];
    if (dev->vendor == VEN_VIA_596B) {
        dev->regs.gpo_val = 0x7fffffff;
        dev->regs.gpi_val = 0xfff57fc1;
    }

    if (dev->power_on) {
        /* Power on always generates a resume event, except on the SiS 5582
           and 5595. There only the RTC and the APC that powers the board up
           run from RTCVDD; the ACPI registers are powered with the rest of the
           board, so they come up cleared (SiS 5581/5582 p. 39 and 41 / PDF 39
           and 41, where they are in the 3.3V OVDD well; SiS 5595 3.6.1.3,
           p. 44, and PM1_STS, p. 134). The press that powers the board up
           goes to the APC, and the ACPI block sees presses only once PWRGD is
           high (SiS 5595 3.7.2.2, p. 47). A PWRBTN_STS set here becomes an
           SMI# as soon as the BIOS sets PWRBTN_EN in legacy mode, which the
           Compaq Mustang-S BIOS does early in POST, before it has installed
           an SMI handler. */
        if ((dev->vendor != VEN_SIS_5582) && (dev->vendor != VEN_SIS_5595_1997) &&
            (dev->vendor != VEN_SIS_5595))
            dev->regs.pmsts |= 0x8100;
        /* The SMC's VTRP_STS: power came up (FDC37C93xAPM Table 86,
           PDF 183). */
        if (dev->vendor == VEN_SMC)
            dev->regs.glbsts |= 0x02;
        dev->power_on = 0;
    }

    /* The VT82C596B's PB_EN is set at reset (VT82C596B p. 70 / PDF 76). And
       its and the 686's SMIIG (Global Control bit 4) comes up 1 (VT82C596B
       p. 75 / PDF 81; VT82C686A p. 96 / PDF 102); the 586B's 0. */
    if (dev->vendor == VEN_VIA_596B) {
        /* PB_EN is 0 at reset on the 686A/B (VT82C686A p. 91 / PDF 97;
           VT82C686B PDF 96), whose GPO is 26 bits (p. 99 / PDF 105). */
        if (!dev->via_686)
            dev->regs.pmen |= PWRBTN_EN;
        else
            dev->regs.gpo_val &= 0x03ffffff;
        dev->regs.glbctl |= 0x0010;
        dev->regs.smi_lock = 1;
    }
    /* The 586B's Power Supply Control: PB_CTL (bit 9) is 1 (VT82C586B p. 49
       / PDF 55). */
    if (dev->vendor == VEN_VIA)
        dev->regs.pscntrl = 0x0200;

    acpi_rtc_status = 0;

    /* Beige: a reset ends any sleeping state and power button hold. */
    if (dev->sleeping)
        acpi_sleeping = 0;
    acpi_sleep_pause_clear();
    dev->sleeping     = 0;
    dev->wake_pending = 0;
    dev->pwrbtn_held  = 0;

    acpi_update_irq(dev);
    dev->irq_state = 0;

    acpi_timer_update(dev, true);

    timer_disable(&dev->gp_timer);

    dev->gp_last_clock = 0ULL;
    dev->gp_count      = 0;

    /* Beige: clock control back to full speed. */
    cpu_stpclk       = 0;
    cpu_throttle_run = 0;

    timer_disable(&dev->per_timer);

    if ((dev->vendor == VEN_SIS_5595_1997) || (dev->vendor == VEN_SIS_5595)) {
        dev->regs.reg_13 = 0x20;
        dev->regs.gp_tmr = 0xff;
        dev->regs.gpe_io = 0x00030b9f;
        dev->regs.gpe_mul = 0x1001;

    }

    /* The PIIX4's first SMI# after reset needs no EOS either (below). Award's
       1999-2000 BIOSes depend on it (ABIT BP6 NJ-RU, Gigabyte GA-6BXD F1-F4b):
       they write APMC with EOS clear for the SMBASE relocation SMI, then set
       EOS, expecting a second SMI -- their real handler's, which sets EOS on
       its way out. With the first one held, the EOS write ran only the
       relocation stub and EOS stayed clear, holding every later SMI. */
    if (dev->vendor == VEN_INTEL)
        dev->ich_smi_free = 1;

    if (dev->vendor == VEN_INTEL_ICH2) {
        /* TCO_TMR 04h (9.9.2), and the timer counting from it; the first
           SMI# after reset needs no EOS. SECOND_TO_STS is in the resume
           well: a reset keeps it, for the BIOS to see. */
        dev->regs.tco[0x01] = 0x04;
        dev->regs.tco[0x06] |= ich_second_to;
        /* SW_IRQ_GEN (9.9.12); Beige: the ICH2's alone. */
        dev->regs.tco[0x10] = (dev->ich_type == ACPI_ICH_82801BA) ? 0x03 : 0x00;
        if (dev->ich_tco_hook)
            dev->ich_tco_hook(dev->ich_tco_priv, 0);
        dev->ich_tco_count  = 4;
        timer_disable(&dev->ich_tco_timer);
        acpi_ich_tco_start(dev);
        dev->ich_smi_free   = 1;
        dev->ich_thrm_dty_locked = 0;
        dev->ich_usb_legacy = 0;
        dev->ich_smbus_smi  = 0;
        timer_disable(&dev->ich_swsmi_timer);
        timer_disable(&dev->ich_per_timer);
    }

    if (dev->vendor == VEN_ALI) {
        /* SLP_TYP 100b, "Working". */
        dev->regs.pmcntrl = 0x1000;
    }

    if (dev->vendor == VEN_SIS_5582) {
        /* SiS Proprietary Bit, must be 1 */
        dev->regs.pmcntrl |= 0x0200;
    }

    /* The board's wiring of the general-purpose pins (machine_acpi.c). */
    if ((acpi_board_hooks != NULL) && (acpi_board_hooks->reset != NULL))
        acpi_board_hooks->reset(dev);
}

static void
acpi_speed_changed(void *priv)
{
    acpi_t *dev            = (acpi_t *) priv;
    cpu_to_acpi            = ACPI_TIMER_FREQ / cpuclock;
    acpi_pmtmr_read_cycles = (int) (cpuclock / ACPI_TIMER_FREQ) + 1;
    bool timer_enabled     = timer_is_enabled(&dev->timer);
    timer_stop(&dev->timer);

    if (timer_enabled)
        timer_on_auto(&dev->timer, acpi_get_overflow_period(dev));

    if ((dev->vendor & 0xffff) == 0x1039) {
        if (timer_is_on(&dev->gp_timer)) {
            timer_stop(&dev->gp_timer);

            if (dev->vendor == VEN_SIS_5595_1997)
                acpi_gp_timer_update(dev, (dev->regs.gpe_en & 0x20000000), dev->gp_count);
            else if (dev->vendor == VEN_SIS_5595)
                acpi_gp_timer_update(dev, (dev->regs.gpe_en & 0x00000400), dev->gp_count);
            else
                acpi_gp_timer_update(dev, (dev->regs.reg_16 & 0x2000), dev->gp_count);
        }

        if (timer_is_on(&dev->per_timer)) {
            timer_stop(&dev->per_timer);

            timer_on_auto(&dev->per_timer, 16000000.0);
        }
    }
}

void *
acpi_get_smbus(void *priv)
{
    acpi_t *dev        = (acpi_t *) priv;

    return dev->smbus;
}

static void
acpi_close(void *priv)
{
    acpi_t *dev = (acpi_t *) priv;

    if (dev->i2c) {
        if (i2c_smbus == i2c_gpio_get_bus(dev->i2c))
            i2c_smbus = NULL;
        i2c_gpio_close(dev->i2c);
    }

    timer_stop(&dev->timer);
    /* Beige: and every other timer of the block, before it is freed. */
    timer_stop(&dev->resume_timer);
    timer_stop(&dev->slp_defer_timer);
    timer_stop(&dev->pwrbtn_timer);
    timer_stop(&dev->gp_timer);
    timer_stop(&dev->per_timer);
    timer_stop(&dev->ich_swsmi_timer);
    timer_stop(&dev->ich_per_timer);
    timer_stop(&dev->ich_tco_timer);

    cpu_stpclk       = 0;
    cpu_throttle_run = 0;

    if (acpi_active == dev) {
        acpi_active   = NULL;
        acpi_sleeping = 0;
        acpi_sleep_pause_clear();
        if (usbn_board_wake_hook == acpi_usb_wake)
            usbn_board_wake_hook = NULL;
    }

    free(dev);
}

static void *
acpi_init(const device_t *info)
{
    acpi_t *dev;

    dev = (acpi_t *) calloc(1, sizeof(acpi_t));
    if (dev == NULL)
        return NULL;

    cpu_to_acpi            = ACPI_TIMER_FREQ / cpuclock;
    acpi_pmtmr_read_cycles = (int) (cpuclock / ACPI_TIMER_FREQ) + 1;
    dev->vendor            = info->local;

    dev->irq_line = 9;

    if ((dev->vendor == VEN_INTEL) || (dev->vendor == VEN_INTEL_ICH2) || (dev->vendor == VEN_ALI)) {
        if (dev->vendor == VEN_ALI)
            dev->irq_mode = 2;
        dev->apm = device_add(&apm_pci_acpi_device);
        if (dev->vendor == VEN_ALI) {
            acpi_log("Setting I/O handler at port B1\n");
            io_sethandler(0x00b1, 0x0003, acpi_apm_in, NULL, NULL, acpi_apm_out, NULL, NULL, dev);
        } else
            io_sethandler(0x00b2, 0x0002, acpi_apm_in, NULL, NULL, acpi_apm_out, NULL, NULL, dev);
    } else if (dev->vendor == VEN_VIA) {
        dev->i2c  = i2c_gpio_init("smbus_vt82c586b");
        i2c_smbus = i2c_gpio_get_bus(dev->i2c);
    }

    switch (dev->vendor) {
        case VEN_ALI:
            dev->suspend_types[0] = SUS_POWER_OFF;
            dev->suspend_types[1] = SUS_POWER_OFF;
            dev->suspend_types[2] = SUS_SUSPEND | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI;
            dev->suspend_types[3] = SUS_SUSPEND;
            dev->suspend_types[5] = SUS_POWER_OFF; /* undocumented, used for S4/S5 by ASUS P5A ACPI table */
            dev->suspend_types[7] = SUS_POWER_OFF; /* undocumented, used for S5 by Gigabyte GA-5AX ACPI table */
            break;

        case VEN_VIA:
            dev->suspend_types[0] = SUS_POWER_OFF;
            dev->suspend_types[2] = SUS_SUSPEND;
            break;

        case VEN_VIA_596B:
            dev->suspend_types[1] = SUS_SUSPEND | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI;
            dev->suspend_types[2] = SUS_POWER_OFF;
            /* SLP_TYP 011b is reserved too (VT82C596B p. 71 / PDF 77), but
               the ASUS P3V4X ACPI tables use it for S1: taken as Power On
               Suspend. */
            dev->suspend_types[3] = SUS_SUSPEND;
            dev->suspend_types[4] = SUS_SUSPEND;
            dev->suspend_types[5] = SUS_SUSPEND | SUS_RESET_CPU;
            dev->suspend_types[6] = SUS_SUSPEND | SUS_RESET_CPU | SUS_RESET_PCI;
            /* SLP_TYP 111b is reserved (VT82C596B p. 71 / PDF 77), but the
               ASUS P3V4X ACPI tables use it for S4 and S5. */
            dev->suspend_types[7] = SUS_POWER_OFF;
            break;

        case VEN_INTEL:
            dev->suspend_types[0] = SUS_POWER_OFF;
            dev->suspend_types[1] = SUS_SUSPEND | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI;
            dev->suspend_types[2] = SUS_SUSPEND | SUS_RESET_CPU;
            dev->suspend_types[3] = SUS_SUSPEND | SUS_RESET_CACHE;
            dev->suspend_types[4] = SUS_SUSPEND;
            break;

        case VEN_INTEL_ICH2:
            /* SLP_TYP: 000b S0, 001b S1, 101b S3, 110b S4, 111b S5 (9.8.3.3). */
            dev->suspend_types[1] = SUS_SUSPEND;
            dev->suspend_types[5] = SUS_SUSPEND | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI;
            dev->suspend_types[6] = SUS_POWER_OFF;
            dev->suspend_types[7] = SUS_POWER_OFF;
            timer_add(&dev->ich_swsmi_timer, acpi_ich_swsmi_timer, dev, 0);
            timer_add(&dev->ich_tco_timer, acpi_ich_tco_tick, dev, 0);
            timer_add(&dev->ich_per_timer, acpi_ich_per_timer, dev, 0);
            acpi_ich_set_rates(dev, 0, 0);
            break;

        case VEN_SIS_5582:
            dev->suspend_types[0] = SUS_SUSPEND;      /* S1 */
            dev->suspend_types[4] = SUS_POWER_OFF;    /* S5 */

            timer_add(&dev->gp_timer, acpi_gp_timer, dev, 0);
            timer_add(&dev->per_timer, acpi_per_timer, dev, 0);
            break;

        case VEN_SIS_5595_1997:
        case VEN_SIS_5595:
            dev->suspend_types[1] = SUS_SUSPEND;
            dev->suspend_types[2] = SUS_SUSPEND;
            dev->suspend_types[3] = SUS_SUSPEND | SUS_NVR | SUS_RESET_CPU | SUS_RESET_PCI;
            dev->suspend_types[4] = SUS_POWER_OFF;
            dev->suspend_types[5] = SUS_POWER_OFF;

            timer_add(&dev->gp_timer, acpi_gp_timer, dev, 0);
            timer_add(&dev->per_timer, acpi_per_timer, dev, 0);

            dev->smbus = device_add(&sis5595_smbus_device);
            break;

        default:
            break;
    }

    timer_add(&dev->timer, acpi_timer_overflow, dev, 0);
    timer_add(&dev->resume_timer, acpi_timer_resume, dev, 0);
    timer_add(&dev->slp_defer_timer, acpi_slp_defer_timer, dev, 0);
    dev->slp_defer_typ = -1;
    timer_add(&dev->pwrbtn_timer, acpi_pwrbtn_timer, dev, 0);

    timer_on_auto(&dev->pwrbtn_timer, 16. * 1000.);

    acpi_reset(dev);

    acpi_enabled         = 1;
    dev->power_on        = 1;
    acpi_active          = dev;
    usbn_board_wake_hook = acpi_usb_wake;

    machine_set_power_button(POWER_BUTTON_ACPI, acpi_power_button, NULL);

    return dev;
}

const device_t acpi_ali_device = {
    .name          = "ALi M7101 ACPI",
    .internal_name = "acpi_ali",
    .flags         = DEVICE_PCI,
    .local         = VEN_ALI,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_intel_ich2_device = {
    .name          = "Intel ICH2 ACPI",
    .internal_name = "acpi_intel_ich2",
    .flags         = DEVICE_PCI,
    .local         = VEN_INTEL_ICH2,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_intel_device = {
    .name          = "Intel ACPI",
    .internal_name = "acpi_intel",
    .flags         = DEVICE_PCI,
    .local         = VEN_INTEL,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_via_device = {
    .name          = "VIA ACPI",
    .internal_name = "acpi_via",
    .flags         = DEVICE_PCI,
    .local         = VEN_VIA,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_via_596b_device = {
    .name          = "VIA VT82C596 ACPI",
    .internal_name = "acpi_via_596b",
    .flags         = DEVICE_PCI,
    .local         = VEN_VIA_596B,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_smc_device = {
    .name          = "SMC FDC73C931APM ACPI",
    .internal_name = "acpi_smc",
    .flags         = DEVICE_PCI,
    .local         = VEN_SMC,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_sis_5582_device = {
    .name          = "SiS 5582 ACPI",
    .internal_name = "acpi_sis_5582",
    .flags         = DEVICE_PCI,
    .local         = VEN_SIS_5582,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_sis_5595_1997_device = {
    .name          = "SiS 5595 (1997) ACPI",
    .internal_name = "acpi_sis_5595_1997",
    .flags         = DEVICE_PCI,
    .local         = VEN_SIS_5595_1997,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};

const device_t acpi_sis_5595_device = {
    .name          = "SiS 5595 ACPI",
    .internal_name = "acpi_sis_5595",
    .flags         = DEVICE_PCI,
    .local         = VEN_SIS_5595,
    .init          = acpi_init,
    .close         = acpi_close,
    .reset         = acpi_reset,
    .available     = NULL,
    .speed_changed = acpi_speed_changed,
    .force_redraw  = NULL,
    .config        = NULL
};
