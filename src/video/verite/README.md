# Rendition Vérité V1000, V2100 and V2200

The card is always built. Extract `PHX49.ROM` from `biosv1-1.ZIP` as
`video/verite/phx49.rom` under a Beige ROM search path, then select
**Rendition Vérité V1000** as the video card on a PCI machine. The card
emulates 4 MiB of VRAM.

The Phoenix ROM runs on the guest x86 CPU. The chip's RISC processor and
pixel engine are in `verite_core.c`, a C translation of rust-dos's
low-level Vérité implementation (as Cacodemon345 ported it to 86Box in
Rust), including its synthetic RISC-side ROM and microcode loader.
`core.h` is the interface `vid_verite.c` uses. Native display timing uses
the programmed CRTC totals and a fixed 60 Hz refresh rate.

Tests: `verite_core_tests` (`Verite.Core`) in `tests/video`, the Rust
core's tests translated with it.

Traces, for looking into microcode: `BEIGE_VERITE_RISC_TRACE=count` (or
`skip:count`) logs the RISC's next instructions, and
`BEIGE_VERITE_CTL_LOG=count` its control register accesses.

## V2100 and V2200

**Rendition Vérité V2100 (Diamond Stealth II S220)** needs
`video/verite/v2100_s220_136a.rom` (Stealth II S220 BIOS 1.36, 128 KB) and
**Rendition Vérité V2200** (a QDI Vision-1 by default) `video/verite/v2200_qdi_144.rom`
(V2200 BIOS 1.44, 64 KB). Both are PCI cards with 4 or 8 MB (the V2200 also
16 MB). The AGP **Rendition Vérité V2200** is the same board on the
AGP bus (the chip is a 66 MHz PCI device with no AGP capability). The BIOS is also the RISC's ROM, and `verite_core_set_v2x00()` adds
the Triangle Engine (`tri`) and Fill Engine (E7h-EFh) the V2x00 drivers'
microcode uses. Windows 9x: the QDI or Rendition reference V2x00 driver.

Video input: on the V2200 cards, "Video capture decoder" set to the ITT VPX
3225D adds the Hercules Thriller 3D's capture decoder (`../vid_vpx3225.c`) on
the DDC lines, fed by the "Video input" source (colour bars or a YUYV file),
and the chip's video input port writes its fields to local memory with their
interrupts. Windows 9x: the Thriller 3D's capture driver 1.52.

BIOS choices (2026-11-23): V1000 Rendition 09/11/96 (default) and 2.105,
Canopus Total3D, Intergraph Intense 3D 100, miroCRYSTAL VRX; V2100 Diamond
S220 1.36/1.35/1.31; V2200 QDI 1.44, Rendition 1.61, Hercules Thriller 3D
1.41.

Timing: the RISC runs at 25 MHz on the V1000 and at SClk (from SClkPLL) on
a V2x00; draws and triangles take the chip's clocks
(`BEIGE_VERITE_TIMING=0` turns that off). The V1000's 16 bpp format is the
Bt485's (command register 1 bit 3).

Debugging: debug_cmd `dev state` logs the RISC and engine state; `dev trace N` traces the RISC's next N instructions
(fill and `tri` with their registers), `dev io N` logs the host's next N
register writes. The log names each `tri` primitive type the first time it
is drawn.
