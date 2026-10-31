"""Example bisect test: the machine boots to its desktop and the frame there has
the size of the desktop's video mode.

Runs the machine (held, so as fast as the host allows) for up to --boot seconds of
emulated time, one second at a time, watching the size of the last frame (status
w/h).  The desktop is reached once the frame has kept one size, taller than 400
lines (the text and boot-logo modes are 400 lines or less), for --settle seconds.
Then:
  - with --expect WxH: good if the frame is that size, else bad;
  - without: good (a graphics desktop mode came up).
If it never settles in a graphics mode: bad (the regression, or a boot that
broke; the screenshots in Bisect\\results\\<hash> show which).

Screenshots: one every 10 s (boot-<s>.png) and the last frame (final.png).

    tools/bisect-run.sh tools/bisect/tests/desktop-size.py --expect 1024x768
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from beige_automation import run, GOOD, BAD  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--expect", help="the desktop's frame size, WxH")
ap.add_argument("--boot", type=int, default=180, help="emulated seconds to wait for the desktop")
ap.add_argument("--settle", type=int, default=10, help="seconds the size must hold")
args = ap.parse_args()
expect = tuple(int(v) for v in args.expect.lower().split("x")) if args.expect else None


def test(b):
    b.hold()
    size, since = None, 0
    for s in range(1, args.boot + 1):
        b.step(1000)
        st = b.status()
        cur = (st["w"], st["h"])
        if cur != size:
            print("%4d s: frame %dx%d" % (s, cur[0], cur[1]))
            size, since = cur, s
        if s % 10 == 0:
            b.screenshot("boot-%03d.png" % s)
        if size[1] > 400 and s - since >= args.settle:
            break
    else:
        b.screenshot("final.png")
        print("no graphics desktop after %d s: the frame stays %dx%d" % (args.boot, size[0], size[1]))
        return BAD
    b.screenshot("final.png")
    if expect and size != expect:
        print("desktop frame %dx%d, expected %dx%d" % (size + expect))
        return BAD
    print("desktop frame %dx%d" % size)
    return GOOD


run(test)
