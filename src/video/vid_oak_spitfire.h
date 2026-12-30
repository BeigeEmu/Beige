/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Oak Spitfire family (OTI-64111, OTI-64317): shared state of
 *          vid_oak_spitfire.c (VGA core, PCI), vid_oak_spitfire_mm.c
 *          (memory-mapped registers: co-processor, cursor, video) and
 *          vid_oak_spitfire_3d.c (the 64317's 3D engine).
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef VIDEO_OAK_SPITFIRE_H
#define VIDEO_OAK_SPITFIRE_H

#define SPITFIRE_64111 0
#define SPITFIRE_64317 1

#define SPITFIRE_HELD  16

struct vinput_t;
struct tv_module_t;

typedef struct spitfire_cop_map_t {
    uint32_t base;
    uint16_t width;  /* minus one */
    uint16_t height; /* minus one */
    uint8_t  format;
    int      rgb24; /* format 2 is three bytes a pixel (64317) */
} spitfire_cop_map_t;

typedef struct spitfire_t {
    svga_t        svga;
    rom_t         bios_rom;
    mem_mapping_t linear_mapping;
    mem_mapping_t mmio_mapping;

    int      chip;
    uint16_t device_id;
    uint8_t  revision;
    uint32_t vram_size;
    int      hicolor;
    int      core;      /* on the VGA core (vid_vga_core.c), not vid_svga.c */
    int      cur_frame; /* ... the frame its cursor was latched in */

    uint8_t pci_regs[256];
    uint8_t slot;
    uint8_t irq_state;

    uint8_t  ext_idx;
    uint8_t  regs[256];
    uint8_t  xio_idx;
    uint8_t  xio[256];
    uint8_t  xio_raw[256];
    uint16_t xio_base;
    /* the 64111's indexed 16-bit video registers (extended I/O C8h-CFh) */
    uint16_t vx[1024];
    uint16_t vx_widx;
    uint16_t vx_ridx;

    uint8_t mm[256];
    /* 64317: MMIO 100h-1FFh (the video windows' YV12 chroma addresses at
       1B8h/1C8h), a store */
    uint8_t mm_hi[256];
    /* 64317: the 3D engine, at MMIO 1000h (vid_oak_spitfire_3d.c) */
    struct w5_t *w5;

    void *i2c;

    /* Co-processor (offsets 10h-7Fh). */
    spitfire_cop_map_t maps[4];
    int                cop_busy;
    uint32_t           cop_ops;

    /* A TextBlt whose glyph the CPU writes to the frame buffer aperture. */
    struct {
        uint8_t  data[8192];
        uint32_t need;  /* bytes it waits for, 0 = none */
        uint32_t got;
        int      ready; /* data[] is being drawn */
    } host;

    /* 64317: copies waiting for the 3D engine's next picture. */
    struct {
        spitfire_cop_map_t maps[4];
        uint8_t            mm[0x70]; /* 10h-7Fh */
    } held[SPITFIRE_HELD];
    int num_held;

    /* Video: the media bus capture and the video window. */
    void               *decoder;  /* the SAA711x */
    void               *tda8425;
    void               *tea6320;
    struct vinput_t    *vin;
    struct tv_module_t *tv;
    int                 tv_on;
    uint32_t            cap_frames;
    int                 cap_field;
    int                 cap_logged;
    uint8_t             vid_regs[256];
    pc_timer_t          cap_timer;
    int                 win_pitch; /* the video window's line pitch, bytes */
} spitfire_t;

extern int  spitfire_log_level(void);
extern void spitfire_set_log_level(int lvl);
extern void spitfire_log(int lvl, const char *fmt, ...);

/* Memory written past the CPU's path: len bytes from a on. */
extern void    spitfire_mark(spitfire_t *spf, uint32_t a, int len);
extern void    spitfire_update_irq(spitfire_t *spf);
extern void    spitfire_xr_write(spitfire_t *spf, uint8_t idx, uint8_t val);
extern uint8_t spitfire_xr_read(spitfire_t *spf, uint8_t idx);
extern uint8_t spitfire_mm_read(spitfire_t *spf, uint8_t addr);
extern void    spitfire_mm_write(spitfire_t *spf, uint8_t addr, uint8_t val);
extern void    spitfire_cop_release(spitfire_t *spf);
extern int     spitfire_3d_waiting(spitfire_t *spf);
extern void    spitfire_3d_flip_asked(spitfire_t *spf);
extern void    spitfire_3d_flipped(spitfire_t *spf);
extern void    spitfire_cop_host_write(spitfire_t *spf, uint32_t val, int bytes);
extern void    spitfire_hwcursor_draw(svga_t *svga, int displine);
extern void    spitfire_overlay_draw(svga_t *svga, int displine);
/* On the VGA core: the cursor and the video windows on line line of the picture,
   p its w pixels, idx (8 bits a pixel, when a window is keyed) their palette indexes. */
extern int     spitfire_cursor_on(spitfire_t *spf, int line);
extern void    spitfire_cursor_line(spitfire_t *spf, int line, uint32_t *p, int w);
extern int     spitfire_windows_on(spitfire_t *spf, int line, int *keyed);
extern void    spitfire_windows_line(spitfire_t *spf, int line, uint32_t *p, const uint16_t *idx, int w);
extern void    spitfire_cop_init(spitfire_t *spf);
extern void    spitfire_video_init(spitfire_t *spf);
extern void    spitfire_video_close(spitfire_t *spf);
extern void    spitfire_video_vblank(spitfire_t *spf);
extern void    spitfire_video_mm_write(spitfire_t *spf, uint8_t addr, uint8_t val);
extern uint8_t spitfire_video_mm_read(spitfire_t *spf, uint8_t addr);
extern void    spitfire_cursor_update(spitfire_t *spf);
extern void    spitfire_vx_write(spitfire_t *spf, uint16_t idx, uint16_t val);
extern uint16_t spitfire_vx_read(spitfire_t *spf, uint16_t idx);
extern void    spitfire_video_xio_a0_write(spitfire_t *spf, uint8_t val);
/* The 64317's 3D engine: whole registers, mask the bits written. */
extern void     spitfire_3d_init(spitfire_t *spf);
extern void     spitfire_3d_close(spitfire_t *spf);
extern void     spitfire_3d_reset(spitfire_t *spf);
extern int      spitfire_3d_irq(const spitfire_t *spf);
extern uint32_t spitfire_3d_read(spitfire_t *spf, uint32_t addr);
extern void     spitfire_3d_write(spitfire_t *spf, uint32_t addr, uint32_t val, uint32_t mask);

/* The TV part's options (RV111 and Warp 5): channel list and the rest. */
#define SPITFIRE_TV_CONFIG                                                                 \
    {                                                                                      \
        .name           = "tv_channels",                                                   \
        .description    = "TV channel list (M3U)",                                         \
        .type           = CONFIG_FNAME,                                                    \
        .default_string = NULL,                                                            \
        .default_int    = 0,                                                               \
        .file_filter    = "Channel lists (*.m3u *.m3u8)|*.m3u,*.m3u8",                     \
        .spinner        = { 0 },                                                           \
        .selection      = { { 0 } },                                                       \
        .bios           = { { 0 } }                                                        \
    },                                                                                     \
    {                                                                                      \
        .name           = "tv_plan",                                                       \
        .description    = "TV channel plan",                                               \
        .type           = CONFIG_SELECTION,                                                \
        .default_string = NULL,                                                            \
        .default_int    = 0,                                                               \
        .file_filter    = NULL,                                                            \
        .spinner        = { 0 },                                                           \
        .selection      = {                                                                \
            { .description = "The board's own (PAL B/G, Philips FI1216)", .value = 0 },    \
            { .description = "PAL B/G (Western Europe: E2-E69, S1-S41)", .value = TV_PLAN_PAL_BG + 1 }, \
            { .description = "PAL I (UK, Ireland: 21-69)",              .value = TV_PLAN_PAL_I + 1 }, \
            { .description = "PAL D/K (Eastern Europe: R1-R12, 21-69)", .value = TV_PLAN_PAL_DK + 1 }, \
            { .description = "PAL D/K (China: DS-1 to DS-68)",          .value = TV_PLAN_PAL_DK_CN + 1 }, \
            { .description = "NTSC broadcast (2-69, Philips FI1236)",   .value = TV_PLAN_NTSC_AIR + 1 }, \
            { .description = "NTSC cable (1-125, Philips FI1236)",      .value = TV_PLAN_NTSC_CABLE + 1 }, \
            { .description = ""                                                        }   \
        },                                                                                 \
        .bios           = { { 0 } }                                                        \
    },                                                                                     \
    {                                                                                      \
        .name           = "tv_audio_out",                                                  \
        .description    = "TV audio out",                                                  \
        .type           = CONFIG_SELECTION,                                                \
        .default_string = NULL,                                                            \
        .default_int    = 1,                                                               \
        .file_filter    = NULL,                                                            \
        .spinner        = { 0 },                                                           \
        .selection      = {                                                                \
            { .description = "Not connected",            .value = 0 },                     \
            { .description = "Sound card line input",    .value = 1 },                     \
            { .description = "Sound card CD input",      .value = 2 },                     \
            { .description = "Host directly",            .value = 3 },                     \
            { .description = ""                                     }                      \
        },                                                                                 \
        .bios           = { { 0 } }                                                        \
    },                                                                                     \
    VINPUT_CONFIG

#endif
