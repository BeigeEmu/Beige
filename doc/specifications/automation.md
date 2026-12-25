# Automation socket

Build with `-D AUTOMATION=ON`, then start Beige with:

```
Beige --automation <endpoint> [--automation-hold] [--automation-seed <n>] ...
```

Beige listens on the endpoint and accepts one client at a time.
`--automation-hold` starts the machine **held**: no emulated time passes until
a client asks for it. That makes runs repeatable and lets a slow client (a
test harness, a script, an [AI agent](../skills/automation/SKILL.md)) take as
long as it needs between moves.

## Transports and security

| Endpoint | Transport |
|---|---|
| `unix:/path/to/socket` | UNIX domain socket (Linux, macOS) |
| `tcp:port` | TCP on `127.0.0.1` |
| `tcp:host:port` | TCP on `host` |
| bare value | A socket path on Linux/macOS; a TCP port (or `host:port`) on Windows |

Prefer the UNIX socket where you can. It is created owner-only (mode 0600), so
only your user can connect, and it can't be reached over the network at all.

Any process on the machine can connect to a TCP port, so TCP requires a
token:

- At startup Beige generates 32 random bytes from the OS random source and
  writes them, hex-encoded, to the token file. That's `--automation-token-file
  <path>`, or `automation.token` in the VM directory by default. On Linux and
  macOS the file is owner-only; on Windows it inherits the folder's
  permissions.
- A client's first line must be `auth <token>`. Anything else, or a wrong
  token, gets `{"ok":false,"error":"authentication required"}` and the
  connection is closed. The comparison is constant-time, and the log shows
  only the first 8 characters of the token.
- `--automation-insecure` turns the token off, for convenience on a machine
  you trust, as with the GDB stub. TCP clients are then accepted without
  one, no token file is written, and an `auth` line from a client that sends
  one anyway gets `{"ok":true,"auth":true}`. Any local process can then
  control the machine, and with `--automation-allow-remote` anyone who can
  reach the port. It has no effect on a UNIX socket.
- Beige refuses to listen on a non-loopback address unless you also pass
  `--automation-allow-remote`, and then logs a warning. Think hard before
  using it. The protocol is unencrypted, and anyone who can reach the port
  and has the token fully controls the machine, including reading and writing
  its memory and changing its media, and can write files into the VM
  directory's `automation-media` folder (`media put`). Loading media also
  lets a client read, through the guest, any file Beige can open.

The token file is deleted when Beige exits.

> [!CAUTION]
> **Never connect a machine running Beige with `--automation-allow-remote` to
> the internet**, nor to any network you don't fully trust, and never forward
> the automation port (or the GDB stub's) through a router. The protocol is
> unencrypted, so the token can be read by anyone on the path, and with
> `--automation-insecure` there is no token at all. Whoever gets in can read
> files on the host through the guest and fill its disk with `media put`. To
> reach Beige from another machine, keep it on `127.0.0.1` and use an SSH
> tunnel or a VPN instead.

## Protocol (version 1)

Each request is one line of space-separated words. Each response is one line
of JSON with `"ok": true` or `"ok": false, "error": "..."`. Requests run on
the emulation thread between 1 ms quanta (`pc_run()` calls), so each request
sees the machine at a consistent point. Requests are handled one at a time,
in order.

Responses to most commands include `ms` (emulated milliseconds since
startup), `frames` (frames rendered) and `held`.

| Request | Effect |
|---|---|
| `status` | Protocol and emulator version, `ms`, `frames`, `held`, `paused` (UI pause), `sleep` (0 awake; in an ACPI sleeping state its SLP_TYP + 1), `ff` (fast forward), last frame size `w`/`h`, `bios_mode` (BIOS data area 0x449; -1 on PC-98 machines), `quantum_ms`. |
| `hold` | Stop running the CPU between requests. |
| `release` | Resume normal real-time execution. |
| `ff [on\|off]` | Fast forward on or off, as the UI's (no pacing to real time when the machine runs); with no argument, what it is. Reply has `ff`. |
| `step <ms>` | Run exactly `ms` of emulated time, then reply. If held, runs without real-time pacing (as fast as the host allows), then holds again. |
| `wait text <timeout_ms> <text>` | Run until `<text>` (rest of line, matched against raw screen bytes) appears in a single row of the text screen, or until the timeout. Reply has `matched`. |
| `wait mem <timeout_ms> <addr> <hex>` | Run until physical memory at `addr` equals the hex bytes, or until the timeout. |
| `wait sound <timeout_ms> <dBFS>` | Run until any sound stream reaches the level (peak, dBFS), or until the timeout. Adds `stream` and `onset_ms`, the emulated time of the first sample at the level (sound arrives in blocks of about 20 ms, so the run stops up to a block later). |
| `wait silence <timeout_ms> <dBFS> <for_ms> [quiet_since_ms]` | Run until every stream has stayed below the level for `for_ms`, counting from `quiet_since_ms` (default now), or until the timeout. Adds `quiet_since_ms`, the time of the last sample at the level, also on a timeout, so a client can go on waiting from there. |
| `wait serial <timeout_ms> <port> <from> <text>` | Run until `<text>` (rest of line, raw bytes) is in what the guest has sent on COM`<port>` from position `<from>` on, or until the timeout. Adds `next`, and with a match `at`, the position where it starts. See [Serial ports](#serial-ports). |
| `key down\|up <scancode>...` | Press or release keys. Scancodes are set-1 make codes; add `0x100` for E0-prefixed keys (e.g. `0x148` = Up). Events are delivered 2 ms of emulated time apart (a burst would overflow the keyboard FIFO); the reply comes after the last event plus its 2 ms, so a request consumes 2 ms per key. Delivered whether or not the window has captured the keyboard. On PC-98 machines the scancodes are the positions of a Japanese 106-key keyboard, which the PC-98 keyboard translates key for key: `0x28` is `:`, `0x1A` is `@`, `0x7D` is `¥`, `0x73` is RO (`_`), `0x79`/`0x7B` are XFER/NFER and `0x70` is KANA. |
| `mouse <dx> <dy> <buttons>` | Relative motion; buttons bitmask 1=left, 2=right, 4=middle. The mouse sends it in reports of its own size and rate (a PS/2 mouse: up to 255 a report, usually 100 a second), so `step` between requests to let it out: what still waits is limited to 4096 on each axis (or to one bigger request), and movement beyond that is dropped. |
| `joy <n> <x> <y> <buttons> [<z> [<pov>]]` / `joy <n> off` | Drives emulated joystick `n` (0-3) of the first game port as if a host joystick were mapped to it: axes `x`,`y` (and the third axis `z`, 0 unless given) from -32767 to 32767, buttons a bitmask (1 = first button), the hat `pov` in hundredths of a degree (-1 centred, the default). It stays until `off`, overriding the host joystick, and needs a joystick type configured. |
| `tablet <x> <y> <buttons>` / `tablet out` | For the configured tablet, touch screen or light pen: the pen at pixel `x`,`y` of the last frame (the coordinates of `screenshot`), with the buttons pressed (1 = tip or touch); `out` lifts it out of range. With a mouse configured too, `mouse` and `tablet` each switch input to their own device, so both can be used. Fails if no tablet is configured. |
| `ioboard pulse <line>` | Press a switch of the fitted arcade I/O board (Settings > Other peripherals), as its I/O Board menu entry does: a coin or an operator button, released by the board after its own pulse time, in emulated time. Line numbers are the board's own (`FWIO_LINE_*`, `MERIT_LINE_*`, `DOLPHIN_LINE_*`; Midway Dolphin: 0-2 coins 1-3, 3 Calibrate, 4 TEST). Fails if no board is fitted. |
| `ioboard keys <serial> <country> <major.minor>` | Midway Dolphin I/O board only: program its U9 chip and Abyss key for a serial number, TouchMaster country code and key version, as Tools > TouchMaster Key Generator does (the game's own factory programming, byte for byte), and save them to the nvr folder. The game reads them when it next starts, so follow with `reset hard`. Fails without the board, or for a serial over 14 digits. |
| `screenshot <path>` | Write the most recent frame of monitor 0 as a PNG file. Reply has `w`, `h`. |
| `monshot <n> <path>` | The same for display `n`: 0 is the main window's, a second monitor is 1. Reply has `w`, `h` and the display's `name`. |
| `record start <interval_ms> [<dir>]` / `record stop` | Save the displayed frame every `interval_ms` of emulated time, whatever advances the clock (steps, waits, real time): with `<dir>` (which must exist) as `<dir>/<emulated ms>.png`; without, in memory for `record pull`, for a client on another machine. `stop` replies with the number of frames written. Each frame saved also gets a line in `<dir>/frames.jsonl`: `ms`, `cycles` (CPU cycles since the recording started, the time base the timers run on), `us` (the same in microseconds), `frame` (frames rendered since startup) and `audio`, each sample-exact sound stream's position in samples since `audio start`, when one is recording. |
| `record pull [<max_frames>]` | The frames recorded in memory since the last pull, oldest first, at most `max_frames` (default 32): each with the same fields as a `frames.jsonl` line, `w`, `h`, `key`, and `zstd`, base64 zstd of the frame as RGB24 (`w` × `h` × 3 bytes), XORed byte by byte with the previous frame in the reply sequence unless `key`. Key frames come first and after a size change or a gap. With `lost` (frames skipped because more than 256 MB were waiting; the next frame after them is a key frame), `pending` (frames still waiting) and `recording`. Works after `record stop`, for the last frames. |
| `audio start [<dir>]` / `audio stop` | Record every sound stream: with `<dir>`, as `<dir>/<stream>.wav`; without, in memory only, for a client on another machine to fetch with `audio pull`. The WAVs are (16-bit stereo, each at its own rate): `main` (the sound cards' digital audio, at the configured sample rate), `music` (OPL FM and the PC speaker, 49716 Hz), `wavetable`, `ym2151`, `cd`, `fdd`, `hdd`, `midi`. The streams polled on emulated timers (`main`, `music`, `wavetable`, `ym2151`) are sample-exact: frame n is at `start_ms + n * 1000 / rate`. The others are rendered on their own threads and are dated by when their blocks arrive. A stream whose rate changes goes on in a new segment (`<stream>-2.wav` and so on). `stop` replies with `start_ms` and each segment's `name`, `segment`, `rate`, `frames`, `start_ms`, `exact` and `file` (with a directory), and for a sample-exact stream `drift_frames`: frames written and pending, against the emulated time elapsed (0 means no gap). Capture runs whether or not the host has a sound device, and while fast-forwarding. |
| `audio level <ms>` | Peak and RMS level (dBFS) of each stream over its last `ms` (up to 30 s), with `rate` and `last_ms`, when its last block arrived. |
| `audio read <stream> <ms>` | The stream's last `ms` (up to 30 s) as base64 16-bit stereo `data`, with `rate`, `frames` and `end_ms`. |
| `audio pull <stream> <from> [<max_frames>]` | The recording's samples for one stream, from position `from` (frames since the recording, or the segment, started) up to now, or up to where it stopped: base64 16-bit stereo `data`, with `segment`, `rate`, `from`, `frames`, `next` (the `from` for the next pull, so successive pulls join exactly), `recording`, and `lost`: frames that left the 30 s ring before they were pulled. Works over TCP, and after `audio stop` for the last samples. After a rate change, pull the new `segment` from 0. |
| `serial read <port> [<from> [<max>]]` | What the guest has sent on COM`<port>` from position `from` (default 0) on, at most `max` bytes (default and limit 65536), as hex `data`. With `from` and `next` (the `from` for the next read), `pos` (bytes sent so far), `lost` (bytes asked for that were no longer kept), `last_ms` (emulated time of the last byte), `pending` (bytes queued for the guest that it hasn't taken), `taken` (bytes it has taken), `attached`, and the lines: `dtr`, `rts`, `break` (set by the guest), `cts`, `dsr`, `dcd`, `ri` (seen by it). Fails if the port doesn't have the `automation` backend. |
| `serial write <port> <hex>` | Queue bytes for the guest to receive on COM`<port>` (up to 65536 waiting). Reply has `queued` and `pending`; fails with `input queue full`, queueing nothing, if they don't fit. |
| `serial lines <port> <cts> <dsr> <dcd> <ri>` | Set the modem status lines the guest sees, each 0 or 1 (CTS, DSR and DCD start on). Reply has the lines, as for `serial read`. |
| `info` | Version, machine, CPU and clock, RAM, video and sound cards, mounted hard disk/floppy/CD images, `hard_resets`/`soft_resets` (every CPU reset, including a guest triple fault) and `last_reset_ms`, `speed_percent` (100 = real time), and `serial`: each enabled COM port's `port` and `device` (the backend's internal name, or `none`), the line settings the guest has programmed when a backend is attached (`baud`, `data_bits`, `parity`, `stop_bits`), and for an `automation` port `pos`, `oldest` (the first position still kept), `last_ms`, `pending` and the lines. In a build with the GDB stub, `gdbstub_port`. |
| `timing` | The primary video card's own timing from the model's state: `clock_hz` (the effective dot clock), `line_khz` and `frame_hz` (derived from the actual display-plus-blanking line period, including dot-clock halving and line multipliers), `bpp`, `lowres`, `interlace`, `rowcount`, `char_width`, `dots_per_clock`, and the horizontal and vertical totals (`htotal`, `hdisp`, `hblankstart`, `hblankend`, `vtotal`, `dispend`, `vdisp`, `vsyncstart`, `vblankstart`, `vblankend`, `split`, `rowoffset`). Fails when no SVGA card drives the primary monitor, or while a passthrough 8514/A or XGA display is active instead of VGA; an 8514/A with a separate output does not block the VGA readout. |
| `text` | Text-mode screen via the BIOS data area: `mode` (the BIOS's mode number, 0x449), `cols`, `rows`, `cursor` [row, col], and `chars`/`attrs` as one hex string per row (CP437). Fails in graphics modes with "not a text mode", where `wait text` never matches either; take a `screenshot` instead. With a VGA or SVGA card, whether the screen is text, and where it is in memory, come from the card's registers (graphics controller register 06h, attribute controller register 10h), so the VESA text modes 108h (80x60), 109h (132x25), 10Ah (132x43), 10Bh (132x50) and 10Ch (132x60), vendor-specific text modes, and 80x43 or 80x50 screens with smaller fonts are read whatever their mode number, up to 132 columns and 60 rows, and a mode 0-3 that a program has switched to graphics through the registers is not; mode 7 is read at B0000h as before, as it may be a monochrome card beside the VGA. With CGA, MDA, Hercules and EGA cards, only modes 0-3 and 7 are text. On PC-98 machines, the text plane from the text GDC's display areas instead (always present, under any graphics): `mode` is -1, `charset` is `shift_jis`, and a full-width character gives its Shift JIS lead byte in its left cell and its trail byte in the right one; half-width kanji and gaiji read as `?`. `cursor` is [-1, -1] when the cursor is off the screen. `wait text` matches the same bytes. |
| `memr <addr> <len> [<view>] [<width>]` | Read up to 65536 bytes of memory, anywhere in the 4 GB address space; `data` is hex. See [Memory views](#memory-views) for `view` and `width`. |
| `memw <addr> <hex> [<view>] [<width>]` | Write bytes to memory. |
| `inttrace on <vector>... [capture <seg>:<reg> <len>]... [timeout <ms>]` | Trace the guest's `INT` instructions for the vectors given, in hex (`inttrace on 10 21 33`), replacing any trace before: the registers at each call, up to 4 captures of `<len>` bytes (1-128) at a pointer (`ds:dx`, `ds:si`, `es:di`, `es:bp`, `ds:bx`, ...) as the call starts, and the registers returned. A call not back within `timeout` ms of emulated time (default 1000; 0 for no limit) is given up. Needs a 286 or later CPU. Reply has `vectors`, `captures`, `recsize` and `timeout_ms`. See [Interrupt trace](#interrupt-trace). |
| `inttrace off` / `inttrace clear` | Stop tracing (the calls traced can still be read), or empty the trace and the counts. |
| `inttrace read [<from> [<max>]]` | The traced calls from call number `from` (default 0, or the oldest still kept) on, at most `max` (default 1024), oldest first, as hex `data` of `recsize`-byte records. With `on`, `vectors`, `captures`, `next` (the number the next call will get), `first` (the oldest kept), `start`, `count`, `lost` (calls asked for that were no longer kept), `pending` (calls waiting for their return), `interpreting` (true while any is: see below) and `gave_up` (calls given up so far). |
| `inttrace counts` | The calls per AH for each vector traced, since `on` or `clear`: `counts`, an object of 256 numbers per vector (keyed by the vector in hex), and `next`. |
| `ior <port> <width> [<count>]` | Read `count` (default 1) values of `width` bytes (1, 2 or 4) from `port` upward, as `IN` would; `values` is an array of numbers. |
| `svgaregs` | The primary video card's own registers, read straight from the model's state (`svga_t`) with no port handler run, so without side effects (3DAh doesn't reset the attribute flip-flop, 3C9h doesn't advance the DAC): `sr`, `cr`, `gr`, `ar` as hex (256, 256, 256 and 21 bytes), `misc` (the miscellaneous output and the index/flip-flop, DAC address and state registers), `egapal` (16 bytes) and `pal` (the 256 DAC entries as RRGGBB hex). `card` is the internal name of the device that owns these registers. Fails when no SVGA card drives the primary monitor. |
| `iow <port> <width> <value>...` | Write each value, `width` bytes, to the next port up, starting at `port`, as `OUT` would. |
| `pcir <bus> <dev> <func> <reg> [<len> [<width>]]` | Read `len` bytes (default 4) of a PCI function's configuration space from `reg`, in configuration cycles of `width` bytes (default 1), straight from the function: the configuration mechanism and the guest's 0CF8h aren't touched. `data` is hex (FF where nothing answers); `present` says whether a card is at `bus`:`dev`. |
| `pciw <bus> <dev> <func> <reg> <hex> [<width>]` | Write configuration space the same way. Reply has `present`. |
| `smi` | Assert SMI#, as a board's SMI logic would: the CPU enters SMM at the next instruction boundary (if it has SMM). For testing a handler where nothing on the board drives the pin. |
| `regs` | General registers, `eip`, `eflags`, segment selectors, `cs_base`, `cr0`. From the 286: each segment's descriptor cache (`ds_base`, `ds_limit`, `ds_ar` and so on, `ar` being descriptor bytes 5 and 6: the access byte, then G, D/B, AVL and limit 19:16), `gdtr_base`/`gdtr_limit`, `idtr_base`/`idtr_limit`, `ldtr` and `tr` with their base, limit and `ar`, and `cpl`. From the 386: `cr2` (the last page-fault address), `cr3` (the page directory base), `dr0`–`dr3`, `dr6`, `dr7` and `smm`. `cr4` and `tsc` on CPUs that have them. No x86 CPU has a CR1 (`MOV` to or from it is an invalid opcode, see `src/cpu/x86_ops_mov_ctrl.h`), so there is none. |
| `fpu` | The x87: `fcw`, `fsw` (with TOP), `ftw` (the full tag word, two bits per register), `top`, and `st0`–`st7` as 20 hex digits each (sign and exponent, then the significand), as FSAVE would store them. With MMX, `mm0`–`mm7` as 16 hex digits. Fails without an FPU. |
| `fdd load <drive> <path>` / `fdd eject <drive>` | Change floppy media (drive 0 = A:). A folder or an archive is mounted as a FAT12 disk of the drive's type, built in memory; `wp://` before the path write-protects it. What doesn't fit is left out, and the reply's `left_out` lists why: `space` (out of space, or a file of 4 GB or more), `root` (the root directory is full), `read` (files or folders could not be read; files that fail partway through are kept, reading as zeros past the failure). |
| `cd load <drive> <path>` / `cd eject <drive>` | Change CD-ROM media. A folder or an archive is mounted as a virtual ISO. |
| `rdisk load <drive> <path>` / `rdisk eject <drive>` | Change removable disk media. A folder or an archive is mounted as a FAT12, FAT16 or FAT32 disk, on the drive's default medium or the smallest one it fits; `wp://` before the path write-protects it. If no medium holds everything, the largest one gets what fits, and the reply has `left_out` as for `fdd load`. |
| `pccard <a-d> eject` / `pccard <a-d> card <internal name>` | Hot-plug a PC Card, as the PC Card status bar menu does: take the card out of a socket (A-B with one controller, A-D with four sockets), or put in a card by its internal name (`3c589d`, `te100pc16`, ...). One card for another is the old card out, the socket empty for a while, then the new one in. Needs a machine with PC Card slots. |
| `mo load <drive> <path>` / `mo eject <drive>` | Change magneto-optical media. A folder or an archive is mounted as a FAT disk without a partition table, in the medium's sector size, on the drive's default medium or the smallest one it fits; MiniDiscs can't take one. `wp://` and `left_out` are as for `rdisk load`. |
| `cart load <slot> <path>` / `cart eject <slot>` | Change a PCjr or JX cartridge (slot 0 or 1), as the media menu does: the machine resets, as a real one does when a cartridge goes in or out. An error on a machine without cartridge slots, or if the image can't be loaded (the log says why). |
| `media put <name> <bytes>`, then the bytes | Receive a file from the client, for a client on another machine: the line is followed on the connection by exactly `<bytes>` raw bytes, saved as `automation-media/<name>` in the VM directory (created if needed), replacing a file of that name once all of it has arrived. `<name>` must stay in that folder: no `/`, `\` or `:`, and not `.` or `..`; any other name the OS refuses gets its error. Reply has `path`, to use with `fdd load` or `cd load`, and `bytes`. The machine runs on (or stays held) while the bytes arrive. If the name is bad or the file can't be written, the bytes are still read, and the reply is an error with the OS's reason; if `<bytes>` isn't a number, the connection is closed, since what follows can't be told from the next request. See [Media from a client](#media-from-a-client). |
| `media remove <name>` | Delete a file received with `media put`. |
| `log [<from> [<max>]]` | What Beige has written to its log, from position `from` (bytes logged since startup; default 0) on, at most `max` bytes (default and limit 65536), as `text`: the last 64 KB are kept. With `from`, `next` (the `from` for the next read), `pos` (bytes logged so far) and `lost` (bytes asked for that were no longer kept). Includes warnings, which Beige logs instead of showing them (see [Warnings](#warnings)); a release build logs little else. |
| `reset hard` / `reset cad` | Hard reset, or send Ctrl+Alt+Del. |
| `quit soft` | Press the machine's power button, like the GUI "ACPI shutdown" / "Suspend" action; a hard power-off on machines without one. Machine must not be held. On an ACPI machine the guest decides; a sleeping machine wakes (also one paused while it sleeps, `pause_on_sleep`). |
| `quit soft hold` | ACPI machines: the power button held down for 4 s of emulated time, the power button override: the chipset goes to soft off (Beige exits) whatever the guest does, unless the chip has the override turned off (ALi M7101 B4h bit 2, SiS 5595 ACPI 13h bit 5), when the button is let go at 5 s. Machine must not be held. |
| `wake` | Out of a UI pause, or of an ACPI sleeping state (S1/S3) by a press of the power button. Reply has `was`: `paused`, `sleeping` or `running` (nothing done). |
| `acpi state\|press\|hold\|wake\|gpe <source>` | The ACPI chipset: `state` its PM1/GP registers and sleeping state, `press`/`hold` the power button, `wake` a sleeping machine (fails if awake), `gpe ring\|usb\|lid\|thermal\|gpi` an event on that general-purpose input (fails if the chip has none). Reply has `sleep` (as in `status`) and `acpi`, the state as text. While the machine sleeps it runs its timers but not its CPU, so `step` and the other requests work. |
| `ac97 jacks <0-3> [codec]\|state [codec]` | An Analog Devices AD1980/AD1981A/AD1981B codec's jack sense pins (the first AD198x codec unless `codec` says which): `jacks` plugs and unplugs, bit 0 JS0 (line out) and bit 1 JS1 (headphones), as the guest's jack timers and interrupt mode see it; `state` only reads. Reply has `ac97`, the state as text: pins, what the codec has recognized, 72h/74h/76h, the JS interrupt, the outputs forced to mute, down-mix and spread. Fails without such a codec. |
| `quit` | Power off and exit Beige. |

Numbers accept C syntax (`0x` hex, decimal).

`wait`, `memr` and `text` read memory through the normal physical memory map,
so a read in a memory-mapped device range may have side effects (for example,
VGA latches). The same goes for `ior` and `pcir`. They don't cost the emulated
CPU time, though: a device's wait states are not charged for reads and writes
made for a client.

### Memory views

`memr` and `memw` take, after their first two words and in either order, a
view and an access width.

| View | Whose view of memory |
|---|---|
| `bus` (the default) | The bus's: what DMA and bus masters see, as `wait mem` and `text` read it. |
| `cpu` | The processor's, as it is now: with SMRAM when it is in SMM, and with mappings only the processor sees. |
| `normal` | The processor's outside SMM, whether or not it is in SMM now. |
| `smm` | The processor's in SMM, whether or not it is in SMM now: SMRAM, as the chipset has it set up. |
| `linear` | The processor's, at a linear address: each page goes through the page tables when paging is on, with supervisor rights (user and read-only pages are reached too), then the A20 mask. A page that isn't present stops the request with `no page at linear <addr>`; `memw` has then written what came before it. |

The width, 1 (the default), 2 or 4, is the size of each access, for device
registers that must be read or written as words or dwords; `len`, or the
number of bytes, must be a multiple of it. An access the mapping can't take
whole, or that crosses a 4 KB boundary, is split as the processor would split
it. `data` is always the bytes in memory order.

Try it by hand:

```
$ Beige --automation unix:/tmp/beige.sock --automation-hold &
$ socat - UNIX-CONNECT:/tmp/beige.sock
status
step 1000
screenshot /tmp/frame.png
```

Over TCP, send the token first:

```
$ Beige --automation tcp:7086 --automation-token-file /tmp/beige.token &
$ (echo "auth $(cat /tmp/beige.token)"; echo status) | socat - TCP:127.0.0.1:7086
```

## Interrupt trace

`inttrace on` records the `INT n` instructions the guest runs for the vectors
given: INT 10h for the video BIOS, 13h for disks, 21h for DOS, 33h for the
mouse, and so on, in real, V86 or protected mode. When the processor is back
at the call's return address with the caller's stack pointer, the call has
returned (by `IRET` or `RETF 2`), and the registers returned are added. Not
seen: hardware interrupts, `INT3` and `INTO`, and the calls a handler passes on
with `PUSHF` and `CALL FAR` instead of `INT` (a TSR chaining to the BIOS). An
`INT` that faults before its handler is reached (a gate or a stack page not
present) and that the fault's handler resumes runs again from the same stack:
that is one call. A fault whose handler does the call itself and returns past
the `INT` (V86 mode with IOPL below 3, a gate's DPL below CPL) is a call that
returned. The same `INT` from the same stack while a call from it is still
waiting, without a fault, is a new call, and the waiting one is given up.

While a call waits for its return, the dynamic recompiler interprets the
guest's code instead, so that the return is seen; the guest runs slower until
then (`interpreting` in `inttrace read`). A call that hasn't returned within
the timeout (it left by another way: a longjmp, a DOS extender switching
modes) is given up on, as are calls that a later call's return shows never
came back, so the recompiler doesn't stay off. Interpreted code doesn't count
CPU cycles exactly as recompiled code does, so a run with the trace on can take
a different course from one without it. The trace needs a 286 or later CPU:
with an 8088, 8086, 80186 or NEC V20/V30, `inttrace on` fails.

The last 32768 calls are kept. Read them with `inttrace read`, from the `next`
of the previous read, often enough not to lose any (the reply's `lost`). Each
record is `recsize` bytes, little-endian:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | call number, from 0 at `inttrace on` or `clear` |
| 4 | 1 | vector |
| 5 | 1 | mode: 0 real, 1 V86, 2 protected |
| 6 | 1 | calls already waiting for their return (the nesting depth) |
| 7 | 1 | state: 0 waiting for its return, 1 returned, 2 given up |
| 8 | 8 | CPU cycles since `inttrace on` or `clear`, at the call |
| 16 | 8 | the same at the return |
| 24 | 4 | emulated ms at the call (low 32 bits) |
| 28 | 4 | emulated ms at the return |
| 32 | 4 | EFLAGS at the call |
| 36 | 4 | EFLAGS returned (bit 0, CF) |
| 40 | 32 | EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP at the call |
| 72 | 12 | CS, DS, ES, FS, GS, SS at the call |
| 84 | 4 | the caller's return EIP |
| 88 | 28 | EAX, EBX, ECX, EDX, ESI, EDI, EBP returned |
| 116 | 4 | DS, ES returned |
| 120 | 4 | bytes captured at each pointer (one byte each; fewer than asked when a page isn't there) |
| 124 | | the bytes at each pointer, in the order of `captures`, each taking its `len` (zeros after what was captured) |

The fields returned are valid in state 1. A pointer's offset is the low 16
bits of the register in real and V86 mode, and all 32 in protected mode.
Capturing reads the guest's memory as the call starts, through the paging
tables if paging is on, without touching any page that isn't present.

## Serial ports

A COM port can be connected to the automation socket instead of a host
device or file. In `beige.cfg`, under `[Ports (COM & LPT)]`:

```
serial1_device = automation
```

The guest's UART then works as usual, and a client reads what it sends with
`serial read`, sends it bytes with `serial write`, and sets its modem status
lines with `serial lines`. Everything happens on the emulated clock:

- **Output** goes into a 64 KiB buffer per port. Each byte has a position,
  counting from 0 at startup. A read doesn't remove anything: a client passes
  the `next` from its last reply as `from`, so a lost reply can be read again
  and several readers can follow one port. When more than 64 KiB are waiting,
  the oldest bytes go, and a read that asks for them gets `lost`.
- **Input** waits in a queue of up to 64 KiB and reaches the guest no faster
  than its line would carry it: one character per frame (start bit, data bits,
  parity and stop bits) at the baud rate the guest has set, in emulated time.
  Sent all at once, it would overrun a guest that reads one byte per
  interrupt.
- **Lines:** the guest sees CTS, DSR and DCD on and RI off until a client sets
  them. Its DTR, RTS and break are in every reply. A client can use them to
  act as a modem or a null-modem cable. BIOS INT 14h, for one, won't send
  without DSR and CTS.
- **Resets:** the buffers belong to the socket, not the port, so a hard
  reset, which closes and reopens serial devices, loses nothing.
  Positions run on across it.

A held run is repeatable here as elsewhere: the same input at the same
emulated times gives the same bytes at the same positions and `last_ms`.

The backend is only built with `-D AUTOMATION=ON`.

## Media from a client

`fdd load` and `cd load` take a path on the machine running Beige. A client
on another machine sends the image first, then loads it from the path in the
reply:

```
media put game.img 1474560
<1474560 bytes>
{"ok":true,"bytes":1474560,"path":"/vms/dos/automation-media/game.img"}
fdd load 0 /vms/dos/automation-media/game.img
```

A CD image in several files (a `.cue` and its `.bin`) goes as several files
under the names the `.cue` uses. The files stay in the VM directory, where
the configuration may refer to them, until `media remove` deletes them.
Replacing a file that a drive has open works on Linux and macOS (the drive
reads the old one until the next load); on Windows, eject it first.

## Warnings

With automation on, Beige writes warnings (such as a media image that can't
be loaded) to its log and carries on, without the warning dialog it otherwise
shows. A client with no window couldn't dismiss it, and the machine and the
socket would be stuck until someone did.

The same goes for two start-up questions. An error raised before the main
window exists (a pcap card when no pcap devices are found, for one) is
logged instead of shown. And a machine with a network card whose `uuid`
doesn't match its folder (it was moved or renamed) is taken as moved,
without the "moved or copied" question: its uuid is updated, its network
cards keep their MAC addresses, and the log says so. Start it with
`--assume_copied_vm` to give the cards new MAC addresses instead.

## When Beige stops

On a fatal error, Beige writes the message to its log and closes the
automation socket before it shows the error dialog, so a client sees its
connection close rather than waiting for a reply. Before it closes, a
connected client gets `{"ok":false,"fatal":true,"error":"<message>"}`: the
reply to its request, if one was waiting, or a line of its own.

## With the GDB stub

In a build with both `-D AUTOMATION=ON` and `-D GDBSTUB=ON`, a GDB client
and an automation client can share a machine:

- While the GDB stub has the CPU stopped (the stub starts it stopped, and a
  breakpoint, a watchpoint or a GDB interrupt stops it), no emulated time
  passes, and `ms` doesn't advance. A `step`, `wait` or `key` command ends
  as soon as the CPU stops, with `"stopped":"debugger"` in its reply. A
  `wait` that ends this way has `"matched":false`.
- While the machine is held, the stub still answers GDB: registers, memory,
  breakpoints and monitor commands work. A GDB `continue` or `step` takes
  effect when the CPU next runs, for example during an automation `step`.

## Determinism notes

- While held, emulated time is fully under the client's control. Disable
  "Synchronize time with host" (`time_sync = disabled`) so the guest RTC does
  not follow the host clock.
- Devices that run their own host threads or use host timers (some sound
  devices, networking, passthrough) can still introduce variation.
- Beige's random numbers mix in the host CPU's timestamp counter on every
  call. They give a network card its MAC when the configuration has none,
  and the weak bits and unformatted areas of 86F floppy images, among other
  things. Software can depend on these: Warcraft II's game setup changes with
  the NE2000's MAC, for example. Pass `--automation-seed <n>` to draw them
  from a fixed seed instead (decimal, or hex with `0x`), so the same seed
  gives the same numbers. Copies of one VM that are networked together then
  need different seeds or their own `mac` lines, or they get the same
  generated MAC.
