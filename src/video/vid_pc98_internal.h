#ifndef EMU_VID_PC98_INTERNAL_H
#define EMU_VID_PC98_INTERNAL_H

#include <beige/pc98_log.h>
#include <beige/vid_pc98.h>

#define PC98_DEFAULT_ACTIVE_START 25u
#define PC98_DEFAULT_ACTIVE_END   425u
#define PC98_DEFAULT_TOTAL_LINES  440u
#define PC98_DEFAULT_VSYNC_LINES  8u
/* NEC Technical Data Book, hardware (1993), pp. 349/351: 21.0526 MHz
 * video clock, 30.4 us active and 40.28 us total. Keep the published clock
 * as an integer; text 2xWCLK is dot/4, graphics is dot/8 or dot/4. */
#define PC98_DOT_CLOCK_HZ 21052600u
/* 31.47 kHz (port 09A8h bit 0): the VGA-rate dot clock.  The GDCs' word
 * clocks are derived from it, so command execution speeds up with it. */
#define PC98_DOT_CLOCK_31K_HZ 25175000u
/* The PC-H98S runs its text GDC with the repeat bit set and AL=376, so its
 * high-resolution text screen is 752 lines; its 40 display cycles of 28
 * dots fill a 1120-dot line.  Size the frame buffer for that and keep the
 * usual 640x400 well inside it. */
#define PC98_MAX_LINES        800u
#define PC98_MAX_WIDTH        1120u

/* Beige: the PC-H98S 24-dot kanji font, see PC98_FONT24_PATH. */
#define PC98_FONT24_CELLS         (94u * 94u)
#define PC98_FONT24_GLYPH         72u
#define PC98_FONT24_SIZE          (PC98_FONT24_CELLS * PC98_FONT24_GLYPH)

typedef struct pc98_beige_t pc98_beige_t;

/* Where each GDC's picture sits in the frame buffer.
 *
 * The graphics GDC is a video sync slave of the text GDC (VSYNC command 6Eh
 * versus 6Fh).  At the end of each master VSYNC pulse the slave resets its
 * sync generator to line up with the master, and from then on each chip
 * runs its own SYNC timing (uPD7220 GDC Design Manual v3, section 4.25.1).
 * Both chips therefore start counting their back porch at the same raster
 * line and each begins its active display after its own VBP; horizontally,
 * each starts after its own HS + HBP.  The board overlays the two outputs.
 * Dragon Buster sets the graphics VBP 32 lines larger than the text VBP to
 * show its playfield below a two-row score bar.
 *
 * The frame is the union of both layers' active areas, in both directions,
 * so a game that narrows or shortens the picture gets a frame of that size
 * (Dragon Buster: 576x448) rather than a 640x400 frame with a black margin.
 *
 * Each chip also reports vertical blanking for its own active window.
 *
 * The offsets only have meaning while the two chips stay locked, that is
 * while their frame and line periods match.  Otherwise, and for interlaced
 * graphics, the layers keep their old shared 640-dot origin and blanking.
 *
 * The layout is computed once per frame, at raster line 0, so a frame is
 * drawn and presented with one geometry. */
typedef struct pc98_layout_t {
    unsigned start;   /* raster line of frame buffer row 0 */
    unsigned end;     /* raster line after the last frame buffer row */
    unsigned width;   /* frame width in dots */
    unsigned height;  /* frame height in frame buffer rows */
    unsigned active_start[2]; /* text, graphics: raster lines of each chip's */
    unsigned active_end[2];   /* active display, for its vertical blanking */
    unsigned text_dy; /* frame buffer row of the text layer's first line */
    unsigned graph_dy;
    unsigned text_dx; /* frame buffer column of the text layer's first dot */
    unsigned graph_dx;
    int      locked;
} pc98_layout_t;

typedef struct pc98_plane_map_t {
    pc98_beige_t *dev;
    uint8_t       plane;
} pc98_plane_map_t;

struct pc98_beige_t {
    pc98_video_t     core;
    monitor_t       *monitor;
    video_timing_t   timing; /* Beige: the card's own bus costs */
    uint32_t       (*linear_graphics)[PC98_MAX_WIDTH];
    /* Even entries mark cached graphics. Odd entries mark rows to interpolate. */
    uint8_t          linear_rows[PC98_MAX_LINES];
    pc_timer_t       scan_timer;
    uint32_t         frame_no;
    uint16_t         raster_line;
    pc_timer_t       gdc_timer;
    uint64_t         gdc_last_tsc;
    uint64_t         gdc_timer_usec;
    uint128_t        gdc_clock_remainder[2];
    uint128_t        gdc_clock_denominator[2];
    uint32_t         raster_clock_remainder;
    uint64_t         vram_page_deadline;
    uint8_t          gdc_write_wait[2];
    uint8_t          vram_write_read;
    uint8_t          in_vsync;
    uint8_t          in_vblank[2]; /* text, graphics GDC */
    pc98_layout_t    layout;       /* current frame; see pc98_update_layout */
    uint8_t          vrtc_armed;
    uint16_t         odd_line_level; /* 0..256 scale for hidden 200-line rasters */
    uint8_t          raster_phase;
    uint8_t          need_resize;
    uint8_t          output_override;
    uint8_t          memsw_dirty;
    void            *wab_gpu;
    mem_mapping_t    wab_map;
    uint8_t          wab_index;
    uint8_t          wab_regs[5];
#if PC98_LOG_ENABLED
    uint8_t          display_on; /* last presented state of video FF 7 */
    uint8_t          logged_state;
#endif
    uint8_t         *ipl;
    uint8_t         *font24;      /* optional; see PC98_FONT24_PATH */
    uint8_t         *font24_have; /* one bit per font24 cell that has dots */
    /* NEC uPD72120 AGDC: register n sits at I/O 4(n>>4)A(n&0F)h, so the
     * block runs from 40A0h to 4FAFh.  The firmware also writes 006Ah to say
     * which chip draws, but it issues the AGDC commands either way, so the
     * engine executes them as they arrive. */
    uint16_t         agdc[0x80];
    /* PGPORT (43AEh) carries PUT/GET data; the command sets the address. */
    uint16_t         agdc_port;
    uint32_t         agdc_port_addr;
    int              agdc_port_left;
    uint8_t         *firmware_banks;
    rom_t           *sound_bios;
    const uint8_t   *ide_bios;
    uint8_t          ipl_bank;
    uint8_t          ipl_h98s;
    /* Experiment: RAM behind the F0000h-FFFFFh window while 43Dh selects 12h. */
    uint8_t          h98s_shadow[0x10000];
    mem_mapping_t    h98s_shadow_map;
    /* Experiment: the H98S E0000h-E3FFFh window as its own 16 KiB store,
     * independent of the A0000h text VRAM. */
    uint16_t         ext_tvram[0x2000];
    /* Experiment: linear RAM behind the H98S A4000h-A7FFFh window, which
     * the ITF POST writes and verifies like plain memory. */
    uint8_t          h98_cgram[0x4000];
    mem_mapping_t    h98_cgram_map;
    uint8_t          flash_bank;
    uint8_t          ems[0x10000];
    uint8_t          backup_ram[PC98_BACKUP_RAM_SIZE];
    mem_mapping_t    ipl_low_map;
    mem_mapping_t    tvram_map;
    mem_mapping_t    cg_map;
    /* PC-H98S additionally exposes the text and CG windows at E0000h and
     * E4000h; the normal A0000h/A4000h windows stay mapped as well. */
    mem_mapping_t    tvram_hi_map;
    mem_mapping_t    cg_hi_map;
    mem_mapping_t    gvram_map[6];
    /* Four extra plane windows for the PC-H98S 128 KiB GVRAM block. */
    mem_mapping_t    gvram_hi_map[4];
    mem_mapping_t    ipl_high_map;
    mem_mapping_t    ipl_reset_map;
    mem_mapping_t    ide_bios_map;
    /* BX4 063Ch flash window at D8000h: the IDE BIOS (bank 3), the PCI
     * BIOS or the ACFG ROM (bank 0); see flash_window_out(). */
    uint8_t          flash_window;
    mem_mapping_t    pci_bios_map;
    void            *onboard_gd5430;
    pc98_plane_map_t plane_map[6];
    /* BX4 BIOS shadow: the RAM hidden under C0000h-FFFFFh, reached through
     * the 80000h-9FFFFh window (0461h) and shown at E8000h-FFFFFh by 053Dh. */
    uint8_t         *shadow_ram;
    uint8_t          window_bank;
    uint8_t          window_a_bank; /* 0463h: A0000h-BFFFFh RAM window bank */
    uint8_t          ram_bios_ctrl;
    uint8_t          vram_detach;   /* 0EAAh: detach planar/text VRAM from CPU bus */
    uint8_t          display_relay; /* 0FACh: display output relay */
    mem_mapping_t    window_map;
    pc98_plane_map_t plane_hi_map[4];
};

static inline unsigned
pc98_gdc_clock_divisor(const pc98_beige_t *d, unsigned index)
{
    /* Text always uses the fast clock, except for the PC-H98S high-resolution
     * mode: there the GDC runs at 1.5 MHz so that one display cycle covers
     * 28 dot clocks and 40 cycles fill the 1120-dot line (see
     * pc98_text_cycle_dots()).  Graphics uses the physical SW2-8 selection
     * reported at PPI port 31h bit 7, not BIOS bookkeeping RAM. */
    if (!index) {
        if (d->ipl_h98s && (d->core.text_gdc.mode & 0x08u))
            return 14u;
        return 4u;
    }
    return d->core.graph_clock_fast ? 4u : 8u;
}

static inline uint32_t
pc98_dot_clock_hz(const pc98_beige_t *d)
{
    return (d->core.display_freq & 1u) ? PC98_DOT_CLOCK_31K_HZ : PC98_DOT_CLOCK_HZ;
}

pc98_beige_t *pc98_active_display(void);
void     pc98_gdc_sync(pc98_beige_t *d);
void     pc98_arm_raster(pc98_beige_t *d, unsigned first_vsync_us);
void     pc98_scan_tick(void *priv);

#endif
