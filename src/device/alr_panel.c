/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR Revolution 6X6's touch LCD front panel ("InforManager"
 *        panel): a Philips 80C552 running ALR's firmware ALRTFP.HEX
 *        (tower front panel 1.3, from ALR's LCDFL2_1 update), worked out
 *        in Info\Multi-CPU Boards\ALR 6X6 front panel\.
 *
 *        The panel's own bus:
 *          0000h-1FFFh  8 KB SRAM
 *          6000h-6FFFh  the bitmap the firmware draws in
 *          7000h-7FFFh  the LCD: 256 x 128, 1 bit a pixel, 32 bytes a row,
 *                       MSB leftmost; mounted turned 90 degrees, so the
 *                       screen is 128 wide and 256 tall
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
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/thread.h>
#include <beige/plat_unused.h>
#include <beige/mcs51.h>
#include <beige/alr_panel.h>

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

typedef struct alr_panel_t {
    mcs51_t cpu;
    uint8_t rom[0x8000];
    uint8_t ram[0x2000];
    uint8_t vram[0x2000]; /* 6000h-7FFFh */
    uint8_t touch[8];     /* per row: the columns read, 0 = touched */

    /* SIO1 */
    uint8_t  i2c_state;
    int      i2c_target; /* the addressed slave, -1 none */
    int      i2c_read;
    uint8_t  cmd[16];
    int      cmd_len;
    uint8_t  reply[40];
    int      reply_len;
    int      reply_pos;

    pc_timer_t timer;
    uint32_t   tick;

    mutex_t *lock;
    uint8_t  front[ALR_PANEL_W * ALR_PANEL_H];
    uint32_t front_gen;
} alr_panel_t;

static alr_panel_t *panel;
static uint8_t      ui_touch[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* ---- the health monitor's side of the conversation --------------------- */

/* The reply to cmd[0] (cmd_len bytes with its parameters), as
   [length][command][data...][checksum]. The data each command carries is
   still being worked out; an echo alone is a valid, empty answer. */
static void
shm_reply(alr_panel_t *dev)
{
    uint8_t data[32];
    int     n   = 0;
    uint8_t sum = 0;

    data[n++] = dev->cmd[0];

    dev->reply[0] = n;
    memcpy(&dev->reply[1], data, n);
    for (int i = 0; i <= n; i++)
        sum += dev->reply[i];
    dev->reply[n + 1] = sum;
    dev->reply_len    = n + 2;
    dev->reply_pos    = 0;
    alr_panel_log("ALR panel: SHM command %02X (%d bytes)\n", dev->cmd[0], dev->cmd_len);
}

/* ---- SIO1 (I2C), master side ------------------------------------------- */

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

    if (addr < 0x2000)
        return dev->ram[addr];
    if ((addr >= 0x6000) && (addr < 0x8000))
        return dev->vram[addr - 0x6000];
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

    if (addr < 0x2000)
        dev->ram[addr] = val;
    else if ((addr >= 0x6000) && (addr < 0x8000))
        dev->vram[addr - 0x6000] = val;
}

/* ---- running it -------------------------------------------------------- */

static void
panel_publish(alr_panel_t *dev)
{
    static uint8_t img[ALR_PANEL_W * ALR_PANEL_H];
    const uint8_t *lcd = &dev->vram[0x1000];

    /* The LCD's row y (0-127) and column x (0-255) as mounted: turned
       clockwise, so screen column 127 - y, screen row x. */
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 256; x++)
            img[x * ALR_PANEL_W + (127 - y)] = (lcd[y * 32 + (x >> 3)] >> (7 - (x & 7))) & 1;

    thread_wait_mutex(dev->lock);
    if (memcmp(dev->front, img, sizeof(img))) {
        const char *dump = getenv("BEIGE_ALR_PANEL_DUMP");

        memcpy(dev->front, img, sizeof(img));
        dev->front_gen++;
        /* For scripted tests: each new screen as a PGM image (lit = white). */
        if (dump && *dump) {
            FILE *f = fopen(dump, "wb");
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

static void
panel_tick(void *priv)
{
    alr_panel_t *dev = (alr_panel_t *) priv;

    memcpy(dev->touch, ui_touch, sizeof(dev->touch));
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
