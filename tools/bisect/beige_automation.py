"""A small client for Beige's automation connection (doc/specifications/automation.md),
for bisect test scripts run by tools/bisect/test-commit.sh.

    from beige_automation import Beige, run, GOOD, BAD, SKIP

    def test(b):
        b.step(5000)
        return GOOD if b.status()["w"] > 640 else BAD

    run(test)

`run()` connects with $BEIGE_PORT and $BEIGE_TOKEN_FILE and turns the result into
the exit status git bisect run wants: GOOD (0), BAD (1) or SKIP (125).  A test may
also raise Bad or Skip.  Any other exception -- a bug in the test, or Beige going
away -- is SKIP unless the test passes crash_is_bad=True to run().
"""

import json
import os
import socket
import sys
import traceback

GOOD, BAD, SKIP = 0, 1, 125


class Bad(Exception):
    """The commit shows the regression."""


class Skip(Exception):
    """This commit can't be judged."""


class BeigeError(Exception):
    """A request Beige answered with ok: false."""


class Beige:
    def __init__(self, port=None, token_file=None, host="127.0.0.1", timeout=600):
        port = int(port or os.environ["BEIGE_PORT"])
        token_file = token_file or os.environ.get("BEIGE_TOKEN_FILE")
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.file = self.sock.makefile("rb")
        self.results = os.environ.get("BEIGE_RESULTS", ".")
        if token_file:
            with open(token_file) as f:
                self.cmd("auth " + f.read().strip())

    def cmd(self, line):
        """Send one request, return its reply as a dict (BeigeError if not ok)."""
        self.sock.sendall(line.encode() + b"\n")
        reply = self.file.readline()
        if not reply:
            raise ConnectionError("Beige closed the automation connection (after: %s)" % line)
        r = json.loads(reply)
        if not r.get("ok"):
            raise BeigeError("%s: %s" % (line, r.get("error", reply.decode().strip())))
        return r

    def status(self):
        return self.cmd("status")

    def hold(self):
        return self.cmd("hold")

    def step(self, ms):
        return self.cmd("step %d" % ms)

    def wait_text(self, timeout_ms, text):
        return self.cmd("wait text %d %s" % (timeout_ms, text))["matched"]

    def key(self, *scancodes):
        """Press and release each key in turn (set-1 make codes)."""
        for sc in scancodes:
            self.cmd("key down 0x%x" % sc)
            self.cmd("key up 0x%x" % sc)

    def screenshot(self, name):
        """Save the last frame as <BEIGE_RESULTS>/<name>; returns the reply (w, h)."""
        path = os.path.join(self.results, name)
        return self.cmd("screenshot " + path)

    def log(self, start=0):
        return self.cmd("log %d" % start)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def run(test, crash_is_bad=False):
    """Run test(beige) and exit with GOOD, BAD or SKIP."""
    code = SKIP
    b = None
    try:
        b = Beige()
        r = test(b)
        # BAD is 1, which Python takes as equal to True: test the bools first.
        if r is None or r is True:
            code = GOOD
        elif r is False:
            code = BAD
        else:
            code = r if r in (GOOD, BAD) else SKIP
    except Bad as e:
        print("bad:", e)
        code = BAD
    except Skip as e:
        print("skip:", e)
        code = SKIP
    except Exception:
        traceback.print_exc()
        code = BAD if crash_is_bad else SKIP
    finally:
        if b:
            b.close()
    print({GOOD: "GOOD", BAD: "BAD", SKIP: "SKIP"}[code])
    sys.exit(code)
