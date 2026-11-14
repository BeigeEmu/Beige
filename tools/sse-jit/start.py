"""Start a rig held under automation, minimized, with BEIGE_JIT_INTERP_STATS=1; print its PID.
    python -u start.py <rig> [logfile]"""
import os, subprocess, sys, time
rig = os.path.abspath(sys.argv[1])
log = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else os.path.join(rig, "beige.log")
port = 47000 + (sum(map(ord, os.path.basename(rig))) % 1000)
env = dict(os.environ, BEIGE_JIT_INTERP_STATS="1", BEIGE_DEBUG_CMD=os.path.join(rig, "debug_cmd.txt"))
si = subprocess.STARTUPINFO()
si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
si.wShowWindow = 7
tok = os.path.join(rig, "automation.token")
if os.path.exists(tok):
    os.remove(tok)
p = subprocess.Popen([os.environ.get("BEIGE_EXE") or os.path.join(rig, "Beige.exe"), "--logfile", log, "--automation", "tcp:%d" % port,
                      "--automation-hold", "--vmpath", rig], cwd=rig, env=env, startupinfo=si,
                     creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP)
for _ in range(100):
    if os.path.exists(tok):
        break
    time.sleep(0.2)
time.sleep(0.5)
print(p.pid)
