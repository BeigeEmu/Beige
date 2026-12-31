/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR Revolution 6X6's touch LCD front panel ("InforManager"
 *        panel): a Philips 80C552 running ALR's firmware ALRTFP.HEX
 *        (tower front panel 1.3, from ALR's LCDFL2_1 update), worked out
 *        in Info\Multi-CPU Boards\ALR 6X6 front panel\.
 *
 *        The panel's own bus:
 *          0000h-7FFFh  32 KB SRAM; its top 16 KB are four screen pages
 *                       (4000h, 5000h, 6000h, 7000h), P3 bits 1:0 choosing
 *                       the one the LCD shows: 256 x 128, 1 bit a pixel, 32
 *                       bytes a row, MSB leftmost; mounted turned 90 degrees,
 *                       so the screen is 128 wide and 256 tall. The firmware
 *                       keeps the main menu in 6000h, draws the other pages
 *                       in 5000h and a button's press highlight in 7000h
 *          8000h-FFFFh  the flash, banked by P1 bits 5:3 (writes ignored:
 *                       the firmware runs from the ROM image)
 *          F000h        with P3.4 low: the touch matrix, the row on P1
 *                       bits 2:0, the 8 columns read back (0 = touched)
 *        and the board's I2C bus through the 80C552's SIO1 (P1.6/P1.7),
 *        where the panel is master towards the server health monitor at
 *        address 01h: a command (and parameters), a repeated START, then
 *        [length][command][data...][sum of length and data]. That
 *        monitor is the board's PIC16C74, whose firmware is not
 *        available: its replies are made here.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/hdd.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/plat_unused.h>
#include <beige/ini.h>
#include <beige/config.h>
#include <beige/mcs51.h>
#include <beige/alr_panel.h>
#include "cpu_smp.h"

#ifdef ENABLE_ALR_PANEL_LOG
int alr_panel_do_log = ENABLE_ALR_PANEL_LOG;

static void
alr_panel_log(const char *fmt, ...)
{
    va_list ap;

    if (alr_panel_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define alr_panel_log(fmt, ...)
#endif

#define PANEL_ROM      "roms/machines/alr6x6/alrtfp.bin"
#define PANEL_CLOCK_HZ 12000000 /* the crystal is not known: 12 MHz, 1 us a machine cycle */
#define PANEL_TICK_US  1000
#define SHM_I2C_ADDR   0x01

/* 80C552 SIO1 */
#define S1CON 0xd8
#define S1STA 0xd9
#define S1DAT 0xda
#define S1ADR 0xdb
#define S1_SI 0x08

#define SLV_IDLE   0
#define SLV_QUEUED 1
#define SLV_BUSY   2
#define SLV_DONE   3

typedef struct alr_panel_t {
    mcs51_t cpu;
    uint8_t rom[0x8000];
    uint8_t ram[0x8000];
    uint8_t touch[8];     /* per row: the columns read, 0 = touched */

    /* SIO1 */
    uint8_t  i2c_state;
    int      i2c_target; /* the addressed slave, -1 none */
    int      i2c_read;
    uint8_t  cmd[16];
    int      cmd_len;
    uint8_t  reply[72];
    int      reply_len;
    int      reply_pos;

    /* SIO1 as a slave (its own address, 19h): the host's messages, which the
       monitor passes on from the mailbox (alr_panel_host_send()). */
    volatile int slv_state; /* SLV_IDLE, SLV_QUEUED, SLV_BUSY, SLV_DONE */
    uint8_t      slv_req[72];
    int          slv_req_len;
    int          slv_req_pos;
    uint8_t      slv_rep[136];
    int          slv_rep_len;
    int          slv_hold_sta; /* a START the firmware asked for meanwhile */

    pc_timer_t timer;
    uint32_t   tick;
    uint32_t   shot_ms;
    int        shm_log; /* BEIGE_ALR_PANEL_SHM_LOG set: log the panel's SHM exchanges */

    mutex_t *lock;
    uint8_t  front[ALR_PANEL_W * ALR_PANEL_H];
    uint32_t front_gen;
} alr_panel_t;

static alr_panel_t *panel;
static uint8_t      ui_touch[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* ---- the health monitor's side of the conversation --------------------- */

/* The firmware's scales, from rendering its pages with known raw values. */
static uint8_t
raw_clamp(double v)
{
    return (v < 0.0) ? 0 : ((v > 255.0) ? 255 : (uint8_t) (v + 0.5));
}

static uint8_t
raw_volts_low(double v) /* the 3.3 V and 5 V rails, either sign: 0.029 V a step */
{
    return raw_clamp(((v < 0) ? -v : v) / 0.029);
}

static uint8_t
raw_volts_high(double v) /* the 12 V rails: 0.0585 V a step */
{
    return raw_clamp(((v < 0) ? -v : v) / 0.0585);
}

/* The firmware shows these two truncated: half a step more reads as meant. */
static uint8_t
raw_volts_cpu(double v) /* a processor's core: 5/256 V a step */
{
    return raw_clamp((v + 0.05) * 256.0 / 5.0);
}

static uint8_t
raw_temp(double c) /* degrees C = 0.54 raw - 17, about */
{
    return raw_clamp((c + 0.5 + 17.0) / 0.54);
}

static uint8_t
raw_rpm(int rpm) /* 60 RPM a step */
{
    return raw_clamp(rpm / 60.0);
}

/* A sensor block (08h volts, 09h temperatures, 0Ah fans): presence bits for
   sixteen sensors, the present ones' values packed from byte 2, their low
   limits from 14h and high limits from 24h (outside them: an alarm). */
static int
sensor_block(uint8_t *d, int n, const uint8_t *val, const uint8_t *lo, const uint8_t *hi)
{
    memset(d, 0, 0x34);
    for (int i = 0; i < n; i++) {
        d[i >> 3] |= 1 << (i & 7);
        d[2 + i]    = val[i];
        d[0x14 + i] = lo[i];
        d[0x24 + i] = hi[i];
    }
    return 0x34;
}

/* The system BIOS the machine runs, as the static information reports it. */
static void
shm_bios_version(uint8_t *major, uint8_t *minor, uint8_t *sub)
{
    const char *bios = config_get_string("ALR Revolution 6X6", "bios", "alr51013");

    *major = 5;
    *minor = 10;
    *sub   = 13;
    if (!strcmp(bios, "alr51011"))
        *sub = 11;
    else if (!strcmp(bios, "hs651611")) {
        *minor = 16;
        *sub   = 11;
    }
}

/* The server health monitor's answer to a command, the data alone (its
   transports frame it: the panel's I2C with the command echoed first, the
   host's C10h/C11h without). The commands are the ones LFLASH's symbols name,
   in that order: 00h NoOp, 01h Identify, 02h GetStatic, 03h SetStatic, 04h
   UpTime, 05h ProcData, 06h SysReset, 07h SysAlive, 08h SysVolts, 09h SysTemp,
   0Ah SysFans, 0Bh SysSwitch, 0Ch SysActivity, 0Dh SysFault, 0Eh SysPower,
   0Fh PassWR, 10h PassRD; 18h and 1Ah (memory) beyond them. The layouts are
   the panel firmware's, read from its parsers and checked by drawing its
   pages; the values are the emulated machine's where it has them, and steady,
   healthy readings where it has no sensors (no fan stops, no temperature
   climbs). Returns the data's length, or -1 for "not ready" (data the BIOS
   has not given yet). */
/* What the monitor has been told (it keeps it as the PIC would: until the
   machine's power goes). SetStatic (03h) records, by their first byte -- the
   BIOS's is 01h: PCB number (4 characters, '0','4','1','0'), revision, BIOS
   version sub/minor/major, then each processor's CPUID signature (low,
   high) --, and 19h, the BIOS's memory report (type, then 16-bit sizes in MB:
   total and banks), which the panel reads back with 1Ah. */
static struct {
    uint8_t stat[4][32];
    int     stat_len[4];
    uint8_t mem[16];
    int     mem_len;
    uint8_t driver[3];
} shm;

/* Activity, sampled every millisecond (panel_tick()): how long each
   processor ran (not halted) since the last 0Ch, and whether a hard disk was
   busy. Kept apart for the panel ([0]) and the host ([1]), which both poll
   0Ch: neither clears what the other has not read yet. */
static struct {
    uint32_t ran[2][8];
    int      last_busy[2];
    uint32_t hdd_seen;
    int      hdd_busy[2];
    uint32_t ms; /* since the machine started: UpTime */
    /* SysActivity2 (18h): ms each processor ran and ms with disk activity,
       over the ms since the panel ([0]) or the host ([1]) last asked */
    uint32_t load_ran[2][8];
    uint32_t load_hdd[2];
    uint32_t load_ms[2];
    /* each AP's turn counts at the last sample, and whether it was busy */
    uint32_t turns[8];
    uint32_t turns_halted[8];
    int      busy[8];
    uint32_t pauses[8]; /* cpu_smp_pause_count() at the last sample */
} act;

void
alr6x6_shm_reset(void)
{
    memset(&shm, 0, sizeof(shm));
    memset(&act, 0, sizeof(act));
}

static void
shm_sample_activity(void)
{
    uint32_t h = hdd_activity;

    act.ms++;
    for (int i = 0; (i < 8) && (i < cpu_smp_count); i++) {
        int r;

        if (i == 0)
            r = !!cpu_smp_not_halted(0); /* the BSP: its own flag, read on its thread */
        else if (cpu_smp_state(i) != CPU_SMP_RUNNING) {
            /* an AP waiting for a STARTUP (the BIOS leaves them so, until the
               guest starts them) gets no turns: idle, whatever it did last */
            act.busy[i] = 0;
            r           = 0;
        } else {
            /* an AP: busy if a turn of its ended running in this ms (none
               ended: as it was) */
            uint32_t t;
            uint32_t th;

            cpu_smp_turn_counts(i, &t, &th);
            if (t != act.turns[i])
                act.busy[i] = (t - act.turns[i]) != (th - act.turns_halted[i]);
            act.turns[i]        = t;
            act.turns_halted[i] = th;
            r                   = act.busy[i];
        }
        /* Running, but in a loop with PAUSE: idle (Windows 2000's idle
           loop on this board spins so, never halting), or waiting on a
           lock. */
        if (cpu_smp_pause_count(i) != act.pauses[i]) {
            act.pauses[i] = cpu_smp_pause_count(i);
            r             = 0;
        }

        act.ran[0][i] += r;
        act.ran[1][i] += r;
        act.load_ran[0][i] += r;
        act.load_ran[1][i] += r;
    }
    act.load_ms[0]++;
    act.load_ms[1]++;
    if (h != act.hdd_seen) {
        act.hdd_seen     = h;
        act.hdd_busy[0] = act.hdd_busy[1] = 1;
        act.load_hdd[0]++;
        act.load_hdd[1]++;
    }
}

int
alr6x6_shm_payload(uint8_t cmd, const uint8_t *params, int nparams, uint8_t *data, int host)
{
    int n    = 0;
    int cpus = cpu_smp_count;

    switch (cmd) {
        case 0x03: /* SetStatic: a record, by its first byte */
            if ((nparams > 1) && (params[0] < 4)) {
                int len = (nparams - 1 > 32) ? 32 : (nparams - 1);
                memcpy(shm.stat[params[0]], &params[1], len);
                shm.stat_len[params[0]] = len;
            }
            break;
        case 0x0c: { /* activity: the busy processor, a disk (bit 0) */
            /* One processor is marked busy, by its index: the next one that
               ran since the last time, in turn, so each working processor is
               shown; the disk bit is any disk activity since then. Processors
               1-4 only: the panel takes bits 1:0, and so does InforManager
               with firmware 2.x (from 3.0, which we report, it reads every
               processor's load with SysActivity2, 18h). Two bytes, exactly:
               InforManager refuses more (SysActivity error 3019). */
            int who  = !!host;
            int cnt  = (cpus > 4) ? 4 : cpus;
            int pick = act.last_busy[who];

            for (int k = 1; (cnt > 0) && (k <= cnt); k++) {
                int i = (act.last_busy[who] + k) % cnt;

                if (act.ran[who][i] > 10) {
                    pick = i;
                    break;
                }
            }
            act.last_busy[who] = pick;
            memset(act.ran[who], 0, sizeof(act.ran[who]));
            data[n++] = pick;
            data[n++] = act.hdd_busy[who];
            act.hdd_busy[who] = 0;
            break;
        }
        case 0x04: { /* UpTime: 32 bits (taken as seconds since the machine started) */
            uint32_t up = act.ms / 1000;

            data[n++] = up & 0xff;
            data[n++] = (up >> 8) & 0xff;
            data[n++] = (up >> 16) & 0xff;
            data[n++] = (up >> 24) & 0xff;
            break;
        }
        case 0x07: /* SysAlive: one byte */
            data[n++] = 0;
            break;
        case 0x17: /* GetDriver: three bytes (what SetDriver, 16h, stored) */
            data[n++] = shm.driver[0];
            data[n++] = shm.driver[1];
            data[n++] = shm.driver[2];
            break;
        case 0x16: /* SetDriver */
            for (int i = 0; (i < 3) && (i < nparams); i++)
                shm.driver[i] = params[i];
            break;
        case 0x18: { /* SysActivity2: the disk's and each processor's load */
            /* [disk][processor 1]...[processor n], 0-255 (FFh fully busy), a
               byte more than there are processors (InforManager's System
               Activity view, from firmware 3, draws them as bars and wants
               exactly that count; SHMLIB takes at most 17). Each processor's
               share of the time since the last 18h it was not halted; the
               disk's, the milliseconds the disk light changed, four times
               over (its light flickers rather than staying on). A
               processor counts as idle in a millisecond it ran PAUSE in.
               The panel (firmware 2.1) asks 18h too, in place of 0Ch, once
               the monitor's firmware is 3 or later (static byte 1, its
               0328h): the same layout, into 0303h (at most 9 bytes, valid
               flag 030Ch), drawn as its DISK ACTIVITY bar (0303h) and CPU
               LOADING bars (CPU page, left arrow; 0304h on). Panel and host
               keep their own samples. */
            int      who = !!host;
            uint32_t ms  = act.load_ms[who] ? act.load_ms[who] : 1;
            uint32_t d   = (act.load_hdd[who] * 4 * 255) / ms;
            int      c   = (cpus > 8) ? 8 : cpus;

            data[n++] = (d > 255) ? 255 : d;
            for (int i = 0; i < c; i++)
                data[n++] = (act.load_ran[who][i] * 255) / ms;
            memset(act.load_ran[who], 0, sizeof(act.load_ran[who]));
            act.load_hdd[who] = 0;
            act.load_ms[who]  = 0;
            break;
        }
        case 0x19: /* the BIOS's memory report */
            shm.mem_len = (nparams > 16) ? 16 : nparams;
            memcpy(shm.mem, params, shm.mem_len);
            break;
        case 0x00: /* NoOp: what the BIOS's handshake looks for */
            data[n++] = 0x55;
            data[n++] = 0xaa;
            break;
        case 0x01: /* Identify: LFLASH finds the devices answering this */
            data[n++] = 0xef;
            data[n++] = 0xbe;
            data[n++] = 0xad;
            data[n++] = 0xde;
            break;
        case 0x02: { /* static information */
            uint8_t major;
            uint8_t minor;
            uint8_t sub;

            shm_bios_version(&major, &minor, &sub);
            data[n++] = 0;    /* InforManager version, minor */
            data[n++] = 3;    /* ... major: from 3, InforManager reads processors' load with 18h */
            data[n++] = 9;    /* its date: day, month, year */
            data[n++] = 11;
            data[n++] = 98;
            if (shm.stat_len[1] >= 8) {
                /* what the BIOS told the monitor at POST */
                memcpy(&data[n], shm.stat[1], 8);
                n += 8;
            } else {
                data[n++] = '0'; /* PCB number, shown last byte first: "0140" */
                data[n++] = '4';
                data[n++] = '1';
                data[n++] = '0';
                data[n++] = 2;   /* PCB revision C */
                data[n++] = sub; /* system BIOS version */
                data[n++] = minor;
                data[n++] = major;
            }
            data[n++] = 1;    /* ID */
            data[n++] = cpus; /* processors */
            data[n++] = 6;    /* voltages */
            data[n++] = 4;    /* temperatures */
            data[n++] = 4;    /* fans */
            data[n++] = 1;    /* switches */
            data[n++] = 0;    /* faults */
            break;
        }
        case 0x05: /* processors: 6 bytes each */
            /* temperature; core voltage (5/256 V); flags -- bit 7 present, 6
               the Pentium Pro VID table (expected core 3.5 V - 0.1 V x VID;
               without it, the Pentium II's, 2.05 V - 0.05 V x VID), 5 internal
               error, 4 thermal shutdown, 3:0 the VID --; fan (60 RPM); CPUID
               signature, low byte first (InforManager's "f-m-s"). The VID is
               2 (3.3 V, a Pentium Pro 200); the signatures the BIOS gave in
               its SetStatic record. */
            for (int i = 0; (i < cpus) && (i < 8); i++) {
                const uint8_t *sig = (shm.stat_len[1] >= 10 + 2 * i) ? &shm.stat[1][8 + 2 * i] : NULL;

                data[n++] = raw_temp(38 + i);
                data[n++] = raw_volts_cpu(3.28); /* 3.33 V to InforManager, 3.3 on the panel */
                data[n++] = 0x80 | 0x40 | 0x02;
                data[n++] = raw_rpm(3000 + 60 * i);
                data[n++] = sig ? sig[0] : 0x17;
                data[n++] = sig ? sig[1] : 0x06;
            }
            break;
        case 0x08: { /* voltages: +3.3, +5, -5, +12, -12, peripheral +5 */
            static const double v[6] = { 3.3, 5.0, -5.0, 12.0, -12.0, 5.0 };
            uint8_t             val[6], lo[6], hi[6];

            for (int i = 0; i < 6; i++) {
                int high = (i == 3) || (i == 4);
                val[i]   = high ? raw_volts_high(v[i]) : raw_volts_low(v[i]);
                lo[i]    = high ? raw_volts_high(v[i] * 0.9) : raw_volts_low(v[i] * 0.9);
                hi[i]    = high ? raw_volts_high(v[i] * 1.1) : raw_volts_low(v[i] * 1.1);
            }
            n += sensor_block(&data[n], 6, val, lo, hi);
            if (host)
                n = 18; /* the host's SHM_SysVolts: presence bits and 16 values, no limits */
            break;
        }
        case 0x09: { /* temperatures: ambient, three remote */
            /* (InforManager marks 34.9 C "degraded" whatever the limits; 33.2 C is OK) */
            static const double t[4] = { 26, 30, 32, 33 };
            uint8_t             val[4], lo[4], hi[4];

            for (int i = 0; i < 4; i++) {
                val[i] = raw_temp(t[i]);
                lo[i]  = raw_temp(0);
                hi[i]  = raw_temp(55);
            }
            n += sensor_block(&data[n], 4, val, lo, hi);
            if (host)
                n = 18;
            break;
        }
        case 0x0a: { /* fans: SYS1-SYS4 */
            uint8_t val[4], lo[4], hi[4];

            for (int i = 0; i < 4; i++) {
                val[i] = raw_rpm(4800 + 60 * i);
                lo[i]  = raw_rpm(2000);
                hi[i]  = raw_rpm(15000);
            }
            n += sensor_block(&data[n], 4, val, lo, hi);
            if (host)
                n = 18;
            break;
        }
        case 0x0b: /* switches: present bits, then closed bits */
            data[n++] = 0x01;
            data[n++] = 0x00;
            data[n++] = 0x01;
            data[n++] = 0x00;
            break;
        case 0x0d: /* presence: bit 0 the power supply, bit 1 memory (ECC); then their alarms */
            /* Two bytes exactly: the panel's buffer (031Eh) has its valid
               flag and its own next 0Dh request (0320h-0323h) right after. */
            data[n++] = 0x02;
            data[n++] = 0x00;
            break;
        case 0x1a: /* memory: the BIOS's report (type, then 16-bit MB sizes) */
            /* Not known until POST has sent it: the panel, which asks once
               at power-on, gets "not ready" and asks again until it is. */
            if (!shm.mem_len)
                return -1;
            /* as the BIOS gave it: type (bit 7 DIMM, 1:0 interleave), total,
               four banks (11 bytes); both take all 11 (the panel into
               0248h, valid flag 0253h: its RAM page) */
            n = (shm.mem_len > 11) ? 11 : shm.mem_len;
            memcpy(data, shm.mem, n);
            break;
        default: /* an empty, valid answer */
            break;
    }
    return n;
}

/* The panel's I2C reply: [length][command][data...][sum of length..data]. */
static void
shm_reply(alr_panel_t *dev)
{
    uint8_t data[72];
    int     n   = 0;
    int     m;
    int     nak = 0;
    uint8_t sum = 0;

    data[n++] = dev->cmd[0];
    m = alr6x6_shm_payload(dev->cmd[0], &dev->cmd[1], dev->cmd_len - 1, &data[n], 0);
    if (m < 0)
        nak = 1; /* not ready: a reply the panel refuses, so it asks again */
    else
        n += m;

    dev->reply[0] = n;
    memcpy(&dev->reply[1], data, n);
    for (int i = 0; i <= n; i++)
        sum += dev->reply[i];
    dev->reply[n + 1] = sum + nak;
    dev->reply_len    = n + 2;
    dev->reply_pos    = 0;
    alr_panel_log("ALR panel: SHM command %02X (%d bytes)\n", dev->cmd[0], dev->cmd_len);
    if (dev->shm_log) { /* BEIGE_ALR_PANEL_SHM_LOG: the panel's own exchanges */
        char line[400];
        int  len = snprintf(line, sizeof(line), "PANEL cmd");
        for (int i = 0; i < dev->cmd_len; i++)
            len += snprintf(line + len, sizeof(line) - len, " %02X", dev->cmd[i]);
        len += snprintf(line + len, sizeof(line) - len, " ->");
        for (int i = 0; (i < dev->reply_len) && (len < 380); i++)
            len += snprintf(line + len, sizeof(line) - len, " %02X", dev->reply[i]);
        pclog("%s\n", line);
    }
}

/* ---- SIO1 (I2C), master side ------------------------------------------- */

static void i2c_post(alr_panel_t *dev, uint8_t state);

/* ---- SIO1 as a slave: the host's messages ------------------------------- */

/* One transaction from the monitor (the I2C master): own address + write
   (60h), the message's bytes (80h each), STOP (A0h: the firmware takes the
   message then, 08D5h, and has its reply ready at 009Dh), own address + read
   (A8h), the reply's bytes (B8h; C0h after the last). The firmware's message
   is [command] for Identify (01h), else [command][n][n bytes][sum]; its reply
   [n][n bytes][sum], or one status byte (00h, or bit 7 set: an error). */
static void
i2c_slave(alr_panel_t *dev, uint8_t st, int sta)
{
    if (sta)
        dev->slv_hold_sta = 1;
    switch (st) {
        case 0x60:
        case 0x80: /* a byte taken: the next, or the STOP */
            if (dev->slv_req_pos < dev->slv_req_len) {
                dev->cpu.sfr[S1DAT] = dev->slv_req[dev->slv_req_pos++];
                i2c_post(dev, 0x80);
            } else
                i2c_post(dev, 0xa0);
            break;
        case 0xa0: /* the message is in: read the reply */
            dev->slv_rep_len = 0;
            i2c_post(dev, 0xa8);
            break;
        case 0xa8:
        case 0xb8: { /* the firmware gave a byte */
            int want;

            if (dev->slv_rep_len < (int) sizeof(dev->slv_rep))
                dev->slv_rep[dev->slv_rep_len++] = dev->cpu.sfr[S1DAT];
            if ((dev->slv_rep[0] == 0x00) || (dev->slv_rep[0] & 0x80))
                want = 1;
            else
                want = dev->slv_rep[0] + 2;
            i2c_post(dev, (dev->slv_rep_len < want) ? 0xb8 : 0xc0);
            break;
        }
        default: /* C0h done (or anything unexpected): the bus is free */
            dev->i2c_state = 0xf8;
            dev->slv_state = SLV_DONE;
            if (dev->slv_hold_sta) {
                dev->slv_hold_sta = 0;
                i2c_post(dev, 0x08);
            }
            break;
    }
}

/* At each tick: a queued message starts once the bus is free. */
static void
i2c_slave_start(alr_panel_t *dev)
{
    if ((dev->slv_state != SLV_QUEUED) || (dev->i2c_state != 0xf8) || (dev->cpu.sfr[S1CON] & S1_SI) ||
        !(dev->cpu.sfr[S1CON] & 0x40) || !(dev->cpu.sfr[S1CON] & 0x04))
        return; /* busy as a master, or not listening (ENS1, AA) */
    dev->slv_req_pos  = 0;
    dev->slv_rep_len  = 0;
    dev->slv_hold_sta = 0;
    dev->slv_state    = SLV_BUSY;
    i2c_post(dev, 0x60);
}

int
alr_panel_host_send(const uint8_t *msg, int len)
{
    alr_panel_t *dev = panel;

    if (!dev || (len < 1) || (len > (int) sizeof(dev->slv_req)) || (dev->slv_state == SLV_QUEUED) ||
        (dev->slv_state == SLV_BUSY))
        return -1;
    memcpy(dev->slv_req, msg, len);
    dev->slv_req_len = len;
    dev->slv_state   = SLV_QUEUED;
    return 0;
}

int
alr_panel_host_reply(uint8_t *out, int max)
{
    alr_panel_t *dev = panel;
    int          n;

    if (!dev)
        return -2;
    if (dev->slv_state != SLV_DONE)
        return -1;
    n = (dev->slv_rep_len > max) ? max : dev->slv_rep_len;
    memcpy(out, dev->slv_rep, n);
    dev->slv_state = SLV_IDLE;
    return n;
}

static void
i2c_post(alr_panel_t *dev, uint8_t state)
{
    dev->i2c_state = state;
    dev->cpu.sfr[S1CON] |= S1_SI;
}

static void
i2c_con(alr_panel_t *dev, uint8_t v)
{
    int     ens = v & 0x40;
    int     sta = v & 0x20;
    int     sto = v & 0x10;
    int     aa  = v & 0x04;
    uint8_t st  = dev->i2c_state;

    if (!ens) {
        dev->i2c_state = 0xf8;
        return;
    }
    if (v & S1_SI)
        return; /* nothing happens until the firmware clears SI */

    if (dev->slv_state == SLV_BUSY) {
        i2c_slave(dev, st, sta);
        return;
    }

    if (sto && (st != 0xf8) && (st != 0x08) && (st != 0x10)) {
        dev->i2c_target = -1;
        dev->i2c_state  = 0xf8;
        if (!sta)
            return;
        st = 0xf8;
    }
    if (sta && (st != 0x40) && (st != 0x50)) {
        i2c_post(dev, (st == 0xf8) ? 0x08 : 0x10);
        return;
    }

    switch (st) {
        case 0x08:
        case 0x10: { /* address sent */
            uint8_t a = dev->cpu.sfr[S1DAT];
            int     r = a & 1;

            if ((a >> 1) != SHM_I2C_ADDR) {
                dev->i2c_target = -1;
                i2c_post(dev, r ? 0x48 : 0x20); /* no acknowledge */
                break;
            }
            dev->i2c_target = a >> 1;
            dev->i2c_read   = r;
            if (r) {
                shm_reply(dev);
                i2c_post(dev, 0x40);
            } else {
                dev->cmd_len = 0;
                i2c_post(dev, 0x18);
            }
            break;
        }
        case 0x18:
        case 0x28: /* a data byte sent */
            if (dev->cmd_len < (int) sizeof(dev->cmd))
                dev->cmd[dev->cmd_len++] = dev->cpu.sfr[S1DAT];
            i2c_post(dev, 0x28);
            break;
        case 0x40:
        case 0x50: /* receiving */
            dev->cpu.sfr[S1DAT] = (dev->reply_pos < dev->reply_len) ? dev->reply[dev->reply_pos++] : 0xff;
            i2c_post(dev, aa ? 0x50 : 0x58);
            break;
        default:
            break;
    }
}

/* ---- the 80C552's hooks ------------------------------------------------ */

static uint8_t
panel_sfr_read(void *priv, uint8_t addr, uint8_t stored)
{
    const alr_panel_t *dev = (alr_panel_t *) priv;

    if (addr == S1STA)
        return dev->i2c_state;
    return stored;
}

static void
panel_sfr_write(void *priv, uint8_t addr, uint8_t val)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    if (addr == S1CON)
        i2c_con(dev, val);
}

static uint16_t
panel_irq_poll(void *priv, int *prio)
{
    const alr_panel_t *dev = (alr_panel_t *) priv;

    /* SIO1: IEN0 bit 5, IP0 bit 5. */
    if ((dev->cpu.sfr[0xa8] & 0x20) && (dev->cpu.sfr[S1CON] & S1_SI)) {
        *prio = !!(dev->cpu.sfr[0xb8] & 0x20);
        return 0x2b;
    }
    return 0;
}

static uint8_t
panel_xread(void *priv, uint16_t addr)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    if (addr < 0x8000)
        return dev->ram[addr];
    if ((addr == 0xf000) && !(dev->cpu.sfr[MCS51_SFR_P3] & 0x10))
        return dev->touch[dev->cpu.sfr[MCS51_SFR_P1] & 7];
    if (addr >= 0x8000)
        return dev->rom[addr & 0x7fff];
    return 0xff;
}

static void
panel_xwrite(void *priv, uint16_t addr, uint8_t val)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    if (addr < 0x8000)
        dev->ram[addr] = val;
}

/* ---- running it -------------------------------------------------------- */

static void
panel_publish(alr_panel_t *dev)
{
    static uint8_t img[ALR_PANEL_W * ALR_PANEL_H];
    const uint8_t *lcd = &dev->ram[0x4000 + 0x1000 * (dev->cpu.sfr[MCS51_SFR_P3] & 3)];

    /* The LCD's row y (0-127) and column x (0-255) as mounted: turned
       clockwise, so screen column 127 - y, screen row x. */
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 256; x++)
            img[x * ALR_PANEL_W + (127 - y)] = (lcd[y * 32 + (x >> 3)] >> (7 - (x & 7))) & 1;

    thread_wait_mutex(dev->lock);
    if (dev->shot_ms || memcmp(dev->front, img, sizeof(img))) {
        const char *dump = getenv("BEIGE_ALR_PANEL_DUMP");

        memcpy(dev->front, img, sizeof(img));
        dev->front_gen++;
        /* For scripted tests: each new screen as a PGM image (lit = white);
           a %d in the name is the screen's number, to keep every one. */
        if (dump && *dump) {
            char  fn[1024];
            FILE *f;

            snprintf(fn, sizeof(fn), dump, dev->shot_ms ? (int) dev->shot_ms : (int) dev->front_gen);
            f = fopen(fn, "wb");
            if (f) {
                fprintf(f, "P5 %d %d 255\n", ALR_PANEL_W, ALR_PANEL_H);
                for (int i = 0; i < (int) sizeof(img); i++)
                    fputc(img[i] ? 0 : 255, f);
                fclose(f);
            }
        }
    }
    thread_release_mutex(dev->lock);
}

static void panel_publish(alr_panel_t *dev);

/* For scripted tests: BEIGE_ALR_PANEL_SCRIPT="ms,x,y;ms,s;..." touches the
   screen at x, y for 300 ms from each time (ms of the panel's running), and
   "ms,s" writes the screen then to BEIGE_ALR_PANEL_DUMP with %d = ms. */
static void
panel_script(alr_panel_t *dev)
{
    const char *p  = getenv("BEIGE_ALR_PANEL_SCRIPT");
    uint32_t    ms = dev->tick; /* one tick a millisecond */

    while (p && *p) {
        unsigned t;
        int      x;
        int      y;
        char     c;

        if (sscanf(p, "%u,%c", &t, &c) == 2 && (c == 's')) {
            if (ms == t) {
                dev->shot_ms = t;
                panel_publish(dev);
                dev->shot_ms = 0;
            }
        } else if (sscanf(p, "%u,%d,%d", &t, &x, &y) != 3)
            return;
        else if (ms == t)
            alr_panel_touch(x, y, 1);
        else if (ms == t + 300)
            alr_panel_touch(0, 0, 0);
        p = strchr(p, ';');
        if (p)
            p++;
    }
}

static void
panel_tick(void *priv)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    panel_script(dev);
    shm_sample_activity();
    memcpy(dev->touch, ui_touch, sizeof(dev->touch));
    i2c_slave_start(dev);
    mcs51_run(&dev->cpu, (PANEL_CLOCK_HZ / 12) / (1000000 / PANEL_TICK_US));
    if (!(++dev->tick % 20)) /* 50 times a second */
        panel_publish(dev);
    timer_on_auto(&dev->timer, PANEL_TICK_US);
}

int
alr_panel_present(void)
{
    return panel != NULL;
}

int
alr_panel_frame(uint8_t *dst, uint32_t *gen)
{
    alr_panel_t *dev = panel;
    int          ret = 2;

    if (!dev)
        return 0;
    thread_wait_mutex(dev->lock);
    if (dev->front_gen != *gen) {
        memcpy(dst, dev->front, sizeof(dev->front));
        *gen = dev->front_gen;
        ret  = 1;
    }
    thread_release_mutex(dev->lock);
    return ret;
}

/* The firmware drives row r of the matrix (P1 bits 2:0) and takes it as strip
   m = (r + 4) mod 8; the key is its table at 1F24h indexed by 63 - (8m + bit).
   On the screen as mounted the strips are 16 pixels wide from the left and
   the column bits 32-pixel bands, bit 7 at the top: the main menu's CPU (key
   02h) is strip 0, bit 6; RAM (03h) strip 4, bit 6; the arrows' keys 0Eh, 0Fh
   and 10h strips 2, 4 and 6 of the bottom band, under the arrows drawn there. */
void
alr_panel_touch(int x, int y, int down)
{
    int strip;
    int band;

    for (int i = 0; i < 8; i++)
        ui_touch[i] = 0xff;
    if (!down || (x < 0) || (y < 0) || (x >= ALR_PANEL_W) || (y >= ALR_PANEL_H))
        return;
    strip = x / 16;
    band  = y / 32;
    ui_touch[(strip + 4) & 7] = (uint8_t) ~(1 << (7 - band));
}

static void *
panel_init(UNUSED(const device_t *info))
{
    alr_panel_t *dev = calloc(1, sizeof(alr_panel_t));
    FILE        *f   = rom_fopen(PANEL_ROM, "rb");

    if (!f) {
        free(dev);
        return NULL;
    }
    memset(dev->rom, 0xff, sizeof(dev->rom));
    if (fread(dev->rom, 1, sizeof(dev->rom), f) < 0x7d00) {
        fclose(f);
        free(dev);
        return NULL;
    }
    fclose(f);

    dev->cpu.code      = dev->rom;
    dev->cpu.code_mask = 0x7fff;
    dev->cpu.priv      = dev;
    dev->cpu.xread     = panel_xread;
    dev->cpu.xwrite    = panel_xwrite;
    dev->cpu.sfr_read  = panel_sfr_read;
    dev->cpu.sfr_write = panel_sfr_write;
    dev->cpu.irq_poll  = panel_irq_poll;
    mcs51_reset(&dev->cpu);
    dev->i2c_state  = 0xf8;
    dev->i2c_target = -1;
    memset(dev->touch, 0xff, sizeof(dev->touch));
    memset(ui_touch, 0xff, sizeof(ui_touch));

    dev->lock = thread_create_mutex();
    dev->shm_log = getenv("BEIGE_ALR_PANEL_SHM_LOG") != NULL;
    timer_add(&dev->timer, panel_tick, dev, 0);
    timer_on_auto(&dev->timer, PANEL_TICK_US);

    panel = dev;
    return dev;
}

static void
panel_close(void *priv)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    panel = NULL;
    thread_close_mutex(dev->lock);
    free(dev);
}

static void
panel_reset(void *priv)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    mcs51_reset(&dev->cpu);
    dev->i2c_state  = 0xf8;
    dev->i2c_target = -1;
}

const device_t alr6x6_panel_device = {
    .name          = "ALR 6X6 front panel",
    .internal_name = "alr6x6_panel",
    .flags         = 0,
    .local         = 0,
    .init          = panel_init,
    .close         = panel_close,
    .reset         = panel_reset,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = NULL
};
