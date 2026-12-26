V2KIT - facts and pictures from a real Rendition Verite V2100 or V2200
======================================================================

Thank you for helping! An emulator has to guess some of the things this card
does. The two parts of this kit ask the card itself. Do either one or both;
the DOS part helps most.

Cards with these chips: Diamond Stealth II S220 (V2100), Hercules Thriller 3D
and QDI Vision-1 (V2200), and others. On any other card both parts say so and
stop without changing anything. For a V1000, please ask for V1KPROBE.

PART 1: DOS  (about 4 minutes)
------------------------------
1. Use the Verite as the only display card, with your usual monitor.
2. Copy V2KPROBE.EXE from the DOS folder to a floppy or a hard disk that DOS
   can write to (300 KB free).
3. Start plain MS-DOS: a DOS boot floppy, or in Windows 95/98 "Safe mode
   command prompt only" (press F8, or hold Ctrl, while the PC starts). A DOS
   window inside Windows won't do.
4. Go to that disk, type V2KPROBE and press Enter. Answer the questions.
   The screen flashes and goes black at times. At the end there are up to nine
   short looks at the screen with one question each.
5. Send back V2KPROBE.TXT and the three files V2KBIOS.BIN, V2KROM0.BIN and
   V2KROM1.BIN (copies of the card's own BIOS, to compare with ours).

PART 2: WINDOWS 98  (about 5 minutes; Windows 95 and Me are untried)
-------------------------------------------------------------------
1. The card's own driver must be installed, not Windows' "Standard PCI
   Graphics Adapter". DirectX 7 or later is needed for the Direct3D tests;
   without it they are left out.
2. Copy the WIN98 folder to the hard disk (100 MB free) and start V2KWIN.
3. It shows three screen modes and asks if you can see them. Then leave the
   mouse and the keyboard alone: it shows many test pictures by itself.
4. Send back V2KWIN.ZIP from the same folder.

Is it safe?
-----------
- Part 1 uses the screen modes that the card's own BIOS offers, 800x600 at
  most (640x480 if you say the monitor can't show 800x600). When it tries
  timings it turns the card's sync signals off, so that the monitor gets no
  signal at all ("no signal" for some seconds is on purpose).
- It puts back every setting it changes, and checks that at the end. It never
  writes to the card's BIOS chip.
- Part 2 only uses Windows' own functions and your driver. It writes nothing
  outside its own folder, and your desktop is as it was at the end.
- The files hold facts about the card, its BIOS, its driver, the Windows
  version, the memory size and the processor type. No names, no serial
  numbers, nothing from your documents.

If something goes wrong
-----------------------
- Part 1, black for more than a minute: restart the PC and send V2KPROBE.TXT
  as it is; its last lines show where it stopped. "V2KPROBE /R" asks less of
  the card (it only reads), "V2KPROBE /N" asks you nothing.
- Part 2, the PC hangs: restart it and start V2KWIN again. It offers to go on
  after the test that hung. That a test hangs is useful to know as well.
- If V2KWIN never gets to the end, send the RESULTS folder as it is.
