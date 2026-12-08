/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Video input from media: files, folders of files, streams and
 *          capture devices, decoded by FFmpeg (built with VINPUT_FFMPEG).
 *          Without FFmpeg every open fails and the port shows its blue
 *          screen.
 *
 *          Copyright 2026 Beige contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <beige/vid_vinput.h>

#ifndef VINPUT_FFMPEG

int
vinput_media_available(void)
{
    return 0;
}

vinput_media_t *
vinput_media_open(const char *url, int pal)
{
    (void) url;
    (void) pal;
    return NULL;
}

void
vinput_media_close(vinput_media_t *m)
{
    (void) m;
}

int
vinput_media_has_signal(const vinput_media_t *m)
{
    (void) m;
    return 0;
}

void
vinput_media_activate(vinput_media_t *m, int on)
{
    (void) m;
    (void) on;
}

void
vinput_media_frame(vinput_media_t *m, uint8_t *buf, int width, int lines, uint64_t t_us)
{
    (void) m;
    (void) t_us;
    memset(buf, 0, (size_t) width * 2 * lines);
}

void
vinput_media_audio_info(const vinput_media_t *m, int *stereo, int *bilingual)
{
    (void) m;
    *stereo    = 0;
    *bilingual = 0;
}

int
vinput_media_audio(vinput_media_t *m, int16_t *buf, int frames, uint64_t t_us)
{
    (void) m;
    (void) t_us;
    memset(buf, 0, (size_t) frames * 4);
    return frames;
}

#endif
