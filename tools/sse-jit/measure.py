"""Boot a rig under automation with BEIGE_JIT_INTERP_STATS=1 and log what the
recompiled blocks hand to the interpreter (debug_cmd "jitstats").

    python -u tools/sse-jit/measure.py <rig dir> <out dir> [step_ms ...]

Each step_ms runs that much emulated time under fast forward and saves a
screenshot; after the last, jitstats is dumped and the run ends. The rig's
log and a BEIGE_PROFILE sample file land in <out dir>."""
import os, subprocess, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige

rig = os.path.abspath(sys.argv[1])
out = os.path.abspath(sys.argv[2])
steps = sys.argv[3:] or ["40000", "40000"]  # a number runs that many ms; key:0x1c presses a key
os.makedirs(out, exist_ok=True)
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
env = dict(os.environ, BEIGE_JIT_INTERP_STATS="1",
           BEIGE_DEBUG_CMD=os.path.join(rig, "debug_cmd.txt"),
           BEIGE_PROFILE=os.path.join(out, "profile.txt"))
si = subprocess.STARTUPINFO()
si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
si.wShowWindow = 7  # SW_SHOWMINNOACTIVE
p = subprocess.Popen([os.path.join(rig, "Beige.exe"), "--logfile", os.path.join(out, "beige.log"),
                      "--automation", "tcp:%d" % port, "--automation-hold", "--vmpath", rig],
                     cwd=rig, env=env, startupinfo=si)
try:
    tok = os.path.join(rig, "automation.token")
    for _ in range(100):
        if os.path.exists(tok):
            break
        time.sleep(0.2)
    time.sleep(0.5)
    b = Beige(port=port, token_file=tok)
    b.cmd("ff on")
    t0 = time.time()
    for i, st in enumerate(steps):
        if st.startswith("key:"):
            b.key(int(st[4:], 16))
            continue
        ms = int(st)
        b.step(ms)
        r = b.cmd("screenshot " + os.path.join(out, "shot_%d.png" % i))
        print("step %d: %d ms done, %.1f s wall, frame %dx%d" % (i, ms, time.time() - t0, r["w"], r["h"]), flush=True)
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f:
        f.write("jitstats\n")
    b.step(300)
    pos = 0
    text = ""
    while True:
        r = b.cmd("log %d" % pos)
        text += r.get("text", "")
        if r.get("next", pos) == pos:
            break
        pos = r["next"]
    with open(os.path.join(out, "jitstats.txt"), "w") as f:
        f.write("".join(l + "\n" for l in text.splitlines() if "jitstats" in l))
    b.cmd("quit") if False else None
finally:
    try:
        b.sock.sendall(b"release\n")
    except Exception:
        pass
    p.terminate()
    try:
        p.wait(10)
    except subprocess.TimeoutExpired:
        p.kill()
print("done", flush=True)
