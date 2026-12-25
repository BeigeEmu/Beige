V1KPROBE - facts from a real Rendition Verite V1000 card
========================================================

Thank you for helping! No manual for the Verite V1000 chip has survived, so an
emulator has to guess some of the things it does. This small DOS program asks
the card itself and writes the answers to a text file.

Cards with this chip: Creative 3D Blaster PCI, Sierra Screamin' 3D, Canopus
Total 3D, Intergraph Intense 3D 100, miroCRYSTAL VRX. A V2100 or V2200 (such as
the Diamond Stealth II S220 or the Hercules Thriller 3D) is useful as well. On
any other card the program says so and stops without touching it.

What to do
----------
1. Use the Verite as the only display card, with your usual monitor.
2. Start plain MS-DOS: a DOS boot floppy, or press F5 when "Starting MS-DOS"
   or "Starting Windows 95/98" appears (in Windows 98 hold Ctrl while the PC
   starts and choose "Safe mode command prompt only"). It can't work in a DOS
   window inside Windows.
3. Put V1KPROBE.EXE on a disk that can be written to, go there and type
   V1KPROBE and Enter. Answer the questions.
4. It takes about three minutes. The screen flashes, changes size and goes
   black at times. At the end there are three short looks at the screen, with
   one question each.
5. Send back V1KPROBE.TXT (about 30 KB; it is plain text, you can read it),
   and the name printed on the card if you know it.

Is it safe?
-----------
- It uses only screen modes that the card's own BIOS offers, 800x600 at most
  (and 640x480 at most if you say the monitor can't show 800x600).
- Every setting it changes is put back, and it checks this at the end. A
  restart clears everything in any case.
- For about one second it turns the card's sync signals off, and the monitor
  may say "no signal". That is on purpose: the monitor is then not sent
  anything unusual while the card's timing is tried.
- It doesn't write to the card's BIOS chip, its clock chip or your disks,
  except for its own text file. The file holds only facts about the card and
  its BIOS: nothing about you, your files or the rest of the computer.

If something goes wrong
-----------------------
- The screen stays black for more than a minute: restart the PC, and send
  V1KPROBE.TXT as it is. Its last lines show where it stopped.
- To use only the BIOS's screen modes and reading: V1KPROBE /R (fewer answers)
- To run without questions: V1KPROBE /N
