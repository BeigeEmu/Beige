/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The S3 SonicVibes' synthesizer: the signal processor in the chip,
 *          which runs the chip's own program (a dump of it is needed).
 *
 *          Copyright 2026 Beige contributors.
 */
#ifndef SOUND_SONICVIBES_SYNTH_H
#define SOUND_SONICVIBES_SYNTH_H

#define SVS_PROGRAM_WORDS 0x4000
#define SVS_CLOCK         49152000 /* instructions a second, at the power-on clock */

typedef struct svs_t svs_t;

/* Sample memory: a byte at an address from the sound set's start. */
typedef uint8_t (*svs_read_t)(uint32_t addr, void *priv);

extern svs_t      *svs_init(const uint16_t *program, svs_read_t read, void *priv);
extern void        svs_close(svs_t *s);
extern void        svs_reset(svs_t *s);
extern void        svs_set_reverb(svs_t *s, int fitted);
extern void        svs_set_clock(svs_t *s, int hz);
extern void        svs_midi(svs_t *s, uint8_t val);
extern void        svs_sample(svs_t *s, int rate, int16_t *l, int16_t *r);
extern const char *svs_error(const svs_t *s, uint16_t *pc);
/* For the test: the chip's self-test; returns the checks run. */
extern int         svs_selftest(svs_t *s, int *failed);

#endif /*SOUND_SONICVIBES_SYNTH_H*/
