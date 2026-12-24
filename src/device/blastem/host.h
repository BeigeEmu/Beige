/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          What BlastEm's Mega Drive parts expect of the program around
 *          them.  It takes the place of BlastEm's own blastem.h, render.h,
 *          system.h, util.h and others; megadrive.c implements it.
 *
 *          GNU General Public License version 3 or later, see COPYING.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef BLASTEM_HOST_H
#define BLASTEM_HOST_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pixel.h"

/* There is no window but the picture. */
#define headless 0

enum {
	FRAMEBUFFER_ODD,
	FRAMEBUFFER_EVEN,
	NUM_FRAMEBUFFERS
};

enum {
	DEBUG_PLANE,
	DEBUG_VRAM,
	DEBUG_CRAM,
	DEBUG_COMPOSITE,
	NUM_DEBUG_TYPES
};

typedef struct system_header system_header;
struct system_header {
	uint16_t (*get_open_bus_value)(system_header *system);
	uint8_t  enter_debugger;
};

typedef struct vdp_context vdp_context;

typedef struct audio_source audio_source;

audio_source *render_audio_source(const char *name, uint64_t master_clock, uint64_t sample_divider, uint8_t channels);
void render_audio_adjust_clock(audio_source *src, uint64_t master_clock, uint64_t sample_divider);
void render_put_stereo_sample(audio_source *src, int16_t left, int16_t right);
void render_free_source(audio_source *src);

pixel_t *render_get_framebuffer(uint8_t which, uint32_t *pitch);
void render_framebuffer_updated(uint8_t which, int width);

static inline pixel_t render_map_color(uint8_t r, uint8_t g, uint8_t b)
{
	return (pixel_t) r << 16 | (pixel_t) g << 8 | b;
}

/* The host crops the borders itself. */
static inline uint32_t render_overscan_top(void) { return 0; }
static inline uint32_t render_overscan_bot(void) { return 0; }

void warning(const char *format, ...);
void fatal_error(const char *format, ...);

#endif /* BLASTEM_HOST_H */
