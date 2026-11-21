"""Run an SSE/SSE2 test boot floppy on a rig (started held, minimized) and dump its result areas.
    python -u run_ssetest.py <rig> <out prefix> [p4]  (p4: the SSE2 floppy's layout)
Writes <prefix>_pass1.bin, _pass2.bin, _exc.bin, _fx.bin, and a screenshot."""
import os, subprocess, sys, time, binascii
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bisect"))
from beige_automation import Beige
rig, prefix = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
p4 = len(sys.argv) > 3 and sys.argv[3] == "p4"
size = 232448 if p4 else 223232
marker, exc_addr, exc_n = (b"SSE2DONE", 0x18000, 40) if p4 else (b"SSEDONE!", 0x10000, 24)
# Beige: a port the OS says is free, not one from the rig's name: rigs whose names
# sum alike (or are alike) got the same port, and one run reached another's emulator
port = (lambda s: (s.bind(("127.0.0.1", 0)), s.getsockname()[1], s.close())[1])(__import__("socket").socket())
si = subprocess.STARTUPINFO(); si.dwFlags |= subprocess.STARTF_USESHOWWINDOW; si.wShowWindow = 7
tok = os.path.join(rig, "automation.token")
if os.path.exists(tok): os.remove(tok)
env = dict(os.environ, BEIGE_JIT_INTERP_STATS="1", BEIGE_DEBUG_CMD=os.path.join(rig, "debug_cmd.txt"))
p = subprocess.Popen([os.path.join(rig, "Beige.exe"), "--logfile", prefix + "_beige.log", "--automation", "tcp:%d" % port,
                      "--automation-hold", "--vmpath", rig], cwd=rig, env=env, startupinfo=si)
b = None
try:
    for _ in range(100):
        if os.path.exists(tok): break
        time.sleep(0.2)
    time.sleep(0.5)
    b = Beige(port=port, token_file=tok)
    b.cmd("ff on")
    t0 = time.time()
    r = {}
    for i in range(12):
        r = b.cmd("wait mem 6000 0x1fff0 " + binascii.hexlify(marker).decode())
        print("progress", b.cmd("memr 0x1ffe0 2")["data"], hex(b.cmd("regs")["eip"]), flush=True)
        if r.get("matched"): break
        b.cmd("key down 0x3b"); b.cmd("key up 0x3b")
    print("matched", r.get("matched"), "ms", r.get("ms"), "wall %.1f s" % (time.time() - t0), flush=True)
    def rd(addr, n):
        out = b""
        while n:
            k = min(n, 65536)
            out += binascii.unhexlify(b.cmd("memr %d %d" % (addr, k))["data"]); addr += k; n -= k
        return out
    open(prefix + "_pass1.bin", "wb").write(rd(0x20000, size))
    open(prefix + "_pass2.bin", "wb").write(rd(0x60000, size))
    open(prefix + "_exc.bin", "wb").write(rd(exc_addr, exc_n * 24))
    open(prefix + "_fx.bin", "wb").write(rd(0x6000, 0x400))
    b.cmd("screenshot " + prefix.replace("\\", "/") + ".png")
    with open(os.path.join(rig, "debug_cmd.txt"), "w") as f: f.write("jitstats\n")
    b.step(300)
    txt = b.cmd("log")["text"]
    open(prefix + "_jitstats.txt", "w").write("\n".join(l for l in txt.splitlines() if "jitstats" in l or "fatal" in l.lower()))
finally:
    try: b.sock.sendall(b"quit\n")
    except Exception: pass
    try: p.wait(10)
    except subprocess.TimeoutExpired: p.kill()
    print("exit", p.returncode)
