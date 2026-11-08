/*
 * Beige  A fork of 86Box with extra features.
 *
 *        The ALR Revolution 6X6's touch LCD front panel: its 80C552
 *        running ALR's own firmware, and what the UI needs of it.
 *
 *        Released under the GNU General Public License version 2 or
 *        later.  See COPYING for more information.
 */
#ifndef BEIGE_ALR_PANEL_H
#define BEIGE_ALR_PANEL_H

#include <stdint.h>

/* The screen as mounted: 128 pixels wide, 256 tall. */
#define ALR_PANEL_W 128
#define ALR_PANEL_H 256

#ifdef __cplusplus
extern "C" {
#endif

extern const struct _device_ alr6x6_panel_device;

/* UI thread: whether the running machine has the panel. */
extern int alr_panel_present(void);

/* UI thread. Copies the screen (ALR_PANEL_W x ALR_PANEL_H, one byte a pixel,
   1 = lit segment) into dst when it changed since *gen, updating *gen.
   Returns 0 while no machine has the panel, 1 with a new frame, 2 with none. */
extern int alr_panel_frame(uint8_t *dst, uint32_t *gen);

/* UI thread. The touch screen: x, y in screen pixels; down 0 lifts. */
extern void alr_panel_touch(int x, int y, int down);

#ifdef __cplusplus
}
#endif

#endif /*BEIGE_ALR_PANEL_H*/
