"""Run Sandra 2001's CPU Multi-Media benchmark on a rig already running (held, automation on) and time 20
emulated s of it. Starts Sandra itself unless its Tip of the Day is already up.
    python -u sandra_bench.py <rig> <shot prefix> [--started]"""
import os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige
rig, shot = os.path.abspath(sys.argv[1]), sys.argv[2]
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
b = Beige(port=port, token_file=os.path.join(rig, "automation.token"))
SC = {c: v for c, v in zip("sandr", (0x1f, 0x1e, 0x31, 0x20, 0x13))}
def combo(*k):
    b.cmd("key down " + " ".join("0x%x" % x for x in k)); b.cmd("key up " + " ".join("0x%x" % x for x in reversed(k)))
def dbg(cmd):
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f: f.write(cmd + "\n")
    b.step(300)
if "--started" not in sys.argv:
    combo(0x1d, 0x01); b.step(1000); b.key(0x13); b.step(1500)    # Start > Run
    combo(0x1d, 0x1e)
    for ch in "sandra": b.key(SC[ch])
    b.key(0x1c); b.step(30000)
b.key(0x01); b.step(1000)                                        # tip of the day
combo(0x38, 0x32); b.step(1000); b.key(0x30); b.step(1000)      # Modules > Benchmarking
dbg("jitstats reset")
b.key(0x150); b.step(200); b.key(0x1c)                           # CPU Multi-Media
b.step(2000)
t = time.time(); b.step(20000); w = time.time() - t
print("20 emulated s of the benchmark: %.1f s wall (%.0f%% of real time)" % (w, 2000 / w), flush=True)
b.step(int(os.environ.get("SANDRA_TAIL_MS", "40000")))
b.cmd("screenshot " + shot + ".png")
dbg("jitstats")
txt = b.cmd("log")["text"]
ls = [l for l in txt.splitlines() if "jitstats" in l]
i = max(k for k, l in enumerate(ls) if "instructions interpreted" in l)
print("\n".join(l[l.index("jitstats"):] for l in ls[i:i + 12]))
