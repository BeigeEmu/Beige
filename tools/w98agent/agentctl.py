#!/usr/bin/env python3
"""Host side of w98agent: drive a Windows 95/98 machine (real or a Beige guest) over TCP.

As a library:

    from agentctl import Agent
    with Agent("192.168.1.50", token="...") as a:
        print(a.info())
        pid = a.run(r"C:\\Program Files\\3DMark99Max\\3DMark.exe")
        a.wait_window("3DMark", timeout=60)
        a.save_shot("shot.bmp", directx=True)

From the command line (token from --token, W98AGENT_TOKEN, or the file named by
W98AGENT_TOKEN_FILE):

    agentctl.py HOST info
    agentctl.py HOST run "C:\\WINDOWS\\NOTEPAD.EXE"
    agentctl.py HOST shot out.bmp [--dd]
    agentctl.py HOST put local.exe "C:\\TEMP\\local.exe"
    agentctl.py HOST get "C:\\WINDOWS\\WIN.INI" win.ini
    agentctl.py HOST raw "PS"
    agentctl.py HOST update out/w98agent.exe       (replace the running agent)
    agentctl.py HOST watch out-%04d.bmp --every 5 --count 60 [--dd]

The protocol is described in w98agent.c and README.md.
"""
import argparse
import os
import socket
import sys
import time

DEFAULT_PORT = 9898


class AgentError(Exception):
    pass


class Agent:
    def __init__(self, host, token, port=DEFAULT_PORT, timeout=30.0):
        self.host, self.port, self.timeout = host, port, timeout
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.buf = b""
        r = self.cmd("AUTH " + token)
        if not r.startswith("w98agent"):
            raise AgentError("unexpected AUTH reply: " + r)

    # ---------------------------------------------------------------- framing
    def _read_line(self):
        while b"\n" not in self.buf:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise AgentError("connection closed")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode("latin-1").rstrip("\r")

    def _read_exact(self, n):
        out = bytearray()
        if self.buf:
            take = self.buf[:n]
            out += take
            self.buf = self.buf[len(take):]
        while len(out) < n:
            chunk = self.sock.recv(min(1 << 20, n - len(out)))
            if not chunk:
                raise AgentError("connection closed in data")
            out += chunk
        return bytes(out)

    def _send(self, line):
        if "\n" in line or "\r" in line:
            raise ValueError("a request is one line")
        self.sock.sendall(line.encode("latin-1") + b"\n")

    def _reply(self):
        line = self._read_line()
        if line.startswith("DATA "):
            return self._read_exact(int(line[5:]))
        if line == "OK":
            return ""
        if line.startswith("OK "):
            return line[3:]
        if line.startswith("ERR"):
            raise AgentError(line[4:])
        raise AgentError("bad reply: " + line)

    def cmd(self, line, timeout=None):
        """Send one request line and return its reply: str for OK, bytes for DATA."""
        old = self.sock.gettimeout()
        if timeout is not None:
            self.sock.settimeout(timeout)
        try:
            self._send(line)
            return self._reply()
        finally:
            self.sock.settimeout(old)

    def close(self):
        try:
            self._send("BYE")
            self._read_line()
        except Exception:
            pass
        self.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # ---------------------------------------------------------------- commands
    def ping(self):
        return self.cmd("PING")

    def info(self):
        return self.cmd("INFO")

    def run(self, cmdline):
        return int(self.cmd("RUN " + cmdline))

    def run_wait(self, cmdline, ms=0):
        """Exit code; AgentError('timeout pid N ...') if it outlives ms."""
        t = None if ms == 0 else ms / 1000.0 + 10
        return int(self.cmd("RUNWAIT %d %s" % (ms, cmdline), timeout=t if ms else 24 * 3600))

    def kill(self, pid):
        self.cmd("KILL %d" % pid)

    def ps(self):
        rows = []
        for line in self.cmd("PS").decode("latin-1").splitlines():
            pid, threads, exe = line.split("\t", 2)
            rows.append((int(pid), int(threads), exe))
        return rows

    def windows(self):
        rows = []
        for line in self.cmd("WIN").decode("latin-1").splitlines():
            hwnd, pid, cls, title = line.split("\t", 3)
            rows.append((int(hwnd), int(pid), cls, title))
        return rows

    def find_window(self, title_part):
        for w in self.windows():
            if title_part.lower() in w[3].lower():
                return w
        return None

    def wait_window(self, title_part, timeout=60.0, poll=1.0):
        end = time.time() + timeout
        while time.time() < end:
            w = self.find_window(title_part)
            if w:
                return w
            time.sleep(poll)
        raise AgentError("no window with %r after %ss" % (title_part, timeout))

    def focus(self, hwnd):
        self.cmd("FOCUS %d" % hwnd)

    def close_window(self, hwnd):
        self.cmd("CLOSE %d" % hwnd)

    def key(self, vk, how="press"):
        self.cmd("KEY 0x%02X %s" % (vk, how))

    def type(self, text):
        return self.cmd("TYPE " + text)

    def move(self, x, y):
        self.cmd("MOVE %d %d" % (x, y))

    def click(self, button="left", how="click"):
        self.cmd("CLICK %s %s" % (button, how))

    def shot(self, directx=False):
        """The screen as BMP bytes. directx=True reads the DirectDraw primary surface,
        which shows full-screen Direct3D programs that GDI may miss."""
        return self.cmd("SHOTDD" if directx else "SHOT", timeout=120)

    def save_shot(self, path, directx=False):
        data = self.shot(directx)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def get(self, remote):
        return self.cmd("GET " + remote, timeout=600)

    def put(self, data, remote):
        self._send("PUT %d %s" % (len(data), remote))
        self.sock.sendall(data)
        return self._reply()

    def dir(self, pattern="*.*"):
        rows = []
        for line in self.cmd("DIR " + pattern).decode("latin-1").splitlines():
            kind, size, name = line.split("\t", 2)
            rows.append((kind, int(size), name))
        return rows

    def delete(self, remote):
        self.cmd("DEL " + remote)

    def mkdir(self, remote):
        self.cmd("MKDIR " + remote)

    def set_mode(self, w, h, bpp, hz=0):
        self.cmd("SETMODE %d %d %d %d" % (w, h, bpp, hz))

    def update(self, exe_bytes, folder=r"C:\W98AGENT"):
        """Replace the running agent with a new build: upload it, start a batch that waits
        for this agent to exit (CHOICE's timeout), copies it over and starts it, then QUIT.
        Reconnect with wait_for_agent()."""
        self.put(exe_bytes, folder + r"\NEW.EXE")
        bat = ("@echo off\r\nchoice /c:y /t:y,3 >nul\r\n"
               "copy %s\\NEW.EXE %s\\W98AGENT.EXE >nul\r\n"
               "del %s\\NEW.EXE\r\nstart %s\\W98AGENT.EXE\r\n") % (folder, folder, folder, folder)
        self.put(bat.encode("latin-1"), folder + r"\UPDATE.BAT")
        self.run(r"COMMAND.COM /C %s\UPDATE.BAT" % folder)
        self.cmd("QUIT")
        # Drop this connection now: held open (through SLiRP at least), every new
        # connection to the restarted agent was reset until it closed.
        self.sock.close()

    def reboot(self):
        self.cmd("REBOOT")

    def shutdown(self):
        self.cmd("SHUTDOWN")


def wait_for_agent(host, token, port=DEFAULT_PORT, timeout=300.0):
    """Connect once the agent answers (after a reboot, say)."""
    end = time.time() + timeout
    last = None
    while time.time() < end:
        try:
            return Agent(host, token, port, timeout=10)
        except (OSError, AgentError) as e:
            last = e
            time.sleep(3)
    raise AgentError("agent at %s:%d did not answer in %ss (%s)" % (host, port, timeout, last))


def _token(args):
    if args.token:
        return args.token
    if os.environ.get("W98AGENT_TOKEN"):
        return os.environ["W98AGENT_TOKEN"]
    f = os.environ.get("W98AGENT_TOKEN_FILE")
    if f:
        with open(f) as fh:
            return fh.read().strip()
    sys.exit("no token: --token, W98AGENT_TOKEN or W98AGENT_TOKEN_FILE")


def main():
    ap = argparse.ArgumentParser(description="Drive a w98agent machine.")
    ap.add_argument("host")
    ap.add_argument("action", choices=["info", "ping", "run", "runwait", "kill", "ps", "win", "type", "key",
                                       "shot", "watch", "put", "get", "dir", "update", "reboot", "shutdown", "raw",
                                       "quit", "help"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--token")
    ap.add_argument("--dd", action="store_true", help="screenshots from the DirectDraw primary surface")
    ap.add_argument("--every", type=float, default=5.0, help="watch: seconds between shots")
    ap.add_argument("--count", type=int, default=12, help="watch: number of shots")
    ap.add_argument("--ms", type=int, default=0, help="runwait: timeout in ms (0 = none)")
    a = ap.parse_args()

    with Agent(a.host, _token(a), a.port) as ag:
        act, args = a.action, a.args
        if act == "info":
            print(ag.info())
        elif act == "ping":
            print(ag.ping())
        elif act == "run":
            print(ag.run(" ".join(args)))
        elif act == "runwait":
            print(ag.run_wait(" ".join(args), a.ms))
        elif act == "kill":
            ag.kill(int(args[0]))
        elif act == "ps":
            for r in ag.ps():
                print("%6d %3d %s" % r)
        elif act == "win":
            for r in ag.windows():
                print("%10d %6d %-24s %s" % r)
        elif act == "type":
            print(ag.type(" ".join(args)) or "OK")
        elif act == "key":
            ag.key(int(args[0], 0), args[1] if len(args) > 1 else "press")
        elif act == "shot":
            print(ag.save_shot(args[0] if args else "shot.bmp", a.dd))
        elif act == "watch":
            pat = args[0] if args else "shot-%04d.bmp"
            for i in range(a.count):
                print(ag.save_shot(pat % i, a.dd))
                if i + 1 < a.count:
                    time.sleep(a.every)
        elif act == "put":
            with open(args[0], "rb") as f:
                ag.put(f.read(), args[1])
        elif act == "get":
            with open(args[1], "wb") as f:
                f.write(ag.get(args[0]))
        elif act == "dir":
            for r in ag.dir(args[0] if args else "*.*"):
                print("%s %10d %s" % r)
        elif act == "update":
            with open(args[0], "rb") as f:
                ag.update(f.read(), args[1] if len(args) > 1 else r"C:\W98AGENT")
            print("updated; waiting for the new agent")
            wait_for_agent(a.host, _token(a), a.port, 120).close()
            print("back")
        elif act == "reboot":
            ag.reboot()
        elif act == "shutdown":
            ag.shutdown()
        elif act == "quit":
            print(ag.cmd("QUIT"))
        elif act == "help":
            sys.stdout.write(ag.cmd("HELP").decode("latin-1"))
        elif act == "raw":
            r = ag.cmd(" ".join(args))
            if isinstance(r, bytes):
                sys.stdout.buffer.write(r)
            else:
                print(r)


if __name__ == "__main__":
    main()
