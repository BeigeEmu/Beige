/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Definitions for the ROM image handler.
 *
 * Authors: Fred N. van Kempen, <decwiz@yahoo.com>
 *
 *          Copyright 2018-2019 Fred N. van Kempen.
 */
#ifndef EMU_ROM_H
#define EMU_ROM_H

#include <stddef.h>

#define FLAG_INT                                  1
#define FLAG_INV                                  2
#define FLAG_AUX                                  4
#define FLAG_REP                                  8

#define bios_load_linear(a, b, c, d)              bios_load(a, NULL, b, c, d, 0)
#define bios_load_linearr(a, b, c, d)             bios_load(a, NULL, b, c, d, FLAG_REP)
#define bios_load_aux_linear(a, b, c, d)          bios_load(a, NULL, b, c, d, FLAG_AUX)
#define bios_load_linear_inverted(a, b, c, d)     bios_load(a, NULL, b, c, d, FLAG_INV)
#define bios_load_aux_linear_inverted(a, b, c, d) bios_load(a, NULL, b, c, d, FLAG_INV | FLAG_AUX)
#define bios_load_interleaved(a, b, c, d, e)      bios_load(a, b, c, d, e, FLAG_INT)
#define bios_load_interleavedr(a, b, c, d, e)     bios_load(a, b, c, d, e, FLAG_INT | FLAG_REP)
#define bios_load_aux_interleaved(a, b, c, d, e)  bios_load(a, b, c, d, e, FLAG_INT | FLAG_AUX)

typedef struct rom_t {
    uint8_t      *rom;
    int           sz;
    uint32_t      mask;
    mem_mapping_t mapping;
} rom_t;

typedef struct rom_path_t {
    char               path[1024];
    struct rom_path_t *next;
} rom_path_t;

extern rom_path_t rom_paths;
extern rom_path_t asset_paths;

extern void asset_add_path(const char *path);

extern void rom_add_path(const char *path);

extern uint8_t  rom_read(uint32_t addr, void *priv);
extern uint16_t rom_readw(uint32_t addr, void *priv);
extern uint32_t rom_readl(uint32_t addr, void *priv);

extern void rom_write(uint32_t addr, uint8_t val, void *priv);
extern void rom_writew(uint32_t addr, uint16_t val, void *priv);
extern void rom_writel(uint32_t addr, uint32_t val, void *priv);

extern void  asset_get_full_path(char *dest, size_t size, const char *fn);

extern void  rom_get_full_path(char *dest, size_t size, const char *fn);

extern FILE *asset_fopen(const char *fn, char *mode);
extern int   asset_getfile(const char *fn, char *s, int size);
extern int   asset_present(const char *fn);

extern FILE *rom_fopen(const char *fn, char *mode);
extern int   rom_getfile(const char *fn, char *s, int size);
extern int   rom_present(const char *fn);

extern int rom_load_linear_oddeven(const char *fn, uint32_t addr, int sz,
                                   int off, uint8_t *ptr);
extern int rom_load_linear(const char *fn, uint32_t addr, int sz,
                           int off, uint8_t *ptr);
extern int rom_load_interleaved(const char *fnl, const char *fnh, uint32_t addr,
                                int sz, int off, uint8_t *ptr);

extern uint8_t  bios_read(uint32_t addr, void *priv);
extern uint16_t bios_readw(uint32_t addr, void *priv);
extern uint32_t bios_readl(uint32_t addr, void *priv);

extern int bios_load(const char *fn1, const char *fn2, uint32_t addr, int sz,
                     int off, int flags);
extern int bios_load_quad(const char *fn1, const char *fn2, const char *fn3,
                          const char *fn4, uint32_t addr, int sz, int off);
extern int bios_load_intel(const char *fn1, const char *fn2, int sz, int invert);

/* The rom_init functions' images are freed after the devices at a hard reset. A device that frees
   one before that does it with rom_free(). */
extern uint8_t *rom_image_new(size_t sz);
extern void rom_free(rom_t *rom);
extern void rom_close(void);
extern int rom_init(rom_t *rom, const char *fn, uint32_t address, int size,
                    int mask, int file_offset, uint32_t flags);
extern int rom_init_data(rom_t *rom, const uint8_t *data, uint32_t address,
                         int size, int mask, uint32_t flags);
extern int rom_init_oddeven(rom_t *rom, const char *fn, uint32_t address, int size,
                            int mask, int file_offset, uint32_t flags);
extern int rom_init_interleaved(rom_t *rom, const char *fn_low,
                                const char *fn_high, uint32_t address,
                                int size, int mask, int file_offset,
                                uint32_t flags);

/* Beige: BIOS override (the BIOS tester; --sys-bios / --vid-bios).  When set,
   the machine's own BIOS files are ignored and this image (pieces already
   merged) is laid at the top of the BIOS window; the first video BIOS that
   the primary add-in card maps at C0000-DFFFF gets vid_bios_override. */
typedef struct bios_override_t {
    uint8_t *data;
    uint32_t size;
} bios_override_t;

extern bios_override_t sys_bios_override;
extern bios_override_t vid_bios_override;
extern int             vid_bios_override_armed;
/* Set when --sys-bios gave the image: the machine's custom BIOS file
   ([Machine] custom_bios) is then not used. */
extern int             sys_bios_override_cli;
/* The ROM size the board asked for the last time the override took its BIOS
   (0 if it never did). */
extern uint32_t        sys_bios_override_board_size;
/* The largest motherboard BIOS size a bios_only probe asked for. */
extern uint32_t        bios_probe_size;

extern int  bios_override_load_file(bios_override_t *ovr, const char *fn);
extern void bios_override_clear(bios_override_t *ovr);
/* Lay an image of size bytes at the top of a window of win bytes, mirrored
   down when smaller, its top win bytes when larger. */
extern void bios_override_place(uint8_t *dst, uint32_t win, const uint8_t *img, uint32_t size);
extern uint32_t bios_override_window(uint32_t size);
extern void bios_override_swap64k(uint8_t *dst, uint32_t win);

/* Beige: called with every file rom_present()/rom_fopen() is asked for. */
extern void (*rom_probe_hook)(const char *fn);

#endif /*EMU_ROM_H*/
