Beige Guest Tools 1.0
=====================

Mouse integration and a shared clipboard for Beige machines.

With the tools running, the mouse moves in and out of the machine's window
without being captured (no click to grab it, no key to let it go), and text
copied on the host can be pasted in the machine and the other way round.

First, in Beige
--------------------
Tools > Install Beige Guest Tools puts this disk into the machine (the CD
if it has a CD-ROM drive, else the floppy), turning the tools on first if
they are off (the machine restarts then). Windows 95 and later start the
installer from the CD by themselves.

The tools are switched in Settings > Other peripherals > "Beige Guest
Tools"; Configure picks the features: mouse integration, and the
clipboard in either or both directions.

Windows 95, 98, ME, NT 4.0, 2000, XP and later
---------------------------------------------
Run BEIGEGT.EXE from this disk and answer Yes to install it: it copies
itself into the Windows directory and starts with Windows from then on.
Its icon in the notification area turns mouse integration and the shared
clipboard on and off.

    BEIGEGT /install     install without asking
    BEIGEGT /uninstall   stop it and remove it
    BEIGEGT /quiet       no messages (with the above too)

Windows 3.1 and Windows for Workgroups 3.11
------------------------------------------
Run GTWIN.EXE from this disk (File > Run in Program Manager) and answer
Yes to install it: it copies itself into the Windows directory and adds
itself to the load= line of WIN.INI. It runs as an icon; its window menu
turns mouse integration and the shared clipboard on and off.

    GTWIN /install, /uninstall, /quiet   as above

OS/2 Warp 3, Warp 4, eComStation and ArcaOS
------------------------------------------
Run GTOS2.EXE from this disk and answer Yes to install it: it copies itself
into the \OS2 directory of the boot drive and adds itself to the Startup
folder. It runs minimized; open its window to turn mouse integration and the
shared clipboard on and off. Text only: files are not shared.
Where there is Win-OS/2, it also copies GTWIN.EXE there and adds it to the
load= line of its WIN.INI: that one moves the pointer in full-screen Win-OS/2
sessions. Close Win-OS/2 sessions before installing or uninstalling. This needs
Beige 0.4.1 or later; with an older one a full-screen session has the mouse to
itself.

    GTOS2 /install, /uninstall, /quiet   as above

No driver is installed: the agents talk to the emulator through two I/O
ports that Beige opens to programs while the tools are enabled.

Notes
-----
- Mouse integration needs the machine's own mouse (PS/2, serial or bus):
  the agent places the pointer, and the clicks and the wheel still come
  through that mouse.
- A program that confines the pointer (many games) gets the mouse to
  itself: the emulator then captures the mouse on a click, as usual.
- Clipboard: text only, up to 512K characters (16000 under Windows 3.x).
  Windows 3.x and 9x/ME keep text in an ANSI code page (Windows 3.x:
  Windows-1252), so characters outside it arrive as "?".
- Shut OS/2 down normally after installing or uninstalling: it writes the
  Startup folder to disk only then.
- OS/2 keeps text in the session's code page (850 in most of Europe): the
  same goes for it. A full-screen DOS or OS/2 session has the mouse to
  itself.
- Windows 3.x checks the pointer every 55 ms while it rests and keeps
  checking as fast as it can while it moves.
