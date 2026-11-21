"""Boot the Win98 Sandra rig, start Sandra's CPU Multi-Media benchmark and time 20 emulated s of it.
    python -u sandra_time.py <rig> <shot prefix>"""
import os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige
rig, shot = os.path.abspath(sys.argv[1]), sys.argv[2]
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
si = subprocess.STARTUPINFO(); si.dwFlags |= subprocess.STARTF_USESHOWWINDOW; si.wShowWindow = 7
tok = os.path.join(rig, "automation.token")
if os.path.exists(tok): os.remove(tok)
env = dict(os.environ, BEIGE_JIT_INTERP_STATS="1", BEIGE_DEBUG_CMD=os.path.join(rig, "debug_cmd.txt"))
p = subprocess.Popen([os.path.join(rig, "Beige.exe"), "--logfile", os.path.join(rig, "beige.log"), "--automation",
                      "tcp:%d" % port, "--automation-hold", "--vmpath", rig], cwd=rig, env=env, startupinfo=si)
SC = {c: v for c, v in zip("sandr", (0x1f, 0x1e, 0x31, 0x20, 0x13))}
def combo(b, *k):
    b.cmd("key down " + " ".join("0x%x" % x for x in k)); b.cmd("key up " + " ".join("0x%x" % x for x in reversed(k)))
b = None
try:
    for _ in range(100):
        if os.path.exists(tok): break
        time.sleep(0.2)
    time.sleep(0.5)
    b = Beige(port=port, token_file=tok)
    b.cmd("ff on")
    b.step(70000)
    combo(b, 0x1d, 0x01); b.step(1000); b.key(0x13); b.step(1500)
    combo(b, 0x1d, 0x1e)
    for ch in "sandra": b.key(SC[ch])
    b.key(0x1c); b.step(30000)
    b.key(0x01); b.step(1000)                       # tip of the day
    combo(b, 0x38, 0x32); b.step(1000); b.key(0x30); b.step(1000)   # Modules > Benchmarking
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f: f.write("jitstats reset\n")
    b.step(300)
    b.key(0x150); b.step(200); b.key(0x1c)          # CPU Multi-Media
    b.step(2000)
    t = time.time(); b.step(20000); w = time.time() - t
    print("20 emulated s of the benchmark: %.1f s wall (%.0f%% of real time)" % (w, 2000 / w), flush=True)
    b.step(int(os.environ.get("SANDRA_TAIL_MS", "40000")))
    b.cmd("screenshot " + shot + ".png")
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f: f.write("jitstats\n")
    b.step(300)
    txt = b.cmd("log")["text"]
    ls = [l for l in txt.splitlines() if "jitstats" in l]
    i = max(k for k, l in enumerate(ls) if "instructions interpreted" in l)
    print("\n".join(l[l.index("jitstats"):] for l in ls[i:i + 22]))
    # close Sandra and shut down
    b.key(0x01); b.step(2000); combo(b, 0x38, 0x3e); b.step(2000)
    combo(b, 0x1d, 0x01); b.step(1000); b.key(0x16); b.step(2000); b.key(0x1c)
    try:
        b.step(30000)
        b.cmd("quit")   # a board that doesn't power off at Windows' shutdown (the P4B)
    except Exception: pass
finally:
    try: p.wait(15)
    except subprocess.TimeoutExpired:
        print("Beige still running after shutdown: killing", p.pid); p.kill()
    print("exit", p.returncode, flush=True)
