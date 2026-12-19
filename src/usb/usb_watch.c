/*
 * Beige  A fork of 86Box with extra features.
 *
 *             What is plugged into and pulled from the host, worked out from
 *             successive listings of its USB devices.
 *
 *             One listing proves little: while another process asks UsbDk for
 *             the devices (a second virtual machine is enough), a listing
 *             fails or silently lacks some of them.  So what was there at the
 *             start is everything seen until several listings in a row agree,
 *             and a device is gone only after several listings without it.
 *
 *             Released under the GNU General Public License version 2 or
 *             later.  See COPYING for more information.
 */
#include <stdint.h>
#include <string.h>

#include <beige/usb_next.h>

static int
same_device(const usbn_host_info_t *a, const usbn_host_info_t *b)
{
    return (a->vid == b->vid) && (a->pid == b->pid) && (a->bus == b->bus) && (a->port_depth == b->port_depth)
        && !memcmp(a->port_path, b->port_path, a->port_depth);
}

void
usbn_watch_start(usbn_watch_t *w)
{
    memset(w, 0, sizeof(*w));
}

int
usbn_watch_update(usbn_watch_t *w, const usbn_host_info_t *list, int n, usbn_host_info_t *arrived)
{
    uint8_t seen[USBN_WATCH_MAX] = { 0 };
    int     narrived             = 0;
    int     changed              = 0;
    int     kept                 = 0;

    if (n < 0)
        return 0;   /* a failed listing says nothing */

    for (int i = 0; i < n; i++) {
        int k = 0;
        while ((k < w->count) && !same_device(&w->dev[k], &list[i]))
            k++;
        if (k == w->count) {
            if (k == USBN_WATCH_MAX)
                continue;
            w->count++;
            changed = 1;
            if (w->settled)
                arrived[narrived++] = list[i];
        }
        w->dev[k] = list[i];
        seen[k]   = 1;
    }

    w->missing = 0;
    for (int k = 0; k < w->count; k++) {
        const int missed = seen[k] ? 0 : (w->missed[k] + 1);

        if (missed >= USBN_WATCH_GONE) {
            changed = 1;
            continue;
        }
        w->missing |= (missed > 0);
        w->dev[kept]      = w->dev[k];
        w->missed[kept++] = (uint8_t) missed;
    }
    w->count = kept;

    if (!w->settled) {
        w->agreed  = (changed || w->missing) ? 0 : (w->agreed + 1);
        w->settled = (w->agreed >= USBN_WATCH_SETTLE);
    }
    return narrived;
}
