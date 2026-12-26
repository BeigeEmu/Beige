/* SPDX-License-Identifier: GPL-2.0-or-later */
/* V2KPROBE's own tests, for the Verite V2100 and V2200 (v1kprobe.c with V2K defined).
   Each one runs in a mode the card's BIOS set, changes one thing and puts it back. */

/* ---- the BIOS, to two files: as the PC sees it, and as the chip's window shows it ---- */
static int
save_bios(const char *name, unsigned seg, u32 size)
{
    FILE    *o = fopen(name, "wb");
    u8 far  *p;
    u32      at;
    unsigned i;
    int      ok = o != NULL;
    for (at = 0; ok && (at < size); at += 512) {
        p = MK_FP(seg + (unsigned) (at >> 4), 0);
        for (i = 0; i < 512; i++)
            vbe[i] = p[i];
        ok = fwrite(vbe, 1, 512, o) == 512;
    }
    if (o && fclose(o))
        ok = 0;
    put("%s: %s\n", name, ok ? "written" : "NOT written (is the disk full?)");
    return ok;
}
static void
bios_shadow(void)
{
    u8 far *r = MK_FP(0xc000, 0);
    section("BIOS copy");
    if ((r[0] == 0x55) && (r[1] == 0xaa) && r[2] && (r[2] <= 0x80))
        save_bios("V2KBIOS.BIN", 0xc000, (u32) r[2] * 512);
    else
        put("no BIOS at C0000h\n");
    flush_out();
}
/* In native mode, BankSelect bit 31. Reads only. */
static void
bios_window(void)
{
    u32 bank = rd(R_BANK);
    section("BIOS through the chip's window");
    wr(R_BANK, 0x80000000UL);
    put("BankSelect %08lX\n", rd(R_BANK));
    save_bios("V2KROM0.BIN", 0xa000, 0x10000UL);
    wr(R_BANK, 0x80010000UL);
    save_bios("V2KROM1.BIN", 0xa000, 0x10000UL);
    wr(R_BANK, bank);
    check_back("BIOS window", R_BANK, bank, 0xffffffffUL);
    flush_out();
}

/* ---- interlace and the doubled lines, with both syncs off: the monitor gets no signal ---- */
#define CTL_OURS (0xaffffUL & ~0x14000UL) /* CRTCCtl without the bits that move by themselves */
static int line_double_safe;

static void
exp_v2k_crtc(void)
{
    u32    ctl = rd(R_CTL), test = rd(R_TEST), off = ctl & ~0xc00UL;
    double plain, hz;
    section("V2x00: interlace and doubled lines");
    wr(R_CTL, off);
    wait_ms(100);
    plain = show_rate("syncs off", vs_native);
    wr(R_CTL, off | 0x20000UL);
    wait_ms(100);
    hz = show_rate("syncs off, doubled lines", vs_native);
    /* Only when the timing stays the same is it shown on the monitor later. */
    line_double_safe = (plain > 0.0) && (hz > plain * 0.98) && (hz < plain * 1.02);
    wr(R_CTL, off | 0x80000UL);
    wait_ms(100);
    put("Interlace on: CRTCCtl %08lX CRTCTest %08lX\n", rd(R_CTL), rd(R_TEST));
    hz = show_rate("syncs off, interlace", vs_native);
    show_status(hz);
    wr(R_CTL, ctl);
    check_back("interlace", R_CTL, ctl, CTL_OURS);
    check_back("interlace", R_TEST, test, 0xffe0UL);
    flush_out();
}

/* ---- the palette ---- */
static u8 pal[768];
static void
pal_get(void)
{
    unsigned i;
    wb(R_DAC + 3, 0);
    for (i = 0; i < 768; i++)
        pal[i] = rb(R_DAC + 1);
}
static void
pal_put(void)
{
    unsigned i;
    wb(R_DAC, 0);
    for (i = 0; i < 768; i++)
        wb(R_DAC + 1, pal[i]);
}
/* Full red with no green and blue then tells how the palette was looked up: index 0 gives
   green, 1 to 63 no red, 64 and up red. Red = palette not used, yellow = the colour's own
   bits at the top of the index, green = at its bottom. */
static void
pal_test(void)
{
    unsigned i;
    u8       on = (rb(R_DAC + 6) & 2) ? 0xff : 0x3f;
    wb(R_DAC, 0);
    for (i = 0; i < 256; i++) {
        wb(R_DAC + 1, (i >= 64) ? on : 0);
        wb(R_DAC + 1, i ? 0 : on);
        wb(R_DAC + 1, 0);
    }
}

/* ---- pictures ---- */
static void
fill32(mode_t_ *m, u32 colour)
{
    u32 far *v    = MK_FP(0xa000, 0);
    u32      size = (u32) m->pitch * m->y, a;
    unsigned i;
    for (a = 0; a < size; a += 0x10000UL) {
        wr(R_BANK, a);
        for (i = 0; i < 0x4000; i++)
            v[i] = colour;
    }
}
/* The upper half in one colour, the lower half in another (256 colours). */
static void
fill_halves(mode_t_ *m, u8 top, u8 low)
{
    u8 far  *v    = MK_FP(0xa000, 0);
    u32      half = (u32) m->pitch * (m->y / 2), size = (u32) m->pitch * m->y, a;
    unsigned i;
    for (a = 0; a < size; a++) {
        i = (unsigned) a;
        if (!i)
            wr(R_BANK, a);
        v[i] = (a < half) ? top : low;
    }
}

enum { L_4444, L_BGR, L_PAL16, L_PAL32, L_VGA, L_DOUBLE, LOOKS };
static const struct {
    const char *name, *text, *ask, *keys;
    u8          bpp;
} looks[LOOKS] = {
    { "16-bit format 5 (4444)", "a green screen, then its colour may change", "It became... S = stayed green, R = red, B = black, O = other:", "SRBO", 16 },
    { "red and blue swapped", "a red screen, then its colour may change", "It became... S = stayed red, B = blue, O = other:", "SBO", 16 },
    { "palette at 16 bits", "a red screen, then its colour may change", "It became... S = stayed red, Y = yellow, G = green, O = other:", "SYGO", 16 },
    { "palette at 32 bits", "a red screen, then its colour may change", "It became... S = stayed red, Y = yellow, G = green, O = other:", "SYGO", 32 },
    { "native picture in VGA mode", "coloured stripes, then the picture may change", "The stripes... S = stayed, B = the screen went black, O = something else:", "SBO", 8 },
    { "doubled lines", "blue above and green below, then it may change", "It became... S = stayed half and half, A = all blue, O = other:", "SAO", 8 }
};

static void
v2k_look(int n)
{
    mode_t_ *m = find_mode(640, 480, (looks[n].bpp == 16) ? 15 : looks[n].bpp, looks[n].bpp);
    u32      ctl, bank;
    u8       cr1, mode;
    int      c;
    if (!m) {
        put("LOOK %d, %s: no such mode\n", n + 4, looks[n].name);
        return;
    }
    if ((n == L_DOUBLE) && !line_double_safe) {
        put("LOOK %d, %s: not shown, the timing changes with it\n", n + 4, looks[n].name);
        return;
    }
    cprintf("\r\nLook %d: %s.\r\n", n + 4, looks[n].text);
    ask("2 seconds each. Press the space bar.", " ");
    if (!set_vesa(m) || !is_native()) {
        bios_mode(3);
        put("LOOK %d, %s: mode %03X refused\n", n + 4, looks[n].name, m->mode);
        return;
    }
    bank = rd(R_BANK);
    ctl  = rd(R_CTL);
    cr1  = rb(R_DAC + 8);
    mode = rb(R_MODE);
    switch (n) {
        case L_4444: /* 0F00h: green in 565 and 555, red in 4444 */
            fill(m, (m->red_pos == 15) ? 0x0f00 : 0x0b00, 0);
            break;
        case L_BGR:
        case L_PAL16:
            fill(m, (m->red_pos == 15) ? 0xf800 : 0x7c00, 0);
            break;
        case L_PAL32:
            fill32(m, 0x00ff0000UL);
            break;
        case L_VGA:
            fill(m, 0, 1);
            break;
        default:
            fill_halves(m, 1, 2);
            break;
    }
    wr(R_BANK, bank);
    wait_ms(2000);
    switch (n) {
        case L_4444:
            wr(R_CTL, (ctl & ~15UL) | 5);
            break;
        case L_BGR:
            wr(R_CTL, ctl | 0x8000UL);
            break;
        case L_PAL16:
        case L_PAL32:
            pal_get();
            pal_test();
            wb(R_DAC + 8, cr1 & ~0x10);
            break;
        case L_VGA: /* video stays enabled, only the VGA is switched on beside it */
            wb(R_MODE, mode | 2);
            break;
        default:
            wr(R_CTL, ctl | 0x20000UL);
            break;
    }
    put("LOOK %d: mode %03X, CRTCCtl %08lX, Mode %02X, CR1 %02X (was %02X)\n", n + 4, m->mode, rd(R_CTL), rb(R_MODE),
        rb(R_DAC + 8), cr1);
    wait_ms(2000);
    if ((n == L_PAL16) || (n == L_PAL32)) {
        wb(R_DAC + 8, cr1);
        pal_put();
        if (rb(R_DAC + 8) != cr1) {
            put("RESTORE CR1 %02X, was %02X\n", rb(R_DAC + 8), cr1);
            errors++;
        }
    }
    wb(R_MODE, mode);
    wr(R_CTL, ctl);
    check_back(looks[n].name, R_CTL, ctl, CTL_OURS);
    if (rb(R_MODE) != mode) {
        put("RESTORE Mode %02X, was %02X\n", rb(R_MODE), mode);
        errors++;
    }
    bios_mode(3);
    c = ask(looks[n].ask, looks[n].keys);
    put("LOOK %d, %s: %c\n", n + 4, looks[n].name, c);
    flush_out();
}
static void
v2k_eyes(void)
{
    int i;
    for (i = 0; i < LOOKS; i++)
        v2k_look(i);
}
