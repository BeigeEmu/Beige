# w98agent: remote control for Windows 9x test machines

`w98agent.exe` runs on a Windows 95/98/ME (or NT4 and later) machine -- a real retro PC
or a Beige guest -- and lets a host script drive it over TCP: start and stop programs,
wait for them, list processes and windows, type, move and click the mouse, take
screenshots, copy files both ways, change the display mode and reboot. `agentctl.py` is
the host side (a Python 3 library and command line).

The point: a real card (an S3 ViRGE, say) in a real Windows 98 PC can run the same
program as a Beige rig, unattended, and its screenshots and results can be compared
with the emulator's.

## Building

`sh build.sh` (Open Watcom; on Windows it finds `C:\WATCOM`, elsewhere set `WATCOM`).
It writes `out/w98agent.exe`, a Win32 GUI program (no console window) that needs no
runtime: Winsock 1.1 and DirectDraw are part of a stock Windows 95/98.

## Setting up a machine

1. Make a folder, e.g. `C:\W98AGENT`, and copy `w98agent.exe` into it.
2. Next to it put `w98agent.ini`:

   ```ini
   [agent]
   token=<a long random string, e.g. 32 hex digits>
   allow=192.168.1.10
   port=9898
   ```

   `token` is required (without one the agent refuses every connection). `allow` is the
   one address that may connect (empty: any). `port` defaults to 9898.
3. Start it at logon: a shortcut to `C:\W98AGENT\W98AGENT.EXE` in
   `C:\WINDOWS\Start Menu\Programs\StartUp`. Windows 98 should log on by itself (no
   password, or TweakUI's auto-logon) so the agent is up after every reboot.
4. A single instance runs at a time (mutex `w98agent-single`); it logs to
   `w98agent.log` beside the exe.

On the host, keep the token in a file and point `W98AGENT_TOKEN_FILE` at it (or pass
`--token`, or set `W98AGENT_TOKEN`).

### Security

Whoever has the token can run anything on that machine. Use it only on a private
network, give it a long random token, and set `allow=` to the controlling host. The
protocol is plain text, not encrypted.

## Command line

```
agentctl.py HOST info                         Windows version, display mode, display driver
agentctl.py HOST run "C:\WINDOWS\NOTEPAD.EXE"  prints the pid
agentctl.py HOST runwait --ms 60000 "C:\TEST\BENCH.EXE /auto"   prints the exit code
agentctl.py HOST ps | win                     processes / visible top-level windows
agentctl.py HOST kill PID
agentctl.py HOST type "dir c:\"               typed through the guest's keyboard layout
agentctl.py HOST key 0x0D [down|up|press]     a virtual-key code
agentctl.py HOST shot out.bmp [--dd]          GDI screenshot, or the DirectDraw primary
agentctl.py HOST watch shot-%04d.bmp --every 5 --count 60 [--dd]
agentctl.py HOST put local.exe "C:\TEMP\local.exe"
agentctl.py HOST get "C:\WINDOWS\WIN.INI" win.ini
agentctl.py HOST dir "C:\TEMP\*.*"
agentctl.py HOST update out/w98agent.exe      replace the running agent with a new build
agentctl.py HOST reboot | shutdown | quit
agentctl.py HOST raw "MOVE 448 457"           any protocol line
```

As a library: `Agent(host, token)` has `run`, `run_wait`, `kill`, `ps`, `windows`,
`find_window`, `wait_window`, `focus`, `close_window`, `key`, `type`, `move`, `click`,
`shot`/`save_shot`, `get`, `put`, `dir`, `delete`, `mkdir`, `set_mode`, `update`,
`reboot`, `shutdown`; `wait_for_agent()` reconnects after a reboot.

## Protocol

TCP, one client at a time. Requests are text lines ending in `\n`. A reply is one line,
`OK [text]` or `ERR text`, except one that carries bytes: `DATA <n>` and then exactly
`n` bytes. The first request on a connection must be `AUTH <token>` (reply
`OK w98agent <version>`).

| Request | Reply |
|---|---|
| `PING`, `INFO`, `HELP` | `OK pong`, `OK <info>`, `DATA` (this list) |
| `RUN <cmdline>` | `OK <pid>` |
| `RUNWAIT <ms> <cmdline>` | `OK <exit code>` (0 ms: no time limit); `ERR timeout pid N` |
| `KILL <pid>`, `PS` | `OK`; `DATA` lines `pid<TAB>threads<TAB>exe` |
| `WIN` | `DATA` lines `hwnd<TAB>pid<TAB>class<TAB>title` |
| `FOCUS <hwnd>`, `CLOSE <hwnd>` | `OK` |
| `KEY <vk> [down\|up\|press]`, `TYPE <text>` | `OK` |
| `MOVE <x> <y>`, `CLICK [left\|right\|middle] [click\|double\|down\|up]` | `OK` |
| `SHOT`, `SHOTDD` | `DATA` (a 24-bit BMP) |
| `GET <path>` | `DATA` (the file) |
| `PUT <size> <path>` then `size` bytes | `OK` |
| `DIR <pattern>` | `DATA` lines `F\|D<TAB>size<TAB>name` |
| `DEL <path>`, `MKDIR <path>` | `OK` |
| `SETMODE <w> <h> <bpp> [hz]` | `OK` (ChangeDisplaySettings, saved) |
| `REBOOT`, `SHUTDOWN`, `LOGOFF` | `OK`, then Windows does it |
| `BYE` / `QUIT` | closes the connection / stops the agent |

## Limits and caveats

- **Full-screen Direct3D and screenshots.** Use `SHOTDD`. While a program holds
  DirectDraw exclusive mode, Windows 9x lets no other process open the primary surface
  (`CreateSurface` gives 887600e1, DDERR_NOEXCLUSIVEMODE); `SHOTDD` then finds the
  program's front buffer through DDRAW.DLL's own objects, which Windows 9x keeps in
  memory shared by all processes, and copies it while no other program runs: a whole,
  finished frame with the program's own palette. Tested with DirectX 9 in 3DMark 99 Max
  (800x600x16, triple buffer) and in a flipping 640x480x8 program. A DirectDraw whose
  objects look different gives an error that says so. `SHOT` reads the frame buffer at the
  desktop's address, under page flipping one of the flip buffers: it may be black, half
  drawn or in the wrong colours. An overlay, a hardware cursor and a program on a second
  card (Voodoo) are in neither.
- **A hard freeze cannot be undone from the agent.** A real machine that locks up needs
  a power cycle from outside: a network-switched power socket (smart plug) and, for a
  reset without power-off, something on the reset header.
- **Win9x process IDs** are above 2^31 and are printed unsigned (e.g. 4294712485).
- **Windows go away lazily on Win9x.** Right after `KILL` a window may still be listed;
  `WIN`/`PS` a moment later shows it gone.
- `INFO`'s display driver comes from `EnumDisplayDevicesA` (98/ME/2000+); on Windows 95,
  which lacks it, from the registry's `Display\0000` key.
- `update` uploads the new exe as `NEW.EXE`, starts a batch that waits 3 s (CHOICE's
  timeout), copies it over the old one and starts it, then quits the running agent and
  closes its connection; the client reconnects when the new agent answers (about 6 s).
