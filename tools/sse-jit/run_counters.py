"""Boot a stress floppy on a rig (started held, minimized), run it for some emulated time and print
its counters at 7000h, then what the compiled blocks interpreted (jitstats).
    python -u run_counters.py <rig> <floppy image> <emulated ms> [counters]
counters: how many dwords from 7000h (default 5). BEIGE_SSE_JIT and the like pass through;
SHOT=<png> saves a screenshot at the end; MEMR="<addr> <len>" dumps guest memory."""
import os, re, struct, subprocess, sys, time, binascii
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige
rig, img, ms = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), int(sys.argv[3])
n = int(sys.argv[4]) if len(sys.argv) > 4 else 5
cfg = os.path.join(rig, "beige.cfg")
s = open(cfg, encoding="utf-8").read()
if img.lower().endswith(".img"):
    s = re.sub(r"(?m)^fdd_01_fn = .*$", "fdd_01_fn = " + img.replace("\\", "/"), s)
open(cfg, "w", encoding="utf-8", newline="").write(s)
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
si = subprocess.STARTUPINFO(); si.dwFlags |= subprocess.STARTF_USESHOWWINDOW; si.wShowWindow = 7
tok = os.path.join(rig, "automation.token")
if os.path.exists(tok): os.remove(tok)
env = dict(os.environ, BEIGE_JIT_INTERP_STATS="1", BEIGE_DEBUG_CMD=os.path.join(rig, "debug_cmd.txt"))
p = subprocess.Popen([os.path.join(rig, "Beige.exe"), "--automation", "tcp:%d" % port, "--automation-hold",
                      "--vmpath", rig], cwd=rig, env=env, startupinfo=si)
b = None
try:
    for _ in range(100):
        if os.path.exists(tok): break
        time.sleep(0.2)
    time.sleep(0.5)
    b = Beige(port=port, token_file=tok)
    b.cmd("ff on")
    t0 = time.time()
    b.step(ms)
    w = time.time() - t0
    c = struct.unpack("<%dI" % n, binascii.unhexlify(b.cmd("memr 0x7000 %d" % (4 * n))["data"]))
    print("%d emulated ms in %.1f s wall" % (ms, w))
    print("counters:", " ".join("%xh=%d" % (0x7000 + 4 * i, v) for i, v in enumerate(c)), flush=True)
    if os.environ.get("MEMR"): # "addr len": a hex dump of that guest memory
        a, l = (int(x, 0) for x in os.environ["MEMR"].split())
        print("memr %x:" % a, b.cmd("memr %d %d" % (a, l))["data"])
    if os.environ.get("SHOT"):
        b.cmd("screenshot " + os.path.abspath(os.environ["SHOT"]).replace("\\", "/"))
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f: f.write("jitstats\n")
    b.step(300)
    ls = [l for l in b.cmd("log")["text"].splitlines() if "jitstats" in l]
    if ls:
        i = max(k for k, l in enumerate(ls) if "instructions interpreted" in l)
        print("\n".join(l[l.index("jitstats"):] for l in ls[i:i + 12]))
finally:
    try: b.sock.sendall(b"quit\n")
    except Exception: pass
    try: p.wait(10)
    except subprocess.TimeoutExpired: p.kill()
    print("exit", p.returncode)
