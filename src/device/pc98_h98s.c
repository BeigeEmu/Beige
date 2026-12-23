/* NEC PC-H98S (NESA) motherboard parts: configuration EEPROM, SASI host, display
 * mode latches, backup memory and the RAM at E0000h (Beige). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pc98_board.h"
#include "cpu.h"
#include <beige/io.h>
#include <beige/machine.h>
#include <beige/nvr.h>
#include <beige/pic.h>
#include <beige/pc98_sasi.h>
#include <beige/plat_unused.h>

/* PC-H98S configuration EEPROM.
 *
 * 468h is a data port, 46Ah selects read/write access and 46Ch selects a
 * 256-byte page.  The reference disk (NECASPFC.ASP) and the ITF itself
 * (hcz8k[0x8488]) both use that protocol: page 0 carries the device-present
 * bitmap, pages 8 and 10h hold device entries beginning with the 38 A3
 * signature, and page 4 is read as the boot setup.  Each page has a checksum
 * in byte 3 (sum of all 256 bytes = 0FFh).
 *
 * The older VX memory-switch window (A3FE2h and friends) keeps its original
 * eight-byte serial stream, still used by normal PC-9801 firmware. */
static const uint8_t pc98_memsw_order[8] = { 1, 2, 5, 7, 9, 10, 13, 15 };

static uint8_t
pc98_h98s_nvram_read(pc98_mb_t *d)
{
    uint8_t v = d->nvram[d->nvram_page & 0x1fu][d->nvram_off];
    d->nvram_off = (uint8_t) (d->nvram_off + 1u);
    return v;
}

static uint8_t
pc98_memsw_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    uint8_t    value;
    (void) port;
    if (d->h98s)
        return pc98_h98s_nvram_read(d);
    if (!d->video)
        return 0xff;
    value = d->video->memsw[pc98_memsw_order[d->memsw_index & 7u]];
    /* The firmware reads eight bytes in a row without touching the
     * control ports in between, so each read advances the position. */
    d->memsw_index = (uint8_t) ((d->memsw_index + 1u) & 7u);
    return value;
}

static uint16_t
pc98_memsw_inw(uint16_t port, void *priv)
{
    uint16_t lo = pc98_memsw_in(port, priv);
    uint16_t hi = pc98_memsw_in(port, priv);
    return (uint16_t) (lo | (hi << 8));
}

static void
pc98_memsw_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    if (d->h98s && (port == 0x468u)) {
        d->nvram[d->nvram_page & 0x1fu][d->nvram_off] = val;
        d->nvram_off = (uint8_t) (d->nvram_off + 1u);
        d->nvram_dirty = 1;
        return;
    }
    (void) val;
    if (port == 0x46au)
        d->memsw_index = 0;
}

static void
pc98_memsw_outw(uint16_t port, uint16_t val, void *priv)
{
    pc98_memsw_out(port, (uint8_t) val, priv);
    pc98_memsw_out(port, (uint8_t) (val >> 8), priv);
}

static void
pc98_memsw_ctrl_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (!d->h98s) {
        if (port == 0x46au)
            d->memsw_index = 0;
        return;
    }
    if (port == 0x46au) {
        d->nvram_mode = val;
    } else {
        d->nvram_page = val;
        d->nvram_off  = 0;
    }
}

#define PC98_H98S_NVRAM_FILE "pc98_h98s.nvram"

static void
pc98_h98s_nvram_default(pc98_mb_t *d)
{
    /* An erased EEPROM reads FFh, but the ITF then fails its password check,
     * prints PASSWORD DESTROYED and halts for good, with the display still
     * blanked.  Zeros are accepted as a valid configuration: the ITF passes
     * the check and the machine boots. */
    memset(d->nvram, 0x00, sizeof(d->nvram));

    d->nvram_page  = 0;
    d->nvram_off   = 0;
    d->nvram_mode  = 0;
    d->nvram_dirty = 0;
}

static void
pc98_h98s_nvram_load(pc98_mb_t *d)
{
    FILE   *fp;
    uint8_t buf[sizeof(d->nvram)];

    pc98_h98s_nvram_default(d);
    fp = nvr_fopen(PC98_H98S_NVRAM_FILE, "rb");
    if (!fp)
        return;
    if (fread(buf, 1, sizeof(buf), fp) == sizeof(buf))
        memcpy(d->nvram, buf, sizeof(buf));
    fclose(fp);
}

static void
pc98_h98s_nvram_save(pc98_mb_t *d)
{
    FILE *fp;

    if (!d->nvram_dirty)
        return;
    fp = nvr_fopen(PC98_H98S_NVRAM_FILE, "wb");
    if (!fp)
        return;
    fwrite(d->nvram, 1, sizeof(d->nvram), fp);
    fclose(fp);
    d->nvram_dirty = 0;
}

/* PC-H98S SASI host: the ITF carries its own driver and only needs the
 * Xebec S1410 protocol on 80h/82h, so the portable core is used directly
 * without the PC-9801-27 board ROM.  One 1 MiB RAM disk backs unit 0. */

static int
pc98_h98s_sasi_read(void *priv, unsigned unit, uint32_t lba, uint32_t count,
                    uint8_t *buf)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (!d->h98s || (unit != 0u) || !d->sasi_ram)
        return 0;
    if (!count || (lba >= d->sasi_blocks) || (count > d->sasi_blocks - lba))
        return 0;
    memcpy(buf, d->sasi_ram + (size_t) lba * PC98_SASI_BLOCK_SIZE,
           (size_t) count * PC98_SASI_BLOCK_SIZE);
    return 1;
}

static int
pc98_h98s_sasi_write(void *priv, unsigned unit, uint32_t lba, uint32_t count,
                     const uint8_t *buf)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (!d->h98s || (unit != 0u) || !d->sasi_ram)
        return 0;
    if (!count || (lba >= d->sasi_blocks) || (count > d->sasi_blocks - lba))
        return 0;
    memcpy(d->sasi_ram + (size_t) lba * PC98_SASI_BLOCK_SIZE, buf,
           (size_t) count * PC98_SASI_BLOCK_SIZE);
    return 1;
}

static uint32_t
pc98_h98s_sasi_capacity(void *priv, unsigned unit)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    return (d->h98s && (unit == 0u)) ? d->sasi_blocks : 0u;
}

/* The H98S wires its built-in SASI completion to slave IR1 (Beige's flattened
 * IRQ9), whose vector is INT 11h; the ITF handler at hcz8k[0x1BF15] sets
 * [055Fh] bit 0 from the status phase. */
/* The ITF reaches its first FDD/SASI completion before the PIC ICW setup at
 * hcz8k[0x9F23] has run, so install the documented PC-H98 vectors
 * (master 08h / slave 10h, cascade on IR7) from the device side. */
void
pc98_h98s_pic_init(void)
{
    if ((pic.icw2 == 0x08u) && (pic2.icw2 == 0x10u))
        return;

    pic_write(0, 0x11, &pic);
    pic_write(1, 0x08, &pic);
    pic_write(1, 0x80, &pic);
    pic_write(1, 0x1d, &pic);
    pic_write(0, 0x11, &pic2);
    pic_write(1, 0x10, &pic2);
    pic_write(1, 0x07, &pic2);
    pic_write(1, 0x09, &pic2);
}

static void
pc98_h98s_sasi_irq(void *priv, int level)
{
    (void) priv;
    if (level)
        pc98_h98s_pic_init();
    if (level)
        picint(1u << 9);
    else
        picintc(1u << 9);
}

/* PC-H98 NMI cause register (UNDOCUMENTED 9801/9821 Vol.2, io_nmi): bit 4 is
 * an onboard memory parity error and bit 2 one on an expansion slot; reading
 * this port, or 0033h, clears both flags.  The ITF polls it after every block
 * of the RAM test (hcz8k[0B1xx], [0B2A1]) and stops with PARITY ERROR when
 * bit 4 is set.  Nothing here generates parity, so the flags are always
 * clear; the other bits are undocumented. */
static uint8_t
pc98_h98s_nmi_cause_in(uint16_t port, void *priv)
{
    (void) port;
    (void) priv;
    return 0x00u;
}

/* PC-H98S display mode register (0431h).
 *
 * The ITF reset firmware writes 1 to this port, and the POST that follows
 * reads bits 0-1 to pick the text timing table: zero selects the H98S native
 * set (hcz8k[0060F], mode 18h, AL=376, CL=14 - the 1120x750 high-resolution
 * screen), any other value the 640x400 set (hcz8k[00614]).  Those two bits
 * therefore describe the display, not the last write, so the latch must not
 * feed them back; a write of 1 at reset must still read as "native".
 *
 * Bit 2 is the CRT type strap, the machine's SW1-1 monitor setting: clear
 * for the dedicated high-resolution monitor, set for one that also does the
 * standard display.  With it set the ITF loads the configuration EEPROM and
 * stays in 640x400; clear, it programs the 750-line timing.  The remaining
 * bits read back from the latch; the ITF stores bit 2 in the configuration
 * EEPROM (page 2), and the BIOS sets bit 7 with bit 0 when it switches
 * displays (AH=DFh, hcz7k[0EB66]). */
static uint8_t
pc98_h98s_disp_in(uint16_t port, void *priv)
{
    const pc98_mb_t *d = (const pc98_mb_t *) priv;
    (void) port;

    /* Bit 2 is the CRT type strap and follows the machine's SW1-1 monitor
     * setting: high-resolution selects the dedicated H98 display (clear). */
    const uint8_t crt = machine_get_config_int("h98s_display") ? 0x00u : 0x04u;

    return (uint8_t) ((d->h98s_disp_ctrl & 0xf8u) | crt);
}

static void
pc98_h98s_disp_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;

    d->h98s_disp_ctrl = val;
}

/* PC-H98S 0467h display-mode latch.  The ITF writes 02h on the
 * high-resolution cold-boot branch (F800:81D2) and expects the CRTT strap it
 * read before that point to stay clear afterwards. */
static void
pc98_h98s_mode_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;
    (void) port;

    d->h98s_disp_mode = val;
}

/* PC-H98S backup memory.  864h is the data port and walks its 256-byte
 * window on every access; 866h restarts the walk.  The ITF data-inversion
 * test at F800:0BE1 writes each position with FFh, AAh, 55h and 00h and
 * compares the read back, and reports BUM ERROR through EEPROM page 1F when
 * the two differ. */
static uint8_t
pc98_h98s_bum_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x866u)
        return 0x00;
    return d->h98s_bum[d->h98s_bum_index++];
}

static void
pc98_h98s_bum_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (port == 0x866u)
        d->h98s_bum_index = 0;
    else
        d->h98s_bum[d->h98s_bum_index++] = val;
}

static uint8_t
pc98_h98s_sasi_in(uint16_t port, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (!d->sasi)
        return 0xff;
    return (port == 0x80u) ? pc98_sasi_data_in(d->sasi)
                           : pc98_sasi_status_in(d->sasi);
}

static void
pc98_h98s_sasi_out(uint16_t port, uint8_t val, void *priv)
{
    pc98_mb_t *d = (pc98_mb_t *) priv;

    if (!d->sasi)
        return;
    if (port == 0x80u)
        pc98_sasi_data_out(d->sasi, val);
    else
        pc98_sasi_ctrl_out(d->sasi, val);
}

/* PC-H98S RAM at E0000h-EFFFFh.  Beige models the PC-98 A0000h-FFFFFh aperture
 * as a hole, but the H98S ITF runs its RAM patterns over three 64 KiB blocks
 * there, A0000h, C0000h and E0000h (hcz8k[0B139]), and reports MEMORY ERROR at
 * E0000h when nothing holds the data.  The other two blocks are backed by the
 * video memory; this one has its own store. */
static uint8_t
pc98_h98s_e0000_read_b(uint32_t addr, void *priv)
{
    return ((pc98_mb_t *) priv)->h98s_e0000_ram[addr & 0xffffu];
}

static uint16_t
pc98_h98s_e0000_read_w(uint32_t addr, void *priv)
{
    const uint8_t *m = ((const pc98_mb_t *) priv)->h98s_e0000_ram;
    const uint32_t o = addr & 0xffffu;
    return (uint16_t) (m[o] | (m[(o + 1u) & 0xffffu] << 8));
}

static uint32_t
pc98_h98s_e0000_read_l(uint32_t addr, void *priv)
{
    const uint8_t *m = ((const pc98_mb_t *) priv)->h98s_e0000_ram;
    uint32_t       v = 0u;
    for (unsigned i = 0u; i < 4u; i++)
        v |= (uint32_t) m[(addr + i) & 0xffffu] << (8u * i);
    return v;
}

static void
pc98_h98s_e0000_write_b(uint32_t addr, uint8_t val, void *priv)
{
    ((pc98_mb_t *) priv)->h98s_e0000_ram[addr & 0xffffu] = val;
}

static void
pc98_h98s_e0000_write_w(uint32_t addr, uint16_t val, void *priv)
{
    uint8_t *m = ((pc98_mb_t *) priv)->h98s_e0000_ram;
    const uint32_t o = addr & 0xffffu;
    m[o]                   = (uint8_t) val;
    m[(o + 1u) & 0xffffu] = (uint8_t) (val >> 8);
}

static void
pc98_h98s_e0000_write_l(uint32_t addr, uint32_t val, void *priv)
{
    uint8_t *m = ((pc98_mb_t *) priv)->h98s_e0000_ram;
    for (unsigned i = 0u; i < 4u; i++)
        m[(addr + i) & 0xffffu] = (uint8_t) (val >> (8u * i));
}

void
pc98_h98s_map_ram(pc98_mb_t *d)
{
    /* E0000h-E3FFFh is the text VRAM window the video device owns (see
     * tvram_hi_map); the rest of the block answers as RAM, which the ITF
     * writes and verifies before it prints anything. */
    mem_mapping_add(&d->h98s_e0000_map, 0xe4000u, 0xc000u,
                    pc98_h98s_e0000_read_b, pc98_h98s_e0000_read_w, pc98_h98s_e0000_read_l,
                    pc98_h98s_e0000_write_b, pc98_h98s_e0000_write_w, pc98_h98s_e0000_write_l,
                    NULL, MEM_MAPPING_EXTERNAL, d);
}

void
pc98_h98s_init(pc98_mb_t *d)
{
    pc98_h98s_nvram_load(d);

    d->sasi_blocks = 0x1000u; /* 1 MiB / 256-byte SASI blocks */
    d->sasi_ram    = (uint8_t *) calloc(d->sasi_blocks, PC98_SASI_BLOCK_SIZE);
    d->sasi        = (pc98_sasi_t *) calloc(1, sizeof(*d->sasi));
    if (d->sasi && d->sasi_ram) {
        const pc98_sasi_ops_t ops = {
            .read_blocks  = pc98_h98s_sasi_read,
            .write_blocks = pc98_h98s_sasi_write,
            .capacity     = pc98_h98s_sasi_capacity,
            .set_irq      = pc98_h98s_sasi_irq,
            .priv         = d,
        };
        pc98_sasi_init(d->sasi, &ops);
        pc98_sasi_set_unit_dip(d->sasi, 0u, 0u);
        pc98_sasi_set_unit_dip(d->sasi, 1u, PC98_SASI_DIP_DISCONNECTED);
    } else {
        free(d->sasi);
        free(d->sasi_ram);
        d->sasi      = NULL;
        d->sasi_ram  = NULL;
        d->sasi_blocks = 0;
    }
}

void
pc98_h98s_install_io(pc98_mb_t *d)
{
    io_sethandler(0x0431, 1, pc98_h98s_disp_in, NULL, NULL,
                  pc98_h98s_disp_out, NULL, NULL, d);
    io_sethandler(0x0467, 1, NULL, NULL, NULL, pc98_h98s_mode_out, NULL, NULL, d);
    io_sethandler(0x0864, 1, pc98_h98s_bum_in, NULL, NULL,
                  pc98_h98s_bum_out, NULL, NULL, d);
    io_sethandler(0x0866, 1, pc98_h98s_bum_in, NULL, NULL,
                  pc98_h98s_bum_out, NULL, NULL, d);
    io_sethandler(0x0468, 1, pc98_memsw_in, pc98_memsw_inw, NULL,
                  pc98_memsw_out, pc98_memsw_outw, NULL, d);
    io_sethandler(0x046a, 1, NULL, NULL, NULL, pc98_memsw_ctrl_out, NULL, NULL, d);
    io_sethandler(0x046c, 1, NULL, NULL, NULL, pc98_memsw_ctrl_out, NULL, NULL, d);
    io_sethandler(0x0080, 1, pc98_h98s_sasi_in, NULL, NULL,
                  pc98_h98s_sasi_out, NULL, NULL, d);
    io_sethandler(0x0082, 1, pc98_h98s_sasi_in, NULL, NULL,
                  pc98_h98s_sasi_out, NULL, NULL, d);
    io_sethandler(0x98f0, 1, pc98_h98s_nmi_cause_in, NULL, NULL, NULL, NULL, NULL, d);
}

void
pc98_h98s_close(pc98_mb_t *d)
{
    pc98_h98s_nvram_save(d);
    free(d->sasi);
    free(d->sasi_ram);
    d->sasi     = NULL;
    d->sasi_ram = NULL;
}
