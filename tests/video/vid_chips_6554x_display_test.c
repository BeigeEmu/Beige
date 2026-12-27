/*
 * Beige: the Chips & Technologies 65545/65548 (src/video/vid_chips_6554x.c) on the
 * old VGA core: the width of a 640x480 picture in 8, 16 and 24 bits a pixel. The
 * CRTC counts bytes, so a character clock is 8, 4 or 8/3 pixels; the blanking, which
 * vid_svga.c works out in character clocks, must not cut the picture. And the
 * hardware pointer's lines, which an interlaced display shows field by field.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/video/vid_chips_6554x.c"
#include "vid_svga_core_stubs.h"

/* The CRTC's write protection (vid_chips_45x.c): nothing is protected here. */
uint8_t chips_crtc_wmask(uint8_t xr15, uint8_t cr11, uint8_t idx) { (void) xr15; (void) cr11; (void) idx; return 0xff; }
int device_get_config_int(const char *name) { return !strcmp(name, "memory") ? 1024 : 0; }
int rom_present(const char *fn) { (void) fn; return 1; }
int
rom_init(rom_t *rom, const char *fn, uint32_t address, int size, int mask, int file_offset, uint32_t flags)
{
    (void) rom; (void) fn; (void) address; (void) size; (void) mask; (void) file_offset; (void) flags;
    return 0;
}
void
pci_add_card(uint8_t type, uint8_t (*read)(int func, int addr, int len, void *priv), void (*write)(int func, int addr, int len, uint8_t val, void *priv), void *priv, uint8_t *slot)
{
    (void) type; (void) read; (void) write; (void) priv; (void) slot;
}
void
video_inform_card(video_timing_t *timing, const video_timings_t *desc, int type, monitor_t *monitor)
{
    (void) type; (void) monitor;
    memset(timing, 0, sizeof(*timing));
    timing->desc = desc;
}

static void
reg(chips_6554x_t *chips, uint16_t port, uint8_t index, uint8_t val)
{
    chips_6554x_out(port, index, chips);
    chips_6554x_out(port + 1, val, chips);
}

/* 640x480 in this many bytes a pixel, blanked from two characters after the picture on. */
static int
width(chips_6554x_t *chips, int bytes, uint8_t xr06)
{
    const int chars = 80 * bytes;
    const int total = chars + 60;
    const int blank = chars + 2;
    const int end   = total - 6;

    chips_6554x_out(0x3c2, 0xe3, chips);
    reg(chips, 0x3c4, 1, 0x01);
    reg(chips, 0x3c4, 4, 0x0e);
    reg(chips, 0x3ce, 5, 0x00);
    reg(chips, 0x3ce, 6, 0x05);
    reg(chips, 0x3d4, 0x11, 0x00);
    reg(chips, 0x3d4, 0x00, (total - 5) & 0xff);
    reg(chips, 0x3d4, 0x01, chars - 1);
    reg(chips, 0x3d4, 0x02, blank & 0xff);
    reg(chips, 0x3d4, 0x03, 0x80 | (end & 0x1f));
    reg(chips, 0x3d4, 0x05, (end & 0x20) << 2);
    reg(chips, 0x3d4, 0x06, 0x0b);
    reg(chips, 0x3d4, 0x07, 0x3e);
    reg(chips, 0x3d4, 0x09, 0x40);
    reg(chips, 0x3d4, 0x12, 0xdf);
    reg(chips, 0x3d4, 0x13, chars & 0xff);
    reg(chips, 0x3d4, 0x17, 0xe3);
    reg(chips, 0x3d6, 0x06, xr06);
    reg(chips, 0x3d6, 0x17, (((total - 5) >> 8) & 1) | ((blank >> 8) << 4));
    reg(chips, 0x3d6, 0x28, 0x10);
    (void) chips_6554x_in(0x3da, chips);
    chips_6554x_out(0x3c0, 0x10, chips);
    chips_6554x_out(0x3c0, 0x01, chips);
    chips_6554x_out(0x3c0, 0x20, chips);
    svga_recalctimings(&chips->svga);
    return chips->svga.hdisp;
}

/* How many lines of a 32x32 pointer are wrong: each line holds its number in its first five
   pixels. A frame, or both its fields. */
static int
pointer_errors(chips_6554x_t *chips, int interlace)
{
    static uint32_t  row[64];
    static bitmap_t  bmp;
    svga_t          *svga  = &chips->svga;
    const uint32_t   at    = 0x40000;
    int              wrong = 0;

    for (int y = 0; y < 2048; y++)
        bmp.line[y] = row;
    svga->monitor->target_buffer = &bmp;
    svga->interlace              = interlace;
    svga->hdisp                  = 32;
    svga->x_add                  = 0;
    chips->dr[8]                 = 1;
    chips->cursor_col[0]         = 0;
    chips->cursor_col[1]         = 1;
    for (int y = 0; y < 32; y++) {
        memset(&svga->vram[at + (y * 8)], 0, 8);
        svga->vram[at + (y * 8) + 1] = y << 3;
    }
    for (int field = 0; field <= interlace; field++) {
        svga->hwcursor_latch.addr = at;
        svga->hwcursor_latch.x    = 0;
        svga->hwcursor_oddeven    = field;
        for (int y = field; y < 32; y += 1 + interlace) {
            int n = 0;

            chips_6554x_hwcursor_draw(svga, y);
            for (int x = 0; x < 5; x++)
                n = (n << 1) | (row[x] & 1);
            wrong += (n != y);
        }
    }
    return wrong;
}

int
main(void)
{
    static const struct {
        int     bytes;
        uint8_t xr06;
        int     bpp;
    } modes[] = {
        { 1, 0x00,  8 },
        { 2, 0x0c, 16 },
        { 3, 0x08, 24 },
        { 1, 0x00,  8 }  /* nothing stays behind */
    };
    static uint32_t six_to_8[256];
    int             failed = 0;
    chips_6554x_t  *chips;

    video_6to8 = video_8togs = video_8to32 = six_to_8;
    stubs_init(1);
    vga_legacy_core = 1;
    chips = chips_6554x_init(&chips_65548_pci_device);
    chips_6554x_pci_write(0, 0x04, 1, 0x03, chips);
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        const int w = width(chips, modes[i].bytes, modes[i].xr06);

        if ((w != 640) || (chips->svga.bpp != modes[i].bpp)) {
            printf("%d bpp: %d pixels wide at %d bpp, not 640\n", modes[i].bpp, w, chips->svga.bpp);
            failed++;
        }
    }
    for (int i = 0; i < 2; i++) {
        const int wrong = pointer_errors(chips, i);

        if (wrong) {
            printf("%s pointer: %d of 32 lines wrong\n", i ? "interlaced" : "progressive", wrong);
            failed++;
        }
    }
    printf("C&T 6554x display on the old core: %d failed\n", failed);
    return failed != 0;
}
