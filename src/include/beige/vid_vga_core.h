/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VGA/EGA core: a register-exact model of IBM's EGA and VGA
 *          (CRT controller, sequencer, graphics controller, attribute
 *          controller and DAC), written from IBM's technical references.
 *
 *          It works on an svga_t, which stays the register file and the
 *          outward interface other code reads (8514/A, XGA, Voodoo
 *          passthrough, capture cards): a card opts in with
 *          vgacore_init() after svga_init(), and svga_recalctimings(),
 *          svga_set_poll() and the memory mapping then go through the core.
 *
 *          What it does differently from the old core (vid_svga.c):
 *            - the beam position is computed from the time, so Input
 *              Status 1, the vertical retrace interrupt and register
 *              writes land where the CRTC really is;
 *            - a scanline is drawn in pieces, up to the beam, before a
 *              register or DAC write that changes the picture, so
 *              mid-line palette and border changes show where they happen;
 *            - the whole raster the monitor shows (the border between
 *              blanking and display included) is drawn line by line;
 *            - text attributes follow the references: underline, cursor in
 *              the foreground colour, cursor and character blink at their
 *              own rates, 9th dot, panning, line compare;
 *            - one pixel pipeline (memory -> serializer -> attribute
 *              controller -> DAC) for every mode, EGA differences by flags.
 *
 * Authors: Beige contributors.
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef VIDEO_VGA_CORE_H
#define VIDEO_VGA_CORE_H

/* vgacore_t.flags */
#define VGACORE_EGA         0x0001 /* IBM EGA: no DAC, write-only registers, EGA CRTC fields */
#define VGACORE_IRQ_LEVEL   0x0002 /* the retrace interrupt is level triggered (MCA) */
#define VGACORE_NO_IRQ      0x0004 /* no interrupt line wired */
#define VGACORE_BLANK_CLIP  0x0008 /* horizontal blanking ends at the line's end and never covers the active display */
#define VGACORE_PACKED_C4   0x0010 /* chain 4 (and doubleword mode) packs: CPU byte A is plane A & 3, offset A >> 2 */

/* EGA monitor kinds (vgacore_t.ega_monitor). */
#define VGACORE_MON_ECD     0 /* Enhanced Color Display: 64 colours at 350 lines, CGA colours at 200 */
#define VGACORE_MON_CD      1 /* Color Display (5153): IRGB */
#define VGACORE_MON_MD      2 /* Monochrome Display (5151): video + intensity */

/* ext.mem_org: where the CPU's address bits and the address counter's go in word
   (odd/even) and doubleword (chain 4) mode, which move one or two of them down to the
   plane address's low bits. 0: the core's own way. */
#define VGACORE_ORG_IBM     1 /* 64 KB a plane, IBM's bits, whatever memory is fitted */
#define VGACORE_ORG_WD256   2 /* Western Digital's, for 256 KB, 512 KB and 1 MB */
#define VGACORE_ORG_WD512   3
#define VGACORE_ORG_WD1M    4
#define VGACORE_ORG_V7      5 /* Video Seven's and Headland's: four 256 KB banks of IBM's, with the
                                 changes org_v7 turns on. The card's cpu_bank resolves the bits that
                                 come down: offset bits 0-15 the address in the window (4 KB start
                                 added), 16 and 17 the replacements for address bits 0 and 1, 18-19
                                 the bank; the address counter's bits 16-17 are the bank */

/* ext.org_v7 */
#define VGACORE_V7_EXT256   0x01 /* chain 4 and doubleword mode take the next two bits down, not two they have */
#define VGACORE_V7_SEQ4     0x02 /* chain 4 stores at consecutive addresses (read in byte mode) */
#define VGACORE_V7_SEQ2     0x04 /* odd/even the same */
#define VGACORE_V7_LIN128   0x08 /* planar: address bit 16 goes through */
#define VGACORE_V7_WORD8    0x10 /* pix8 in word mode: the counter counts pairs of addresses, the two a character takes */

#define VGACORE_LINE_MAX    5120 /* dots in one scanline's buffer */
#define VGACORE_IDX_BLACK   0x100 /* line_idx: the screen is off (SR01 bit 5, CR17 bit 7) */

/* How the CPU reaches the memory with the registers as they are: worked out
   once and used until one of them changes (cpu_path() in vid_vga_core.c). */
typedef struct vgacore_path_t {
    uint64_t gr;       /* the registers it is for: GR00-GR07, */
    uint64_t sr;       /* ... SR02-SR05, GR08 and Misc Output */
    uint32_t vram_max; /* ... and the memory; 0: none */
    uint32_t base;     /* the window; size 0: not decoded */
    uint32_t size;
    uint32_t pmask;    /* plane_mask() */
    uint32_t olimit;   /* with a bank set: vram_max, or UINT32_MAX where the card maps the offset itself */
    uint8_t  oshift;   /* an offset's byte address: offset << oshift (2 outside chain 4) */
    uint32_t planes;   /* SR02 as FFh a plane */
    uint32_t keep;     /* GR08 the same */
    uint32_t sr_on;    /* set/reset: the planes it is on for, */
    uint32_t sr_val;   /* ... and their values */
    uint32_t page;     /* odd/even: what takes A0's place */
    uint8_t  addr;     /* PATH_* */
    uint8_t  raddr;
    uint8_t  data;
    uint8_t  banked;   /* the bank registers count in this map */
    uint8_t  wm;       /* the write mode, */
    uint8_t  fn;       /* ... and GR03, as they count (ext.no_sr) */
} vgacore_path_t;

typedef struct vgacore_t {
    uint32_t flags;
    vgacore_path_t path;
    int64_t  line_extra; /* ext.line_adj in ticks */
    int      ega_monitor;   /* VGACORE_MON_*, EGA only */
    int      mono_color;    /* mono EGA: the phosphor colour (DISPLAY_* style 0 white, 1 green, 2 amber) */

    /* Timing, in timer units (32.32 TSC). */
    uint64_t char_ticks;    /* one character clock */
    uint128_t line_start_full; /* timestamp of the current line's character 0 */
    int      line_running;  /* the line sequencer runs (line_start_full is valid) */

    /* CRTC geometry in character clocks / scanlines, from the registers. */
    int htotal;             /* characters per line */
    int hdispend;           /* first character after the display */
    int hblank_start;
    int hblank_end;         /* compared on hblank_end_mask bits */
    int hblank_end_mask;
    int hsync_start;
    int hsync_end;          /* compared on 5 bits */
    int skew;               /* display enable skew, characters */
    int vtotal;             /* lines per frame */
    int vdispend;
    int vblank_start;
    int vblank_end;         /* compared on vblank_end_mask bits */
    int vblank_end_mask;
    int vsync_start;
    int vsync_end;          /* compared on 4 bits */
    int line_compare;
    int dots;               /* dots per character: 8 or 9 (a card's timing_hook: 6 to 10) */
    int dot_div;            /* 1 or 2 (SR01 bit 3); a card's timing_hook: 4 too (Matrox's zoom) */
    double dot_clock;       /* Hz */
    int    bad_clock_logged; /* a non-finite or absurd clock was reported */

    /* Visible raster (what the monitor shows), in characters/lines from the
       start of the line/frame, and in output pixels. */
    int vis_hstart;         /* first visible character (the end of horizontal blanking) */
    int vis_hchars;         /* visible characters per line */
    int vis_vstart;         /* first visible line (the end of vertical blanking) */
    int vis_lines;
    int out_w;              /* output pixels per visible line */
    int out_h;
    int act_x;              /* the active display within it */
    int act_y;
    int act_w;
    int act_h;
    int half_out;           /* output every other dot (disable_doubling with a halved dot clock) */
    int out_div;            /* dots an output pixel takes: 1, 2 (half_out) or ext.dot_skip */
    int out_ph;             /* the first one shown, so that they start with the display */
    int out_rep;            /* screen buffer pixels each of the output pixels above goes to: 2 for a
                               double-scanned 320-pixel mode, to keep its shape. Nothing else here, nor
                               svga->hdisp, has it in: a card's pointer and video window needn't know */

    /* Vertical state. */
    int vc;                 /* vertical counter: the line the beam is on */
    int row_scan;           /* row scan counter (0 .. CR09 max scan line) */
    int dscan;              /* double scan: lines shown twice (CR09 bit 7) */
    int dscan_ff;           /* which of the two */
    int dscan_n;            /* ext.dscan34: the source line's place in its group of four */
    int vdisp_on;           /* vertical display enable */
    int line_cmp_hit;       /* the line compare has reset the address this frame */
    uint32_t ma_row;        /* start address of the current character row */
    uint32_t ma_line;       /* address counter at the start of this scanline */
    uint32_t start_latch;   /* start address, latched at the start of vertical retrace */
    uint32_t fb_latch;      /* ext.fb_start of this frame */
    int      pan_latch;     /* pixel panning for this frame (latched with the start address) */
    int      presetrow;     /* CR08 preset row scan */
    uint32_t ma_hi;         /* ext.ma_wrap: the bits past 15 of this part of the frame */
    int      frame;         /* frame counter: cursor and attribute blink */
    int      retrace_irq;   /* the vertical retrace interrupt is pending (Input Status 0 bit 7) */
    uint8_t  irq_state;

    /* The scanline being drawn. */
    int      line_y;        /* its row in the output (-1: not a visible line) */
    int      drawn_chars;   /* characters of it already drawn */
    int      line_active;   /* the line shows display (not only border) */
    int      line_pan;      /* pixel panning used on this line */
    uint32_t line_buf[VGACORE_LINE_MAX];
    int      line_lo;       /* output rows drawn this frame */
    int      line_hi;

    /* Output. */
    uint32_t pal_out[256];  /* attribute controller output (DAC index) -> RGB */
    uint32_t ega_pal[64];   /* EGA: the 6 colour lines -> RGB, for the monitor in use */
    int      pal_dirty;
    uint32_t border_rgb;

    /* Text blink: on/off states for this frame. */
    int cursor_blink_on;
    int attr_blink_on;

    /* Light pen (EGA). */
    uint16_t lightpen;
    int      lightpen_latched;
    int      pen_hit;       /* the pen's character was drawn in this frame, */
    int      pen_x;         /* ... at this dot of the screen buffer, */
    int      pen_y;
    uint16_t pen_ma;        /* ... from this address */

    /* Other registers and straps. */
    int      ega_switches;  /* EGA configuration switches (SW1-SW4, 1 = open) */
    uint8_t  feature_ctl;   /* Feature Control (3?A write) */
    uint8_t  vga_enable_3c3; /* 3C3 bit 0 */
    uint8_t  cr07_open;      /* CR07 bits a card keeps writable under CR11 bit 7, besides bit 4 */
    uint8_t  gpos[2];       /* EGA graphics 1 and 2 position registers */

    /* An SVGA card's extensions. Set back to IBM's values at every
       recalctimings, before timing_hook, which sets what the card's own
       registers ask for (a card calls svga_recalctimings() when they change). */
    struct {
        uint32_t ma_mask;     /* the address counter's width (all ones: no limit but the memory) */
        uint32_t start_hi;    /* start address bits past CR0C/0D, ORed in when it is latched */
        uint32_t cursor_hi;   /* the same for the cursor address */
        int      start_add;   /* characters added to the start address, after that shift (a Korean card's delayed text) */
        int      cursor_add;  /* the same for the cursor address */
        int      start_shift; /* the start address is in units of 1 << start_shift addresses */
        int      row_mul;     /* CR13 units a character row (interlaced: a row of the whole picture) moves on by: 2 */
        int      row_hi;      /* CR13 bits past 7 */
        int      win_b0_64k;  /* the window at B0000h is 64 KB (a Hercules card's two pages); the card sizes its mapping */
        int      win_a0_128k; /* the window is A0000h-BFFFFh whatever GR06 bits 2-3 say (ATI's ATI3D bit 2); the card
                                 sizes its mapping */
        uint32_t row_step;    /* when not 0, what a character row moves on by, whatever CR13 says */
        int      hmul;        /* 2, 4, 8: 16, 32, 64 dots a character clock, shown as that many 8-dot characters */
        int      ilace;       /* interlaced: a field draws every other row; the vertical counts are a field's */
        int      spare_disp;  /* blanking never covers the display */
        int      hblank_more; /* characters the horizontal blanking lasts past its end's match (S3's EHB+64) */
        int      pix8;        /* 256 colours at a dot a pixel: 8 bytes (2 addresses) a character, straight to the DAC;
                                 2: characters of 4 dots, one address each (c->dots 4);
                                 3: a pixel a dot whatever its bytes (ext.hicolor: 2, 3 or 4), so a character takes 4, 6
                                 or 8 addresses */
        int      col8;        /* 256 colours as mode 13h has them (a byte two dots, four bytes an address, doubleword
                                 addressing), whatever GR05, AR10 and CR14 say */
        int      pix4p;       /* packed 4-bit pixels. 1: even ones in bits 0-3 and at DAC 0nh, odd ones in bits 4-7 and at DAC
                                 n0h; 2: even ones in bits 4-7, all at DAC 0nh (a DAC with a 4-bit pixel port); 3: even
                                 ones in bits 0-3, all at DAC 0nh */
        int      pix2;        /* 4 colours at 16 dots an address (with hmul 2). 1: planes 3-2, then 1-0, make each two dots;
                                 2: dots 0-7 from planes 0 and 2, 8-15 from planes 1 and 3.
                                 2 colours: 3 and 4, dots 0-7 from plane 0, 8-15 from plane 1, colours 0 and 1 or 0 and 7 */
        int      vdouble;     /* show every line twice (a 200-line field on a TV) */
        int      half_dots;   /* the dots come in pairs at a fast clock: show one of each */
        int      hicolor;     /* 15, 16, 24 or 32: the DAC takes 2, 3 or 4 bytes as a 5-5-5, 5-6-5, 8-8-8 or 8-8-8-x pixel,
                                 low byte (blue) first; a byte is a dot with pix8, two without */
        int      hicolor_rgb; /* ... 24 and 32. 1: red first, blue last; 2: green, red, blue; 3 (32): a byte that does
                                 not show, then blue, green, red */
        int      hicolor_lut; /* ... each part of it through the palette (gamma correction); 2: indexed by the field widened by repeating its top bits; 3: by the field's own value (Matrox) */
        int      hicolor_mix; /* ... 15: pixels with bit 15 set are palette entries, the number in their low byte */
        int      lut_base;    /* the palette entries the DAC looks up start here (0 or 256: the Banshee's 512-entry CLUT,
                                 vidProcCfg DESKTOP_CLUT_SEL) */
        int      dot_skip;    /* show one dot of so many (0: the core decides) */
        int      fb;          /* a plain frame buffer, by the card's registers: neither the CRTC's address registers
                                 nor the modes of the sequencer and the graphics controller have a part in it. 1: packed
                                 pixels (with pix8 3 and hicolor, or pix4p); 2: 16 colours in planes. The hook sets the
                                 raster. Interlaced (ilace), a field's line n is the buffer's line 2n + field;
                                 double scanned (dscan), lines 2n and 2n + 1 show line n */
        uint32_t fb_start;    /* ... the byte of vram[] it starts at (2: a multiple of 4), latched at vertical retrace; may
                                 be changed at any time */
        uint32_t fb_step;     /* ... and the bytes a line moves on by; the same */
        int      fb_split;    /* ... and the line compare applies: the lines after it start again from address 0
                                 (a card whose frame buffer is the VGA CRTC's: NVIDIA's packed modes, the Matrox chips'
                                 Power Graphic mode) */
        int      fb_half;     /* ... and each of its lines shows on two scanlines, as with dscan, whatever CR09 says (the
                                 Banshee's vidProcCfg half mode) */
        int      fb_rep;      /* ... and each shows on so many scanlines, on top of dscan or fb_half (0 and 1: one; the
                                 Matrox chips' vertical zoom, CR09 bits 0-4 + 1) */
        int      fb_swap;     /* ... and the display reads byte b of it from b ^ fb_swap within its 32-bit word (1-3): the
                                 Verite's RISC keeps pixels big-endian in a little-endian word (3 at 8 bpp, 2 at 16) */
        int      fb_mapped;   /* ... and every 32-bit word of it is read where the card's fb_map hook says (the Rage
                                 128's tiled scanout) */
        uint32_t fb_mask;     /* ... and the display reaches vram[] through this mask of 32-bit word addresses (0: the
                                 memory's size; a card that keeps display-only copies past it, the Rage 128's GPU
                                 snapshots) */
        int      pan_off;     /* 256 colours and up, pix4p 2: AR13 does nothing (a path past the panning) */
        int      pan_lo;      /* 256 colours and up: AR13 counts pixels in bits 0-1, not 1-2; 2: in bits 0-2 */
        int      pan_add;     /* 16-colour graphics: dots the picture stands further left than AR13 says */
        int      dword;       /* the CRTC addresses as in doubleword mode, whatever CR14 and CR17 say, and no count by 2
                                 or 4 (CR17 bit 3, CR14 bit 5): S3's CR31 bit 3, which "overrides" them (Trio64 book) */
        int      gfx;         /* graphics whatever GR06 bit 0 says (S3's enhanced modes take the pixels past the
                                 attribute controller, CR3A bit 4: Windows' VDD leaves GR06 at 04h after a DOS box) */
        int      chain4;      /* chain 4 whatever SR04 bit 3 says */
        int      packed;      /* chain 4 and doubleword mode pack, as VGACORE_PACKED_C4 (a card that reaches memory
                                 linearly in some modes only); 2: only the CPU's chain 4, not the display's
                                 doubleword mode */
        int      direct;      /* ... and the CPU's window is that memory's bytes: the map mask, the bit mask, the write and
                                 read modes, set/reset, rotation and logic functions have no part in it (with chain4 and
                                 packed: the Matrox chips' Power Graphic mode) */
        int      expand;      /* chain 4 writes: bits 3-0 choose fg or bg for the 4 pixels at the address */
        int      col8_ar14;   /* 256 colours with AR10 bit 7 set: AR14 bits 0-3 take the place of DAC bits 4-7 */
        int      mem_org;     /* VGACORE_ORG_* */
        int      org_a16;     /* ... WD1M: word mode's low address bit is A16 (CA15), as in 256 and 512 KB, not A18 (CA17) */
        int      oe_page;     /* ... and Misc Output bit 5 picks the odd/even page, as on IBM's */
        int      org_v7;      /* VGACORE_V7_*, with VGACORE_ORG_V7 */
        int      ma_wrap;     /* the address counter is 16 bits: it stays in the 64 K addresses it starts in;
                                 2: and so does the memory address made from it in word mode (S3's CR32 bit 6) */
        uint32_t split_hi;    /* address bits past 15 the line compare leaves in place */
        uint32_t font_hi;     /* plane address bits past 15 of the character maps */
        int      card_write;  /* CPU writes go through mem_write below */
        uint32_t ma_add;      /* added to the address counter after ma_mask; 18 bits stay */
        int      ma_19;       /* ... 19 bits do (2 MB) */
        uint32_t disp_add;    /* plane addresses added to what the display reads outside fb, the character maps too, once
                                 the address is worked out: a VGA that stands elsewhere in the card's memory (the
                                 Banshee's vgaInit0 base). The CPU's side is mem_map's */
        int      font_plane;  /* text: plane 3 holds character map A (bit 0), B (bit 1) */
        int      font_sel;    /* ... both maps are the plane's 8 KB block font_sel - 1 (0: where SR03 says) */
        int      font_rows;   /* text: the map goes by row: row r of character n is byte r * 256 + n; one map */
        int      ul_odd;      /* text: every odd colour is underlined and attribute bit 3 only picks the map */
        int      cur_steady;  /* the cursor does not blink */
        int      cur_slow;    /* ... or blinks at half the rate */
        int      cur_add;     /* added to the cursor's first and last row (ATI35 bit 6) */
        int      dscan34;     /* three of every four source lines take two scanlines, the fourth one (ATI31) */
        int      blink_half;  /* VSYNCs the cursor is on, and then off (0: the VGA's 8) */
        int      blink_chr;   /* text: characters blink every so many VSYNCs (0: the VGA's 32, half of them on) */
        int      blink_chr_on; /* ... and show for this many of them */
        int      cur_xor;     /* ... and inverts the character's dots instead of filling them */
        int      xattr;       /* text: plane 3 holds a third byte for each character. 1: the dots it lights on the
                                 underline row, in place of the underline; 2: bit 7 underline, 6 reverse,
                                 5 a line on row ol_row, 4 blink */
        int      ol_row;
        int      rows_x2;     /* a character's rows, the cursor's and the preset row scan count two scanlines each */
        int      no_border;   /* the border is black */
        int      own_border;  /* the border is border_rgb (vgacore_set_border()), not AR11 through the palette */
        int      no_pas;      /* the display ignores the attribute controller's palette address source (AR index bit 5):
                                 a card's own CRTC, outside the VGA's attribute path (Mach64 accelerator CRTC) */
        uint32_t border_rgb;
        uint32_t border_hi;   /* high colour: the border's bytes after AR11, the second in bits 0-7, the third in 8-15, with
                                 bit 16 set (0: AR11 in each) */
        int      sload_ma;    /* SR01 bit 2 also clocks the address counter every 2nd character */
        uint8_t  expand_fg;
        uint8_t  expand_bg;
        /* The CPU reaches the memory through a wrong bus or chip size setting (a BIOS sizing
           it): where byte a (plane a & 3 of address a >> 2) lands, past the memory for nowhere.
           NULL: in its place. The second argument is the svga_t. */
        uint32_t (*mem_map)(uint32_t a, void *svga);
        uint32_t vram_limit;  /* the CPU reaches no byte at or above this (0: vram_max), as past the memory: writes lost,
                                 reads FFh. Like vram_max it never cuts bank 0 (a card that must, maps with mem_map) */
        int      mem_256k;    /* the memory ends at 256 KB for the CPU and the display, as IBM's: whatever is fitted */
        int      c4_a16;      /* chain 4 and doubleword mode past 256 KB: address bits 16-17 take the place of 0-1
                                 (the core's own way keeps A14-A15 there in the first 64 KB) */
        int      no_sr;       /* CPU writes: 1: set/reset is off; 2: and in chain 4 the rotation, the logic function, write
                                 modes 2 and 3 (they are 0) and read mode 1 too. The bit mask and write mode 1 stay */
        int      line_adj;    /* dots a scanline takes more (or less) than its character clocks */
        int      blank;       /* the card holds the picture blanked: black everywhere, border and pointer too */
        int      vstatus;     /* how long Input Status 1 bit 3 stays set: 0 to CR11's retrace end, 1 to the frame's end,
                                 2 to the end of vertical blanking (Rage 128, CRTC_GEN_CNTL bit 17) */
        int      no_scroff;   /* SR01 bit 5 (screen off) does not blank: the card's own CRTC drives the picture */
    } ext;
    int field;                  /* interlaced: the field being drawn (1: the odd rows) */

    void    *frame_priv_internal; /* the core's own tables (vid_vga_core.c) */

    /* Card hooks; NULL keeps IBM's behaviour. */
    double (*clock_hz)(struct svga_t *svga, int sel); /* dot clock for Misc Output bits 2-3 (sel) */
    void   (*timing_hook)(struct svga_t *svga);       /* after the CRTC geometry is read, before the raster is laid out */
    /* What a card's bank registers add to the offset in the window, for the CPU address
       A0000h + a, in every map (NULL: svga->read_bank and write_bank, A0000h maps only). */
    /* The registers the CRTC takes its timing from, when they are not svga->crtc
       (a panel's shadow registers): CR00 to CR18. */
    const uint8_t *timing_regs;
    uint32_t (*cpu_bank)(struct svga_t *svga, uint32_t a, int write);
    void    *card;                                    /* the card's own state, for its hooks */
    /* The vertical retrace interrupt's line, when it is not ISA IRQ 2/9 (a PCI card's INTA):
       called with 1 while the interrupt is out, 0 once it is not. */
    void   (*irq_hook)(struct svga_t *svga, int out);
    /* A card's own write data path (ext.card_write): the byte at CPU offset off goes to plane
       address poff of the planes enabled for it. The hook reads and writes vram[poff << 2 | plane];
       the core has marked it. And, after every read, the address the latches were loaded from. */
    void   (*mem_write)(struct svga_t *svga, uint32_t off, uint32_t poff, uint8_t planes, uint8_t val);
    void   (*mem_read)(struct svga_t *svga, uint32_t poff);
    /* A hardware pointer. Called for every line of the display (line: its number in the picture, so
       an interlaced field's are two apart) as it starts, with draw 0: is the pointer on it? Such a
       line is never skipped as unchanged, and is passed again with draw 1 once it is drawn, for the
       hook to change its dots through vgacore_char_cell(). With keep_idx set at the first call the
       second has the dots' DAC indexes in line_idx as well. */
    int    (*pointer)(struct svga_t *svga, int line, int draw);
    /* With ext.fb_mapped: the 32-bit word of vram[] the display reads for the linear word address
       ma (fb_start / 4 and on, fb_step bytes a line). Called for each word, from the display only. */
    uint32_t (*fb_map)(struct svga_t *svga, uint32_t ma);
    /* ... and how many words from ma on follow each other in vram[] too, at least 1 (NULL: 1). */
    int (*fb_run)(struct svga_t *svga, uint32_t ma);
    /* With ext.fb: the memory the display reads in place of vram[] (NULL: vram[]), through
       ext.fb_mask, which must then be set. For a card whose frame buffer is not its VGA memory
       (the i810's, gathered through its GTT): the CPU and the VGA modes keep vram[]. No CPU write
       marks it, so no line from it is ever skipped as unchanged. */
    uint8_t *fb_mem;

    /* A card that remaps the picture (the P70's plasma panel): with keep_idx
       set, line_idx holds every dot's attribute controller output (DAC
       index, or VGACORE_IDX_BLACK) beside line_buf; line_hook is called after
       a line went out, with its first output row, its row count (doubled
       lines) and its width in the screen buffer. A line the core skips as
       unchanged is neither drawn nor passed to the hook: a card that changes
       its mapping calls vgacore_invalidate(). */
    int      keep_idx;
    uint16_t line_idx[VGACORE_LINE_MAX];
    void   (*line_hook)(struct svga_t *svga, int y, int rows, int w);
    /* EGA: a light pen. pen_pos: is the pen on the screen, and where (0.0 to 1.0 of the window)?
       pen_lit: is there light enough at this dot of the screen buffer to trigger it? Called once
       a frame at most, when the frame is drawn. */
    int    (*pen_pos)(struct svga_t *svga, double *x, double *y);
    int    (*pen_lit)(struct svga_t *svga, int x, int y);
    /* A card with its own text renderer (JEGA): called at the end of every
       visible line, after the core drew it and before it goes out; it draws
       over the display part through vgacore_char_cell(). The core then
       never skips a line as unchanged. */
    void   (*line_render)(struct svga_t *svga);
    /* EGA: a card's own 64-colour monitor table for 200-line ([0]) and
       350-line ([1]) modes, in place of the IBM monitor's. */
    const uint32_t *ega_pal_src[2];
    /* For tests: when set, the core calls this instead of blitting a frame. */
    void (*frame_done)(struct svga_t *svga, void *priv);
    void *frame_priv;
    int past_logged; /* an access through a bank past the memory was logged */
} vgacore_t;

/* Make svga a core card. Call after svga_init(); flags are VGACORE_*. */
extern void     vgacore_init(svga_t *svga, uint32_t flags);
extern void     vgacore_close(svga_t *svga);
/* Reset the registers to their power-on state (all zero, display off). */
extern void     vgacore_reset(svga_t *svga);

/* Port I/O, for 3B0h-3DFh (the card's own handler calls these). */
extern void     vgacore_out(uint16_t addr, uint8_t val, svga_t *svga);
extern uint8_t  vgacore_in(uint16_t addr, svga_t *svga);

/* The palette part of a RAMDAC chip model (3C6h-3C9h): the core's on a card
   that runs on it, else the old code's. */
extern void     svga_out(uint16_t addr, uint8_t val, void *priv);
extern uint8_t  svga_in(uint16_t addr, void *priv);

static inline void
vgacore_pal_out(uint16_t addr, uint8_t val, svga_t *svga)
{
    if (svga->vgacore)
        vgacore_out(addr, val, svga);
    else
        svga_out(addr, val, svga);
}

static inline uint8_t
vgacore_pal_in(uint16_t addr, svga_t *svga)
{
    return svga->vgacore ? vgacore_in(addr, svga) : svga_in(addr, svga);
}

/* Korean (KSC 5601) text, a line_render hook: two character cells whose
   codes make a Hangul or Hanja are drawn from the card's font ROM
   (fontdatksc5601, svga's ksc5601_* settings; vid_vga_ksc5601.c). */
extern void     vgacore_ksc5601_line(svga_t *svga);

/* Memory (the A0000h-BFFFFh window). */
/* Set by an XGA attached to the VGA: its memory test watches the VGA's cycles. */
extern void (*vgacore_xga_write_test)(uint32_t addr, uint8_t val, void *priv);
extern uint8_t (*vgacore_xga_read_test)(uint32_t addr, void *priv);
/* The core's memory handlers on svga->mapping (a coprocessor that took the
   window over gives it back with them). */
extern void     vgacore_restore_mapping(svga_t *svga);
extern void     vgacore_write(uint32_t addr, uint8_t val, void *priv);
/* Lets compiled code do the writes to A0000-AFFFF (vga_window, cpu.h), if
   every one through the handlers of map, whose write_b is vgacore_write(),
   only stores its bytes as the registers are now. */
extern void     vgacore_window_set(const mem_mapping_t *map);
extern void     vgacore_writew(uint32_t addr, uint16_t val, void *priv);
extern uint8_t  vgacore_read(uint32_t addr, void *priv);
extern uint16_t vgacore_readw(uint32_t addr, void *priv);
extern void     vgacore_writel(uint32_t addr, uint32_t val, void *priv);
extern uint32_t vgacore_readl(uint32_t addr, void *priv);
/* For a card with handlers of its own (a linear aperture, drawing assists): the
   offset a window address stands for, banks and all (-1: not decoded); accesses at
   such an offset, or one in a linear aperture, through the same data path (no
   cycles taken); and a note that the card wrote byte a of vram[] itself. */
extern int32_t  vgacore_cpu_offset(svga_t *svga, uint32_t addr, int write);
extern void     vgacore_write_at(svga_t *svga, uint32_t off, uint8_t val);
extern void     vgacore_writew_at(svga_t *svga, uint32_t off, uint16_t val);
extern void     vgacore_writel_at(svga_t *svga, uint32_t off, uint32_t val);
extern uint8_t  vgacore_read_at(svga_t *svga, uint32_t off);
extern uint16_t vgacore_readw_at(svga_t *svga, uint32_t off);
extern uint32_t vgacore_readl_at(svga_t *svga, uint32_t off);
extern void     vgacore_mark(svga_t *svga, uint32_t a);
/* An accelerator that shares the VGA's memory (the Mach32's) wrote byte a of vram[]: while the
   VGA shows the picture (the accelerator's CRTC is off), the core must draw it again. */
#define VGACORE_ACCEL_MARK(svga, dev, a)                  \
    do {                                                  \
        if ((svga)->vgacore && !(dev)->on)                \
            vgacore_mark((svga), (a));                    \
    } while (0)
/* The processor's time for such an access, for a card that does not include cpu.h. */
extern void     vgacore_take_cycles(int n);
/* Where in vram[] the byte at such an offset is in chain 4. */
extern uint32_t vgacore_chain4_addr(svga_t *svga, uint32_t off);
/* With ext.mem_org: the byte of vram[] at plane a & 3 of address counter value a >> 2, as the display would read
   it without the row scan substitutions (a drawing engine that shares the CRTC's memory organization). */
extern uint32_t vgacore_org_addr(svga_t *svga, uint32_t a);

/* Timing and display. svga_recalctimings() and svga_set_poll() call these
   for a core card. */
extern void     vgacore_recalctimings(svga_t *svga);
extern void     vgacore_poll(void *priv);
extern void     vgacore_set_poll(svga_t *svga);

/* Draw the current line up to the beam, before something that changes
   the picture. */
extern void     vgacore_catch_up(svga_t *svga);
/* Anything that changes the picture without a CPU write through the core or
   a port write through vgacore_out() (a card's own registers, memory written
   behind the core's back): every line is drawn again. */
extern void     vgacore_invalidate(svga_t *svga);
extern void     vgacore_set_border(svga_t *svga, int on, uint32_t rgb);
/* A card changed ext's CPU side (chain4, expand, card_write, mem_map, mem_org, org_v7)
   outside its timing_hook. */
extern void     vgacore_path_changed(svga_t *svga);

/* The DAC's width: RAMDAC_6BIT or RAMDAC_8BIT. */
extern void     vgacore_set_ramdac_type(svga_t *svga, int type);

/* The beam: the character clock in the line and the line in the frame. */
extern void     vgacore_beam(svga_t *svga, int *hc, int *vc);
/* Is it in the vertical retrace (Input Status 1 bit 3, without reading it)? */
extern int      vgacore_vretrace(svga_t *svga);

/* For a line_render hook, on the line being drawn: the display memory
   offset (plane address) and the CRTC address counter of display character
   k, and its dots in the line buffer (dots * dot_div of them; NULL when it
   is not shown). */
extern uint32_t  vgacore_char_addr(svga_t *svga, int k);
extern uint32_t  vgacore_char_ma(svga_t *svga, int k);
extern uint32_t *vgacore_char_cell(svga_t *svga, int k);
/* The 1-byte path's colour for a DAC index. */
extern uint32_t  vgacore_idx_rgb(svga_t *svga, uint8_t idx);
/* ... is the cursor on that character and this row, and a 4-bit text colour
   through the attribute controller and the DAC. */
extern int       vgacore_char_cursor(svga_t *svga, int k);
extern uint32_t  vgacore_text_rgb(svga_t *svga, int colour);
/* BEIGE_VGA_LEGACY_CORE: 1 the old core, 0 the new one, -1 not set. */
extern int      vgacore_env_override(void);

/* Is the old core to be used for core cards? The environment variable says so,
   else Preferences > Cores (vga_legacy_core). */
extern int      vgacore_legacy_forced(void);

#endif /*VIDEO_VGA_CORE_H*/
