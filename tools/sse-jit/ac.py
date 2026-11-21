"""One-shot automation requests to a running rig: python -u ac.py <rig> <request> [<request>...]
Each request is sent in turn on one connection; replies are printed."""
import os, sys, json
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige
rig = os.path.abspath(sys.argv[1])
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
b = Beige(port=port, token_file=os.path.join(rig, "automation.token"))
# Set-1 make codes, Portuguese layout (ground rules): ':' is Shift+'.', '\' left of 1
SC = {c: v for c, v in zip("1234567890", range(0x02, 0x0c))}
SC.update({c: v for c, v in zip("qwertyuiop", range(0x10, 0x1a))})
SC.update({c: v for c, v in zip("asdfghjkl", range(0x1e, 0x27))})
SC.update({c: v for c, v in zip("zxcvbnm", range(0x2c, 0x33))})
SC.update({" ": 0x39, ".": 0x34, "\\": 0x29, "-": 0x35, ",": 0x33})
SHIFTED = {":": 0x34, "_": 0x35}

US_EXTRA = {".": 0x34, "\\": 0x2b, "-": 0x0c, ",": 0x33, "/": 0x35}
US_SHIFTED = {":": 0x27, "_": 0x0c}

def type_text(b, text, us=False):
    sc = dict(SC, **US_EXTRA) if us else SC
    shifted = US_SHIFTED if us else SHIFTED
    for ch in text:
        if ch in shifted:
            b.cmd("key down 0x2a 0x%x" % shifted[ch])
            b.cmd("key up 0x%x 0x2a" % shifted[ch])
            continue
        if ch in SHIFTED and not us:
            b.cmd("key down 0x2a 0x%x" % SHIFTED[ch])
            b.cmd("key up 0x%x 0x2a" % SHIFTED[ch])
        elif ch.lower() in sc:
            if ch.isupper():
                b.cmd("key down 0x2a 0x%x" % sc[ch.lower()])
                b.cmd("key up 0x%x 0x2a" % sc[ch.lower()])
            else:
                b.key(sc[ch])
        else:
            raise ValueError(ch)

for req in sys.argv[2:]:
    if req.startswith("typeus "):   # a guest with the US layout
        type_text(b, req[7:], us=True)
        print(req, "ok")
        continue
    if req.startswith("type "):
        type_text(b, req[5:])
        print(req, "ok")
        continue
    if req.startswith("combo "):
        codes = req[6:].split()
        b.cmd("key down " + " ".join(codes))
        b.cmd("key up " + " ".join(reversed(codes)))
        print(req, "ok")
        continue
    if req.startswith("keys "):
        for sc in req[5:].split():
            b.key(int(sc, 16))
        print(req, "ok")
        continue
    r = b.cmd(req)
    r.pop("text", None) if req.startswith("log") is False else None
    print(req, "->", json.dumps(r)[:600])
