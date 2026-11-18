# Rendition Vérité V1000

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
