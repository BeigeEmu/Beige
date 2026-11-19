/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <beige/beige.h>
#include <beige/device.h>
#include <beige/dma.h>
#include <beige/io.h>
#include <beige/mem.h>
#include <beige/pci.h>
#include <beige/rom.h>
#include <beige/timer.h>
#include <beige/video.h>
#include <beige/vid_svga.h>
#include <beige/vid_vga.h>

#include "verite/core.h"

#define VERITE_ROM "roms/video/verite/phx49.rom"
#define ROM_SIZE   0x8000
#define VRAM_SIZE  0x400000
#define BAR_SIZE   0x1000000
#define TICK_US    50
#define MODE_VESA  0x01 /* Mode register: A0000h window in native mode */
#define MODE_VGA   0x02 /* Mode register: VGA mode, else native */

enum {
    CRTC_CTL    = 0x84,
    CRTC_HORZ   = 0x88,
    CRTC_VERT   = 0x8c,
    FRAME_BASE  = 0x94,
    CRTC_OFFSET = 0x98,
    CRTC_STATUS = 0x9c,
    RAMDAC      = 0xb0
};

typedef struct {
    vga_t         vga;
    rom_t         bios;
    mem_mapping_t linear;
    mem_mapping_t banked;
    pc_timer_t    timer;
    verite_core  *core;
    void         *ramdac;
    uint8_t       regs[256];
    uint8_t       pci_slot, irq_state, irq_line, irq_asserted, command;
    uint8_t       bar_hi, io_hi, io_installed, endian, pci_control, mode;
    uint32_t      rom_bar, bank, frame, pitch;
    uint64_t      time_ns;
    uint32_t      frame_flags;
} verite_t;

static const uint16_t dac_ports[] = { 0x3c8, 0x3c9, 0x3c6, 0x3c7 };

static const video_timings_t verite_timing = { VIDEO_PCI, 2, 2, 1, 20, 20, 21 };

static uint32_t
verite_reg(const verite_t *v, uint8_t reg)
{
    return v->regs[reg] | ((uint32_t) v->regs[reg + 1] << 8) | ((uint32_t) v->regs[reg + 2] << 16) | ((uint32_t) v->regs[reg + 3] << 24);
}

static void
verite_render(svga_t *svga)
{
    const verite_t *v = svga->priv;
    int             y = svga->displine + svga->y_add;
    if (y < 0 || y >= 2048 || !svga->monitor->target_buffer)
        return;

    uint32_t      *pixel = &svga->monitor->target_buffer->line[y][svga->x_add];
    uint32_t       addr  = v->frame + v->pitch * (svga->displine >> !!(verite_reg(v, CRTC_CTL) & 0x20000));
    const uint8_t *ram   = svga->vram;

    if (svga->firstline_draw == 2000)
        svga->firstline_draw = svga->displine;
    svga->lastline_draw = svga->displine;

    for (int x = 0; x < svga->hdisp; x++) {
        uint32_t a = addr & (VRAM_SIZE - 1);
        switch (svga->bpp) {
            case 8:
                pixel[x] = svga->map8[ram[a ^ 3] & svga->dac_mask];
                addr++;
                break;
            case 15:
            case 16:
                {
                    /* Beige: the RISC's half-word at A is the little-endian one at
                       A ^ 2 (verite_core.c); it was read the other way round, so
                       Windows 98's 16 bpp desktop came out in the wrong colours. */
                    uint16_t color = ram[a ^ 2] | ((uint16_t) ram[(a ^ 2) + 1] << 8);
                    pixel[x]       = (svga->bpp == 15 ? video_15to32 : video_16to32)[color];
                    addr += 2;
                    break;
                }
            default:
                pixel[x] = ((uint32_t) ram[(a + 2) & (VRAM_SIZE - 1)] << 16) | ((uint32_t) ram[(a + 1) & (VRAM_SIZE - 1)] << 8) | ram[a];
                addr += 4;
                break;
        }
    }
}

/* Beige: the Bt485 shows its cursor on VGA port data only while CDE is
   asserted (Bt485A data sheet, CDE/CBLANK* table). Windows 98's rend.drv
   leaves the cursor on when it hands the card to a full-screen DOS box, so in
   VGA mode the V1000 must hold CDE low (inferred): no cursor there. */
static void
verite_hwcursor_draw(svga_t *svga, int displine)
{
    const verite_t *v = svga->priv;
    if ((verite_reg(v, CRTC_CTL) & 0x1000) && !(v->mode & MODE_VGA))
        bt48x_hwcursor_draw(svga, displine);
}

static void
verite_recalctimings(svga_t *svga)
{
    verite_t *v   = svga->priv;
    uint32_t  ctl = verite_reg(v, CRTC_CTL);
    if (!(ctl & 0x1000) || (v->mode & MODE_VGA)) {
        /* Beige: in VGA mode the card drives the Bt485's PORTSEL to its VGA
           path, whatever pixel port mode CR1/CR2 hold (Windows 98's rend.drv
           leaves them at 16 bpp, and the BIOS never resets them). */
        if (svga->bpp != 8) {
            svga->bpp = 8;
            svga_recalctimings(svga);
        }
        return;
    }

    int bpp;
    switch (ctl & 15) {
        case 1:
        case 2:
            bpp = 8;
            break;
        case 4:
            bpp = 16;
            break;
        case 6:
            bpp = 15;
            break;
        case 12:
            bpp = 32;
            break;
        default:
            return;
    }

    uint32_t horz  = verite_reg(v, CRTC_HORZ);
    uint32_t vert  = verite_reg(v, CRTC_VERT);
    int      width = ((horz & 0xff) + 1) * 8;
    int      total = width + 8 * (3 + ((horz >> 9) & 63) + ((horz >> 16) & 31) + ((horz >> 21) & 7));
    int      lines = (vert & 0x7ff) + 1;
    int      front = ((vert >> 20) & 63) + 1;
    int      sync  = ((vert >> 17) & 7) + 1;
    int      back  = ((vert >> 11) & 63) + 1;
    unsigned bytes = width * ((bpp + 7) / 8);
    unsigned fifo  = (ctl & 0x10) ? 128 : 64;

    v->frame = verite_reg(v, FRAME_BASE) & 0xffffff;
    v->pitch = ((bytes - !(v->frame & 7)) / fifo * fifo) + (verite_reg(v, CRTC_OFFSET) & 0xffff);
    if (v->pitch < bytes)
        v->pitch = bytes;

    svga->render = verite_render;
    svga->bpp    = bpp;
    svga->hdisp = svga->hdisp_time = width;
    svga->htotal                   = total;
    svga->hblankstart              = width - 1;
    svga->hblank_end_val           = total - 1;
    svga->hblank_end_mask          = 0xfff;
    svga->dots_per_clock           = 1;
    svga->dispend = svga->vblankstart = lines;
    svga->vsyncstart                  = lines + front;
    svga->vtotal                      = lines + front + sync + back;
    svga->clock                       = (cpuclock * (double) (1ULL << 32)) / (60.0 * total * svga->vtotal);
    /* Beige: the timings above are in pixels. The SVGA core multiplies a line by
       the VGA character width (and doubles it for SR01 bit 3), which ran native
       modes at 60/9 Hz. */
    svga->char_width = 1;
    if (svga->seqregs[1] & 8)
        svga->clock /= 2.0;
    svga->interlace = svga->linedbl = svga->rowcount = 0;
    svga->split                                      = 0x1000;
    svga->monitor->mon_overscan_x = svga->monitor->mon_overscan_y = 0;
}

static void
verite_redraw(void *priv)
{
    verite_t *v            = priv;
    v->vga.svga.fullchange = changeframecount;
}

static uint32_t
verite_ext_read(void *priv, uint8_t reg, uint8_t len)
{
    verite_t *v      = priv;
    svga_t   *svga   = &v->vga.svga;
    uint32_t  status = 0;
    int       native = svga->render == verite_render;
    /* Beige: CRTCStatus as XFree86's v1kregs.h has it: the vertical state in
       bits 23:22 (01 front porch, 11 sync, 10 back porch), the scan lines left
       in 21:11, the horizontal state in 10:9. Windows 98's rend.drv waits for
       the vertical sync bits before it moves the frame base. */
    if (svga->cgastat & 8)
        status = 3u << 22;
    else if (svga->vc >= svga->dispend)
        status = (svga->vc < svga->vsyncstart ? 1u : 2u) << 22;
    if (svga->cgastat & 1)
        status |= 1u << 9;
    if (native && (svga->vc < svga->dispend))
        status |= ((uint32_t) (svga->dispend - svga->vc) & 0x7ff) << 11;

    uint32_t value = 0;
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = v->regs[r];
        if (r >= RAMDAC && r < RAMDAC + 16)
            byte = bt48x_ramdac_in(dac_ports[r & 3], r & 4, r & 8, v->ramdac, svga);
        else if (r >= CRTC_STATUS && r < CRTC_STATUS + 4)
            byte = status >> (8 * (r - CRTC_STATUS));
        else if (r >= CRTC_CTL && r < CRTC_CTL + 4)
            byte |= v->frame_flags >> (8 * (r - CRTC_CTL));
        value |= (uint32_t) byte << (8 * i);
    }
    return value;
}

static void
verite_ext_write(void *priv, uint8_t reg, uint32_t value, uint8_t len)
{
    verite_t *v = priv;
    for (unsigned i = 0; i < len; i++) {
        uint8_t r    = reg + i;
        uint8_t byte = value >> (8 * i);
        if (r >= RAMDAC && r < RAMDAC + 16) {
            bt48x_ramdac_out(dac_ports[r & 3], r & 4, r & 8, byte, v->ramdac, &v->vga.svga);
        } else {
            v->regs[r] = byte;
        }
    }
    if (reg < FRAME_BASE + 4 && reg + len > FRAME_BASE)
        v->frame_flags &= ~0x44000;
    if (reg < CRTC_STATUS && reg + len > CRTC_CTL) {
        svga_recalctimings(&v->vga.svga);
        verite_redraw(v);
    }
}

static uint32_t
verite_dma_read(void *priv, uint32_t address)
{
    const verite_t *v = priv;
    uint8_t         data[4];
    if (!(v->command & 4))
        return UINT32_MAX;
    dma_bm_read(address, data, sizeof(data), 4);
    return data[0] | ((uint32_t) data[1] << 8) | ((uint32_t) data[2] << 16) | ((uint32_t) data[3] << 24);
}

static const verite_board board = { verite_ext_read, verite_ext_write, verite_dma_read };

static void
verite_update_bank(verite_t *v)
{
    uint32_t bank = verite_core_bank(v->core) & 0xffe000;
    v->bank       = bank;
    /* Beige: Mode register (72h) as XFree86's v1kregs.h has it: bit 1 VGA
       mode, else native; bit 0 opens the banked A0000h window in native mode
       only. Native mode without bit 0 (XFree86 writes 00h) decodes neither. */
    if (!(v->command & 2) || !(v->mode & (MODE_VGA | MODE_VESA))) {
        mem_mapping_disable(&v->vga.svga.mapping);
        mem_mapping_disable(&v->banked);
    } else if (!(v->mode & MODE_VGA)) {
        mem_mapping_disable(&v->vga.svga.mapping);
        mem_mapping_enable(&v->banked);
    } else {
        mem_mapping_disable(&v->banked);
        mem_mapping_enable(&v->vga.svga.mapping);
    }
}

static void
verite_settle(verite_t *v)
{
    static const uint8_t endian_xor[] = { 0, 3, 1, 2 };
    uint32_t             status       = verite_core_status(v->core);
    v->endian                         = endian_xor[(status >> 8) & 3];
    uint8_t mode                      = verite_core_mode(v->core);
    if ((v->mode ^ mode) & (MODE_VGA | MODE_VESA)) {
        v->mode = mode;
        verite_update_bank(v);
        svga_recalctimings(&v->vga.svga);
        verite_redraw(v);
    }
    if (status & 2)
        verite_redraw(v);
    uint8_t asserted = status & 1;
    if (asserted != v->irq_asserted) {
        v->irq_asserted = asserted;
        pci_irq(v->pci_slot, PCI_INTA, 0, asserted, &v->irq_state);
    }
}

static void
verite_run(verite_t *v)
{
    verite_core_run(v->core, v->time_ns, v->vga.svga.vram, VRAM_SIZE, &board, v);
    verite_settle(v);
}

static void
verite_timer(void *priv)
{
    verite_t *v = priv;
    timer_advance_u64(&v->timer, TICK_US * TIMER_USEC);
    v->time_ns += TICK_US * 1000;
    verite_run(v);
}

static void
verite_vsync(svga_t *svga)
{
    verite_t *v    = svga->priv;
    v->frame_flags = (v->frame_flags ^ 0x10000) | 0x44000;
    if (verite_reg(v, CRTC_CTL) & 0x400) {
        verite_core_retrace(v->core);
        verite_settle(v);
    }
}

static uint32_t
verite_port_read(uint16_t port, uint8_t len, verite_t *v)
{
    uint8_t reg = port & 0xff;
    verite_run(v);
    if (reg >= 0x80)
        return verite_ext_read(v, reg, len);
    uint32_t value = verite_core_read(v->core, reg, len, v->vga.svga.vram, VRAM_SIZE);
    verite_settle(v);
    return value;
}

static void
verite_port_write(uint16_t port, uint32_t value, uint8_t len, verite_t *v)
{
    uint8_t reg = port & 0xff;
    verite_run(v);
    if (reg >= 0x80)
        verite_ext_write(v, reg, value, len);
    else {
        verite_core_write(v->core, reg, value, len, v->vga.svga.vram, VRAM_SIZE, &board, v);
        if (reg < 0x10)
            verite_run(v);
        if ((reg <= 0x48 && reg + len > 0x48) || (reg < 0x78 && reg + len > 0x72))
            verite_update_bank(v);
        verite_settle(v);
    }
}

static uint8_t
verite_in(uint16_t port, void *priv)
{
    return verite_port_read(port, 1, priv);
}
static uint16_t
verite_inw(uint16_t port, void *priv)
{
    return verite_port_read(port, 2, priv);
}
static uint32_t
verite_inl(uint16_t port, void *priv)
{
    return verite_port_read(port, 4, priv);
}
static void
verite_out(uint16_t port, uint8_t val, void *priv)
{
    verite_port_write(port, val, 1, priv);
}
static void
verite_outw(uint16_t port, uint16_t val, void *priv)
{
    verite_port_write(port, val, 2, priv);
}
static void
verite_outl(uint16_t port, uint32_t val, void *priv)
{
    verite_port_write(port, val, 4, priv);
}

static uint8_t
verite_vga_in(uint16_t port, void *priv)
{
    verite_t *v = priv;
    if (port >= 0x3c6 && port <= 0x3c9)
        return bt48x_ramdac_in(port, 0, 0, v->ramdac, &v->vga.svga);
    return vga_in(port, &v->vga);
}

static void
verite_vga_out(uint16_t port, uint8_t value, void *priv)
{
    verite_t *v = priv;
    if (port >= 0x3c6 && port <= 0x3c9)
        bt48x_ramdac_out(port, 0, 0, value, v->ramdac, &v->vga.svga);
    else
        vga_out(port, value, &v->vga);
    if (port == 0x3cf && v->vga.svga.gdcaddr == 6)
        verite_update_bank(v);
}

static uint8_t
verite_vram_read(verite_t *v, uint32_t addr)
{
    return v->vga.svga.vram[(addr ^ v->endian) & (VRAM_SIZE - 1)];
}

static void
verite_vram_write(verite_t *v, uint32_t addr, uint8_t value)
{
    addr                                = (addr ^ v->endian) & (VRAM_SIZE - 1);
    v->vga.svga.vram[addr]              = value;
    v->vga.svga.changedvram[addr >> 12] = changeframecount;
}

static uint8_t
linear_read(uint32_t addr, void *priv)
{
    return verite_vram_read(priv, addr & (BAR_SIZE - 1));
}
static void
linear_write(uint32_t addr, uint8_t val, void *priv)
{
    verite_vram_write(priv, addr & (BAR_SIZE - 1), val);
}

static uint8_t
banked_read(uint32_t addr, void *priv)
{
    verite_t *v = priv;
    return verite_vram_read(v, v->bank + (addr & 0xffff));
}

static void
banked_write(uint32_t addr, uint8_t val, void *priv)
{
    verite_t *v = priv;
    verite_vram_write(v, v->bank + (addr & 0xffff), val);
}

static void
verite_decode(verite_t *v, int enable)
{
    if (v->io_installed) {
        io_removehandler((uint16_t) v->io_installed << 8, 0x100,
                         verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        v->io_installed = 0;
    }
    io_removehandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    io_removehandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
    if (!enable)
        return;
    v->vga.svga.vga_enabled = !!(v->command & 1);
    if (v->command & 1) {
        io_sethandler(0x3c0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        if (!(v->vga.svga.miscout & 1))
            io_sethandler(0x3a0, 0x20, verite_vga_in, NULL, NULL, verite_vga_out, NULL, NULL, v);
        if (v->io_hi) {
            v->io_installed = v->io_hi;
            io_sethandler((uint16_t) v->io_hi << 8, 0x100,
                          verite_in, verite_inw, verite_inl, verite_out, verite_outw, verite_outl, v);
        }
    }
    if ((v->command & 2) && v->bar_hi)
        mem_mapping_set_addr(&v->linear, (uint32_t) v->bar_hi << 24, BAR_SIZE);
    else
        mem_mapping_disable(&v->linear);
    verite_update_bank(v);

    if (v->rom_bar & 1)
        mem_mapping_set_addr(&v->bios.mapping, v->rom_bar & ~(ROM_SIZE - 1), ROM_SIZE);
    else
        mem_mapping_disable(&v->bios.mapping);
}

static uint8_t
verite_pci_read(int func, int addr, int len, void *priv)
{
    const verite_t *v = priv;
    (void) len;
    if (func)
        return 0xff;
    switch (addr) {
        case 0x00:
            return 0x63;
        case 0x01:
            return 0x11;
        case 0x02:
            return 0x01;
        case 0x04:
            return v->command;
        case 0x07:
            return 2;
        case 0x08:
            return 2;
        case 0x0b:
            return 3;
        case 0x13:
            return v->bar_hi;
        case 0x14:
            return 1;
        case 0x15:
            return v->io_hi;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            return v->rom_bar >> ((addr - 0x30) * 8);
        case 0x3c:
            return v->irq_line;
        case 0x3d:
            return PCI_INTA;
        case 0x50:
            return v->pci_control;
        default:
            return 0;
    }
}

static void
verite_pci_write(int func, int addr, int len, uint8_t value, void *priv)
{
    verite_t *v = priv;
    (void) len;
    if (func)
        return;
    switch (addr) {
        case 0x04:
            v->command = value & 7;
            break;
        case 0x13:
            v->bar_hi = value;
            break;
        case 0x15:
            v->io_hi = value;
            break;
        case 0x30:
        case 0x31:
        case 0x32:
        case 0x33:
            {
                unsigned shift = (addr - 0x30) * 8;
                v->rom_bar     = ((v->rom_bar & ~(0xffU << shift)) | ((uint32_t) value << shift)) & 0xffff8001;
                break;
            }
        case 0x3c:
            v->irq_line = value;
            return;
        case 0x50:
            v->pci_control = value;
            return;
        default:
            return;
    }
    verite_decode(v, 1);
}

static int
verite_available(void)
{
    return rom_present(VERITE_ROM);
}

static void
verite_speed_changed(void *priv)
{
    verite_t *v = priv;
    svga_recalctimings(&v->vga.svga);
}

static void
verite_reset(void *priv)
{
    verite_t *v = priv;
    verite_core_reset(v->core);
    memset(v->regs, 0, sizeof(v->regs));
    v->command = 3;
    v->bar_hi = v->io_hi = v->irq_line = v->pci_control = 0;
    v->rom_bar                                          = 0xc0001;
    v->frame_flags                                      = 0;
    v->mode                                             = verite_core_mode(v->core);
    verite_decode(v, 1);
    verite_settle(v);
    verite_speed_changed(v);
}

static void *
verite_init(const device_t *info)
{
    verite_t *v = calloc(1, sizeof(*v));
    if (rom_init(&v->bios, VERITE_ROM, 0xc0000, ROM_SIZE, ROM_SIZE - 1, 0, MEM_MAPPING_EXTERNAL)) {
        free(v);
        return NULL;
    }

    v->core   = verite_core_new();
    v->ramdac = device_add(&bt485_ramdac_device);
    video_inform(VIDEO_FLAG_TYPE_SPECIAL, &verite_timing);
    svga_init(info, &v->vga.svga, v, VRAM_SIZE, verite_recalctimings,
              verite_vga_in, verite_vga_out, NULL, NULL);
    v->vga.svga.dac_hwcursor_draw = verite_hwcursor_draw;
    v->vga.svga.ramdac            = v->ramdac;
    v->vga.svga.vsync_callback    = verite_vsync;
    mem_mapping_add(&v->linear, 0, 0, linear_read, NULL, NULL, linear_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, v);
    mem_mapping_add(&v->banked, 0xa0000, 0x10000, banked_read, NULL, NULL, banked_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL, v);
    pci_add_card(PCI_ADD_NORMAL, verite_pci_read, verite_pci_write, v, &v->pci_slot);
    verite_reset(v);
    timer_add(&v->timer, verite_timer, v, 0);
    timer_set_delay_u64(&v->timer, TICK_US * TIMER_USEC);
    return v;
}

static void
verite_close(void *priv)
{
    verite_t *v = priv;
    timer_disable(&v->timer);
    timer_disable(&v->vga.svga.timer);
    mem_mapping_disable(&v->vga.svga.mapping);
    verite_decode(v, 0);
    mem_mapping_disable(&v->linear);
    mem_mapping_disable(&v->banked);
    mem_mapping_disable(&v->bios.mapping);
    svga_close(&v->vga.svga);
    verite_core_free(v->core);
    free(v->bios.rom);
    free(v);
}

const device_t verite_v1000_device = {
    .name          = "Rendition Vérité V1000",
    .internal_name = "verite_v1000",
    .flags         = DEVICE_PCI,
    .init          = verite_init,
    .close         = verite_close,
    .reset         = verite_reset,
    .available     = verite_available,
    .speed_changed = verite_speed_changed,
    .force_redraw  = verite_redraw
};
