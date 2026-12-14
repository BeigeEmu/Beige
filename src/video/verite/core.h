/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef VIDEO_VERITE_CORE_H
#define VIDEO_VERITE_CORE_H

typedef struct verite_core verite_core;

typedef struct verite_board {
    uint32_t (*read)(void *opaque, uint8_t reg, uint8_t len);
    void (*write)(void *opaque, uint8_t reg, uint32_t value, uint8_t len);
    uint32_t (*dma_read)(void *opaque, uint32_t address);
} verite_board;

verite_core *verite_core_new(void);
/* A V2100 or V2200: the RISC's ROM is `rom` (the board's BIOS as the host
   sees it, `len` bytes), and the triangle and fill engines are there. */
void         verite_core_set_v2x00(verite_core *core, const uint8_t *rom, size_t len);
/* Beige: a V1000 board with a flash part the RISC reads (Creative's 3D Blaster
   PCI, CT6240): `len` bytes (128 KB) at FFF00000h, mirrored over the ROM's
   area, in place of the synthesized ROM. Its words are big-endian, as the
   RISC fetches them. */
void         verite_core_set_flash(verite_core *core, const uint8_t *flash, size_t len);
void         verite_core_free(verite_core *core);
/* Trace the RISC's next `count` instructions into the log (debug_cmd dev trace). */
void         verite_core_trace(verite_core *core, uint64_t count);
/* The RISC's and the engines' state into the log (debug_cmd dev state). */
void         verite_core_dump(const verite_core *core);
void         verite_core_reset(verite_core *core);
uint32_t     verite_core_read(verite_core *core, uint8_t reg, uint8_t len,
                              const uint8_t *vram, size_t size);
void         verite_core_write(verite_core *core, uint8_t reg, uint32_t value, uint8_t len,
                               uint8_t *vram, size_t size, const verite_board *board, void *opaque);
void         verite_core_run(verite_core *core, uint64_t now_ns, uint8_t *vram, size_t size,
                             const verite_board *board, void *opaque);
void         verite_core_retrace(verite_core *core);
/* The end of a captured video input field (`odd` or even): Intr's and
   riscintr's VideoInOddIntr/VideoInEvenIntr. */
void         verite_core_vin_field(verite_core *core, int odd);
uint32_t     verite_core_status(verite_core *core);
uint32_t     verite_core_bank(const verite_core *core);
uint8_t      verite_core_mode(const verite_core *core);

#endif
