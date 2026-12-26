# T9400

A DOS program for somebody with a real Trident TGUI9400CXi, to settle what its data book and VGADOC leave open.
`README.TXT` is what that person gets, with `T9400.EXE`. They send back `T9400.TXT`.

- Build: `sh build.sh [folder]` from Git Bash, with Open Watcom in `C:\WATCOM` (or set `WATCOM`).
- `beige-result.txt` is the result of Beige's own 9400CXi (new VGA core, 2 MB VL-bus card, BIOS VL4.7). Compare a real card's file with it
  using `diff`; the `timing:` tick counts differ by a few ticks from run to run.

## What each part settles

| In the file | Question | What Beige's new core assumes |
| --- | --- | --- |
| Picture "offset 0" | Line length with CR13 = 0 (BIOS modes 106h, 107h) | 100h: upright bars, 5 white lines. If 0 means 0: upright bars, no white lines |
| Picture "offset 28h + CR29 bit 4" | CR29 bit 4 is bit 8 of the offset (modes 115h-117h) | yes: upright, 5 lines (with 2 MB the lowest part is black; with 1 MB the lower half, and only 4 lines). If not: broken |
| Pictures "interlaced" | CR1E bit 2 makes CR13 count two scanlines (modes 107h, 116h, 117h) | yes: 28h is double, 50h is upright with 10 lines. If one scanline: 28h is upright with 10 lines, 50h upright with 20. If the bit does not change the line length: 28h is upright with 5 lines |
| Timing of each mode | The clock table (SR0D, SR0E, 3DBh) and dividers | 31.5 kHz in all of them |
| Timing of mode 10Fh | Its line total (CR0 = 24h) lies below the display's end | taken as a 9-bit counter: 31.56 kHz |
| Banks | SR0E and GR0E bit 1 turned round; 3D8h/3D9h; which bank counts when both are written; old mode's 128 KB banks | the last one written counts; the old mode has 128 KB banks |
| Colours | The DAC's command register, bits 5-7 | 20h: 15 bits through the palette (cyan); 60h: 16 bits through it (light blue); 80h, A0h: 15 bits (red); E0h: 16 bits (olive) |

Only modes of at most 640x480 are set. So the clocks of 107h, 116h and 117h (1024x768 and above) and the 16-dot characters
at those sizes are not measured; mode 112h has the 16-dot characters.
The program writes the registers once more after the bank tests, to show that they are back: the two dumps of mode 101h must be equal.
