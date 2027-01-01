# Beige

A fork of [86Box/86Box](https://github.com/86Box/86Box) with extra features.

- Its repository is `BeigeEmu/Beige` (remote `origin`; public since 2026-12-25, when it was
  created anew: commit IDs in older notes may not exist in it). It and the working ROM set
  `Beige-roms` (private) moved from the owner's account (`Xeon3D/...`) to the BeigeEmu organization on 2026-11-04;
  older notes and commits still say `Xeon3D/Beige`. The users' ROM set is `BeigeEmu/Beige-romset` (public).
- Every "86Box" became "Beige" on 2026-10-30 -- names, paths (`src/include/beige/`), `beige.cfg`
  (an old `86box.cfg` is not read), guest-visible hardware IDs (`BEIGE` disks, CD-ROMs...), the exe
  `Beige.exe` -- but for copyright lines and credit to 86Box. Upstream is no longer merged
  (sync-upstream.yml is gone; the last merge was 86Box@00341f173, 2026-10-28): port fixes by hand.
  2026-11-02: the PRs merged upstream up to 86Box PR 8670 (2026-11-01) were cherry-picked
  (`git cherry-pick -m 1 -x`), all but 8616/8626/8631/8646/8670
  (memory viewer), 8615 (GDB stub) and 8601 (Celeron 450A). 8584 (automation: `memr`/`memw` views
  and widths, `ior`/`iow`, `pcir`/`pciw`; `mem_view_read/write()`, `pci_config_read/write()`) was
  taken later the same day: it only extends the automation protocol Beige already shares with
  upstream (old `memr`/`memw` requests mean what they did) and needs nothing from the memory viewer.
  The Tandy 2000's hard disk controller is upstream's `hdc_st506_wd10.c` (`st506_tandy2k_wd1010_device`,
  added when Internal is the controller), taken with those PRs; Beige never had one of its own. Upstream's
  direct (non-PR) commits up to 86Box@f1358b1eb were cherry-picked too, but for d97322ace (secondary
  mono cards: 8586's `video_card_is_secondary()` covers it) and 6615c2c71 (already here). Plus Cacodemon345's open PR 8539
  (Machine > Advanced Search, `qt_machinesearch.cpp`; `MACHINE_APIC`). The 386EX PRs 8581/8594/8602/8654
  (the CPU, `intel_386ex*.c`, the TS-3100/3200/3400 in `m_at_386ex.c`) were cherry-picked later the same
  day, without needing the memory viewer; then the reset ID made 2309h and SMM added (User's Manual ch. 7:
  SMRAM fixed at 38000h, the P5-layout dump, HALT/I/O restart slots, revision 10000h; the CSU's
  CASMM/CMSMM through `cpu_smm_change_hook`). 2026-11-03: upstream up to 86Box@e6740efa8 (PR 8689)
  was cherry-picked the same way -- PRs 8671 (flash chips split from the BIOS ROM), 8672 (serial
  OUT2 gate bypass: i386EX, PCjr), 8673 (serial IRQ retarget), 8683 (CI downloads), 8685 (VM
  Manager background scans), 8688 (recompiler: more instructions compiled, block linking,
  `cpu_events`), 8690 (ATI 18800 = VGA Wonder 16), 8689 (Sidewinder pad) and 0d245c23e -- but for
  8682 (AGP GART, not wanted) and Xeon3D's 8675-8677 (ported from here). 2026-11-07: 8737 (Mach64 trapezoid
  edge fields; its doc file dropped), 8695 (VGA Wonder XL24's Bt481, built only with `XL24`/`DEV_BRANCH`) and
  8772 (VGA Wonder XL/XL24 BIOS paging) the same way. The Mach64 3D test links Beige's Rage Pro GUI-master call
  through `tests/video/mach64_3d_test_stubs.c`, the bus master test the debug_cmd hook through
  `mach64_busmaster_test_stubs.c`; with 8661 every Mach64 test passes (the 3D test's 54 scissor failures are
  gone) but the accel test, which does not build against Beige's timing code (`mach64_timing_pll_clocks`). 8688's block linking
  (`codegen_backend_x86-64.c`) also misses while `cpu_stpclk` or `cpu_bus_hung` is set (Beige).
  2026-11-07, later: the PRs merged upstream 2026-11-03..07 (8693-8775, 8389, 6913) and the direct
  commits of those days, the same way -- but for ebc39714b (CMI8x38 clean-ups of code Beige rewrote),
  ba7fbf6c6 in part (its IS_TEST guards and test fixes; the tests upstream deleted as not building on
  Windows are kept), 8773 without c13214c09 and 1b241729c (the per-block event gate and the clean-block
  fast test: Beige's MTTCG dispatch, per-processor events and NMI), 8716 (Beige's 3da946204 already),
  8712 (it came with 8728), 8704, 8705 and 8751 adapted. Upstream's 91c2df102 (fdc build fix) came with 8766.
  8707 (keep the lookup entries ring 3 may use when entering ring 3) is in for the read table only since
  2026-11-28: `flushmmucache_ring3()` drops the read entries ring 3 may not use and empties the whole write
  table (`BEIGE_RING3_KEEP=2`, the default; `=0` empties both, as from 2026-11-13; `=1` keeps the write
  entries too, 8707 as upstream has it). The cause of 8707's ArcaOS 5.0 failures (installer: unzip CRC
  errors, stalls, OS2KRNL traps; `Reports\ArcaOS regression - PR 8707 2026-11-13.md`): OS2KRNL clears a
  PTE's Dirty bit (at times its User bit too) with no INVLPG or CR3 load after, and a kept write entry let
  ring 3 write the page on without D ever being set again, so OS/2 took it for clean. Translations were
  always right, which is why the first check found nothing. Keeping the reads only: ArcaOS installs 3 of 3,
  Quake under Windows 98 SE 297% -> 327% of real time on 290fb7bbe, but 334% -> 336% on 31f354b54 (the
  recompiler work of 2026-11-28 took the gap away). Details and the experiments:
  `Reports\PR 8707 RING3_KEEP retest 2026-11-28.md`.
  `mem_a20_reset_line` and its opening sit outside mem.c's CPU_FX copy; `reset_deferred_src` and
  `x87_sf_written` are per processor, in `cpu_state`. 8661 (upstream's Rage Pro/IIC/XL/LT Pro work, much
  of it Beige's own sent upstream) was taken commit by commit: the owner's commits (Beige's, already
  here) left out, the others taken but for 086b14b35 (Beige keeps the debug_cmd "dev" hook),
  5f7106edf/1c6b0f087 (already here); af55ceaec/42377b571 came later the same day, once upstream's ROMs
  were fetched from 86Box/roms: the XL's default BIOS is upstream's 113-72301-101, Beige's 113-72307-100
  (`XL_5219.bin`) the other choice (the AMI 4.333 image is not in 86Box/roms). Upstream's tiled textures and I2C engine replace Beige's own
  (the I2C engine now serves the LT Pro and XL too); the LT Pro BIOS is upstream's full 64K image,
  `ragelt_agp_113-55702-100.bin`; Beige's on-board AGP IIC keeps 4757h, upstream's add-in AGP IIC is
  475Ah.
  2026-11-17: from upstream after 86Box@ab43f4267 up to 6511eade0, the owner picked (interactive
  picker) only direct commits and two direct merges -- no PRs: a72b372be, f93598b15, 52c4db6ca,
  665429700, a2c9070a3, 7f43788a4, cf2aac958, de9dab890, 755bf2ccb, 39dd6575d, 6c7721451, 321f13580,
  944b8cf2a, 99153ca75, c04d7d661, and the merges 5ffecfd74 (PR 8781, Vulkan staging image) and
  b11ec48af (PRs 8792 PowerVR PCX dev options, 8794 the automation skill doc, renamed for Beige).
  Adapted: 52c4db6ca's prefetch gate on Beige's single-read locals and `cpu_msr`; a2c9070a3's
  `x86_int_external` is per processor (`cpu_state.pc_x86_int_external`); de9dab890 (ViRGE render
  threads reverted) keeps Beige's LPB/video input and 8 bpp palettized 3D (now `tex_read`, the
  thread count option gone); 99153ca75 on Beige's simpler optical menu. 321f13580/944b8cf2a needed
  the `hdc_st506_at.c` part of fe0d54d42 (WD1003 rework from PR 8836), taken without its VAXmate
  hook. Skipped as moot: 8e455b732 (Beige's modems have no "char API" device) and 3637427eb
  (`reset_deferred*` are per processor here).
  2026-11-17, round 2 (up to 86Box@3c0ab9155): 72 PRs picked; 63 taken whole, 8883 (recompiler) 25 of
  31 commits, and 8938 plus 8924's ZIP reader (`miniz_reader.h`, `floppy/vendor/miniz`) as prerequisites;
  not taken: 8831 (USB: upstream's stack, which Beige replaced), 8850 (Beige's PIT fix), 8819 (Beige's own
  audio recording), 8892, 8931 (no MUNT), 8930 (Beige's Sound Canvas), 8961 (Beige's Elo). Adapted:
  `MACH64_FLAG_GD` is bit 27 (Beige's RAGE2 holds 23); the 80186 PCB keeps Beige's DMA, upstream's timers
  added; the floppy split's `fdd_ctrl_t` gained optional `get_format_n/get_format_write` for Beige's
  FORMAT AND WRITE; 8875's startup fast forward and 8922's MIDI menu pause use Beige's `fast_forward` /
  `plat_pause()` (no runctl); 8970 only the 802.3 framing (Beige's older SLiRP). 8883: the JIT flag
  wrappers stay in `codegen_ops_jit_wrappers.c` (built twice; the new per-op tables outside CPU_FX),
  `UOP_TYPE_COLD` is bit 23 (24 is Beige's `UOP_TYPE_SIDE_EFFECT`), `update_tsc_write()` on `cpu_tsc`;
  left out: be58c4a89/fbf97c5d0 (arm64 link hop, loads), 7f92e9d66 (a global AGP aperture write table:
  per-processor page tables here), f0ea2dd02/ea0524179/8a1b98ea6 (link-hop interrupt test, event pairs,
  clock control in the per-processor `cpu_events`). Details: `Reports\Upstream sync 2026-11-17 round 2.md`.
  2026-11-17, round 3 (same range): 8802, 8838, 8839, 8853, 8868, 8891, 8912 and the rest of 8924
  (folder/ZIP floppies: `fdd_folder.c`, FatFs in `floppy/vendor/fatfs`); 8856 had nothing to remove
  (Beige's CD-ROM table never got the duplicates). The media menu's folder mounts pause with
  `plat_pause()` (no runctl). Details: `Reports\Upstream sync 2026-11-17 round 3.md`.
  2026-11-18, from Cacodemon345's fork (remote `caco86`): `aaru-fixes-more` (Mode 2 forms), the Rendition
  Verite V1000 (`vid_verite.c`; its RISC and pixel engine translated from the Rust core to C in
  `src/video/verite/verite_core.c` behind `core.h`, always built, tests `Verite.Core`; ROM
  `video/verite/phx49.rom`, other BIOSes and engine timing since 2026-11-23: see the V2100/V2200 entry;
  an add-in PCI card; Windows 98's own driver runs (640x480 to
  1024x768 at 8/16 bpp, 800x600x32, DirectDraw tests, DOS boxes) once CRTCStatus follows XFree86's
  v1kregs.h -- but not under `DISPLAY.SYS` code pages: renduc.dll finds the video BIOS through INT 43h;
  Mode register 72h bit 1 VGA, bit 0 the native A0000h window; the Bt485 cursor only in native mode;
  its DX3 Direct3D HAL passes DxDiag's test under 98 SE's own DirectX 6.1a -- REND3D.UC loaded at VRAM
  8000h -- but DirectX 9 shows it Not Available; test disk `Source Images\Windows 98\Windows 98 Hard
  Disk.vhd`, 98 SE with DX 6.1a; Turok's Direct3D, VQuake and Rendition's Tomb Raider draw right,
  Tomb Raider II's Direct3D mode exits (a page fault in 98 SE's rend32.dll, not the emulation: ContextCreate keeps the context in the render target's surface (LCL dwReserved1, B00B3A1E), ContextDestroy frees its command pages but leaves that pointer, and TR2 releases its 3D device after three flips, so DirectDraw's flip back to the GDI surface writes into a freed page; with Rendition's 2.1b2 reference driver, `Driver ISOs`, it runs textured, given TR2's 16-bit textures); SrcMode field write 62 is both clamp bits 16:15, 63 V's
  alone -- inferred from REND3D.UC's and Speedy3D's sequences), and 34 NV3/NV4 commits from `nv4-riva-tnt-xp`
  (speed, game fixes, Voodoo over NV3, new NV tests). That branch starts from an Oct. snapshot of Beige's
  NV code: b0e30c8de, cac43d1d4 and d413bc3a7 were already in Beige in its own form and were skipped.
  Details: `Reports\Cacodemon345 fork ports 2026-11-18.md`.
  2026-11-22: from upstream after 86Box@3c0ab9155 up to 6d3d9392e, the owner picked (interactive
  picker) 37 PRs and 10 direct commits; all taken, many adapted (`Reports\Upstream sync 2026-11-22.md`
  and the per-group reports beside it). Not picked: 8882 (upstream's PCMCIA: Beige has its own), 9011
  (upstream's Weitek), 9043 (EMU8000 rewrite), the USB PRs (8981, 8989, 9003, 9013), 8998 (SC-55 LCD),
  5d0c3efc8 (CD burning; its FDC part taken as the prerequisite of 5dc8922ec/2ae9966c1), CI and
  translation updates. Notes: 8996 (fault/limit checks per CPU class, held lookup entries) is per
  processor in `mem_tlb_t`/`cpu_state`; `cpu_table.h` (a97d63bb9) has its own guard `EMU_CPU_TABLE_H`.
  9035's 67DIAG fixes went into Beige's own `weitek3167.c` (no 4167). 8958 replaced the round-3
  FatFs/miniz folder and ZIP mounts with libarchive (`fat_image.c`, `media_archive.c`; linked static
  from MSYS2's `libarchive.a`); its USB flash parts left out; `MACHINE_JAPANESE` is bit 36. 9005 moved
  the Sony MDM110/MDH-10 out of the MO table into MD DATA drives (`md.c`, status bar group "md"); a
  config without `mo_types = 2` in [Other removable devices] has the old MO numbering and is migrated
  at load (28/29 become MD DATA drives, 30 the Hi-MD 28). 9033's early zlib lookup is CONFIG-only here
  (it cached `libz.dll.a` and Beige.exe imported zlib1.dll). 8985 keeps Beige's PIIX4/M1543C IRQ resume
  sampling; 8871 only adds DAC2's end-of-loop increment; the Vortex 2/AWE64D close without
  `sound_in_remove_handler()` (Beige has none).
  2026-12-02: from upstream after 86Box@6d3d9392e up to 13975e7ba, the owner picked 121 PRs, 10 direct
  commits and the direct merge 436c289e3 (`Reports\Upstream sync 2026-12-02.md` and the per-group reports).
  Beige keeps its own Savage4 and Verite (upstream's 9206/9296 devices not taken, their fixes ported); upstream's
  Impression Plus is a second device beside Beige's Athena boards (`vid_mga_impression.c`). 9092's sound backend
  is ported onto Beige's sound core: `sound_add_handler()` and its siblings are gone, a card adds a source with
  `sound_source_add_stream()`. PC-98 (9161 and its follow-ups) is in, without its ROMs. `MACHINE_APM` stays
  removed (dropped from upstream's new entries); `USE_AIC7890` is gone (the 7890 always built). The PC-98 SASI
  bus is `HDD_BUS_SASI` 16, its activity through `indicator_set()`. CPU group: 9126 (in Beige's `weitek3167.c`) and
  9293 (K5 timing; the AMD_K5 option gone, K5 REP CMPS credit in Beige's one-call loop) taken; 9102 (content-checked
  SMC blocks) not, by the owner's choice: its port on `upstream-sync-1202-cpu` made Quake 5-8% slower (unprofiled).
  2026-12-02, open (unmerged) upstream PRs picked by the owner (`Reports\Upstream open PRs 2026-12-02.md`), from the
  PR heads of that day: 8984 (timers due together run in arming order), 8383 (`ATOMIC_INC/DEC/ADD/SUB` are locked
  read-modify-writes on x86, void), 8917 and 8829 in part (see the dynarec group's entry below), and 9162: monitors
  are allocated dynamically and handed to video devices (`monitor_t *`, `svga->monitor`; a device takes
  `video_monitor_pending` at init), `GFXCARD_MAX` 4 with a main-window monitor choice. Every video device uses that
  API: a new or changed device must too -- a leftover `monitors[]`/`monitor_index` does not build, a literal 0 for a
  monitor builds as a null pointer. A guest resize of the main window's monitor goes through 8829's resize throttle.
  2026-12-07: from upstream after 86Box@13975e7ba (`Reports\Upstream sync 2026-12-07.md`), the owner picked 111 PRs, 11
  direct commits and the open PRs 8829, 8917, 9466-9468; 74 PRs taken (many adapted), the XTCE 8088/8086/V20/V30 cores (the
  legacy cores an option; the 80186 stays on `808x.c` with Beige's chip-select waits), 9434 (Savage4 texture palette) by
  hand. Not taken by the owner's choice: upstream's video input / TV tuners (9317 and the 20 built on it) and the line-in
  group (9389, 9395, 9401, 9403, 9456) -- Beige keeps its own capture (`vid_vinput.c`); upstream's BP6 (9413; Beige's has
  two CPUs, six BIOSes, SoftMenu). Run control: upstream's `runctl.c` (series 8805, 8825, 8827, 8844, 9084, 9145, 9365)
  replaces `plat_pause()`/`do_pause()`, the `fast_forward` flag and the frontends' pacing loops: pause with a reason
  (`runctl_pause/resume(RUN_PAUSE_*)`), park the CPU around a device change with `runctl_sync_pause/resume()` (nests; a no-op
  on the CPU thread), run code on the CPU thread with `runctl_call(_wait)()`, read `runctl_mode()`/`runctl_state()`;
  `dopause` is only a mirror. Beige's `runctl.c` keeps 250 ms of catch-up, reads the debug command file while paused and
  runs the profiler; automation's `hold` is runctl's claim + hold (steps from held unpaced). The media layer on top (9423,
  9429): every drive has `<drv>_mount/eject/reload()`, frontends call `media_mount/eject/reload()`, drivers report changes
  with `media_changed()` (indicators, config save, `UI_NOTIFY_MEDIA`); upstream's CD burning and USB flash parts are not
  here. Tests: `tests/utils/runctl_pacing_test.c`, `media_test.c`.
  2026-12-14: from upstream after 86Box@b0d8a70c6 up to a835369e2 (`Reports\Upstream sync 2026-12-14.md`), the owner picked
  229 PRs, 31 direct commits, the merge d5ceeb06f (PC-9821Ap2), the open PRs 9653/9793/9817/8829/8917 and fork work (WNT50's
  PC-H98S `nesa` and `mindset`, Cacodemon345's A20/CRTV/VRAM commits, gmcn42's S3 blits). 9615: the sound backend selector is
  gone, OpenAL only (`sound_backend_get_output_devices()`, `_get_input_devices()`, `_get_supported_rates()`). 9542 moved C/MS
  to SAASound; its legacy core keeps Beige's SAA1099 envelopes (9564 by hand). 9493: the EMU8000 renders on the sound worker
  (`snd_worker.c`) from a copy of Beige's AWE32Emu chip, never while `EMU8K_TRACE`/`AWE32_WAV`/`EMU8K_STATE_DUMP` is set.
  The USB keyboard (`src/usb/usb_hid.c`, 9787 by hand) is a composite device: interface 1, Consumer Control (report ID 1) and
  System Control (report ID 2) on endpoint 82h, its HID descriptor before the endpoint; interface 0 is unchanged for AMI's
  BIOS code. Windows 98 SE installs it from its own USB.INF/HIDDEV.INF and reads both. The keyboard and mouse have a "HID
  version" option (9506). Not taken: upstream's Rendition v2x00 core and video input, DVD-RAM (9782). The SDL frontend
  files follow upstream and are not built. Ported later the same day: its Savage4 fixes (9505) by hand onto Beige's Savage
  (below), the CT6240 (9693) onto Beige's Verite (see its entry), and the ViRGE rewrite (9762: CPU renderer, then the GPU
  lane's kernel to match; see the ViRGE GPU lane below).
  2026-12-24: from upstream after 86Box@a835369e2 up to 9de118367 (`Reports\Upstream sync 2026-12-24.md`), the owner picked
  107 items (round 1) and 202 (rounds 2-5: merged PRs, direct commits, 9821/10127/10206 from `version/next`, 64c2be7a8).
  Video picks went into the old core and, where it had the fault, the new one. Not taken: 9877, 9923, 10029, 10030, 10098,
  10203, 10204 (Beige has them its own way or lacks the device) and 10250 (arm64 link epoch: assumes one CPU thread and one
  TLB; owner to decide). Beige's own form: `sb16_scsi` kept (10117; the sound card's interface stays off when a separate
  controller of its kind is chosen); USB game controllers on Beige's bus, ports `gamepad1`/`gamepad2` in `[USB]`, a pad
  fitted only when a host controller is mapped to it (10112); Bt848 snow and an 18-field lock-in in `vid_bt848.c` (10107);
  the VG-469 on Beige's PCIC core; 10127's Maestro-2E/MX400 record through the shared AC'97 ADC; the PC-H98S stays apart
  (`pc98_h98s.c`, model 6 in the split chipset devices). `svga_reset_keep_attached()`: a card that returns from a reset by
  copying an image of itself must call it, or a separate 8514/A or XGA is cut off. 10252 (x87 and MMX compiled for the
  softfloat FPU): `sf_jit_*` state is per processor in `cpu_state`, the FX copy has twins (`sf_jit_lookup_fx`), and every SSE
  form with an MMX register, prefixed 66/F2/F3 ones too, stays interpreted with softfloat. 10248's lock-free path crashed
  with processors on threads (a block evicted between the lookup and the mark): `exec386_dynarec_dyn()` looks `hash` and
  `block` up again after marking. Creative SB16/AWE mixers reset to -14 dB, line and CD to -62 dB until set (10234); the
  CS423x plays its FM through the codec, so it is silent after a reset until software sets the mixer (10213). The "Regression tests" workflow is manual only.
  2026-12-30: from upstream after 86Box@9de118367 up to 8f7c30f8e (`Reports\Upstream sync 2026-12-30.md`), the owner picked 287
  items (merged and open PRs, direct commits, 13 of `version/next`). Video picks went into the old core and, where it had the
  fault, the new one. Beige's own form: the compiled stores to the VGA window (10518) serve both cores, with one processor only
  (`vga_window_drop()` from `timer_process()`); 10440 without its `debugger.c` part; hubs and pads are `usb_hub_2`, `hub2_N`,
  `gamepad3`/`gamepad4`; `--headless` without upstream's Docker files; 3dfx GPU lane, both recompilers and interpreter checked
  against each other by `Voodoo.Draw`. The GUS memory size changed meaning: `gus_ram_format = 1` in `[General]` marks a converted
  file, so a `beige.cfg` with a GUS taken from 86Box needs its size checked. The IMFC runs its own firmware when
  `sound/ibm_mfc` is there, else the former emulation; its output gets +7 dB, limited, to be as loud as that one. A Slot 1 board
  starts with a Pentium II in Settings: a family that was the old board's own series is not carried over to a board of another
  one (`cpu_family_carries_over()`). NEAT boards: RB12 bit 1 opens A20 beside the keyboard controller (`neat_a20_trap()`). 10559 replaced two of Beige's Revolution 3D rules (ELINE ties; fog
  changes alpha at every depth unless AMSK is set). CPU clocks come from the board (T1200, FE2010A, GRiD 1520, Laser XT3, Juko ST,
  T3100e differ from before). The YMF71x resets with CD and line muted, FM 4.5 dB louder. Upstream's `doc/` files are not
  taken into the repository.
- **Never open pull requests, issues or comments against 86Box/86Box** unless the owner
  explicitly asks for that specific submission. All PRs target `BeigeEmu/Beige`.

## Fork additions
- Elo TouchSystems SmartSet serial touchscreen (`src/device/mouse_elo_touchscreen.c`),
  ported from [PeepeeBox](https://github.com/Xeon3D/PeepeeBox).
- `EMU_NAME` and `EMU_DISPLAY_NAME` are both "Beige"; use `EMU_DISPLAY_NAME` for anything users
  read. The exe is `Beige.exe` (`OUTPUT_NAME`). The fork's changes are marked `/* Beige: ... */`.
- No global config: every setting lives in the machine's own `beige.cfg`
  (`config.c`; `global_cfg_path` is `cfg_path`, so upstream's `config_save_global_setting()`
  rewrites one key of that file); the optional VM Manager's `vmm.ini` (its machine list) sits
  next to it. Upstream's global sections share the file: `[General]` (language, colour scheme)
  shares the machine's own `[General]` -- the keys differ -- and `[Manager]` holds the manager's
  preferences (`vmm_discord_presence`, `vmm_update_check`...; Discord was `[Emulator]
  discord_presence` before, read from there once via `moved_setting_section()`).
- VM Manager is optional and off by default (Preferences > Emulator, "Use the VM Manager"; the key stays `vmm_disabled`;
  ours, not upstream's). Preferences pages: upstream's General, Emulator, our Cores, upstream's Input, Key bindings, our
  Status bar, and upstream's VM Manager page under the manager.
  Its default machines folder is `VMs\` beside the exe (created when the manager is on). Its window is the
  "Workbench" design (2026-12-18, branch `vmm-workbench`): a sidebar of CPU-family chips (`StringListProxyModel::
  setCpuFamily()`, families from `VMManagerSystem::cpuFamilyGroupFor()`) and rows grouped Active / Powered off
  (`qt_vmmanager_listviewdelegate.cpp`), a details pane with Overview / Hardware / Notes / Log tabs
  (`qt_vmmanager_details.cpp`, shared widgets in `qt_vmmanager_workbench.cpp`, palette-derived colours with the
  beige accent in `qt_vmmanager_theme.hpp`), the search field in the toolbar (Ctrl+F), Add existing (copies a
  machine folder into the machines folder), a status bar with the machines folder and host CPU load. The slot list
  comes from the machine itself: a machine started by the manager writes `hwreport.txt` in its folder at each hard
  reset (`src/hwreport.c`: `machine=`, `slot=bus:dev:type:number:occupied:name` from `pci_get_slot_*()`,
  `device=flags:internal:name` for every device), read by `WbHwReport`; until it has run once (or after its board
  changed) the list comes from the config alone. Protocol message `TakeScreenshot` presses the machine's
  Take screenshot action. The Overview's screen (`WbScreenshot`) is the running machine's own: every 30 s (and 4 s after
  a start, and at a resume) the manager sends `UpdatePreview`, the machine saves its primary monitor's next blit, at most
  640x480, as `vmm-preview.png` in its folder (`RendererStack::requestPreview()`, every renderer), and the manager reloads
  it when its time changes (`VMManagerSystem::preview`); off it shows nothing (the file is deleted at start and stop),
  paused the last one dimmed under a pause sign, as VMware and VirtualBox show a suspended machine. The event log is kept in memory only. The old look stays as the "classic" design: Preferences > VM Manager "Use the classic VM Manager design" (`[Manager] classic_design`, off by default; read once per run, `vmmClassicDesign()`, so it takes effect at the manager's next start) picks `VMManagerClassicDetails` and `VMManagerClassicListViewDelegate` (`qt_vmmanager_classicdetails.*`, `qt_vmmanager_classicdelegate.*`: the files as they were before the Workbench, renamed) and keeps the .ui toolbar and the sidebar's search field; both panes derive from `VMManagerDetailsPane`. The Workbench rows take their colours from the window's palette, not the list's (its stylesheet makes the background transparent, which reads as black: light mode drew black rows).
- Arcade I/O boards (`src/device/io_board.c`, one per machine, Settings > Other
  peripherals): funworld Photo Play (PeepeeBox `funworld_io.c`) and Merit
  Megatouch XL/MAXX (MegaPPBox `merit_io.c`; the MAXX's PC Card slots are the
  `src/pcmcia` controller). UI controls in `src/qt/qt_ioboard_controls.cpp`.
- PCMCIA (`src/pcmcia/`, Settings > Other peripherals > PCMCIA tab, ISA): MegaPPBox's Cirrus
  CL-PD6722 controller (`pcic_pd6722.c`, 0x3E0, two sockets, one per machine, shared with the
  MAXX I/O board): attribute and common memory windows, per-socket status changes and IRQs
  (every IRQ line worked out from all sources), card-detect events. Hot-pluggable: the PC Card
  status bar icon (`src/qt/qt_pccard_menu.cpp`, in `qt_machinestatus.cpp`) puts any card in or
  out of either socket; `pcmcia.c` makes and closes cards itself (device context instance
  socket+1) inside its "PC Card slots" device, not the device list, applying UI requests in
  the controller's 10 ms poll -- so a card must close everything it made (TE100: its DP8390).
  Cards (`pcmcia.c`'s list): 3Com 3C589D (`net_3c509b.c`'s PC Card mode), TRENDnet TE100-PC16
  (`net_te100pc16.c`), 3Com 3C562D LAN+33.6 Modem (`pccard_3c562.c`), the first
  multi-function card: `pccard_mfc.c` is a PC Card 95 MFC framework (per-function COR/CCSR/
  I/O base/limit registers, I/O routed by each function's decode, IREQ = OR of the functions),
  CIS with LONGLINK_MFC chains (Windows 9x's ID walk follows function 0's chain); its LAN is
  `net_3c509b.c`'s `threec562_lan_device`, its modem the modem engine on a detached
  16550 (`serial_init_detached()`, no COM slot; after `char_modem_attach()` on its `char_port`,
  `serial_attach_detached()` makes that the UART's backend -- upstream's serial split, PR 8659) opened with `char_modem_attach()` (its own
  `char_modem_model_t`, label "PC Card A/B") in the card's device context, so its line is saved in
  the card's section. Verified in Win98 (NET3C562.INF + MDMGATEW.INF, ping, ATI over ReadFile); caveat:
  Windows tends to give its modem COM4 at 2E8h, which the S3 cards' 8514/A register shadows
  (`vid_s3.c`, as on real hardware) -- reads come back 00h; move the modem's I/O in Device
  Manager; see `Docs\Markdown\mfchandoff.md`. Hayes Accura 56K PC Card (`pccard_accura56k.c`): a V.90
  data/fax modem, single function -- a detached 16550 with the modem engine on it
  (`char_modem_attach()`), COR/CCSR at 200h (index 0 memory-only, any other I/O; the UART decodes
  A2-A0), CIS (`pccard_cis_accura56k()`): FUNCID serial, COM1-COM4 on ten lines (indexes 1-4) or
  anywhere on three (5), matched to MDMHAY2.INF's `PCMCIA\Hayes-Accura_56K_PC_CARD-EBBB`; ATI
  answers plausible, not dumped. Verified in Win98 SE (2026-12-10, branch `s3d-hayes`; report `Reports\Savage3D GPU lane and Hayes Accura 56K 2026-12-10.md`):
  Windows installs it by itself (COM4, IRQ 3, 2E8h, NS 16550AN; no 8514 shadow on the Savage3D), More Info lists ATI1-ATI7,
  Unimodem dials line 1 (TCP) from HyperTerminal: CONNECT, bytes both ways. Fixed for it: `serial_reset()` reset no detached
  UART (and read `com_ports[0xff]`); the engine hunts for AT (Unimodem pads commands with NULs) and a model without voice
  answers `+FCLASS` class 0. Open: HyperTerminal shows none of the received bytes (direct or dialled) though serial.vxd's ISR
  reads them -- not the card's: the same with `modem_hayes` on the board's own COM1 (on the AX59Pro the guest's 3F8h
  COM1 is UART instance 1, `serial2_device`), and a Win32 test (synchronous ReadFile, overlapped WaitCommEvent
  EV_RXCHAR, overlapped ReadFile) gets every byte there, so the serial path serves Win32 programs; Unimodem's own
  reads are fine too. HyperTerminal blocks (not responding at disconnect) and its capture file stays empty. Adaptec APA-1460 SlimSCSI (`scsi_apa1460.c`): the AIC-6360 of
  `scsi_aic6360.c` (`aic6360_chip_init()`: the chip without ISA I/O or IRQ), COR at 2000h as its
  Technical Reference has it (SRESET/IOEN/PRIMARY, so CIS indexes 09h = 340h, 08h = 140h), PORTA/B
  read FFh; Windows 98's SCSI.INF ID `...-BE89` (SPARROW.MPD). Its SCSI bus is its socket's
  (`pcmcia_scsi_bus()`), kept from the hard reset (or first insertion) to the next, after every
  other device's -- `scsi_plan()` lists it, so Settings > Hard disks names it. Verified in Win98: a
  disk on its bus as E:, read and written. No memory cards (the SRAM and Intel flash cards
  were removed, 2026-10-07). CIS in `pccard_cis.c`: built there, with NO_LINK, and a 2-byte CONFIG filler subtuple solved at
  build time so Windows 9x's ID matches the INF's (its checksum: ARC by nibble tables with one
  wrong entry, from PCCARD.VXD/CONFIGMG.VXD). Config in `[PCMCIA]`; a card's own settings are
  device instance #1/#2 (socket A/B); a PC network card links through
  `net_cards_conf[NET_CARD_MAX + socket]` (`NET_CONF_MAX`). Tests: `tests/pcmcia/` (controller;
  CIS parsed by pcmcia-cs cistpl.c's rules, Windows IDs pinned to ones Windows 98 produced).
  2026-11-03 (datasheet work): the PD6722's extensions take effect -- timing sets 3Ah-3Fh (reset 01/06/03,
  01/0F/03; I/O windows pick a set by 07h bit 3/7, memory windows by stop-high 7:6; a card cycle is
  (prescaler x value + 1) x 3 clocks of 40 ns, 70 ns with Misc Control 2 bit 0; beyond an ISA cycle it holds
  the CPU through `sub_cycles`; memory writes go through the FIFO; Win98's PCIC driver selects set 1, 07h =
  0Bh), Misc Control 1 (pulse IRQs; bit 5 stays the software interrupt Linux's IRQ scan relies on), Misc
  Control 2 (suspend, LED/ring/DMA pins taking IRQ12/15/9-10, 3F7h/377h bit 7 float), FIFO, ATA mode, Data
  Masks, Extension Control 1 (VCC lock, auto power clear), VS sense. No DMA data path, speaker, LED or GPSTB
  (nothing drives them). Controller `i82365sl` (`PCMCIA_CONTROLLER_I82365SL`, ID 82h, no Cirrus
  registers, ISA-clock wait states). `pccard_mfc.c`: CCSR IntrReset, AN-975's positive acknowledge.
  debug_cmd `pccard <a-d> <card | none>` hot-plugs a card. The single-socket PD6710 is not wanted (owner).
- USB (`src/usb/`, Settings > Other peripherals > USB, PCI): UHCI USB 1.1 cards (VIA
  VT83C572, Intel PIIX4) and USB 2.0 cards (EHCI + UHCI companion: VIA VT6202, Intel
  ICH4 layout with EHCI at function 7), ports in `usb_bus.c`, host passthrough via
  libusb (UsbDk on Windows when installed) in `usb_host.c` -- bulk/interrupt/control,
  isochronous streams (USB audio at full speed via UHCI; high speed via EHCI iTDs,
  high-bandwidth endpoints included; no siTDs -- full-speed devices use the companion),
  high-speed devices shown at full speed on USB 1.1 ports (`usb_speed.c`) -- the
  VMware-style connect prompt and USB menu in `src/qt/qt_usb_manager.cpp` (it asks only about devices plugged in
  after the start; `usb_watch.c` tells, since a listing through UsbDk fails or silently lacks devices while another
  process, e.g. a second VM, lists too: the start ends once 5 listings agree, a device is gone after 4 without it), and an
  activity trace (USB menu / BEIGE_USB_TRACE=1) to usb_trace.txt. The PIIX3's and PIIX4's own USB
  functions (82371SB function 2, 8086:7020 rev 01h; 82371AB/EB 8086:7112) are this UHCI too
  (`uhci_onboard_create()`, made by `intel_piix.c` for types 3 and 4; the other southbridges go
  through `usb_chipset.c`, below): its PCI space through `uhci_pci_read/write`, its interrupt on PIRQD
  (`PCI_IIRQ_BASE | PCI_INTD`), and LEGSUP (C0h) working -- traps on 60h/64h that keep a trapped cycle
  from the KBC (`io_set_claim()` in `io.c`: a read floats, the SMI follows the instruction; Intel's
  VS440FX handler gives up on a command when it finds the KBC's input buffer full, and the KBC's answer
  then raised IRQ1 and was taken for a key), SMI on the USB interrupt, USBPIRQDEN,
  the A20GATE pass-through sequence -- each event asserting SMI# through CSMIGATE, held until the gate
  reopens if it is closed, and setting SMIREQ bit 8 (ABh bit 0) only when SMIEN bit 8 (A3h bit 0) is on
  (`piix_usb_legacy_smi()`): the datasheet makes SMIEN bit 8 the enable, but the ECS P5VX-B's Award BIOS
  (1.5c) never sets it nor clears RLUSB and needs the SMI (a stuck RLUSB re-raised SMI at every gate
  reopening and hung POST). Its USB keyboard works in POST and setup (Del, arrows) with no PS/2 keyboard.
  The UHCI raises USBINT for an inactive TD with IOC met in the schedule (real controllers do; that BIOS
  keeps one in frame 0 as its SMI timer, Linux's uhci-hcd its term TD). A TD with MaxLen 500h-7FEh is a
  process error: HCPE, halted, Run/Stop cleared, an interrupt whatever USBINTR says, and FRNUM stays, so a
  restart meets it again (the VS440FX's BIOS ticks on that; with FRNUM moving on its POST crawled for
  minutes). RLUSB is a status only for the
  gate's reopening (AMI never clears it: counting it as pending re-entered their SMM handler forever).
  The PIIX4 (`piix4_usb_legacy_smi()`) raises the SMI through its power management (GLBCTL SMI_EN) with
  GLBSTS bit 1 (LEGACY_USB_STS) set, not gated on GLBEN bit 0 (the P6KDI's AMI BIOS never sets it); that
  bit follows LEGSUP (cleared when no enabled event is left, the UHCI's `legacy_smi(priv, 0)`), a write
  does not clear it (`acpi.c`) and GLBCTL's end of SMI re-raises while it is set: the Phoenix 4.0 R6.0
  BIOSes of Intel's boards (SE440BX-2, AN430TX, RadiSys EM440, HP Pavilion 85xx) looped in SMM forever
  on a latched one, and lost the USB interrupt to a wholesale GLBSTS clear. PIIX4 USB register FFh bit 4
  is the RTC index read-back (`nvr_read_addr_set()`), as upstream's stub has it.
  AMI's 1995-97 USB keyboard code (Biostar MB-8500TUC/TVX-A, AOpen AP5VM/AP53, FIC KN-6000, AIR P6KDI:
  verified, keys reach the BIOS after POST -- it starts USB at the end of POST, after its DEL prompt, so
  setup is out of reach by design) needs the HID devices low speed, the HID descriptor after the endpoint
  (it takes the descriptor after a boot interface for its endpoint) and HID class requests sent to the
  endpoint (bmRequestType 22h/A2h, SET_PROTOCOL/SET_IDLE/SET_REPORT) taken as the interface's. The KN-6000
  and P6KDI never supported the Pentium Pro (their BIOSes install no SMM with it: use a Pentium II); the
  P6KDI has a PIIX4, not a PIIX3 (its BIOSes' tables are the PIIX4's and their USB code looks for
  8086:7112). The VS440FX (USB Legacy in Advanced > Peripheral Configuration, off by default) works after
  POST; the SE440BX-2 and EM440 reach setup / their F1 prompt; the AN430TX reaches setup (F2, arrows)
  since 2026-11-13: on every SMI its BIOS's SMM code (segment A040h) takes a byte waiting in the KBC's
  output buffer, reads the input port (C0h) and puts the byte back with D2h, leaving SMM once IBF is
  clear; `kbc_at.c` made D2h/D3h's byte visible only a 100 us poll later, so the USB handler's SMI for
  the guest's trapped 60h read found OBF clear and answered with the input port value (F4h-F7h). D2h/D3h
  now fill the output buffer as the 8042 takes the byte (`kbc_write_ob_now()`; a byte already waiting
  keeps the old path). The ports have one owner: `usbn_set_root()` refuses a
  second controller (the onboard one is made first, so a card on a PIIX3/PIIX4 board gets none; Other
  peripherals says so), releases only for its owner, and `usbn_apply(priv)` runs for the owner only.
  The USB menu/icon show with any controller (`UsbManager::fitted()`); Settings knows an onboard-USB board
  by chipset 430HX/VX/TX or 440FX/LX/EX/BX/ZX/GX with `MACHINE_USB` (`UsbManager::machineHasOnboardUsb()`;
  the Virtual PC 2007's PIIX4E without USB lacks it). debug_cmd `peekr addr [len]` reads RAM itself (SMRAM
  included), `wpr addr` watches RAM itself (not what the CPU sees there), `wpp addr` RAM by its physical address. Tests:
  `tests/usb/usb_piix3_test.c` (Usb.piix3). Emulated keyboard and mouse
  (`src/usb/usb_hid.c`): "USB Keyboard" / "USB Mouse" in Settings > Input devices' keyboard and mouse
  lists (`keyboard_type`/`mouse_type` "usb", `KEYBOARD_TYPE_USB`, `keyboard_usb_device` /
  `mouse_usb_device` with no init), offered only while Other peripherals has a USB controller on a PCI
  machine or the board has the PIIX3's (`Settings::currentUsbCard()`, `usbCardChanged`; without one the list falls back to the
  machine's PS/2 or AT keyboard); hard reset. USB only, as a real machine: the keyboard controller gets
  no keyboard (`keyboard_add_device()`; a BIOS without USB support says so) and there is no other mouse.
  Two separate low-speed devices, never one composite (Windows 98 got neither working from the composite
  one): VID 86B0, PID 1 the keyboard, PID 2 the mouse, each a HID boot interface on EP 81, plugged by
  `usbn_hid_attach()` after `usb_card_reset()` into the first ports the remembered host devices left free
  (both take both ports). HID class requests to endpoint 0 or 1 and GET_DESCRIPTOR(HID/report) asked of
  the endpoint are the interface's: Windows 98 SE, finding the HID descriptor after the endpoint's, sends
  SET_IDLE to endpoint 0 and asks the endpoint for the report descriptor (stalling them made it drop both
  devices); verified there with both together (P5VX-B rig). Their Configure options are the PS/2 ones: the keyboard's "keys" (101 ANSI, 102
  ISO, 106 JIS, 103 KSC, 104 ABNT2: the HID country code, and the layout's own keys -- ISO 64h, JIS
  87h-8Bh, KSC Hangul/Hanja 90h/91h, ABNT2 87h/85h -- are dropped on other layouts) and the mouse's
  "buttons" (2, 3, 4 wheel, 5 five + wheel, 6 five + AC Pan; the report descriptor follows, and
  `mouse_set_buttons()` gets the value as from a PS/2 mouse). Every key goes to
  `usbn_hid_key()` (a locked queue, UI thread to emulation thread), dropped unless the guest drives the
  keyboard (configured, endpoint polled in the last 500 ms, `hid_frame()`); the mouse takes the motion
  when polled. SET_REPORT LEDs go to `keyboard_update_states()`.
  Tests: `tests/usb/usb_hid_test.c` (Usb.hid). Linux: the device nodes are
  root's, so passthrough needs `src/unix/assets/70-beige-usb-passthrough.rules` (`uaccess` for every
  USB device; installed in lib/udev/rules.d, by hand in /etc/udev/rules.d); a LIBUSB_ERROR_ACCESS
  open says so, naming the node.
  The other southbridges' USB (2026-10-27): upstream's wiring as it is -- the `via_pipc.c`, `ali1543.c`,
  `sis_5513_p2i.c`, `sis_5571_h2p.c`, `sis_5572_usb.c`, `sis_5581_h2p.c`, `stpc.c` and `sis_55xx.h` changes
  of upstream's 5da7f19dc/75306e7b2 (skiretic's USB stack, 86Box/86Box#8527), its `src/usb_legacy.c` (VIA's
  LEGSUP) and `usb.h` verbatim, its per-port `io_set_claim(port, ...)`, and 226d3a1e1's `pci.c` (PIRQ
  re-routing, a southbridge's PIRQ on the I/O APIC), `kbc_at.c` and `acpi.c` (all but the SiS 5582
  power-on hunk) -- so those files merge cleanly at the sync. Behind it, our controllers: `usb_chipset.c`
  implements usb.h (`usb_device`, `uhci_update_io_mapping()`, `ohci_update_mem_mapping()`, the IRQ/SMI/
  bus-master/present/chip-flag/NDP calls); a `usb_t` becomes our UHCI (`uhci_chipset_create()`: the
  southbridge owns its PCI space and routes its interrupt) or our OHCI the first time it is used as one.
  Upstream's own USB stack (`src/usb.c`, `usb_hid.c`, `usb_msd.c`, `usb_audio.c`, `usb_card*.c`) is
  removed and sync-upstream.yml keeps it so (KEEP_DELETED) -- but for its device core `usb_dev.c/.h` and
  4-port hub `usb_hub.c`, taken as they are: `src/usb/usb_devbridge.c` puts a `usb_dev_t` device on our
  bus (each transaction to `usb_dev_packet()` with the toggle it expects; `usb_dev_add/remove`,
  `usb_dev_suspended`, `usb_resume_upstream` are there), and makes the hub's four ports bus slots 3-6
  (`USBN_ROOT_PORTS` 2 + `USBN_HUB_PORTS` 4 = `USBN_PORTS`; `usbn_set_hub()`, `usbn_port_exists()`): what
  is plugged there reaches the hub as a stand-in `usb_dev_t`, and the controllers find it through
  `usbn_route()` (a device's `route` hook). Settings > Other peripherals, beside the USB controller:
  "Hub" (`usb_hub` in `[Other peripherals]`, hard reset, needs the board's or a card's controller); at
  the hard reset the hub takes the first free root port, then the keyboard and mouse the first free
  slots (the keyboard root port 2, the mouse hub port 1). The FIC VA-503+'s Award BIOS enumerates the
  hub and the mouse behind it. Tests: Usb.hub. A USB 2.0 hub too (`src/usb/usb_hub2.c`, derived from
  upstream's hub; "4-port USB 2.0 hub", internal name `usb_hub2_4port`; the hub list is ours,
  `usbn_hub_*`, config `usb_hub`): high speed with one TT on an EHCI port, full speed (bDeviceProtocol 0,
  bInterval FFh) on a USB 1.1 port, decided at each of its resets (`usbn_bridge_running_high_speed()`,
  which also sets its children's `fs_view`); PORT_HIGH_SPEED for a high-speed child, the TT requests
  accepted. The EHCI does split transactions in one step: a queue head with EPS full/low speed reaches
  the device through the hub's route, and siTDs (full-speed isochronous) run one transaction a frame.
  Tests: Usb.hub2. Windows 2000 SP4 (a copy of the rig on its P/I-P55TVP4, VIA USB 2.0 card): its EHCI
  driver takes the card's port, the hub runs at high speed, a low-speed USB mouse behind it works
  through the TT.
  Ports (2026-10-27): every controller has its own (`usb_bus.c` roles: `USBN_ROLE_ONBOARD`, `_ONBOARD2`
  -- the VIA 686's second UHCI -- and `_CARD`, a block of `USBN_ROOT_PORTS` 3 slots each, then the hub's
  4 at `USBN_HUB_BASE`); a controller made while `usbn_card_context` is set (`usb_card_reset()`) is the
  card's, any other the motherboard's, so a card on a PIIX3 board has ports beside the PIIX3's. A
  turned-off VIA function keeps its devices, unreachable (no moving ports any more). What is on each
  port is the user's: Settings > Ports > USB (`SettingsPorts::buildUsbTab()`: a row per port the
  machine, card and hub give -- `UsbManager::machinePorts()`: ALi 3, the seven 686 boards a second
  controller -- each None / USB keyboard / USB mouse / USB hub (controller ports) / a host device from the
  USB menu; one port each for the keyboard, mouse and hub; a hub just chosen goes on the first free
  controller port). Saved in `[USB]` by port name (`onboard_1`, `onboard2_2`, `card_1`, `hub_3`, values
  `keyboard`/`mouse`/`hub`/`vvvv:pppp`) with `layout = 2`; hard reset. The keyboard, mouse and hub are
  plugged in only where assigned (`usbn_assigned()`); Input devices says in red when the chosen USB
  keyboard or mouse has no port (`SettingsInput::refreshUsbNote()`; pages follow each other through
  `Settings::usbStateChanged()`). An older config (no `layout`): its `port1`-`port6` and the old
  first-free placement of hub, keyboard and mouse are written down once at the hard reset
  (`usbn_migrate()`). The USB menu puts a host device on the first port with nothing on it and nothing
  assigned; disconnecting forgets the assignment (`usbn_detach()` no longer does). Tests: Usb.chipset
  (keys, migration). `usb.h` and
  `usb_legacy.c` are KEEP_OURS (usb_chipset.c implements that API: a southbridge change upstream that
  needs a new usb.h call fails to build here until ported). Upstream's other USB edits (keyboard.c,
  mouse.c, config.c, beige.c, the Qt pages, src/CMakeLists.txt) still conflict once and are merged by hand.
  VIA 586B/596A/596B/686A/686B (two UHCIs on the 686: the first made takes the ports;
  `uhci_set_present(0)` on the owner moves them, devices and all, to the other -- `usbn_move_root()`),
  ALi M1543/C (M5237, NDP 2 or 3), SiS 5571/5582/5595 (7001), SMSC SLC90E66 (`intel_piix.c` type 5, nPIRQD,
  its SMI -> GLBSTS USB_STS, `acpi_set_usb_sts_w1c()`), STPC Atlas. The OHCI (`src/usb/usb_ohci.c`,
  OpenHCI 1.0a): 4 KB window, root hub with global/per-port power switching, reset (10 ms), selective
  suspend/resume (23 ms), USBRESET/RESUME/OPERATIONAL/SUSPEND (5 ms settling before a wakeup), control/bulk
  lists with ControlBulkServiceRatio and the Filled bits, periodic list from PeriodicStart (interrupt and
  isochronous EDs), general TDs (page crossing, toggles, BufferRounding, halts) and isochronous TDs (PSWs),
  done queue with DelayInterrupt, INT/SMI with InterruptRouting and OwnershipChange, HCE* legacy
  registers (registers only, as upstream), upstream's `OHCI_CHIP_*` quirks. Card: OPTi 82C861 FireLink
  (`usb_opti861.c`, upstream's PCI side, `usb_ohci_opti`). Settings knows an onboard controller by
  `MACHINE_USB` + `MACHINE_BUS_USB` (upstream made them follow the southbridge). Timing, both
  controllers: every transaction charged its USB 1.1 bus time (`usbn_bus_ns()`, 5.11.3), a frame of
  FrameInterval + 1 (OHCI) / 11936 + SOFMOD (UHCI) bit times; a NAKed TD is asked again until the time
  runs out. UHCI also: no transaction past the preSOF point (MAXP), EOF babble (port disabled unless VIA's
  Rx40 bit 6), software debug mode (one TD, then halted; Run/Stop resumes in the same frame), remote
  wakeup (`usbn_remote_wakeup()`: FGR + RD in global suspend, PORTSC RD on a suspended port; the OHCI's
  RD/port resume). The USB keyboard advertises remote wakeup (bmAttributes A0h, DEVICE_REMOTE_WAKEUP);
  a key while the guest let it sleep wakes the bus and is not delivered.
  A control IN of the HID devices carries at most bMaxPacketSize0 (8) bytes per transaction, and a UHCI TD
  starts only if its own longest transaction ends before EOF2 (a low-speed 8-byte packet is ~117 us, past the
  MAXP preSOF room): the MB-8500TUC's AMI code queues a 255-byte GET_DESCRIPTOR in one frame and got an EOF
  babble that disabled its port (2026-11-14).
  Tests: `tests/usb/` (plain C, no framework; Usb.ohci, Usb.chipset too).
- COM port modems (`src/char/char_modem.c`, PeepeeBox's): Diamond SupraExpress 56e PRO,
  ELSA MicroLink 56k and a Standard Hayes-compatible 56k Modem (`modem_hayes`: generic ATI
  answers matching none of funworld's rows, data/fax, no voice), chosen as a COM port's device
  in Settings > Ports. Upstream's network-card modem (`net_modem.c`) is removed; a config with it
  gets `modem_hayes` on that COM port (`load_network()`). Serial Plug and Play (a model's `pnp_id` /
  `pnp_name`; only the Supra: `SUP2311` "SupraExpress 56e PRO", Diamond's SUPIV92.INF): DTR rising with
  RTS off, then RTS rising at least 50 ms later (Windows' serenum sequence) queues the PnP string
  (7-bit, rev 1.00, `\MODEM\<name>`, checksum); `ATI9` answers it too. AT engine with ATI
  answers that funworld's modem table resolves to exactly one part; the line is dead or dials
  a TCP host (any number), with a real call's timing and sounds (`modem_sound.c`, a pool of
  speakers whose sound handlers are registered once per sound reset: `sound_has_handler()`).
  `DEVICE_HOTPLUG`, so attaching, removing or reconfiguring one is a soft change (the soft
  settings path refreshes the status bar). Status bar modem icon (`src/qt/qt_modem_menu.cpp`,
  shown while a COM port is configured with a modem or a device carries one -- the status bar's
  75 ms poll notices a carried modem come or go; `char_modem.h` slots: the COM ports, then the
  carried modems) sets each modem's line live through
  `char_modem.h` (applied on the emulation thread; a call in progress gets NO CARRIER) and saves
  it in the modem's section (`<name> #<COM+1>`). Tests: `tests/modem/` (FN_SYS's tables).
  The modem engine and the PC Card code know nothing of each other: another device carries a
  modem with `char_modem_attach(port, model, label)` (a `char_modem_model_t`: ATI answers and
  `voice`; settings from `CHAR_MODEM_CONFIG_LINE` / `CHAR_MODEM_CONFIG_SPEAKER` in its own
  config), and `pcmcia.c` knows a modem card only as a device in its list. Only the modem cards
  themselves (`pccard_3c562.c`, `pccard_accura56k.c`) include both.
  The modem's bytes to the line go through a queue (`MODEM_TXQ_*`): short sends and would-block
  lose nothing, CTS drops at the high-water mark, an overrun past CTS ends the call; a full
  receive ring is not a hangup. Lines are backends (`modem_line_ops_t`: TCP, phone) behind the
  unchanged call state machine (CONNECT before DCD). Line 2, "Telephone network (Beige ISP)",
  with `phone_number` (blank: the exchange assigns) and `exchange` (127.0.0.1:2323) settings: the
  modem holds a REGISTER connection to Beige ISP's exchange (reconnects every 3 s, polled every
  32nd `modem_read`), gets RING/CANCEL on it -- RING result every 6 s, RI 2 s, S1 counts, S0
  auto-answers, ATA, caller ID with `AT#CID=1`/`AT+VCID=1` -- and opens a connection per call
  (DIAL/ANSWER, the reply read a byte at a time until CONNECT; BUSY plays the busy tone). Modem
  menu: "Telephone network (Beige ISP)", "Set phone number...", the number in the status line.
  (Line 2 was the built-in ISP for a day; the exchange still reaches the ISP on any unknown
  number.)
- Internal modem card (`src/char/modem_card.c`, Settings > Modems > Internal modem, one
  per machine, `modem_card` in `[Other peripherals]`, ISA, hard reset; the `io_board.c` pattern):
  Diamond SupraExpress 56i Sp (`supra56i`) -- the modem engine (`char_modem_attach()`, label
  "Internal (ISA)", voice) on a detached 16550 decoded on the ISA bus, IRQ via `picint_common()` as
  `serial_do_irq()` does; config `mode` 0 = ISA PnP card `SUP2171` (built-in ROM: IRQ 3/4/5/7/9-12/15,
  3E8h/2E8h/3F8h/2F8h or 100h-3F8h; inactive until configured), 1-4 = jumpered COM1-COM4 address
  with `irq`. Windows 9x: Diamond's SUPIV90.INF / MDMISUPV.INF (`*SUP2171`); Linux 8250_pnp knows
  the ID. (Diamond's "56i PRO" is a PCI HCF soft modem, not this.)
- Voice calls (models with `voice`: Supra and ELSA, not the PC Cards' data/fax modems): Rockwell's `#` voice set, as Windows 9x's
  Unimodem/V uses it (the Diamond INF: `#CLS=8`, `#VLS=0`, `#VBS=4`, `#VSR=7200`, `#VTX`/`#VRX`,
  `#VTS`) and vgetty's Rockwell driver. `AT#CLS=8` then ATD/ATA give VCON (`#VRN=0`: once
  dialled); ATD...; is a voice call too (OK once dialled). `#VTX` plays the DTE's audio
  (DLE-shielded, DLE ETX ends it once played out, DLE CAN flushes; CTS paces it) and `#VRX`
  records the line until any byte (DLE ETX, OK; the rest up to the next `A` is swallowed); both
  report DLE events: the far end's digits, `b` once it hung up, `s` after `#VSP` of silence,
  `a`/`e` for a modem's answer/calling tone. `#VLS` 0/4 the line, 1/2/3 handset/speaker/mic,
  6 speakerphone. `modem_voice.c`: Rockwell ADPCM 2/3/4-bit, a reentrant port of vgetty's
  rockwell.c, bit-exact with it (and so with Rockwell's coder, which Windows' SERWAVE.VXD
  decodes) -- the tests pin CRCs computed with vgetty's own code; mu-law, 7200<->8000 Hz, DTMF,
  silence. On the exchange DIAL/ANSWER take ` VOICE` and each end's CONNECT says what the other
  is (`CONNECT VOICE`); two voice ends exchange 20 ms frames (`'A'` 8000 Hz mu-law, `'D'` a
  digit), paced by the wall clock in `modem_voice_poll()` (from `modem_read`); a voice end facing
  a modem hears its tones and sends nothing; a data modem answered by a voice waits out S7: NO
  CARRIER. The handset (status bar modem menu: pick up / answer / call a number / hang up;
  `char_modem_handset()`) is the phone beside the modem: the host's speakers
  (`modem_sound_voice()`) and microphone (`src/sound/snd_mic.c`, OpenAL capture at 8000 Hz,
  static `AL_LIBTYPE_STATIC` like openal.c); it answers or dials as a voice call of its own (no
  result codes, ATH does not end it), joins the guest's voice call, hears dial/ring/busy tones;
  an incoming RING also rings the phone (`MODEM_SOUND_BELL`, heard whatever ATM says when the
  Speaker option is on). Tests: `tests/modem/voice_codec_test.c` (Modem.voice: the codecs).
  Also the ITU's set, V.253 (`modem_v253_command()`): `+FCLASS=8`, `+VLS` (V.253 numbering: 0 on
  hook, 1 the line -- off hook, answering a call ringing -- 2 handset, 4 speaker, 6 mic, 7/13
  speakerphone, mapped onto Rockwell's `vls`), `+VSM` (0/1 signed/unsigned 8-bit, 2/129 16-bit,
  4 mu-law, 5 A-law, 128 8-bit; `+VSM=?` lists names, which vgetty matches), `+VTX`/`+VRX`
  (`<DLE>!` stops), `+VTR` full duplex (`<DLE>^`), `+VTS` (10 ms units, `{d,len}`, `+VTD`),
  `+VSD`, `+VGT/+VGR/+VRA/+VRN`, `+VIP`; others accepted. `vset` says which set the DTE spoke last:
  V.253 answers OK where Rockwell says VCON, and reports silence as `q` after a voice, `s` before.
- Beige ISP, the virtual ISP and telephone exchange the modems dial, is a separate project since
  2026-11-11: BeigeEmu/Beige-ISP, checked out at `Beige-ISP` (its own `CLAUDE.md`,
  tests and releases). Beige neither builds, tests nor packages it, and no Beige test may need it.
  What the two share is only the wire: a modem's "Telephone network" line speaks the exchange's
  `BEIGE-EXCHANGE 1` protocol (REGISTER / DIAL / ANSWER, then RING/CANCEL, `CONNECT [VOICE]` and
  the voice frames: `'A'` 20 ms of 8000 Hz mu-law, `'D'` a digit), and a plain TCP line reaches its
  ISP (PPP from the first byte). Beige ISP keeps its own copy of `modem_voice.c/.h`: a change to
  the voice frames or codecs here must be made there too.
- EMU8000 (Sound Blaster AWE32/AWE64, `src/sound/snd_emu8k.c`, 2026-11-22): the chip of the
  AWE32Emu project, taken from turican0/86Box-AWE32 (branch `masterAWE32`, commit `616801d3`);
  the same file is used in AWE32Emu and turican0/dosbox-x-AWE32. It is upstream's EMU8000
  corrected against recordings of a real card: Chamberlin filter, 0.75 dB sustain steps,
  B-spline interpolation, reverb fitted per preset, measured chorus, the INIT3/INIT4 equaliser,
  the card's output level and clipping (changes marked `AWE32Emu:`). Keep it close to theirs so
  their updates drop in: Beige differs only in the include path (`beige/`, `beige.h`) and in
  its fix of odd-address byte reads (`>> 8`, theirs still `>> 1`). Effects always run, even with
  no voice active (on purpose: otherwise the output depends on how updates are split), and
  the filter computes its coefficients per sample -- about 10-25% more emulation time on a
  P200 DOS rig playing MIDI. `EMU8K_TRACE=<file>` (port writes, for AWE32Emu `--replay`),
  `AWE32_WAV=<file>` (the chip's output) and `EMU8K_STATE_DUMP=<file>` (+ `EMU8K_STATE_STEP`)
  write files only when set (`snd_emu8k_trace.c`, `awe32_trace.h`).
- Sound Blaster Live! (EMU10K1, `src/sound/snd_emu10k1.c`, `sb_live`, 2026-12-14, branch `emu10k1`):
  richardg867's emulation from his 86Box fork (`fork-richardg867/feature/emu10k1` at 5d38911426, 90
  commits, taken as one port; models CT4620-SB0220 by subsystem ID, option `model`, default CT4670): DSP
  microcode on a thread of its own, voices with the 10K1's envelopes, LFOs, 8-point interpolation, voice
  cache and FX sends, TRAM, the AC'97 codec's mixer and ADC, two MPU-401s, gameport, legacy I/O traps (NMI).
  Its voices live inside his EMU8000 engine, so that engine is the card's own: `snd_emu10k1_e8k.c/.h`, all
  of it `emu10k1_e8k_*`/`EMU10K1_E8K_*`, generated by `tools/emu10k1-e8k-import.sh [<rev>]` (renames,
  `beige/` includes, prefix-less globals static, and the parts the 10K1 never reaches dropped: ISA ports
  and set-up, the EMU8008 voice tick, the sound worker, the close). Never edit it by hand: rerun the script
  on his newer commit, then port `snd_emu10k1.c`'s changes. The AWE32/AWE64 keep AWE32Emu's chip
  (`snd_emu8k.c`, untouched; owner's choice 2026-12-14: each engine for its own chip). Beige's side: audio
  input through `sound_in_add_handler_ex(SOUND_IN_OWN_INPUTS)` + `ac97_codec_record_input()` (his
  split handler and line monitor are upstream API Beige lacks), so the record select also takes the
  emulated CD (1Ah = 1, and the stereo mix at the CD volume 12h); the line in plays through
  `sound_set_line_in_filter()` (Line 10h then master). `random_generate32()` feeds the DSP's random
  operands (`random_generate()` stays 8-bit for its callers). It renders on its sound source, not the
  sound worker: its voices read guest memory through the card's page table. AC'97: STAC9758,
  `ac97_codec_getslots()`. Tests: Sound.emu10k1_dsp, Sound.ac97_slots. His header ended with
  `#define OP_BASE E##M##U##_##N##A##M##E` and his decode shifted by `*OP_BASE ^ 014` (52 only while EMU_NAME starts
  with '8'): under Beige every DSP instruction ran as MACS and drivers' programs were silent. The decode says 52, the
  import script drops the line; look for such traps in his later commits. Verified on Win98 SE (AX59Pro): Creative's VxD
  driver (`Driver ISOs`, sblive2: EMU10K1.INF has the default CT4670's 0020) and WDM driver (SB0060, 8061) play wave
  audio and the startup sound. Report:
  `Reports\Sound Blaster Live! (EMU10K1) port 2026-12-14.md`.
- S3 SonicVibes (86C617, `src/sound/snd_sonicvibes.c`, `sonicvibes`, PCI 5333:CA00, 2026-12-29, branch `sonicvibes`): codec, mixer,
  DMA A/C, Sound Blaster, FM, MPU-401, game port. Its General MIDI synthesizer (`snd_sonicvibes_synth.c`) runs the chip's own
  program, `roms/sound/s3/sonicvibes_86c617.bin` (never in the repository), on the sound worker, with the sample set the guest's
  driver loads (address in PCI 60h); without that file MIDI goes to Beige's MIDI output. Options: `midi_out` (0 the MIDI output
  only while the synthesizer can't play, 1 always, as wired), `reverb_ram`, `sb_dma`, `receive_input`. The program reads the
  FM/wavetable choice and the sample set's directory only as it starts, so it restarts when CM00 bit 3 goes to 1 and at a CX2E
  write, and forgets reverb and chorus then: S3's NT 4.0 driver switches them on before that, so NT has neither (not a fault).
  Port accesses take PCI bus time: S3MIDI.DRV polls the transmitter 1,800 times, then drops the byte. SRS (CX2C/2D) is stored
  only. DOS needs S3LEGACY.COM; on the AX59Pro it finds VIA's 62h set and leaves D-DMA at base 0 (faithful `sb_dma` mode only).
  `BEIGE_SONICVIBES_LOG=1` logs what a guest programs. Tests: `tests/sound/sonicvibes_test.c` (`BEIGE_SONICVIBES_ROM=<file>`
  adds the chip's self-test). Verified in Windows 95, 98 SE, NT 4.0 and MS-DOS 5.
- Roland Sound Canvas MIDI out (`src/sound/midi_soundcanvas.c`, replacing upstream's CLAP-plugin
  device and `src/sound/clap/`, and MUNT's MT-32/CM-32L devices (removed with `src/sound/munt`,
  the MUNT options; `load_sound()` moves `mt32`/`mt32_new`/`cm32l`/`cm32ln` to `soundcanvas`
  with the same board); sync-upstream.yml keeps both ours (KEEP_OURS / KEEP_DELETED),
  upstream changes to the SOUNDCANVAS blocks of the CMake files or midi.h can still conflict):
  88emu from gearmulator (GPLv3, so builds with it are GPLv3), vendored in
  `src/sound/emu88/gearmulator/` (`VENDORED.md`: commits, MinGW patches, how to update), built
  as the `emu88` static library (`src/sound/emu88/CMakeLists.txt`; framework sources C++17, the
  rest C++20, `-ffast-math`, asmjit JIT). `emu88_host.h/.cpp` is the C glue: catalogue (88emu's
  24 boards, config key = 88emu's CLI id), per-slot ROM status from `RomInventory`, boards
  created powered and booted in the first `emu88h_render()` on the MIDI thread (never the
  emulation/UI threads), power/standby, panel buttons/encoder/LEDs, LCD textures
  (`emu88_lcd.cpp`, ported from 88emuPlayer). ROMs: `roms/soundcanvas` under every ROM path,
  recursive, identified by MD5+size. One device ("Roland Sound Canvas", internal name
  `soundcanvas`; config `model` = key, legacy numeric values map to SC-55/SC-55mkII,
  `factory_reset`, `fast_boot`, `output_gain` = the panel's knob, `panel_x/y/width`, `panel_scale` =
  the size the panel opens at, 25-200 % of the 612 x 187 dp skin, 0 = last size; set in the
  Configure dialog, applied to an open panel at once, no board restart).
  The board outlives a device close for 3 s (hard resets re-create devices): the next init with
  the same options takes it back, so the synth keeps running through a PC reset.
  Qt (`src/qt/qt_soundcanvas.cpp`): Settings > Sound > MIDI Out > Configure opens
  `SoundCanvasConfigDialog` (synth list with availability lamps, ROM table with lamps and each
  file's MD5, the known dumps' in its tooltip); `SoundCanvasPanelManager` polls
  `soundcanvas_get_board()` and opens `SoundCanvasPanel` once per new board (no focus steal);
  the status bar's first icon, a piano (`midi.ico`, while MIDI out is the Sound Canvas, lit while
  its board runs, `MachineStatus::setSoundCanvas()`), opens `SoundCanvasPanelManager::menu()`:
  Show front panel, "Show the panel when the synth starts" (= Preferences > Emulator's "Don't
  show the Roland Sound Canvas panel...", global `soundcanvas_hide_panel`), Configure... (the
  same dialog, applied paused with `midi_config_changed()` as Settings' soft path does). The panel:
  88emuPlayer's artwork without the playlist (`src/qt/soundcanvas/*.png`, 2x, generated from
  88emu's assets; SVG faces pre-rendered to PNG -- the dynamic Qt has no Svg module), its
  controls and key bindings in the skin's 612 x 187 dp. Tests: `tests/soundcanvas/`
  (SoundCanvas.emu88; board tests need `BEIGE_SC_ROMS`).
- Settings > Machine shows each board's BIOS vendor (Award, AMI, Phoenix, MR BIOS, IBM, Compaq,
  in-house OEM BIOSes...; boards with selectable BIOSes list the default first) from
  `src/machine/machine_bios_vendor.c`, generated by `tools/machine-bios-vendors.py <rig dir>`
  from the ROM images' strings plus its hand-checked OVERRIDES; rerun it when upstream adds
  machines (it names any it cannot place; those show "Unknown").
  Below it, "Custom BIOS" (2026-12-13, branch `custom-bios`): a file chosen per machine (`[Machine] custom_bios`,
  saved relative to the VM folder like disk images) replaces the board's BIOS image at every hard reset through the
  BIOS tester's override (`machine_custom_bios_apply()` before `machine_init_ex()`; `--sys-bios` wins over it; a file
  that cannot be read, or over 1 MB, leaves the board's own and is logged). The ROM set is never touched. The page
  checks its size against the board's (`machine_get_bios_size()`: the chosen BIOS's size on a board with a BIOS choice,
  else what its init asks `bios_load*()` for in a `bios_only` probe, `bios_probe_size`) and says when it is smaller
  (mirrored) or larger (window grown). A board's flash chip keeps a backing file per image under an override
  (`machine_get_flash_nvr_name()`: `<nvr name>_bios_<FNV-1a of the image>.bin`), so the board's own flashed copy is
  never overwritten and is used again once the option is cleared.
- Settings > Machine > Time & Date tab (`time_date.ico`, after Performance): upstream's time
  synchronization group (since 2026-10-25 upstream has a fixed year and a keep-the-guest's-date
  mode too: `time_fixed_year`, `time_keep_date` in `[Machine]`) sits there instead of on the
  Machine tab; the code is upstream's but for one difference in `nvr_time_sync()`: a fixed year
  is an offset from the host's year at the hard reset (`fixed_year_host`), so syncs after a pause
  keep the clock running (upstream pins the year at every sync, so New Year's Eve goes back).
- UI design, 2027-01-01 (branch `New-UI`). Accent: beige in every window (`applyPaletteOverrides()`, `Workbench::accentFill()`), the text on it
  `HighlightedText`; the windows11 style writes a selected row of a view with alternating row colours in `Text`, which `StyleOverride` corrects.
  Icons: `lineIcon()` (`qt_lineicon.cpp`, painted in the text's colour, no Svg module); `LinkButton` for links. VM Manager: machines without an icon get a
  badge with their CPU family (`wbPaintBadge()`); a machine's actions are beside its name (`fitHeader()`: icons only when narrow) and all of them in
  `VMManagerMain::fillMachineMenu()`, the one menu behind Machine, "..." and the list's context menu; the Overview is a list of facts (`updateFacts()`) and a row of
  drives. Protocol message `ShowWindow` raises a running machine's window on every platform. The manager gives its light/dark choice to its machines
  (environment `BEIGE_MANAGER_COLOR_SCHEME` at the start, a message when it changes); a machine with a `color_scheme` of its own keeps it. Add existing is the
  wizard (`VMManagerAddMachine::Kind::Existing`).
- Translations: a text in `tr()` or a `.ui` shows in English until it is in `src/qt/languages/beige.pot` and the `.po` files (nothing extracts it automatically), so a
  change that adds one adds it there too, in every language. Counts use `tr("%n machine(s)", "", count)`, with one form per `Plural-Forms` in each file; en-US and
  en-GB need those as well. A fixed width for a label must fit the longest translation. Older texts outside the VM Manager, Settings and Preferences (menus,
  other dialogs) are still missing from the template (2027-01-01).
  Settings: `PagedDialog::Page` is a name and a group, in the order of the `PAGE_*` enum (Computer, Drives, Connections); its API takes page indices, the list has
  rows for the headings too. The search (`setSearchable()`, Ctrl+F) indexes labels, check boxes, group boxes and tabs as they are shown, so a new setting needs
  nothing; `FittedRows` (`qt_fittedrows.cpp`) hides the rows of cards that aren't fitted and its link shows the next one (`PagedDialog` turns it on once it has
  taken its size with every row shown). A new row of cards goes in one. It never changes what a list holds. USB is a page of its own, made of Other cards'
  controller list (`SettingsOtherPeripherals::usbPage()`) and Ports' port tree (`SettingsPorts::usbPage()`), each saved by its owner; "Other cards" was "Other
  peripherals" (the config section keeps that name). Older entries here that say "Other peripherals > USB" or "Ports > USB" mean this page.
- Settings layout (2026-10-28, before the groups above): the page list ends Other peripherals, Modems, Integration ("Ports
  (COM & LPT)" is "Ports"). Other peripherals' tabs are USB (up to four cards, `usbn_card_get/set()`,
  config `usb_card`, `usb_card_2`-`_4`, ports `card_1`, `card2_1`...; offered up to the free PCI slots of
  the machine that ran last -- `pci_get_normal_slots()`/`pci_get_normal_cards()`, recorded by
  `pci_register_cards()` -- else all four), PCMCIA, ISA (the old General tab's ISA devices, the memory
  expansion and ROM cards, in group boxes) and Arcade IO; the old General tab is gone. Modems
  (`src/qt/qt_settingsmodems.cpp`) and Integration (Guest Tools) are rows of Other peripherals' (saved
  with it: `modemsPage()`, `integrationPage()`) placed as pages; Modems also lists the COM ports'
  modems -- the same choice as Ports > Serial ports (`SettingsPorts::comDevice()/setComDevice()`), with
  each one's Configure -- and, while a machine runs, every modem's live state ("Now", 1 s). In Ports a
  COM port holding a modem shows its settings under it (`SettingsModems::summary()`), and its
  Configure switches to Modems and presses that port's Configure there (`Settings::showModemsPage()`).
  Ports > USB is a tree: a heading per controller (the motherboard's, its second on the 686 boards, each
  card by name), its ports, and under the port with the hub the hub's ports; the hub (USB 1.1 or 2.0) is
  chosen in a controller port's dropdown (the Hub dropdown is gone; `usbn_hub_type` saved from Ports).
- Soft settings changes (no PC reset, `Settings::accept()`'s soft path): a PC Card put in, taken
  out, swapped or reconfigured (settings page hands it to `pcmcia_request_card()` /
  `pcmcia_request_reinsert()`; only fitting/removing the controller is hard; `tests/pcmcia/slots_test.c`);
  every COM/LPT port device and its options, unless a non-hotplug device (a serial mouse) holds
  the port (the LPT sound devices are `DEVICE_HOTPLUG`: their
  close unregisters handlers with `sound_remove_handler()`/`music_remove_handler()`, OPL2/3LPT
  closes its OPL with `device_close_priv()`); MIDI out/in and the standalone MPU-401 on ISA
  (`mpu401_standalone_hotplug()`; MCA stays hard). Port enable/disable and the ECP DMA jumper
  stay hard (the UARTs/ports are made at the hard reset).
  Joysticks (2026-12-24, branch `joystick-live`): the type, the host controllers and their mappings, the USB game
  controllers' ports and the key repeat are `SETTINGS_LIVE` (qt_defs.hpp; Haiku: `ReopensDevices()` false): applied with
  no reset and without re-opening the COM, LPT and MIDI devices. `gameport_joystick_changed()` (CPU parked) swaps the
  type on the port, adds the standalone port if the machine has none, and plugs, pulls or moves only the USB pads that
  differ. A joystick type's close must disable its timers. Cancel puts every mapping back (`SettingsInput::restore()`).
  Test: Game.gameport_live.
- Media playlists (2026-12-19, branch `media-playlists`; `src/qt/qt_mediaplaylist.cpp`, `qt_mediamenu.cpp`): every
  removable drive (floppy, CD-ROM, removable disk, MO, tape, MD DATA, cassette, cartridge) has New playlist (the
  creator, `PlaylistDialog`) and Existing playlist in its menu, which the status bar icon opens too, and while one is
  loaded Previous / Next image and Close playlist. The file is UTF-8 M3U: `#EXTM3U` first, an image a line (relative to
  the playlist or absolute), `#BEIGE-MEDIA:<kind>` optional. `MediaPlaylist::load()` refuses, changing nothing, a file
  not in that format, one for another kind of drive, or one with images that don't exist (named in the error).
  `playlistFollow()` runs after every change of medium (`UI_NOTIFY_MEDIA`) and at every menu refresh, so it doesn't
  matter who mounted: an image of the playlist moves its position there, any other medium closes it, an empty drive
  keeps it. Saved in `[Media playlists]` (`<kind>_NN_playlist`, `_playlist_position`; `media_playlists[]` in media.c);
  one that can't be read at the start shows as "not available", without a message.
  Tools > Playlist manager (`MediaMenu::managePlaylists()`) is the same `PlaylistDialog` in its manager mode: a list of
  the kinds of media, New, Open and Save as, and it stays open; it never mounts. Images that don't exist are shown
  marked there, to be repaired. Every other row has a colour of its own (`setRowColors()`: the list's base mixed with
  an eighth of the text's, in any style, light or dark). After either dialog writes a file, `playlistSaved()` re-reads it in the drives that
  have it loaded (position kept by image, closed where it no longer fits). Each kind of media has its accelerators,
  `next_<kind>` / `previous_<kind>` (floppy Ctrl+Shift+PgDown / PgUp, CD-ROM Ctrl+Shift+End / Home; the others
  none by default), for its first drive with a playlist; that drive's menu shows them, and without a playlist the keys go to the guest. Every image a playlist
  mounts shows a `Toast` (`qt_toast.cpp`: an owned top-level window, as the GPU renderers draw over child widgets).
- Status bar icon order (Preferences > Status bar, `qt_preferencesstatusbar.cpp`: a list of the icon groups --
  Sound Canvas, cassette, cartridges, floppy, CD-ROM, removable disk, MO, tape, network, hard
  disks, PC Card, USB, modems, board LEDs (upstream's `board_led_device`), sound, dynarec -- drag or Move up/down, Default order): saved as
  `status_icon_order` (comma-separated keys from `MachineStatus::iconGroups()`, blank = default;
  unknown keys dropped, missing groups follow in default order) with the other emulator
  preferences; `MachineStatus::refresh()` collects each group's widgets, then adds them in
  `iconOrder()`; `Preferences::save()` saves that page before the emulator page, whose save
  rebuilds the status bar. A new icon group needs a key there and a name in `iconGroupName()`.
  Preferences OK replaces `MachineStatus`; `adoptMenus()` carries the PC Card/USB/modem/Sound
  Canvas hooks over (they were lost before).
- Beige Guest Tools (Settings > Integration, `guest_tools_enabled` in `[Other peripherals]`,
  any machine, hard reset; device `guest_tools` with `pointer` and `clipboard` options): our own
  VMware Tools-like integration -- no VMware backdoor. `src/device/guest_tools.c` is a two-port channel
  at 86B0h (`guest_tools_proto.h`, shared with the agents: command port reads "86BX", the data port is
  a byte stream, any access width so 8088 DOS code can use it too; every reply starts with a status;
  HELLO / POLL / CLIP_GET / CLIP_SET / BYE). `check_io_perm` (`386_common.h`) lets every privilege
  level reach those ports while the device is in (`guest_tools_io_bypass()`), so agents need no
  kernel driver, NT included. Pointer integration: the agent polls the host pointer (0-65535 across
  the guest display, from `RendererStack::guestToolsPointerMoved()`) and moves the guest's own
  pointer; while it does (`guest_tools_pointer_active()`: features on, the agent's last POLL under
  2 s old, mouse input mode 0) the UI never captures (`GuestTools::poll()` lets go of a capture),
  hides the host pointer over the display and feeds only buttons and the wheel to the machine's
  mouse (PS/2, serial...); `guest_tools_keyboard()` counts as capture for "Keyboard requires
  capture". The keyboard follows the pointer: off the guest's display (`guest_tools_keyboard_outside()`)
  `keyboard_input()` drops new presses (releases of keys down in the guest still pass), the Windows
  low-level hook and the Qt key filter let the host have the keys, and `GuestTools::poll()` hands
  the focus to another Beige window (same exe name) under the pointer -- only between machines,
  and without raising it: it posts that window a registered message ("Beige.GuestTools.TakeFocus")
  after AllowSetForegroundWindow, and the window's `FocusFilter` (a native event filter) takes the
  foreground itself while adding SWP_NOZORDER to its WM_WINDOWPOSCHANGING for 250 ms. Clipboard: UTF-16 text, LF line ends, 1 MB; `src/qt/qt_guesttools.cpp` keeps a
  snapshot of the host clipboard for the emulation thread and drops its own echoes. Agents in
  `guest-tools/` (built in WSL: `wsl -e sh guest-tools/build.sh` -> `guest-tools/out/`
  BEIGEGT.EXE, a 1.44 MB floppy image and an ISO): `windows/gtagent.c`, one Win32 exe for
  Windows 95 / NT 4.0 and later, no C runtime (KERNEL32/USER32/ADVAPI32/SHELL32/WINMM only,
  subsystem 4.0), tray icon, `/install` (copies itself to the Windows directory + Run key) /
  `/uninstall` / `/quiet`; stops following when a program confines the pointer (ClipCursor) --
  but not for a clip that came only after the primary button went down: Windows' move/size loop
  clips the cursor while a window is dragged (both agents; the UI also releases a button pressed
  under Guest Tools the Guest Tools way, `guestToolsHeld`, so a release never captures).
  Tools > "Install Beige Guest Tools..." (`GuestTools::insertMedia()`): the images are built in
  (`src/qt/guesttools.qrc` from `guest-tools/images/`, committed: build.sh writes them with fixed
  dates/serial so they only change with the tools; Q_INIT_RESOURCE is needed -- `ui` is a static
  library), written to `<global data dir>/guest-tools/beige-guest-tools-<md5 prefix>.iso|img`
  and mounted in the first CD-ROM drive (else the first floppy, write-protected); with the tools
  off it only says to turn them on in Settings first. The CD carries AUTORUN.INF (open=BEIGEGT.EXE).
  Installing from a disk: the Win32 agent stops a running agent and waits for its process, clears
  the read-only bit a CD copy carries, copies, then starts the installed copy and exits; GTWIN keeps
  running itself (Windows 3.x would take the installed copy for a second instance of the disk's
  module), with code and icon PRELOAD FIXED so the disk can go. debug_cmd `gt insert` runs it.
  `mkicon.py` makes its BMP-format icon (Windows 95 reads no PNG icons; `--win16`: one 32x32
  16-colour image). `win16/gtwin.c`: GTWIN.EXE for Windows 3.1 / WfW 3.11 (Open Watcom, WATCOM
  defaults to WSL's ~/ow), 16-bit port I/O, an icon window with the toggles in its window menu,
  Windows-1252 clipboard text (16000 chars), `/install` copies it to the Windows directory and adds
  it to WIN.INI `load=`; polls on a 55 ms timer and from the message loop (PeekMessage) for 1 s
  after a move. Tested in Windows 95, 98 SE, NT 4.0, 2000 and WfW 3.11 (pointer, clicks, both
  clipboard directions, autostart). A DOS agent was tried and shelved at the owner's request
  (source kept outside the repo, `guest-tools-dos-wip`; notes: INT 33h
  function 04h raises no motion event, so event-driven programs like EDIT need a real motion
  packet; a hook must `iret`, not `retf 2`, or the caller keeps interrupts off).
  `os2/gtos2.c`: GTOS2.EXE for OS/2 Warp 3 and later, eComStation and ArcaOS (PM, 32-bit, Open Watcom
  `-bt=os2`; `wrc` binds the icon after the link, wlink ignores `option resource` for LX): pointer and text
  clipboard (UCONV.DLL for the code page), a small window with both switches, `/install` copies it to
  `<boot>:\OS2` and puts an object in `<WP_START>`. A thread paces the polls (PM timers tick at 31 ms). OS/2
  draws a pointer moved by WinSetPointerPos only at the next real mouse motion, of 2 units or more:
  the agent says so in POLL (`GT_STATE_NUDGE`) and `mouse_nudge()` moves the mouse two steps and back. A
  full-screen session is told by QSV_FOREGROUND_FS_SESSION (low byte; not always 1 on the desktop) and the
  switch list's program type. A window's children move with its top edge, so they are placed on WM_SIZE.
  debug_cmd
  `gt pointer x y` / `gt buttons mask` / `gt motion dx dy` / `gt clip text` (`|` = new line;
  switches to a stand-in host clipboard and logs the guest's) / `gt state`.
  Files (device option `files`, on; follows the clipboard's directions; `GT_FEAT_FILES`, agent cap
  `GT_CAP_FILES`): host to guest, CLIP_GET answers `GT_CLIP_FILES` (u32 count, then flags/u64
  size/name per entry, names relative with '\', folders before their contents) when the host
  clipboard holds local files (`hostFiles`, from `QMimeData::urls()`); `FILE_READ` reads 64 KB
  chunks from a snapshot taken at that moment (`GuestTools::filesList()`, emulation thread). The
  Win32 agent offers CF_HDROP with delayed rendering and only copies the files into
  `%TEMP%\BEIGEGT\<tick>` on WM_RENDERFORMAT (the previous copy is deleted then; the folder is
  emptied at agent start); names are made safe there (no `..`, bad characters -> `_`). Guest to
  host: a CF_HDROP on the guest clipboard starts an upload thread (FILES_BEGIN / FILE_ADD / FILE_WRITE
  with REP OUTSD / FILES_END) into `<global data dir>/guest-tools/clipboard/<pid>-<n>` (the UI checks
  every name, `safeName()`), and FILES_END `GT_FILES_CLIPBOARD` puts the top-level entries on the
  host clipboard as URLs + "Preferred DropEffect" copy; `ownFiles` keeps that from coming back to the
  same guest, other machines see it as host files (machine to machine). Limits 20000 entries / 2 GB.
  The agent uses the W file APIs only through GetProcAddress on NT (Windows 95 has stubs), ANSI on
  9x. Drag and drop (same option): host to guest, `RendererStack` accepts drops of local files from
  outside the program while integrated (`guestToolsDragFiles()`; the OpenGL/Vulkan windows forward
  drag events in `eventDelegate`), feeds the pointer from the drag positions and sets
  `guest_tools_host_drag()` 1/2/0; POLL says `GT_POLL_DRAG`/`GT_POLL_DROP` with a drag seq, the agent
  takes the list with DRAG_GET and runs `DoDragDrop` with its own IDataObject (CF_HDROP, rendered on
  GetData with `GT_FILE_DRAG_INDEX` reads) and an IDropSource whose QueryContinueDrag follows the
  host (drop / cancel); the poll thread wiggles the cursor when the host's state changes so the drag
  loop sees it. Guest to host: POLL says `GT_POLL_DRAG_OUT` while the host pointer is off the display
  with the guest's left button down; the agent opens a 3x3 topmost drop target under the guest
  pointer ("catcher"), a guest drag of files entering it uploads them (FILES_END `GT_FILES_DRAG`) and
  reports `GT_STATE_DRAG_OUT` once FILES_BEGIN went through; the UI (`GuestTools::poll()`, 50 ms)
  then lets go of the guest's left button (the guest drops on the catcher, copy) and starts a QDrag
  whose `GuestDragData` waits in `retrieveData()` (`waitDragOutFiles()`, a nested event loop) until
  the upload is done. OLE32 + uuid are linked into the agent. `GT_CMD_LOG` writes an agent's line to
  the emulator log (`gt_log()` in the agent). debug_cmd `gt files a|b` (stand-in host clipboard
  files; the guest's files are logged, not put on the host clipboard), `gt drag a|b` / `gt drop` /
  `gt dragleave`; a drag out in debug mode logs the files instead of starting a QDrag.
  Versions: `src/include/beige/guest_tools_version.h` (1.1.<revision>, shared by both agents and the
  emulator); `guest-tools/bump-revision.py`, run by build.sh, raises the revision when the agents'
  sources hash differently from `guest-tools/images/SOURCES` (commit both with the images). The
  version is in each EXE's VERSIONINFO, the About box and the tray tooltip, and goes in HELLO (u32
  after the caps; older agents send none -> 1); `guest_tools_agent_version()` gives it to the UI,
  which names the Tools menu item "Install Beige Guest Tools 1.1.N..." or, for an older agent,
  "Update Beige Guest Tools (old -> new)..." (`GuestTools::updateInstallAction()`); `gt state`
  logs it. Raise the minor version by hand for new features.
- STB video cards from STB's own release BIOSes (in `Roms`, untracked; not the 86Box ROM set):
  - S3 ViRGE/MX (86C260, 5333:8C01), STB Symmetry 3D (`vid_s3_virge.c`, `S3_VIRGEMX`: the GX2
    core, 4 MB SGRAM, ROM `video/s3virge/stb_symmetry3d_m5_17_14.rom`). Its paired
    CRTC registers (`s3_virge_mx_paired`) exist per controller: SR26 bit 3 blocks Controller 1
    writes, bit 2 writes Controller 2 (40h C1, 44h both, 4Eh/4Fh C2 = the panel/TV CRTC), bits 1/0
    read from C2. C2 is a read-back shadow (`crtc_iga2`), only C1 is displayed -- without it
    Windows' panel timings overwrote the CRT's.
    The ROM (1.0B0) holds its sign-on 20-25 s by itself. Also from TheRetroWeb, AGP: an unbranded
    ViRGE/MX (`virge_mx_agp`, S3's BIOS 3.05.01-26, `video/s3virge/s3_virge_mx_3.05.01-26.rom`)
    and the ViRGE/MX+ Spectrah LD-S500 (8C03h, `virge_mx_plus_spectrah_ld_s500`, BIOS A1.3A,
    `video/s3virge/spectrah_ld-s500_a1.3a.bin`); S3's BIOS waits for SR46 bit 6 (panel powered
    down), and SR01 bit 3 (half dot clock: 320x200-512x384) doubles pixels. Windows, 2026-10-16
    (both AGP cards, 440 boards): MX+ with S3VMX 4.11.01.3009 on Win95/98 SE, NT4 SP6a (S3 3.28.05;
    SP1 has no AGP) and Win2000 SP4's inbox driver all run 1024x768. The generic MX on Win2000 and
    NT4 is fine too, but on Win95/98 (the Win98 CD's `drivers\display\s3\86c260m5`) only a
    640x480 window of a larger desktop shows: S3's BIOS (a laptop one) always reports an LCD
    to 4F14h, the BIOS boots CRT-only (CR6B=01) and the driver then programs C1 with 640x480
    timings. The STB BIOS boots in duoview (CR6B=83) and is fine. Genuine pairing, not emulation.
    With the flat panel on (SR31 bit 4, Controller 1) the panel's registers (SR60-SR6F) time every
    mode at SR12/13's clock (SR1B bit 7): 60 Hz whatever the CRTC says (`s3_virge_core_panel()`, new
    core only; the picture isn't centred in the panel). The Spectrah's crystal is 27 MHz, not 14.318.
    White surfaces in Direct3D on a GX2 or an MX are S3's driver (GX2 3.22.08, MX "50114"): its
    CreateSurface says E_OUTOFMEMORY when video memory is full, so Direct3D never frees old textures;
    GX2 driver 3.42.02 is right.
  - C&T 65554, STB Monocle (`vid_chips_69000.c`, `CHIPS_65554`: the 69000 code with 1/2/4 MB
    external DRAM that wraps (the BIOS sizes it so), ROM `video/chips/stb_monocle_65554_110.bin`).
    The BIOS and Windows run the panel path (FR01 = 2) with no panel: the 65554 shows the CRTC
    timing, not the picture cut to the panel. Interlaced modes halve all vertical timings.
    Its packed 16-colour modes (20h-2Ah: GR05 bit 6 without AR10 bit 6) show each nibble as a
    pixel. SciTech VBETest draws those modes with planar writes (it resets GR05), so its 4-bit
    "Banked+Linear" tests look wrong -- VBETest's doing, not the card's. Win98 SE's built-in
    "Chips & Technologies 65554 PCI" driver works; its 1024x600 entry fails.
  - C&T 65550, the first HiQV (`CHIPS_65550` in `vid_chips_69000.c`, 102C:00E0, revision 00h
    assumed: the data sheet says "??h"): 1/2 MB of wrapping DRAM; BIOS 2.5.5 from the NEC Versa
    6200 (`video/chips/ct65550_nec_versa6200_v2.5.5.bin`), a notebook BIOS on the panel path, so the
    CRTC timing is shown as on the 65554. `chips_65550_pci` uses the 69000's 16 MB PCI space;
    `chips_65550_vlb` (`CHIPS_LOCAL_VLB`) has no PCI space: VGA and BIOS decode from reset, the 8 MB
    linear space sits at XR06/XR05[7] while XR0A bit 1 is set (the linear handlers subtract the
    mapping base). BR04 bits 23-25 are ignored; XR20 alone sets the BitBLT depth. Win98 SE's
    inbox "Chips & Technologies 65550 PCI" driver works at 8 and 16 bpp up to 1024x768x8; the VLB
    card is untested with a guest driver.
  - `debug_cmd dev` dumps both cards' registers.
- S3 ViRGE 3D engine on the host GPU (2026-12-04, every ViRGE in `vid_s3_virge.c`: ViRGE, /VX, /DX, /GX, /GX2, /MX,
  /MX+; option "Draw 3D on the host GPU (Vulkan)", `gpu_raster`, off; `VIRGE_GPU=1` turns it on for every card). Off,
  or with no Vulkan device, the CPU renderer and its render threads run as before. The lane (`s3d_gpu_*`, before
  `queue_triangle()`) works on the FIFO thread: `queue_triangle()` hands it the triangle, which joins the batch by the
  render threads' own rules (`s3d_batch_accepts()`: one destination and Z buffer, rows that share no bytes, textures
  outside them); `s3d_gpu_spans()` walks its lines as `tri()` does (clipping, HC skips) into spans of one row; the
  batch is shaded synchronously -- the write ranges and textures uploaded to the VRAM mirror of `vid_s3_virge_vk.c` (its own copy of the plumbing), one
  workgroup per 64 pixels of a row, each invocation one pixel walking the row's spans in submission order (so overlap
  keeps the CPU's order), the write ranges copied back and only bytes that changed against the snapshot stored (CPU
  writes in between survive) -- when a triangle does not fit the batch, before a 2D BitBLT, when the guest polls the
  engine's busy bits (8504h/8505h; the FIFO thread is woken to flush), after 1 ms idle, and at reset/close. Kernel
  `vid_s3_virge_gpu.comp` (SPIR-V via `scripts/regen-virge-gpu-spv.sh` into `src/include/beige/virge_3d_gpu_spv.h`):
  the closed form of `tri()`'s int32 interpolants (each span carries dx, its first pixel's distance from the edge in
  1/32 pixels), every dest_pixel mode, `tex_decode()`/`tex_fetch()` (flat textures' line stride, Alpha4/Blend4 between
  COLOR0 and COLOR1), the nearest/bilinear/vertical filters with 7-bit steps and the mip blend, perspective with the
  ViRGE's 12 or the DX's own-mode 8-bit scale (W as the double quotient's integer part), the DX's mip level from log2 D,
  fog and blending by `S3D_BLEND`, `s3d_z_test()` with MUX buffering, and dither as C has them (since upstream PR 9762,
  the rewrite after a real ViRGE/VX, 2026-12-14). A 3D line, a triangle with no clipping rectangle and a line off
  0-4095, a texture past VRAM, 32 bpp, aliasing rows
  or a texture inside its own buffers is drawn on the CPU (`s3d_gpu_fallback()`, reason logged once, totals at close).
  `VIRGE_3D_VERIFY=1` shades every batch again serially on the CPU over the same VRAM, keeps the CPU's result and
  logs differing bytes. Test `tests/video/vid_s3_virge_gpu_test.c` (S3.VirgeGpu: random triangles over every command,
  format, sampler, blend, fog, Z, clip, dither, filter and both perspective scales; `VT_*` pins a feature; exits 77
  without Vulkan; also MUX passes, flat strides, the DX's own mode, 3D lines): 25541 triangles, 23124 in 9245 batches on
  the GPU, 0 differ. After 9762 (`Work-Rigs\virge-9762\virge9762-w98`, same guest): Game 1 with `VIRGE_3D_VERIFY`, 81501
  triangles in 1713 batches, 0 differ, none on the CPU; upstream's S3.Virge (41 drawings of the real ViRGE/VX) passes.
  Before 9762: Verified on `Work-Rigs\vk-virge\vk-virge-w98` (Win98
  SE's inbox ViRGE/DX driver, 3DMark 99 MAX at 800x600x16): Game 1 with `VIRGE_3D_VERIFY`, 105441 triangles in 2397
  batches, 0 differ, none on the CPU. The benchmark hangs at Game 2's "Processing textures" with the CPU renderer too:
  the guest loops at B00D4004h (`while (u < 0) u += 128.0`) on a NaN u, from the inbox driver's triangle setup
  (FDIVR at B00EE560h) dividing by a zero area -- two vertices clamped to screen (0,0) -- with no zero-area check.
  The guest's bug, not the lane's nor the x87's (both FPUs, interpreter and recompiler hang alike). Report:
  `Reports\Vulkan ports\virge.md`.
- Aquarius VGA-22, an NCR 77C22E on 16-bit ISA (2026-12-02, `src/video/vid_ncr77c22.c`, `aquarius_vga22`;
  SC11483 RAMDAC, 512 KB/1 MB/2 MB, default 1 MB; BIOS NCR & Award N2.6, `roms/video/ncr/aquarius_vga22_ncr77c22e_n2.6.bin`).
  Registers from the BIOS and VGADOC's NCR.TXT (no datasheet): SR05 unlock, SR08 = 20h, host/display offsets
  SR18-1E in 16-unit steps of the plane address (so a bank is `<< 6` in packed chain-4, `<< 4` planar), SR1F
  character width (4-pixel characters in the 256-colour modes), SR20 extended chain-4, SR21 bit 0 the 8-bit path
  (renders 256 colours whatever GR05 bit 6: NCR's drivers write GR05 with the write mode alone), CR30/CR31
  extensions. NCR's Windows 3.1 drivers also need SR26 colour expansion (SR24/25; the planar view's top four
  bits a byte = four 8-bit pixels), the 64-bit read latch (SR26 bit 6: write mode 1 and expansion use the
  address's half) and the hardware cursor (SR0A-17: AND then XOR map per line, LSB first on the 77C22E; blink
  SR0C bits 4/3; the SR17 pixel mask in the 8-bit path, from the line address `dac_render_post` gives;
  interlaced, each field draws every other cursor row). SR26
  bit 4 masks whole pixels (GR08's top four bits) in 256-colour expansion. Host address + offset wraps at 4 MB
  (`decode_mask` 3FFFFFh, 20-bit plane address): NCR's 1993 N4768 uses offsets like FDD0h. Clocks: the
  ICS2494N-253, ICS's NCR 77C22E pattern (`Info\Specs\Video\Clock generators`), 25.175/28.322/40/65/44.9/50/130/75
  MHz on MISC 3:2 + SR1F bit 6; the drivers confirm 7 = 75 MHz. SR1F bit 5 is a strap, reset 1 (clock output
  enable = a synthesizer): HIGH_RES.SYS reads it and then replaces the BIOS's discrete-oscillator tables (its
  interlaced 1024x768 on 7) with its own: 800x600 on 5 (50 MHz, 72 Hz), interlaced 1024x768 on 4 (44.9 MHz).
  SR08 = 20h: nothing reads the revision but for the 77C22E/E+ split. Verified: every BIOS
  mode, HIGH_RES.SYS 2.10's VESA 101h-105h, and in WfW 3.11 NCR's 1992 drivers at 640x480 to 1280x1024x256
  and 640x480/800x600x32K and the 1993 ones (N4600, N4768, N8480, N8600, N8768, with their HIGH_RES.SYS)
  (`Drivers\Video\NCR\77C22E`); NCR's OS/2 drivers: 1.3's 800x600x16/1024x768x16 (DDINSTAL, rig
  `Work-Rigs\ncr77c22\ncr-os213`) and 2.1's 32-bit 1024x768x16/256 with WIN-OS/2 and DOS full screen (rig `ncr-os221`). The 1280x1024 driver's black block at line 960 and VESA 104h's INT 10h pixels
  stopping at line 512 are the guest software's (traced). Report: `Reports\Aquarius VGA-22 (NCR 77C22E) 2026-12-02.md`.
- S3 Savage3D, the STB Nitro 3200 (`src/video/vid_s3_savage.c`, AGP and PCI, 5333:8A21, 8 MB;
  BIOS `roms/video/s3savage/n32_110.rom`, in `Roms`): ViRGE-style VGA core,
  128 MB BAR0 (LFB, MMIO at +16 MB with the VGA ports at 8000h + port, six tiled apertures at
  +32 MB), primary stream via MM81C0/81C8 with 16/32 bpp tiled scan-out (2 KB tiles of 8x8-pixel
  blocks, a block being two 4-pixel columns of 8 rows), and the BCI 2D engine (rectangles with ROP3, patterns, host and screen blits, text,
  lines, bitmap descriptors, shadow status in system memory; a dword with bits 31:30 set where a
  position or size is expected starts the next command). GX3 3D engine (`savage_3d_*`):
  DrawPrimitive and DrawIndexedPrimitive (vertex buffer at register 3Eh) lists/strips/fans,
  textures tiled in 2 KB tiles (8 bpp 64x32, 16 bpp 64x16, 32 bpp 32x16) in video or AGP memory,
  S3TC (DXT1), mipmaps (levels in whole 8x8 blocks, 4x4 and smaller sharing one), point/bilinear/
  trilinear sampling with LOD bias, wrap/clamp/mirror (TexCtrl 15:14), texture blend, transparency (TexCtrl bit 20), specular,
  vertex/table fog, alpha test/blend, 16- and 32-bit Z, scissors; the scan-out latches MM81C0 page flips
  per frame. The Win9x driver also draws palettized DIBs at 16 bpp that way. Direct3D
  verified: DxDiag 6.1 cube, Tomb Raider 2 (matches its software renderer; with the
  driver's HKCC\Display\Settings AC=ON and AT=ON it draws with S3TC and trilinear). Win98 SE (S3
  4.11.01) and NT4 (S3 6.10.04) run accelerated. NT4 and AGP cards (2026-11-28, branch `nt4-agp`, report
  `Reports\NT4 miniports behind the AGP bridge 2026-11-28.md`): an NT4 miniport for a card behind the AGP
  bridge needs a Service Pack HAL (SP6a verified). NT4 RTM's hal.dll (the SP1 media carry the same one)
  gives bus 1 only the bridge's I/O and memory windows as its supported ranges, so translating the legacy
  VGA ranges (3B0h, 3C0h, A0000h) on bus 1 fails and VideoPortVerifyAccessRanges rejects the miniport (the
  BIOS leaves the I/O window empty, as real BIOSes do); its VGA Enable code only writes the "VGA cronk"
  alias list. SP6a's HAL adds A0000-BFFFFh, 3B0-3BBh and 3C0-3DFh to the bus when the bridge's 3Eh bit 3 is
  set, and the emulated bridges have it set by the BIOS (440BX 88h, VIA 8598 0Ch): no emulation fault. With
  SP6a s3mini runs the AGP Savage3D at 1024x768x16 on the AX6BC (`Work-Rigs\nt4agp\na-sav-bx`). Secondary stream (overlay, `savage_overlay_*`, composed by a
  wrapper around the primary line renderer): GX3 register meanings as the drivers use them -- scale
  factors are 1.15 source steps (MM8198/81E0), MM81E8 is the source line count (bit 15 vertical
  filter), MM81EC bit 0 horizontal interpolation, MM8190 source width + format (YVYU, YUY2
  CCIR/full range, Y211, RGB 555/565/888/8888), MM819C colour adjust, MM81A0 compose modes and
  keys (dest key compares the primary's raw bits, YUV source keys whole bytes). Interrupts:
  MM8504 status 7:0 (bit 0 vsync) / enables 15:8, CR32 bit 4 master,
  INTA. DDC2 on CRAA, as the BIOS's VBE 4F15 and both drivers use it. Tests:
  OVTEST.EXE modes 1-7 and IRQTEST.COM (savage3d-tools in the notes folder). "dev" in the debug
  command file dumps the BCI parser, 3D, overlay and interrupt state; "dev bcilog 1|0" logs every BCI dword and MMIO register write; "dev texdump <TexAddr>
  <TexDescr> <file.bmp>" decodes a texture as the 3D engine reads it. (The debug command file is read every
  100 ms of emulated time and then deleted: a command written too soon after another overwrites it.)
  2026-11-03 (datasheet work): BCI `C2xxxxxx` waits for a scan line now hold the commands behind them,
  released at `vblank_start` in the order line waits, flip latch, line-0 waits -- S3's driver flips with
  "wait for the last line", the flip, "wait for line 0", and without them Direct3D drew into the shown
  buffer (DxDiag's cube in 8-line bands at ~6% speed); status word 0 shows the queue count and flip-pending
  bit 23 (MM81C0 latched at vblank). Status word 1 bits 31:16 count TexAddr writes; word 2 is the scan line
  plus the retrace count (Savage3D only; the Savage4 reads 0). LPB/VIP fed from `vid_vinput.c` (`vin_*`
  options, default none; Video 8/VIP capture, decimation, mirror, capture ring, MM81CC buffers the overlay
  can follow; no VIP device, so its transactions time out); mastered image transfers both ways (length is
  QWords - 1); motion compensation and the video scaling engine are idle register files (formats and the
  scaling destination undocumented); SR1B senses no TV; CRA0 an empty I2C bus. 3D bits fixed
  (DPF 29:28, scissor widths, alpha reference 5 MSBs, palette location; TexCtrl bit 17 and
  12/13 added). Verified: Win98 SE 4.11.01.4005 DxDiag DDraw/D3D7/D3D8 and overlay; NT4 OpenGL 3D Pipes.
  GPU lane (2026-12-05; report `Reports\Vulkan ports\savage.md`): option `gpu_raster`
  ("Draw 3D on the host GPU (Vulkan)", off by default) draws triangles with a Vulkan compute kernel
  (`vid_s3_savage_gpu.comp`, embedded as `savage_gpu_spv.h`: rerun `scripts/regen-savage-gpu-spv.sh` after editing
  it) through the lane `vid_s3_savage_gpu.c` and Vulkan plumbing of its own (`vid_s3_savage_vk.c/.h`, a renamed copy
  of `nv/nv_gpu_vk.c`; it asks for shaderInt64 and shaderFloat64 and refuses a device without them). The CPU makes
  each triangle's records (`savage_gpu_tri_t`: set-up, flat colours, W, the binary64 edge terms) and the lane batches
  them in 8x8 tiles, one batch in flight, drawn when the emulator next looks at VRAM; a triangle the lane cannot take
  (log2f table not ready, past VRAM, a surface wider than its tiles, a texture or Z read from what the batch writes,
  arena full, submit failed) is drawn on the CPU after the batch, the reason logged once. Bit-exact with the CPU
  renderer: the kernel does in binary64 what the CPU does in C doubles (edges, e/area, Z, UVs; add/sub/mul `precise`,
  so never fused; divide native and corrected to round to nearest with an fma residual), and log2f through a table of
  the inputs where a float series misses the host's (`<global data dir>/savage-gpu-log2f.bin`, built on 4 threads at
  first use; LOD triangles go to the CPU until it is ready). Texel fetches sit in `[[dont_unroll]]` loops: unrolled,
  NVIDIA's pipeline compile took minutes and gigabytes. `vid_s3_savage_gpu_math.h` is the math for both sides (C, the
  soft binary64 kept for `Savage.GpuMath`, `tests/video/savage_gpu_math_test.c`, and GLSL). `SAVAGE_3D_VERIFY=1` draws
  every batch both ways and logs differing bytes (VRAM keeps the CPU's) and a count every 4096 batches.
  Verified on the Savage4 (Manli AGP, Win98 SE, S3 4.11.01.8007): DxDiag's D3D7 test (32,096 batches), 3DMark 99 Max
  game tests and S3's Savage Island S3TC demo (4,784 batches, 4.39 M triangles, DXT1 textures) under verify mode: 0 bytes
  differed; no triangle went to the CPU. The Savage3D's path (`savage3d_gpu_triangle()`), 2026-12-10 on the STB Nitro 3200 (Win98 SE, S3 4.11.01.4005,
  `SAVAGE_3D_VERIFY`): DxDiag's D3D7/D3D8 tests and a full 3DMark 99 Max run (1783 3DMarks), 12,358 batches, 19.1 M
  triangles, 0 bytes differed, none on the CPU.
  2026-12-06 (branch `savage4-creative`, report `Reports\Creative Savage4 and flash chips 2026-12-06.md`):
  the Creative 3D Blaster Savage4 (`savage4_creative_agp`, BIOS 1.02.4 default, 1.01.3, 1.01.3 sideband off, extracted
  from Creative's DOS flashers with `BIOS\_Tools\CreativeUnpack`; 32 MB default). Every Savage4 has an SST
  29EE010 flash (`savage4_flash_*`): CRA1-CRA3 the address (raised at each CRA4 access), CRA4 the data; writes only with
  CR36 bit 3 (BIOS programmable strap) and SR31 bit 0 clear; ID BFh/07h; page writes, chip erase, software data
  protection; reads through the ROM BAR, which wins over the MMIO window it overlaps (Creative's flasher maps it at
  BAR0 + 30000h, `savage4_rom_hit()`). A changed chip goes to the machine's nvr folder (`<card>[_<bios>]_flash.bin`), read
  back at the next start; the ROM set's image is never written. The Creative card's chip also holds the factory
  "reserved data area" at A800h ("savage_4" + 1 per byte, the subsystem IDs) its flasher refuses a card without.
  Creative's SW1024JA flashed it (owner). Fixed the same day: a BCI rectangle with pattern type 0 takes the foreground
  colour as its pattern (Windows' greyed text, XOR/AND/XOR with a solid brush, came out black with S3's and Creative's
  drivers); the Savage4's cursor start address is 15 bits, 32 MB (Creative's driver keeps it above 8 MB: a black block).
  Ported from upstream's own Savage4 (`Reports\...flash chips 2026-12-06.md` lists each): byte-packed mono host data
  rows, BCI registers D5h/D6h (background/foreground), the texture colour key (TexCtrl 21) giving alpha 0 instead of
  dropping the pixel (bit 20's alpha-0 discard gone), combiner add select 2 = argument 1 and doBlend Mod1 x Mod2 +
  Add x (1 - Mod2), argument 1 select 2 on stage 1 = the texel, zExpOffset signed, the palette in the texture's memory
  space, Savage4 pixel centres at integer coordinates (the lane's records carry `SAVAGE_GPU_ICTR`), the blanked display
  keeping its width. The lane's kernel follows; `SAVAGE_3D_VERIFY` with Creative's OpenGL ICD (glxgears): 0 differed.
  Not taken: upstream's render-thread work, and its Diamond Stealth III S540 BIOS (not in the ROM set).
  2026-12-29 (branch `savage2000`, report `Reports\Video cards\S3 Savage2000 - feasibility 2026-12-29.md`): the
  Savage2000 (`savage2000_agp`, 86C410, 5333:9102; Diamond Viper II Z200 and S3 BIOSes; 16/32/64 MB), stage 1 only: the
  card, its BIOS, VGA and VESA modes. `chip >= SAVAGE_4` is what it shares with the Savage4 (VGA side, streams, LPB,
  flash); `== SAVAGE_4` stays the Savage4's own (BCI, 3D, tiled apertures, GPU lane). Its own, read out of its BIOS
  and S3's NT4 miniport: BAR 0 512 KB of registers, BARs 1-4 64 MB each (2-4 only registers so far; 2 is the tiled
  apertures); bank CR6A + CR42 1:0; DDC on CRAA as on the Savage3D; subsystem IDs in CR95-CR98 (the vendor half is
  what the BIOS writes, the other inferred); SR29 holds R[2], N[6], M[8] of the pixel clock in bits 0-2
  (`savage_dclk()`); status words 0 when idle. The PCI revision is not known (reads 0). `s3_savage_bci_write()` drops
  its commands at this stage (2D came with stage 2, 3D with stage 4, both below). Verified on the AX6BC: six BIOSes, CARDTEST's VBECHK
  (63 of 63 at 64 MB) and VGACHK, S3DFLASH 1.15. VBE 4F06 on a mode whose lines are too short for the memory size
  ends in a divide overflow: S3's BIOS (Savage4's too), not Beige.
  2026-12-29 (branch `savage2000-2d`, living notes `Docs\Markdown\handoff-savage2000.md`): the Savage2000's stage 2,
  the desktop: BCI, status, tiled surfaces, streams and overlay. The 2D commands are the Savage4's; its own:
  set-register units (3 = MM8100, 5 = MM8000), 4 KB tiles (128 bytes x 32 lines), surfaces 0-5 in BARs 2-4, status at
  MM48C60 (0 = idle), the primary on with CR67 bit 3 and the linear stride from the CRTC offset, command DMA A8h
  (4 KB) and E8h (whole pages), one more word for bitmap patterns, no source reduction but by the 3D engine. GDICHK
  and DDCHK at 8/16/32 bpp on Windows 98 SE, NT 4.0 (SP6a needed by S3's miniport) and 2000. S3's Windows 98
  driver shrinks video with the 3D engine (stage 4). Open: Windows 98 standby on an APM board stays on a
  text screen. Fixed on the way, every Savage: a line's command carries its clip words, taken for coordinates before;
  the Savage4 sends no colour word for a line whose ROP takes none (the Savage3D's driver does, the Savage2000's
  clears the flag). A line's count is its pixels, one more with bit 26; S3's Windows 98 Savage4 driver 4.11.01.8007
  adds an end pixel of its own (its Windows 2000 driver doesn't).
  2026-12-29 (branch `savage2000-3d-cpu`, register list `3D registers.md` beside the report above): the Savage2000's stage 4,
  3D on one host core, `vid_s3_savage2000_3d.c` (its registers and pipeline are its own;
  transform and lighting came with stage 6, below). `savage2000_state()` turns the unit 4 registers into
  a draw state, `savage2000_combine()` runs the two combiners. What the drivers don't tell and pictures settled: flat shading takes
  the last vertex (S3's Direct3D drivers rotate only some triangle lists for it, so FLATSTRP, and FLATGOUR on Windows 98, differ:
  theirs); 4164h bit 14 = pixel centres at whole coordinates; depth modes 6:5 0 = W, 1 = OpenGL's perspective, 2 = Z; levels
  below 4x4 live in the 4x4 level's block; alpha word bit 20 alone uses input D; 416Bh's bottom row is the last from OpenGL and
  MeTaL but the one after it from Direct3D (told apart by 4167h, a guess). `B0000000h` flips the page at the retrace,
  `B0600000h` at once; `9Axxxxxxh` is a third event tag (MM48C6C, shadow word 3) that shows once the flip before it is taken; with
  buffers numbered in 5071h bits 29:28 (Direct3D's triple buffering) a new start waits, with all commands behind it, until the last
  one is shown (`savage2000_flip_held()`). A texture on both units of a pair takes the first unit's coordinates
  only when the vertices lack the second's set (trilinear filtering); with both sets it is embossing. `C8000000h` is the scaled copy. Not emulated: draws with indices (88h; no driver sends them), the copy's
  mirror and key styles. Checked on XEON3DPC with VIDTEX's Direct3D and OpenGL cases on Windows 98 SE and 2000, Unreal
  Tournament (MeTaL), Quake II and III (OpenGL) and 3DMark 2000 (Direct3D).
  2026-12-30 (branch `savage2000-speed`, section 14 of that report): stage 5, speed. "3D rendering" (`gpu_raster`) works on the Savage2000
  as on the Savage4: 0 one core, 2 render threads (`savage4_rt_*`, shared), 1 the host GPU, every pixel the same in all three
  (`SAVAGE_3D_VERIFY=1`). The threads' queue also takes 2D that touches none of its rows. The lane has a kernel for it
  (`vid_s3_savage2000_gpu.comp`) and sends its batches in parts: up to `SG_SLOTS` (3) in flight, a part at 768 triangles once the GPU
  has room, at most `SG_PARTS` (64) between flushes; `away` marks the pages the GPU has newer. Textures in system (AGP) memory are
  copied level by level into a 40 MB pool (`savage2000_pool_*`; on the GPU the lane's own staging memory) and compared with the
  guest's memory again at every new state and draw command, since a game may rewrite one between two draws; a full pool syncs and
  starts over. A change to `savage2000_state()`, the combiners or the triangle loop must go into the kernel too, and be run under
  `SAVAGE_3D_VERIFY` in both modes.
  2026-12-30 (branch `savage2000-tl`, section 15 of that report): stage 6, transform and lighting, `vid_s3_savage2000_tl.c`. Each vertex
  is transformed on the emulation thread before `savage2000_triangle()`, so all three "3D rendering" modes get finished triangles and the
  kernel knows nothing of it. A register the T&L state is made from must set `s2k_tl_dirty` (`savage2000_set_register()`). 4164h bits 4:0
  are 1Fh for it. The clipping planes are Z in eye space (416Eh near, 416Fh far) and the depth only stops at 0 and 1.0: S3's OpenGL drivers
  send Quake III's sky with depths of 1.0 and more. Those drivers also scale the projection by 2^-30 or so, so the least W goes by the
  matrix. The chip doesn't normalise normals. Bit 24 of a draw command: more of the primitive follows in the next one. S3 left T&L off: its
  Windows 98 Direct3D driver hides it (only a patched copy offers it, with faults of its own), its OpenGL drivers want a setting or
  `glHint(80F0h, GL_FASTEST)`; wrong there and theirs: spotlights, and by version culling or unnormalised normals (the report lists them).
  2026-12-31 (branch `savage2000-speed2`, section 17 of that report): faster again, pixels unchanged. A part also goes to the GPU at
  `SG_PART_TILES` (4096) covered tiles, and all there is of a batch goes at the page flip (`savage_gpu_kick()`); a big fill or copy starts the queue
  itself while a program draws in 3D (`s2k_3d_frame`), so a frame's clears are the GPU's too. Every other plain fill and copy that doesn't overlap
  itself goes through `savage2000_rect()`, eight pixels at a time, in all "3D rendering" modes; `savage_rect()` does the rest and is what the core
  test compares it with. The VGA core has an optional hook `fb_run` beside `fb_map`: how many words follow each other in a mapped frame buffer
  (NULL: one). Time Unreal Tournament over many starting places: one place alone can be four times as heavy as another.
  2026-12-31 (branch `savage2000-mocomp`, sections 18 and 19 of that report): MPEG-2 motion compensation, `vid_s3_savage2000_mc.c` (its registers at
  the top): register 224Ah draws a macroblock on the emulation thread, after what the render threads or the GPU have queued. Planes are 16x16-pixel tiles
  of 256 bytes, in the order Y, Cr, Cb; 1280h bit 28 is this tiling for a planar scaled copy, which turns a finished picture into the overlay's YUY2 and
  puts the sub-picture (subtitles, menu highlights; 1280h bit 2, palette 62E0h-62EFh as Y, Cr, Cb) over it. Only Windows 98's driver offers it to players
  (PowerDVD 3.0 with "Use hardware acceleration", WinDVD 2000 2.3). Theirs, not Beige's: PowerDVD halves the vectors of 16x8 field macroblocks and gives
  frame dual prime a whole-frame vector; WinDVD's subtitles are a black bar, as it passes memory of its own that the driver takes for AGP memory. The overlay
  of every Savage reads untiled packed 4:2:2 lines straight from memory (`savage_ov_packed()`). The Savage3D's and Savage4's motion compensation is still
  only registers.
  2026-12-07 (branch `savage4-palette-sram`, upstream PR 9434): the Savage4's texture palette is on-chip SRAM
  (`s4_pal[256]`), loaded from TexPalAddr (S4_TEX_PAL) only at a paletted draw after TexDescr bit 31 (newPal) was
  written set -- 64 x (bits 30:29 + 1) entries -- or at the first one after reset (`savage4_pal_latch()`,
  `savage4_reg_written()` from both register paths); texels look it up (`savage_tex_t.pal_lut`) instead of reading
  memory, so a game that reuses the palette's memory keeps its colours (upstream's UT MeTaL smoke). The Savage3D
  reads memory as before. The GPU lane uploads the latched copy as a host buffer (`savage_gpu_use_t.sys_src`, keyed
  by `s4_pal_gen`). `SAVAGE_3D_VERIFY` on the Creative card with 3DMark 99 Max: 20,480 batches, 0 differed -- but
  nothing there draws paletted textures (no load logged; "Savage4: first texture palette load" marks the first).
  2026-12-14 (branch `savage4-streams-9505`, upstream PR 9505 by hand, report `Reports\Savage4 9505 port 2026-12-14.md`): status word 2 counts on the Savage4 too; the secondary stream registers reach the display through a shadow (`ss_work[]`, `SWREG()`) at VSYNC, held by CR66 bit 5 until CR51 bit 7 (ERL); the Savage4's MM81C0/81C4 the same (`pri_fb[]`, CR66 bit 4, MM81C0 bit 26 at once, a BCI flip loads them); MM8180 PSIDF gives the primary format with the streams processor on (after a driver wrote it), PSFC 1/2 the 2x stretch (`savage_render_pri_2x`); Savage4 overlay formats 0 = UYVY and 4 = 4:2:0 planar, KRGB key bit, LOI, HDM, tiled secondary, alpha compose mode 4; BCI C0h-C9h per chip (the Savage3D's C2h-C6h were mapped wrongly). Win98 SE, S3 8007: YUY2/UYVY overlays, colour key, WMP 6.4 MPEG overlay moved and clipped at the screen edge.
  2026-12-07 (branch `savage4-render-modes`, report `Reports\Savage4 render modes 2026-12-07.md`): the
  Savage4s' "3D rendering" option (`gpu_raster`, now a selection; 1 still the GPU lane, so older configs keep their
  meaning; the Savage3D keeps the on/off GPU option): One host core (0, default), Multiple host cores (2), Host GPU
  (Vulkan) (1). Multiple host cores is Beige's take on upstream's render threads: `savage4_tri_setup()` sets each
  triangle up on the emulation thread into a `savage4_tri_t` (the pixel pipeline -- `savage4_raster()`,
  `savage4_pixel()`, `savage4_uv_at()`, `savage4_blend_stage()` -- reads its registers, textures and vertices from
  it, never from `dev`), and `savage4_rt_queue()` copies it with the registers, both textures and the latched
  palette into a 256-job ring; every worker (`SAVAGE_RENDER_THREADS`, default half the host's logical processors,
  2-4) goes through every job and draws its own bands of 2^`savage4_rt_band` rows (`SAVAGE_RENDER_BAND`, default 2:
  4 rows), so pixels come out as the in-order renderer draws them. Everything else that touches VRAM waits for the
  queue at the GPU lane's points (`savage_gpu_sync()` calls `savage4_rt_sync()`; the BCI's 2D/flip check and the
  vertex buffer read also ask `savage4_rt_pending()`/the queued write range). A triangle reading what queued ones
  write (render to texture: the textures against the union of queued destination/Z rows) waits first; one with a
  texture in system memory (only the emulation thread may read the bus) or wider than its surface (tiled addresses
  wrap into other bands) waits and is drawn on the emulation thread. `SAVAGE_3D_VERIFY=1` in this mode snapshots
  VRAM before each batch, redraws its jobs in order at the sync and compares ("Savage4 render threads verify"
  lines; VRAM keeps the in-order result). Creative Savage4, Win98 SE, 3DMark 99 Max Game 1: 53,248 (16-row bands) and 307,466 (defaults) batches
  compared, 0 differed; 20 emulated s took 86.6 s wall on one core, 34.1 s on four threads with 4-row bands (40.8 s
  with 16-row; eight threads 37 s), 17.5 s on the GPU lane (no builds running, one other session's idle rig up).
  Ported from upstream's engine the same day: the BCI's pattern type 2 (an 8x8 colour pattern of 64 pixels sent after
  each rectangle, continuations included: state `BCI_CPAT`, `bci.cpat[]`) and MM850C bit 15, the MS-1 tile mode,
  which fixes the Savage4 aperture pitch at 4/8 KB as a surface without YF has it (`advfunc_cntl`). Neither has
  been seen used by a guest yet.
  2026-12-07 (branch `savage4-one-card`): the Savage4 boards are one card, "S3 Savage4 AGP" (`s3_savage4_agp_device`,
  `savage4_agp`), the board chosen by its "Board / BIOS" option (`bios`; the BIOS's `local` is `dev->board`,
  `SAVAGE4_*`): Manli Savage4 V2.1D11 (`savage4_manli_agp`, default), Manli DH-Savage4 V2.1D32 (`savage4_manli_dh_agp`),
  Creative 3D Blaster Savage4 1.02.4 / 1.01.3 / 1.01.3 sideband off (`creative_savage4_*`), and the Diamond Stealth III
  S540 (`stealthiii_s540`, BIOS 256E4809 of 2000-05-16, upstream's `roms/video/s3savage/stealthiii.rom` from 86Box/roms,
  44 KB). 16 MB default. The Manli BIOS names are the old cards' internal names, so `video_cards_migrate` moves an old
  config to the one card with that board and its section (`old_name`); the Creative card's own BIOS choice and its
  32 MB default move with it in `config_video_migrate()` (config.c, which the generic migration's "bios = old card
  name" would otherwise lose). A board's flashed BIOS is `nvr\savage4_agp_<bios>_flash.bin`; the old names
  (`savage4_manli_agp_flash.bin`, `savage4_creative_agp_<bios>_flash.bin`) are read when the new one is missing.
  Only the Creative board gets the reserved data area in its flash. Verified on a copy of the Creative Win98 rig: the
  Creative and Manli configs migrate (board, BIOS version and memory kept) and reach the Windows 98 desktop with S3's
  driver; the S540 POSTs ("Stealth III S540 ... 32MB Video Memory, BIOS Version 256E4809") and boots Windows, which
  sees a new card (Diamond's subsystem ID) and offers only its standard VGA driver: the S3 driver on that disk does
  not list the S540, so it wants Diamond's or S3's Savage4 driver installed by hand.
- ATI 3D Rage Pro (Mach64 GT-B family, `MACH64_FLAG_RAGEPRO`): the GT-B's 2D/3D engines and
  scaler (`vid_ati_mach64_accel.c`, `vid_ati_mach64_3d.c`) plus what the Rage Pro adds. Cards: "ATI
  3D Rage Pro AGP" (`mach64_ragepro`, "GB" 4742h, BGA, AGP capability at 50h, 2/4/8 MB, four BIOSes,
  default Turbo 3.091), "ATI 3D Rage Pro PCI" (`mach64_ragepro_pci`, "GP" 4750h, PQFP,
  `MACH64_FLAG_PQFP`, no capability list, SGRAM, 2/4/8 MB, default 4; BIOS 113-41901-104 BK3.9.0/3.077,
  `roms/video/mach64/ragepro_pci_113-41901-104.bin`, the user's `atirage.vbi`) and the Intel BL440ZX's
  on-board Rage Pro Turbo (`mach64_ragepro_onboard`; since 2026-11-02 also the Gateway Lucas, Dell
  OptiPlex GXa/GX1, BCM IN440EX/-D, Acer V66MA and MSI MS-6147 -- a board's init must
  `device_add(machine_get_vid_device(machine))` while the card is Internal, or there is no chip at all;
  the 3D Rage II boards (Gateway Mailman, Sony PCV-90, Intel CU430HX) need `mach64_rage2_onboard`, the
  GT-B under the Rage II's own ID 4754h, as their BIOSes ignore 4755h; the Rage IIC AGP boards (TriGem
  Delhi-III and Como, Dell OptiPlex E1) `mach64_rage2c_agp_onboard`, the IIC under "GW" 4757h on AGP; the Fujitsu ErgoPro x365
  (2026-12-25) has the Rage Pro on AGP too, and its BIOS copies the video BIOS from its flash only while PIIX4 GPI13 is low). All BIOSes in `Roms\video\mach64`
  (untracked). The formats first came from
  X.Org's mach64 driver (atiregs.h, atimach64render.c), the DRI driver (Mesa mach64_tris.c/texstate.c,
  DRM mach64_dma.c), with ATI3DCIF's semantics. Setup engine
  (`vid_ati_mach64_3d.c`, "Rage Pro's setup engine"): block 1 MM 190h-1CFh, VERTEX_n_S/T/W (floats),
  SPEC_ARGB (its alpha the fog factor), Z (16.16), ARGB, X_Y (quarter pixels), the by-kind aliases at
  1ABh-1BFh, secondary S/T/W; ONE_OVER_AREA (1/doubled area, its sign the winding; not with
  SETUP_CNTL bits 0/2) or ONE_OVER_AREA_UC (always: ATI3DCIF sets 44h) draws. Triangles sampled at
  integer pixels, top-left rule, every value a plane from the driver's 1/area, S/W T/W W perspective
  divide (TEX_CNTL TEX_ST_DIRECT: S/T premultiplied), FLAT_SHADE_VERTEX_n; TEX_SIZE_PITCH 11:0 primary
  (S over 2^pitch, T over 2^height), mip levels TEX_<size-n>_OFF, LOD from the derivatives with
  TEX_CNTL LOD_BIAS (stride 1 + bias/16), TEX_BLEND_FCN 0-3 (3 true trilinear), BILINEAR_TEX_EN for
  magnification, clamp/wrap per axis; composite texture (TEXTURE_COMPOSITE, 27:16 of TEX_SIZE_PITCH,
  SECONDARY_TEX_OFFSET, DP_PIX_WIDTH 7:4; blend by COMP_FACTOR/16 or its alpha, modulate,
  add-specular); TEX_SRC_AGP textures read at AGP_BASE + offset through the chipset's aperture;
  TEX_LIGHT_FCN, ALPHA_TST_CNTL (alpha test, ALPHA_DST_SEL, SPECULAR_LIGHT_EN), fog by specular alpha
  towards DP_FOG_CLR, blend factors with destination alpha and ALPHA_BLEND_SAT, Z, the GT-B's
  dither/pack. TEX_PALETTE_INDEX then TEX_PALETTE stores in turn. Not emulated: VQ textures (the
  codebook's layout is undocumented), edge anti-aliasing, the direct (trapezoid) path's W
  registers. `vid_ati_mach64_ragepro.c`: block 1 registers (AGP_BASE/CNTL, scaler coefficients,
  GUI_CNTL, BM_*, planar scaler offsets), GUI master (BM_GUI_TABLE[_CMD] circular buffer,
  kicked by DST_WIDTH/DST_HEIGHT_WIDTH with SRC_CNTL or DP_SET_GUI_ENGINE 27:24 BM enable + op 3;
  BM_ADDR packets, BM_HOSTDATA, run at once on the CPU thread, BUSMASTER_EOL_INT), system bus
  master on BM_SYSTEM_TABLE writes (SYSTEM_TRIGGER: 0/5 to the frame buffer, 1 from it at
  once, 2/3/4 from it when capture buffer 0/1 or the one-shot completes, `mach64_ragepro_capture_event()`
  from vid_ati_aiw.c; 2026-12-09). Command FIFO 192/128/64
  by GUI_CNTL (`mach64_fifo_depth()`; ATI's HAL waits for 128 free in GUI_STAT), FIFO_STAT in
  sixteenths. DP_SET_GUI_ENGINE pitch 0 = USR_DST_PITCH (2F0h) on the Rage Pro. Verified in Win98 SE
  (copy of the "Windows 98 SE 2" disk on the AX59Pro, both cards): inbox "ATI 3D Rage Pro (atir3)"
  4.10.1720, desktop, DxDiag D3D7 cube (textured, bilinear, lit), ATI3DCIF.DLL from the retail
  driver (`rage2c9x.zip`) with test programs for compositing and specular; the AGP card got
  AGP_BASE and 2x. NT4 (copy of the "Windows NT4 - NV3" disk on the P6BAP): ATI's NT miniport from
  `ati-rageiic.zip` (WINNT, ATI.INF via Display Type > Have Disk) runs the PCI card at 1024x768 in 24 and
  16 bpp, and its OpenGL MCD (ATIMCDR3) draws 3D Pipes through the setup engine with Z at 16 bpp (at
  24 bpp OpenGL is software). On the AGP card NT4's miniport does not start on that RTM install: a card
  behind the AGP bridge needs a Service Pack HAL (see the Savage3D's NT4 and AGP note; not yet tried with
  SP6a on the Rage Pro). NT4 needed the 2D engine's packed
  24 bpp mono host expansion (`mach64_blit()`: the miniport hung waiting for idle): a mono host bit is one
  byte of the 3-byte pixel (the host sends each bit three times), and a whole pixel only on the Rage Pro and
  Rage IIC with DP_PIX_WIDTH's DP_HOST_TRIPLE_EN (bit 13), which the NT miniport sets; Windows 3.x's driver
  (WfW 3.11, "16.7M") sends the tripled bits. Windows 2000 SP4 (a copy of the
  "Windows 2000" disk): inbox "ATI Technologies Inc. 3D RAGE PRO PCI" / "3D RAGE PRO AGP 2X" (atidrab.dll,
  atimpab.sys 5.00.2180.0001, chip "GT-C2U2"), 1024x768x24; DxDiag's DirectDraw and Direct3D tests pass
  on both cards: the PCI one on its P/I-P55TVP4, the AGP one on an AOpen AX6BC (440BX; the disk needed
  8086:7111 added to CriticalDeviceDatabase for intelide first: PIIX3 to PIIX4 is otherwise a 0x7B; a VIA
  board needs pciide). AGP texturing works: Win98 SE's atir3 on the AGP card (AX59Pro, VIA MVP3) reports
  "AGP Texture Acceleration: Enabled", sets AGP_BASE/AGP_CNTL and the DxDiag cube reads its textures
  through the GART (TEX_CNTL TEX_SRC_AGP). Win2000's "AGP Support: Not Available" is the inbox
  driver's: atimpab gets the AGP services (8 MB) and reports AGP, but atidrab.dll ORs 3 into the word
  it keeps at PDEV+158h at init and declares the non-local heap in DrvGetDirectDrawInfo only when its
  bit 0 is clear, so it never does (no GART is ever built). ATI's own Win2000 driver (w2k-j5-30-1-b02,
  ati2mpad/ati2drad 5.0.2195.5013) on the AGP card: "AGP Support: Enabled", AGP_BASE/AGP_CNTL set and
  the 440BX's ATTBASE filled (GART built), 1024x768x16, Direct3D and its OpenGL ICD ("RagePRO") run.
  It needed PLL 1Ch/27h bit 3 (an update request) to clear by itself, and CRTC_INT_CNTL bit 31
  (CRTC_VBLANK_BIT2_INT, set at vblank, write 1 to clear, no enable): ati2drad calls a flip done only
  once it is set (DDERR_WASSTILLDRAWING before: full-screen DirectDraw/D3D froze). ATI's Win98
  driver 4.11.2628 (w98rpro4112628en, ati2ddad) works and keeps textures tiled (TEX_CNTL
  TEXTURE_TILING 14, COMPOSITE_TEX_TILING 15; `mach64_rp_tiled()`): micro tiles of 4 rows of 8 bytes
  in Z order, tile x bit 3 XORed with tile y bit 3 (2 KB blocks swap in pairs every other 32 rows)
  -- worked out from 48 textures 3DMark 99 uploaded (565/4444, 16x16 to 256x256, 128x256; debug_cmd
  "dev tiledump prefix" writes each new tiled texture's top map as `<prefix>_NN_WxH_fF.bin`), the XOR
  scoring best of every one-bit XOR by smoothness on all of them; 8/32 bpp unseen, a guess. 3DMark 99's
  HUD and status-screen text then right; CARDTEST D3DCHK: 13 pass, 1 warn (TRILIN), 3 fail (ZFUNC,
  COLORKEY as with atir3, TEXOPS). ATI's
  Win9x/ME driver (wme-j5-30-1-b02, ati2vxae/ati2drae 4.13.1.2655) needed the MPP registers (block 0
  ECh-FBh, the Rage Pro's block 1 C0h-CFh again: MPP_BUSY never set, data reads FFh; `mach64_mpp_*`)
  and the Rage Pro's DDC pins (its BIOS's VBE 4F15h: SCL GP_IO_D, SDA GP_IO_C, not the GT-B's A/B + 4/C;
  it waits for SCL high). Win98 SE's fall back to VGA after ATI2DRAE.DRV's Enable no longer happens (2026-12-25, 4.13.1.2655 and
  the Rage XL's 4.12.2647). A full-screen DOS box under ATI's
  4.11.2628 is garbled: its BitBlt's busy path clears the BUSY bit VDD.VXD set for the switch, so DIBENG paints
  the desktop into the VGA memory (traced, open: `Docs\Markdown\bugfix.md`). Not
  exercised by any guest: the GUI/system bus master. Boards and clocks (2026-12-25): the Rage II+DVD All-in-Wonder's PLL runs from
  28.636 MHz (`AIW_PLL_REF_HZ`; its BIOS divides by 66, the others 14.318 by 33); from the CT on the VGA's clock
  select 0/1 is 25.175/28.322 MHz (`mach64_core_clock()`); the small apertures answer FFh past the memory
  (`mach64_core_past_end()`: the 3D Rage's BIOS sizes the memory there); a 1x1 fill with SRC_CNTL 14:13 = 01 loads
  the SGRAM's colour register and draws nothing (ATI's NT driver); the VGA retrace interrupt is ATI36 bit 5 on the
  GX, CRTC_INT_CNTL on the others. The Rage XL's Win98 driver shows a black DOS box from 720x480 only without ACPI
  (ATI2VXAE's own fault). GR05 bit 6 without AR10 bit 6 under VGA_XCRT_CNT_EN and VGA_ATI_LINEAR is a byte a dot
  (the Rage II+DVD All-in-Wonder BIOS's logo). CR12 is CRTC_V_DISP 7:0 on the Rage II+ too (`mach64_cr12_shared()`):
  that BIOS checks it and otherwise stays in the VESA mode, its text clear landing in the registers at BFC00h. The All-in-Wonders' S-Video socket is the Bt829's MUX1 whatever its
  COMP bit says (ATI-TV 5.2's VfW driver leaves it clear). debug_cmd "dev" dumps the bus master,
  2D, timing and setup state; "dev tris N" logs the next N triangles, "dev wlog N" the next N GUI
  register writes, "dev alog N" the next N register byte accesses (any card of the family) with CS:EIP.
  debug_cmd `bps sel:off [n]` breaks at a selector:offset (sel 0: any protected-mode CS above 64 KB); `m=<hex>`
  after n fires only where the code bytes there are those (a Windows module's function whatever its selector;
  leave relocated bytes out of the match).
  `bp <addr> [n] spin` also parks the processor there (EB FE written over the instruction) for reading memory
  and page tables at that point; `unspin` puts the bytes back. `bp <addr> [n] str` logs the string its first
  stack argument points to (a bp on OutputDebugStringA logs a program's debug messages) and goes on.
  GPU lane (2026-12-04, branch `vk-mach64`): option "Draw 3D on the host GPU (Vulkan)" (`gpu_raster`, off; or
  `MACH64_GPU=1`) on the Rage Pro family (AGP, PCI, XL, LT Pro, on-board). The setup engine's triangles are walked
  and timed on the CPU as before; their state and rows go into a batch that a Vulkan compute kernel
  (`vid_ati_mach64_3d_gpu.comp`, SPIR-V via `scripts/regen-mach64-gpu-spv.sh` into `mach64_3d_gpu_spv.h`) shades,
  one invocation per pixel walking its row's rows in draw order -- `mach64_rp_pixel` and the opaque span loop of
  `mach64_rp_draw_spans_k` ported, its 4-pixel groups and scalar tail rounded as the CPU does. The kernel uses
  doubles (`mach64_vk_desc_t.need_float64`, `vid_ati_mach64_vk.c`, its own copy of the plumbing: shaderFloat64 enabled, no lane without it), `precise`, and a correctly
  rounded divide; `vid_ati_mach64_3d.c` is built with `-ffp-contract=off`. The GPU keeps a mirror of VRAM: a batch
  uploads the pages it reads or writes that differ from a shadow copy, and its rows come back when something needs
  them: an aperture access meeting its bytes (`mach64_gpu_touch()` in the banked, linear and big-endian handlers),
  2D, trapezoids/lines, the scaler, the IDCT, bus master (`mach64_gpu_sync()`), every vertical blank. On the CPU,
  with the reason logged once (and counted at close): AGP, VQ and YUV textures, destinations other than
  1555/565/8888, error diffusion, rows past VRAM, a Z pitch narrower than the rows, a triangle reading its own
  destination or Z; after a failed submit everything. The 3D Rage / Rage II trapezoid engine has no lane.
  `MACH64_3D_VERIFY=1` shades each batch on the GPU, draws it again serially on the CPU from the same memory,
  compares byte for byte ("Rage Pro 3D verify (GPU)" lines) and keeps the CPU's. Report:
  `Reports\Vulkan ports\mach64.md`.
- Mixer volume steps (2026-12-08, branch `wss-volume`; `Reports\WSS codec volume steps 2026-12-08.md`):
  upstream's dB-to-gain tables were power (dB / 10), so every step was doubled; the WSS codecs (AD1848 family,
  CS423x, OPTi/YMF7xx/AZT front ends, the GUS's CS4231), ESS master 60h/62h (0.75 dB a unit, 63 = 0 dB) and record
  level, PAS16 bass/treble (boosts had cut) and the TEA6330T now use amplitude (dB / 20). Added: CS4235 master
  I27/I29 and DAC2 I18/I19 with FM mute and X19, CS4236B master X14/X15, loopback I13 on every WSS codec, mic to
  output X2/X3 (+20 dB boost). The CS423x's FM renders on whichever side owns the synth (it read the SB side's
  music clock, reset to 0 while WSS owned FM: silent). Mono input I26 is not emulated (it would gate the PC
  speaker). Crystal's Win9x driver (CWDAUDIX.VXD) writes the CS4235 master through the Control device's indirect
  index 1Bh/1Dh (CTRLbase+3/+4), not the codec: on CS4235/39 those two indices are I27/I29 (`ctrl_master`, branch
  `crystal-master`). CS4235/36B record path: the mic goes into the ADC through `cs423x_mic_gain()` (X2/X3 gain,
  +20 dB MBST, CS4235 11111 = mute), LMIM/RMIM per channel and the LIS/RIS summer (X4/X5 bits 6:5).
  ESS AudioDrive 4-bit mixer inputs (branch `es1869-level`): `ess_4bit_gain()`, the data sheets' dual slope (0 =
  mute, +3 dB a step to 8, +1.5 dB a step to 15; dB at 15 per input: Audio 1 +1.5, Audio 2 / 32h 0, FM and mic
  +10.5, CD/AuxB/line +3), not 2 dB steps; ES1788+ master resets to 36h (-6.75 dB). The ES1788+ master is computed
  (`ess_6bit_gain()`): the old table was filled after the mixer reset, so those cards were silent until the first
  mixer write. At equal dB the ES1869 and the SB16 give the same level;
  Creative's SB16/AWE mixers reset to -14 dB, line and CD to -62 dB (since 2026-12-24, 86Box PR 10234).
- Audio input (2026-11-01): every sound device whose real hardware could record takes the host's input
  (`sound_in_add_handler()`, host capture opened by `sound_in_start_input()` -- only while recording where
  the card allows -- and `DEVICE_AUDIO_IN` on the device, or on a board's internal sound device, else
  Settings greys out "Enable audio input"). automation `audio tone <hz> [<dBFS>]` puts a sine in place of
  the host's input, for tests without a microphone. Recording cards resample the host's frames to their
  ADC rate with 40 ms in hand (the AudioPCI's scheme, aabb193fc). Added on top of upstream's cards:
  ES137x record channel; CMI8338/8738 native ADC channels (CHADC; counts are sample frames, which also
  fixed 8-bit/mono playback running 2-4x past its buffer); ESS Solo-1 Audio 1 record through its DDMA
  controller (bytes land one past the DDMA address, as ESS's driver and Linux read them) and its legacy
  DSP; VIA 686 AC'97 record SGD (codec 32h is VRA's; codecs without a rate range take 8-48 kHz) and the
  686's/CS423x's SB Pro core; AdLib Gold and Tandy Sensation YMZ263B (MMA) record, shared in
  `snd_ymz263b.c` (the Gold's control registers 13h/14h now hold IRQ/DMA as the SDK reads them); IBM PS/1
  Audio Card ADC (its FIFO timer runs reload + 1 us, as documented); Covox Voice Master Key (a read of the
  DAC port returns the last conversion and starts the next). No ADC on the real Covox Sound Master or Sound
  Master Plus, nor on the GUS ACE, AdLib, CMS, IMFC, SSI-2001 and the other DAC/FM-only cards. Verified
  with tones recorded and played back: CMI (Win98 SE VxD, Win2000 WDM), Solo-1 (Win2000 inbox, ESS's
  Win98 driver: its WAVs were spliced every 62 ms because the chipset's DDMA stand-in slave answered at the
  Solo-1's DDMA base too, ANDing its count reads with the base count; `ddma_claim_slave()` keeps it off a
  device's own slave), VIA (Win98 SE VxD
  at 48 kHz, Win2000 WDM 5.12, VRA rates from DOS), AdLib Gold (SDK RECORD.EXE, GSS.DRV), Sensation
  (TANDYMMA.DRV), PS/1 and Covox from DOS. IBM's Win 3.1 PS/1 driver cannot record on any hardware: PS1.DLL
  reads the ADC only in an IRQ 7 handler (offset 490h) whose install/unmask routines (349h/38Ch) nothing
  calls (no near call, no relocation), so IRQ 7 stays masked and Sound Recorder sits at 0.00 s; IBM's
  README lists every record format as "NO" and PS1.INI ships `[WAVEIN] CHANNELS=0`. A write to the PS/1's
  FIFO reload (203h) no longer restarts the running timer (the driver rewrites it faster than it
  overflows: the FIFO never drained). A write of 0 there stops the timer and empties the FIFO (not
  documented; inferred): after the exit chime the DLL pauses the stream from its timer callback (203h = 0
  at 92Ch, pause flag set by request 40h/999 at 177Fh) with ~1 KB still queued, and its close (0DFCh)
  then waits for FIFO Empty before restarting anything -- Windows hung at Exit Windows; the POST writes 0
  then 32 bytes and fails if the FIFO reads empty, so it is the write that empties it, not the stopped
  timer. The chime's last ~0.1 s is cut, as the driver's pause implies. MMA playback (AdLib Gold
  and Sensation, decoder `mma_play_decode()` in `snd_ymz263b.c`): format 0 (8-bit) is signed on the
  AdLib Gold and offset binary on the Sensation (`mma_rec_t.offset8`: Tandy's driver sends 8-bit WAV
  data as it is, the Gold's sends 00h as silence); format 1 is decoded; the FIFO flag level is
  (7 - level) * 16 for playback too (SDTK) and the flag is a latch only a status read clears (cleared
  on refill, IRQ 5 could fall before the CPU took it and TANDYMMA.DRV waited for ever); DMA refills the
  FIFO while it has room and an empty FIFO no longer stops the channel. The Sensation's MB87077 mixer
  resets every channel to 0 dB, enabled (code 3Fh; gains 10^(dB/20)) -- Tandy's driver only reads a
  volume back to unmute it, so the old muted, code-0 reset left wave at -63 dB. CMI8x38: the playback
  fragment interrupt comes from the codec side, as frames leave the FIFO (`cmi8x38_codec_frames()`),
  not when the bus master fetches a fragment's end a FIFO earlier (the VxD then refilled the half just
  begun: clicks); 84h-87h/8Ch-8Fh read frames left - 1 at the bus master and codec. VIA SGD: a block's count is in bytes and need not be
  a multiple of 4 (the last transfer moves only what is left; whole dwords lost 1-3 samples per block at
  44.1 kHz mono/8-bit under Win2000). VRA under Windows: VIA's Win98 VxD 1.03 never sets VRA (48 kHz,
  converts itself, exact); WDM 5.12 sets it only on a codec with VRA (not the VA-503A's WM9701A) and
  then records 8/11.025/22.05/44.1/48 kHz exact; other rates (and all but 44.1/48 on the WM9701A) go
  through kmixer from 48 kHz and come out at the nearest 300 Hz -- guest-side, not the emulator.
- Emulated line/CD inputs recorded (2026-12-09, branch `linein`): what the TV cards send to the line or CD
  input (`vid_tvmod.c`, FlyVideo 3000 `vid_saa7134.c`, All-in-Wonders, Bt848 boards, MGA RRG) and the CD-ROM
  drives' audio reach the sound cards' ADCs, not only their playback. Each producer gets a slot
  (`sound_ain_add(owner, rate)`, `sound_ain_write(ain, SOUND_AIN_LINE/CD, l, r)` per frame before the card's
  playback filter, `sound_ain_commit()` per block, `sound_ain_remove()` in close; slot 0 is the CD thread's,
  pre-filter): a lock-free float ring per slot, pulled and resampled by `sound_in_poll` to the input rate, so
  the ADC sees one block of emulated time per poll (host input through a FIFO to fit) and a stopped or muted
  producer reads as silence; a slot with no writes for 200 ms stops driving. The host's input stays the
  microphone, and the line input too while no emulated device drives it. Cards that mix their own inputs
  register with `sound_in_add_handler_ex(..., SOUND_IN_OWN_INPUTS)` and read `sound_in_get_ain()`: SB16/AWE
  (3Dh/3Eh switches incl. CD, emulated sources through Line 38h/39h and CD 36h/37h, then input gain), SB Pro
  (0Ch: mic/CD/line), ESS (1Ch: mic/CD/line/record mix), WSS/AD1848 and CS423x (LSS, the board's line/CD
  pins via `ad1848_record_ain()`, CS423x MODE 3 input mixer I18/I19), AC'97 (ES1371, VIA, ICH:
  `ac97_codec_record_select()` on 1Ah while an emulated input is live). Other cards get host + emulated line
  summed (none of the sound cards since `linein2`, below). Muting the host (`sound_muted`) does not touch it. Verified (Win98 SE, SB16 PnP, Voodoo3 3500 TV,
  Sound Recorder WAVs read back): Line-In records the TV's 440 Hz at -20 dBFS (source -24, Line -2 dB, gain
  x2), the host tone stays off Line-In and records as Mic exactly as on master, playback level identical.
  AC'97 cards share `ac97_codec_record_frame()`: 1Ah select, Mic = mono host with the 0Eh 20 dB boost,
  stereo/mono mix = Line, CD and Mic at their volumes plus PCM, gain 1Ch, PR0 silent. The rings carry
  `AC97_IN_*` (host, line, CD). ES1370: AK4531 12h/13h switches (bit 4/3 line L/R, 2/1 CD, 0 mic) and 18h, each
  input at its own volume (Line 08h/09h, CD 06h/07h, Mic 0Eh + 19h's +30 dB): verified with Ensoniq's Win9x
  driver (1998 AudioPCI CD, EAPCI.VXD; Win98 SE has none for the ES1370), whose "Auxiliary" is the line jack.
  `BEIGE_AC97_LOG=1` logs its AK4531 writes too.
  ES1869/ES1887 1Ch follows its register table (05h = record mixer 68h/6Eh/6Ah, which Win98's driver
  uses; 07h/03h = the playback mix). The CS423x line jack is on AUX1 (Crystal's "Line In"). OPTi,
  Aztech and YMF7xx use the WSS LSS path. Guest results: ES1370, ES1371, ES1869 and CS4236B PASS; SB16 CD recording 660 Hz at the
  expected -20 dBFS. `BEIGE_AC97_LOG=1` logs every guest AC'97 codec register read and write (beige.log). The
  Recording master slider that VIA's 1999 WDM driver (VIAUDIO.SYS 4.10.01.3103) leaves greyed is the driver's:
  its topology has only a mute after the record mux (per-source volumes are 1Ch); it never reads 1Ch or 00h.
  Upstream's own line-in PRs (86Box 9386/9401/9403/9387/9395/9409) are on the skip list; ideas only.
  Follow-ups (2026-12-10, branch `linein2`): no card is summed any more. CMI8x38 (3Dh/3Eh, line/CD through
  38h-39h/36h-37h, 6-value ring), Solo-1 (1Ch incl. AuxA = CD; record mixer 6Ah, master-volume inputs 38h),
  AD1816 (I20 010 = CD; since 2026-12-10, branch `ad1816w`, as its data sheet has it: 001 the output mix -- DAC after I4, FM
  after I5 through a ring at the capture rate, line/CD/mic at their gains and mutes, before the master --, 101 right the mono
  mix, 110 PHONE_IN silent, the mic with I19's M20 +20 dB into the ADC too), PAS16 (input mixer: MVA508 bank 1 32h/52h, 33h/53h bit 5 -- a channel written to the output mixer leaves it, as
  Media Vision's Win9x driver deselects; `BEIGE_PAS16_LOG=1` logs the MVA508 writes; LMC835 bit 6), Mozart and
  SoundScape (LSS 00 line, 01 AUX1 = CD), Vortex2 (Line In 4 = the emulated line) all own their inputs.
  CMI8330: one record mux for both engines -- the enhanced I16 switches (C-Media's Win9x driver selects
  there, records through the SB16 DSP and leaves 3Dh/3Eh at 55h/2Bh) with gains I19h/I1Ah, via the
  `sb_t.record_mux` hook in the SB16 record path; MODE2 (I12 bit 6) is write-only, so a debugger that
  rewrites I12 must leave it set or the driver's later I16-I1Ah writes are lost. CS5530 bus master 1 now
  captures the codec ADC (`ac97_codec_record_frame`): Cyrix's Win9x XpressAUDIO driver (VSA's SB16 emulation, P5GX-M)
  records Line/Mic/CD through it, VSA writing 1Ah per source and 1Ch from the Recording slider (2026-12-10). ES1370 (traced from Ensoniq's
  driver): Synthesizer 12h/13h 40h/20h = DAC1 via 04h/05h, Wave Record 14h/15h 04h = DAC2 via 02h/03h; Modem
  (14h/15h 01h, mono 0Ch) and TV Tuner (14h 10h/15h 08h, AuxA 0Ah/0Bh) have nothing cabled in Beige.
  Guest-verified (Win98 SE, Voodoo3 3500 TV, PT): CMI8738, Solo-1, CMI8330 Line/Mic/CD each alone; 2026-12-10 (branch
  `rectest`, `Reports\Recording - card tests 2026-12-10.md`) also Vortex2, PAS16, Mozart, AD1816 (from DOS; under Win98 SE with Analog Devices' own Win95 driver 15_16W95 since 2026-12-10: install, wave, OPL MIDI, mixer, every record source),
  CS5530 and the ES1370's Synthesizer/Wave Record routes; the SoundScape's codec from DOS (Line, AUX1 = CD, mic, gains, playback). The SoundScape loads without its 2 MB sample ROM `ensoniq.2m` (socket FFh, logged; branch `sscape`), but Ensoniq's drivers then cannot start: their loader SCOPE.COD picks SNDSCAPE.CO<n> by the ROM's ID byte (12h). With the S-2000 ROM (86Box/roms `sound/ensoniq/soundscape/ensoniq.2m`, MD5 bd34e5abe3e4dd028194b902e811b8fb, ID FDh = CO0) Ensoniq's Win95 driver 4.00.38b loads and passes wave playback, MIDI wavetable and Sound Recorder takes from each "Recording Input Source": "CD/Aux" = LSS 01, "Mic/Line" = LSS 10, "Mixed Input" = LSS 00 (the line input here).
- Icon (2026-10-31): a beige case with a slab-serif B, a drive slot and a power LED whose colour is the
  build kind (green release, yellow beta, red alpha/dev, gray branch). `tools/make-icons.py` (Pillow +
  resvg-py) draws it and writes every copy -- the Windows .ico files, macOS .icns, Linux PNGs and the VM
  wizard's images; change the drawing there, never the outputs by hand.
- Advanced Storage Concepts ASC-88 (2026-11-25, `src/scsi/scsi_asc88.c`, `asc88`, 8-bit ISA): NCR 5380, BIOS
  SCSIBIOS 4.0N (`roms/scsi/ncr5380/asc88_bios_v4.0n.bin`) in a 16 KB window with 2 KB SRAM, the 5380 at 3FF0h and a
  latch at 3FF8h bit-banging a 93C06 EEPROM (settings; `nvr\asc88_<seg>.nvr`) and routing IRQ 2/3/5 and DMA 1/3;
  data by 8237 DMA (a receive stopped by terminal count holds the next byte and ACK until DMA MODE goes off); loss
  of BSY with Monitor Busy interrupts. The BIOS uses only a disk with its parameter block in LBA 0 (ASC_MODE's F5,
  `Work-Rigs\asc88\asc88prep.py`) and is drive 80h alone; test it on an XT (GLaBIOS: rig `Work-Rigs\asc88\asc88-xt`).
  Its lost DOS utilities, rewritten: `tools/asc88-utils/` (ASC_MODE, SCSITEST + SCSI.HLP, SCSI_MAP; Open Watcom).
  Everything: `Reports\ASC-88 SCSI host adapter.md`.
- libaaruformat built in (2026-12-10, branch `aaru-static`): Aaru images (`.aaruf`, `.aaruformat`, `.aif`) no
  longer need `libaaruformat.dll`. CMake option `AARU_STATIC` (on by default on Windows) builds the vendored
  copy in `src/cdrom/libaaruformat/` (aaru-dps/libaaruformat f092a0a6, trimmed; `src/cdrom/VENDORED-libaaruformat.md`
  says what was kept, Beige's changes and how to update) and links it as one relocatable object,
  `aaruformat_beige.o`. In that object every global symbol but the `aaruf_*` functions is renamed `aaru_beige_*`
  (`src/cdrom/aaru_hide_symbols.cmake`): the library bundles its own FLAC and LZMA SDK, and Beige links
  libsndfile's FLAC and libchdr's LZMA SDK. Making them local is not enough: MinGW's `.refptr.*` stubs are COMDAT,
  and a local copy still won the selection and left libsndfile's FLAC references unresolved. zstd is the
  program's own (`AARU_SYSTEM_ZSTD`). `cdrom_aaru.c` calls the functions directly under `USE_AARU_STATIC`, and
  otherwise loads the DLL as before. Before this, a CUE/BIN that Beige's own loader rejected fell through to the
  Aaru reader and reported the missing DLL; now it reports "Unable to load CD-ROM image". Verified in MS-DOS
  (MSCDEX, rig `Work-Rigs\aaru-static\aaru-dos`): the library's test images cdmode1/cdmode2, in both the current
  and the v1 format, list and read; the AWE64 CUE/BIN still mounts.
- Removed devices (2026-10-31): the Savage Quest HASP dongle (LPT), the Novell NetWare 2.x Key
  Card, the Beige Unit Tester and the ISABugger -- code, options and config keys (`load_other_peripherals()`
  drops `bugger_enabled`, `unittester_enabled`, `novell_keycard_enabled`).
- ACPI power button, sleep and GPEs (`src/acpi.c`, 2026-11-01): a press sets PWRBTN_STS and raises SCI,
  or SMI# while SCI_EN is clear, through each chip's own SMI enables (`acpi_legacy_pending()`; the M7101's
  via `acpi_set_event_hook()` in `ali1543.c`); a BIOS in legacy mode (DOS, APM) handles it, the P3V4X's
  powering off. Held 4 s (automation `quit soft hold`) it is the override: soft off, Beige exits (not
  where the chip has it turned off). SLP_EN with an S1/S3 type no longer pauses: the machine sleeps
  (`acpi_sleeping`; `pc_run()` calls `acpi_sleep_run()`, timers without the CPU) and the automation
  socket and debug_cmd keep working; the power button, an RTC alarm with RTC_EN or an enabled GPE wakes
  it, setting WAK_STS, with the CPU/PCI resets of its `suspend_types[]` entry done on the way out.
  2026-12-02 (upstream PR 9056; on runctl since 2026-12-07): with `pause_on_sleep` (`[General]`, default 1)
  the emulator pauses once the machine sleeps (`RUN_PAUSE_SLEEP`, from the end of that block), unless an RTC alarm is armed (RTC_EN + the alarm interrupt: then it sleeps
  with the timers as above); resuming (UI, automation `wake`, debug_cmd `acpi resume`) is the wake
  event, and the power button or an enabled GPE event (`acpi gpe`) unpauses and wakes it. Guests arm
  GPEs routinely (Linux: the PIIX4's USB and GPI enables), so they do not keep it running. A `step`
  while paused waits for ever, as before. Verified with Tiny Core (`echo standby`) on the SE440BX-2. GPE
  sources (`acpi_gpe_event()`: ring, USB resume, lid, thermal, GPI/PME) on the PIIX4, VIA and M7101 (and
  the SiS 5595's ring); a COM port's RI and a remote wakeup on the board's own USB ports drive them. The
  AX6BC's and P3V4X's DSDTs have a PNP0C0C power button device but use the fixed button (FADT
  PWR_BUTTON clear), notifying PWRB only from `_WAK`: no GPE carries the press. Automation `wake`
  (a sleeping or paused machine), `acpi state|press|hold|wake|gpe <source>`, `status` `sleep`;
  debug_cmd `acpi ...` (also `acpi resume`, read while paused too). The 596B takes SLP_TYP 3 (the
  P3V4X's S1) as Power On Suspend. Verified in the Debian 12 installer on the AX6BC and P3V4X rigs.
  2026-11-12: a dual board whose ACPI BIOS gives no MADT (the S2DGE's AMIBIOS 1.0 with "ACPI Aware O/S" on:
  RSDT -> FACP only; its BIOS 1.6 has no ACPI at all) gets one made from the MP table at the I/O APIC's POST
  trigger (`apic_platform_acpi_post()`, two or more processors only): processors, I/O APICs, ISA overrides,
  the SCI level/active high, NMIs, in unused E0000h-FFFFFh shadow RAM, added to the RSDT (moved with the RSDP
  if it has no room); duplicate DSDT Processor IDs are renumbered. Linux then runs SMP in ACPI mode there
  (before: "No APIC-table, disabling MPS", one CPU). Automation/debug_cmd `acpi tables` decodes a BIOS's tables
  into the log (any machine). The PIIX4/ICH2 RTC's register D date alarm (bits 5:0) is modelled. A datasheet
  review of every chip fixed GBL_RLS/BIOS_STS SMIs (ALi, SiS, SMC never fired), VIA's Global Control read,
  the SMC block and others; open items in `Reports\ACPI work 2026-11-12.md`.
  Later the same day: `acpi.c` knows no machine. A board's wiring of the general-purpose pins (GPI defaults,
  GPO writes that reset the machine or switch onboard parts) is in `src/machine/machine_acpi.c`, called
  through `acpi_board_hooks` (set in `machine_init_ex()`; NULL in tests). `tests/acpi` (build-tests,
  `acpi_tests`) includes `acpi.c` with fakes and the real timers. The ICH2's TCO timer runs (TIMEOUT SMI#,
  second time-out reboot unless NO_REBOOT). A BIOS's own MADT that lists fewer processors than the MP table
  (`BEIGE_SMP_ANY_MACHINE`) is copied with the missing Local APICs and the MP table's I/O APIC IDs.
  MADT processors without a DSDT Processor object get one in an SSDT of Beige's (`Scope (\_PR)`, `BCPn`).
  `cpu_stpclk`/`cpu_throttle_*` are `atomic_int` (cpu.h; hidden from C++).
  2026-11-13: a bus master's request (`acpi_bus_master_request()`, from `dma_bm_read/write()` and the 8237's
  memory accesses) sets BM_STS on every chip but the SMC, ends C3 with BM_RLD and is an SMI# with the
  PIIX4's BM_TRP_EN; ARB_DIS stays stored only. Waking from S3 (SUS_NVR) also resets the ISA/LPC devices
  but the RTC (`device_reset_all_but()`). S3 verified under Linux on the CUSL2-C (setup's Suspend-to-RAM
  Capability on; power button and RTC wake); the W83977/W83627HF UART power-down bits are CR22 4/5 (the
  handler read 2/3, so a CR22 write took COM1 off). `Reports\ACPI gaps and S3 2026-11-13.md`.
  2026-11-14: VIA 596B/686: undecoded offsets from 40h up read 0 and ignore writes (the common code's 3Fh mask
  made them PM1_CNT again: the CUV4X-LS's S3 resume wrote FFFFh to 45h = SLP_EN with type 7, soft off); SLP_TYP 3
  (reserved there; Award's DSDTs use it, the P3V4X's _S1_, the CUV4X-LS's _S1_/_S3_) waits 20 us for the BIOS's
  trap SMI, whose handler writes the real type, and is Power On Suspend only without one. S3 verified on the CUBX
  (PIIX4E) and on the CUV4X-LS (686B): the VIA wake clears INSMI (the BIOS sleeps inside its trap handler;
  kept, it held the SMBASE-relocation SMI after the wake), and the 693A/694X have their own 63h SMI mapping
  table (mode 2 = SMM code DRAM, data PCI: the resume handler runs the VGA BIOS in SMM). The CUV4X-LS sets the processor's VID on its
  AS99127F (its POST stopped at "Hardware Monitor found an error"). The FDC's DSR software reset is self-clearing
  (82077AA 2.1.5): every write with bit 7 resets (Linux's floppy driver timed out after every S3 resume).
  `Reports\Open items fixes 2026-11-14.md`.
  2026-12-11 (branch `vp6-smm`): on the VIA chips a P_LVL2/P_LVL3 read while the SMI lock holds SMI# low (SMIIG
  and INSMI set: inside the SMI handler) stops nothing (`acpi_enter_cx()`): SMI# is a break event, so STPCLK# is
  negated at once. The ABIT VP6's Award BIOS (YT) saves PM 00h-4Fh with byte reads in its ACPI-enable handler
  (SMI_CMD A1h), and ArcaOS's ACPI.PSD writes A1h with the 8259 masked: no break event ever came and the machine
  stopped in SMM for good, with one processor or two (CPU 0 in C2 at A800:1110; CPU 1 at B000:801A-8031 polling
  SMBus port 5004h for CPU 0's release byte AAh -- the BIOS's mailbox between the processors). ArcaOS 5.0's
  installer now reaches its Welcome page on the VP6 with one and two processors. `tests/acpi` (test_via_cx_in_smi).
  `Reports\ArcaOS SMP stall on Apple Silicon - arm64 review 2026-12-10.md`, last section.
  Guests (2026-11-12, rigs in `Work-Rigs\acpi-os`): the PIIX4's IRQ9OUT# (the SCI in APIC
  mode, level) reaches the I/O APIC input a board names with `piix4_set_irq9out()` -- INTIN20 on the P2B-D/DS,
  P6DBE, P6DGU and Tiger 100, as their MADTs say (without it Windows 2000 Setup hung at "Installing Devices",
  and the power button's SCI never arrived). APMC (B2h) raises SMI# only
  with APMC_EN *and* function 3's IOSE (PIIX4 specification update, clarification 8 -- not the datasheet).
  The PIIX4's first SMI# after reset needs no EOS (`ich_smi_free`, as the ICH2 documents): Award's 1999-2000
  BIOSes (BP6 NJ-RU, 6BXD F1-F4b) write APMC with EOS clear for POST's SMBASE-relocation SMI, then set EOS
  for a second SMI their real handler takes; with the first held, EOS stayed clear and every later SMI was
  held -- including the device 13 I/O trap (DEVRESG 4040h, DEVCTL bit 25) through which those BIOSes emulate
  PM1a_CNT at 4040h (older ones: 4004h), so Windows never entered ACPI mode.
  Windows 2000 SP4 with the ACPI multiprocessor HAL (Setup's own choice on the P2B-D; the Source Images disk
  converted with `Driver ISOs\acpihal-w2k.iso` + `tools/smp/sector-patch.py`) runs both CPUs and shuts down to
  S5 from the power button on the P2B-D/DS, 6BXD (2.6c and F3), P6DBE, P6DGU, Tiger 100, BP6 (RU), CUV4X-D,
  VP6, MS-6321 and S2DGE; ArcaOS 5.0's installer runs SMP once its `/MAXCPU=1` is removed; Linux 6.6 SMP from
  the MADT. ACPI is a setup choice on the AMI boards (P6DBE/P6DGU: Power Management Mode Disabled -- the
  manual's "APM mode must be disabled" -- with Chipset > ACPI Control Register Enabled; Tiger 100: Power
  Management > ACPI Aware O/S Yes, plus the same chipset item) and on the BP6 (Power Management > ACPI
  function); their default CMOS builds no tables. The BP6's "CPU is unworkable or has been changed" (F1) is
  its BIOS's own check: SoftMenu II defaults to 300(66), which only a Celeron 300A matches; set CPU Operating
  Speed to the processor's (400(66) for a Celeron 400) and POST is clean. Its clock generator (SMBus 69h, 6
  bytes: FS3:0 in byte 0 bits 7:4, FS4 bit 2, bit 3 software select; table in the ACPI report, section 13)
  is not modelled: a Celeron's multiplier is locked and Beige has only 66 MHz Celerons, so no bus clock
  could move it (the BP6 takes no Coppermine). The 6BXD's 1.04/1.07 have no ACPI.
  The CUV4X-D's BIOS checks VCORE2 (AS99127F in1) against CPU2's VID on the 686B's
  GPI16-20 (`machine_acpi.c`). The VP6's processor clock follows SoftMenu: 0D90h is only the multiplier pins'
  code (ignored by Socket 370 parts); the bus clock is its SMBus clock generator's (`ICS9xxx_ABIT_VP6`: the
  ICS9250-18's FS table -- the manual's 16 external clocks -- in an 8-byte part), whose `ics9xxx_set_bus_hook()`
  switches to the family's entry at the new clock and the same multiplier with `cpu_speed_switch()` (speed
  state only; `cpu_dynamic_switch()`'s `cpu_set()` resets the APICs and hung POST). No entry (e.g. 66 MHz for a
  6x part): the speed stays and the BIOS reports "CPU is unworkable or has been changed", as a real board
  after a CMOS clear (SoftMenu defaults to 333(66)).
- Two processors (2026-11-04, `src/cpu/cpu_smp.c`): boards with `MACHINE_DUAL` (the P/I-P65UP5 with
  each CPU card, Dual Fortress, S2DGE, 54TDP, P54NP4D, AIR P6KDI, D823, TD-3) run two Intel P54C/P55C/P6 processors with `[Machine]
  cpu_count = 2` (Settings > Machine > Processors; recompiler on). Both run in turns on the emulation
  thread: each processor's state is a context swapped into the globals between 5 us turns
  (`exec386_dynarec_turn()` / `exec386_dynarec_ap_turns()`); the BSP's turn moves time, an AP's runs
  in the same stretch with time frozen (`cpu_smp_ap_turn`: no timer movement; only its own TSC moves, below). Each processor has
  its own TLB tables (MTTCG phase 2, `mem_tlb_t` in `mem.c`): `readlookup2`, `writelookup2` and
  `page_lookup` are macros onto pointers in `cpu_state` (so no local or member may be called that), the
  rings static to `mem.c` behind `mem_tlb`; an AP's tables are allocated when it first runs. A switch
  points them at the incoming processor's (`mem_tlb_select()`), emptied first if `mem_tlb_gen` moved
  since it last ran (every flush, `mem_flush_write_page()` and `resetreadlookup()` bump it; filling
  entries does not). A new invalidation path in `mem.c` must bump it too, and one that must reach
  every processor at once (as `resetreadlookup()` and `mem_reset()` do) walks `mem_tlbs[]`. Generated
  code never holds a table's address: the backends load the pointer from `cpu_state` (x86-64
  `MOV64_REG_TABLE_INDEX`/`MOV64_REG_ABS`, arm64 `tlb_table()`), and a link slot keeps its
  `readlookup2` entry as an offset (`xlat`). Two locks (MTTCG phase 3, `cpu_lock.h`/`cpu_lock.c`):
  the big lock (BQL) for everything that is not a processor, and the code lock for the recompiler's
  blocks. A processor's turn runs guest code without the BQL (`exec386_dynarec_turn_unlocked()`; the
  emulation thread holds it everywhere else, from `pc_run()`); `inb`..`outl`, the CPU and physical
  access functions of `mem.c`, `cpu_RDMSR/WRMSR`, `enter/leave_smm`, `picint_common/steered` and the
  loop's machine-wide steps (timers, `update_tsc()`'s timer run, interrupt acknowledge, SMI,
  STPCLK, resets) take it. The block dispatcher (`exec386_dynarec_dyn()`) holds the code lock for
  the lookup and a compile, let go while the block runs; compiling runs instructions that do I/O, so
  the order is always the code lock, then the BQL. Both are recursive TLS counts, really taken only
  with two or more processors (`cpu_lock_active`; `BEIGE_NO_CPU_LOCKS=1` keeps them off, for
  measurements). `BQL_ASSERT()`/`CODEGEN_LOCK_ASSERT()` at the timer, PIC, APIC, memory-map and block
  entry points log a "CPU lock:" line, once per site, when a turn reaches them without the lock: a
  new device entry point that CPU code calls directly takes `BQL_SCOPE()`. Per-processor state the compiled code reaches lives in `cpu_state` (MTTCG
  phase 1): `cpu_events` (whole: the arm64 link routine loads it as two pairs of words), `cpu_cur_status`,
  `oldcs`, `oldcpl`, `nmi`, `nmi_enable`, `cpu_fetch_device`, `cpu_lapic_irr_link_mask`, `get_phys_virt`/`get_phys_phys`
  (get_phys()'s cache) as macros onto `cpu_state._*` (so no local or member may be called that), and `cpu_state._cycles_old`/`_tsc_old` named in
  full (opcode handlers have locals `cycles_old`). The machine's settings `cpu_force_interpreter`/`cpu_override_dynarec` are not per
  processor: they live in the global `cpu_settings` (one 64-bit word the link routines test), and
  `cpu_events` keeps two zero spare words in their place. The UI reaches Force interpretation through
  `cpu_get/toggle_force_interpreter()`. The x86-64 backend reaches `cpu_state` alone through RBP (`x86_state_disp()`, fatal for anything else) and the executable's other globals RIP-relative (`emit_global()` in `codegen_backend_x86-64_ops_helpers.h`): the code memory is allocated within 2 GB of the image (`codegen_mmap_near()`, logged as "Recompiled code memory at ..."); if that fails, or with `BEIGE_CODEGEN_FAR=1`, globals go through R9/R10 saved around the access (`emit_far()`). Block linking stays on with two processors (on arm64 hosts
  too since 2026-12-11; off there before): the link
  routine tests the running processor's IRR bit (`cpu_lapic_irr_link_mask`, set at each switch), and
  an AP's own TSC (`pc_tsc_own`) moves with its cycles in every mode (`update_tsc()`, the dispatch loop,
  the links), a turn starting it from the machine's only if that is further on (2026-12-10: before, in turns
  it moved only through the x86-64 link routine, so without links -- arm64, Force interpretation -- an AP's
  RDTSC stood still for a whole turn, and with links it stepped back by the turn's overrun at each turn;
  `Reports\ArcaOS SMP stall on Apple Silicon - arm64 review 2026-12-10.md`). Test switches:
  `BEIGE_NO_LINK_SMP=1` turns links off with two processors, `BEIGE_NO_LINK=1` with any number. arm64
  (2026-12-11): its link routine reads the running processor's TSC and timer target through `pc_tscp`/
  `pc_timer_targetp` and tests its IRR bit (`cpu_lapic_irr_link_mask`), as x86-64's two-processor routine;
  before, it read `tsc`/`timer_target` and IRR bit 0 and so linking was off there with two processors (the
  ArcaOS idle loop ran ~3-9x slower). Later the same day (branch `arm-mttcg`, the groundwork for threads on arm64):
  compiled code reaches `cpu_state` only through X29, which the prologue takes from the block's first argument
  (`host_arm64_addr()`: a field's address becomes X29 + offset, an absolute address into another processor's state
  is fatal), the link routine is built twice as on x86-64 (one processor: `tsc`/`timer_target` by ADRP; several:
  through the pointers, a miss while `codegen_mutating`, its set routine a miss while `cpu_atomic_active`;
  `codegen_backend_link_select()`), and CPU_FX works there: block calls go through `cpu_fx_call_target()`, the
  shared routines' calls through a table of targets in data memory that `codegen_backend_fx_update()` rewrites
  (no code patching under macOS's JIT write protection). Item 3, the guest's x86 memory order (branch `arm-tso`,
  2026-12-11; `src/include/beige/mem_tso.h`): arm64 hosts now run processors on host threads too (`cpu_smp_config()`
  clamps only hosts other than x86-64 and arm64). While `cpu_atomic_active` (processors at the same time) every
  guest load is an acquire and every store a release, as FEX maps TSO: the backend builds its load/store and REP
  routines twice at init (plain; ordered: LDAPR where the host has FEAT_LRCPC -- sysctl/getauxval/
  IsProcessorFeaturePresent(45), `BEIGE_ARM64_LDAR=1` forces LDAR --, STLR, an unaligned ea load a plain load +
  DMB ISHLD, REP copies between DMB ISH) and `codegen_backend_link_select()` picks the set at each `codegen_reset()`
  (`cpu_atomic_active` changes only at a hard reset); the interpreter's fast paths (`386_common.h` macros, `eal_r/w`,
  checkio) go through `mem_tso_ld/stN()`, mem.c's slow paths fence after a read / before a write, the physical
  (DMA) entry points and LOCK'd instructions (`cpu_atomic_run()`) and MFENCE fence fully. On x86 hosts all of it
  compiles to plain accesses. Not tested on an arm64 machine yet. No arm64 host here: `tools/arm64-link-bench/run.sh`
  builds the real routines with clang for arm64 and runs them in unicorn (26 cases: BSP, an AP in turns, an AP on
  its own thread with X29 at `cpu_states[1]`, the one-processor routine, `codegen_mutating`; and a real block prologue entered at its start and at `CODEGEN_LINK_ENTRY_OFFSET`). The link entry is past the prologue's `SUB X29, X0, #128` (44 on arm64 since 10245 saves d8-d15, 2026-12-24; it was 28; 2026-12-11, branch `arm-link-entry`): at 24 a linked entry ran it with X0 the exit's slot, X29 pointed into `codegen_link_slots` and the first guest load read a TLB table pointer of 0 -- the arm-tso Mac test build segfaulted at its first linked block. Both prologues now fail with `fatal()` if the offset is wrong. `tools/arm64-link-bench/run-mem.sh` does the same for the load,
  store and REP routines, plain and ordered, under LDAPR and LDAR (84 cases: values through the tables, tracked RAM
  stores and their dirty bits, and the instructions each build uses). An AP's turn also lifts `timer_target` out of
  reach (no timer runs in it; put back from `timer_head` after), or every link missed once the AP's TSC
  passed the next timer. Linux, both CPUs busy, 20 emulated s: 22.6 s wall before, 16.7 s with these two,
  about 14.5 s with the per-CPU TLBs; one CPU 6.3 s. Longer turns (20-100 us) gained little and switches take 4% of host time: the rest is two
  CPUs on one host thread (`Info\MTTCG plan - Beige.md`, threads per CPU, is the next step). RESET/board INIT reset the AP to wait for a STARTUP IPI; INIT and
  STARTUP IPIs reach it through `lapic_delivery.c`; the current local APIC is the running processor;
  an AP takes only its own APIC's interrupts; the 8259 is the BSP's. With two processors the
  BIOS's MP table stays as built. Verified on the P65UP5 C-P6ND with two Pentium Pro 200s: its BIOS
  reports two processors; BeOS R5 runs both (each at about half the one-processor speed); Windows NT
  4.0 (RTM) and 2000 (SP4) boot the MPS multiprocessor HAL and kernel, show two CPUs in Task Manager
  and keep both at 100% under load (NT4: about 385% of real time with both busy). One-processor NT
  installs are converted with `tools/smp/` (`nt-mp-cd.py` for the HAL, kernel and boot.ini,
  `sector-patch.py` for the files Setup stripped of lock prefixes, else STOP c0000249). Socket 7:
  the P65UP5 C-P55T2D's BIOS reports two Pentium MMX 200s and Windows 2000 runs both at 100%; the
  second P54C/P55C reports CPUID type 10b (dual processor, `cpu_p5_dual_type()`); the 60/66 MHz P5
  and the OverDrives are not offered. SMI#: the board's (chipset, APM, ACPI: `smi_raise()`) reaches every running
  processor, an SMI IPI or LVT SMI only its target (`cpu_smp_smi_to()`); INIT keeps an AP's SMBASE
  (only RESET sets 30000h), so the BIOS's POST relocation (the P65UP5 BIOSes: CPU 1 to B0000h)
  survives the OS starting it. NMI is each processor's own too (`nmi` in the context,
  `cpu_smp_nmi_to()`): an NMI IPI, LVT/LINT NMI or I/O APIC NMI entry reaches its target, the board's
  pin without an APIC the BSP (Linux's SysRq-l NMI backtrace answers from both CPUs). MSR 2Ah bits
  21:20 read the processor's agent ID (0, 1).
  The AIR 54TDP has a BIOS choice (`[AIR 54TDP] bios`): `54tdp103` (default, one processor) and
  `54tdp151` (AIR's dual build, from The Retro Web, ID ...-1MW_15_AIR54TDP); with two Pentium MMX
  200s, 1.51 lists both in its MP table and Tiny Core runs both at 100% (CD on the on-board AIC-7880).
  With two processors every I/O APIC device turns the local APICs on (`ioapic_init()`: the board's
  one-processor default, like the 54TDP's, left them off, and 1.51 then found one CPU). Linux: Tiny Core 15 (6.6
  kernel) brings up both CPUs from the MP table and keeps both busy (local timer, reschedule and
  call-function IPIs on each); its "[Firmware Bug]: CPU1: APIC id mismatch" is the P6's: CPUID 1's
  EBX is reserved, 0, on it. A halted AP with nothing in its local APIC skips its turn (no switch,
  no TLB flush). BEIGE_SMP_STATS logs each AP's turns every 2 s, every 5 s of host time both
  processors' positions and how many blocks the recompiler made, and each processor's SMM entries.
- Processors on host threads (MTTCG phase 4, 2026-11-06, merged for Release 0.3; the full story, measurements
  and how to test are in `smp.md` and `Info\MTTCG plan - Beige.md`). `cpu_state` is
  `(*cpu_cur)`: every processor's state lives in `cpu_states[]` (`CPU_SMP_MAX` 8 since 2026-11-07, below) and `cpu_cur` is per
  thread (Win64/GCC: TEB TLS slot 63, the offset into `cpu_states`, `cpu_cur_set(n)`; never in a function
  that uses `cpu_state`, as the asm is not volatile). Every former per-processor global is a `pc_*`/`_*`
  field behind a macro (`cpu_msr`, `cpu_dr`, `cpu_tr`, `cpu_trap`, `cpu_tempc`, `cpu_opcode`...): a pointer
  into `cpu_state` kept outside a function is a bug. Settings > Machine > Processor threads (`[Machine]
  cpu_smp_mode`, shown with two processors) offers "CPUs on the same Host CPU Core (Slow)" (0, the
  default: in turns as above), "CPUs on Multiple Host Cores (80µs - Fast)" (3) and "... (160µs - Faster)"
  (4): each AP runs on a host thread of its own at the same time as the BSP, in 20 us periods, lagging or
  running ahead up to 4 or 8 of them; modes 1 (threads in turns) and 2 (a barrier every period) remain for
  measurements (`BEIGE_SMP_THREADS`, `BEIGE_SMP_LAG`, `BEIGE_SMP_AHEAD`) and show in Settings only on a
  machine set to them. A period runs in turns while any processor is in SMM or has paging off. At the same
  time: LOCK'd instructions and XCHG with memory are host compare-and-swaps on the operand's quadword
  (`cpu_atomic_run()`, `mem_atomic_begin/end()`), else run alone (`cpu_exclusive_begin/end()`); compiled
  blocks are found and run without the code lock inside the processor's `codegen_in_block[]` mark, a lock
  holder setting `codegen_mutating` and waiting for the marks; the link routine's set trade is a miss;
  TLB invalidations mark the other processors stale (checked at every block); dirty marks, A/D bits and the
  evict list are atomic or locked; each AP has its own TSC and timer target (`pc_tscp`,
  `pc_timer_targetp`, an offset for its WRMSR 10h). Shared hot lines sit on cache lines of their own and
  blocks' `used`/`runs_left` are written only on change. The hot CPU core is compiled twice (`cpu_fx.c`,
  `CPU_FX`, `cmake/CpuFxNames.cmake`): the emulation thread runs a copy with `cpu_state` fixed at
  `cpu_states[0]` (renamed `_fx`; the copy may hold no data of its own -- the build stops), compiled code
  calls it while no AP has a thread (`cpu_fx_call_target()`, `codegen_backend_fx_update()`), and
  `codegen_reset()` picks a one-processor link routine (`codegen_backend_link_select()`); `BEIGE_NO_FX=1`
  turns it off. One processor runs as fast as before the threads work; Linux with two busy processors,
  60 emulated s: 22-23 s at 160 us against 42-43 s in turns. Open: BeOS SMP's `dhcp_client` crash with no
  network card and a rare NT4 `win32k.sys` stop, both in the threaded modes and most likely the guests' own
  races. A halted AP's host thread sleeps on its event at once after its turn instead of spinning first (2026-11-14:
  an idle two-CPU Linux used 4.5 s of host CPU per 30 s instead of 5.2). Beige has no save states at all.
- More than two processors (2026-11-07, Phase 0 of `Info\Multi-CPU boards - feasibility
  report.md`; details in `smp.md` 5b): `CPU_SMP_MAX` 8, a board's maximum from its flags --
  `MACHINE_DUAL` 2, `MACHINE_QUAD` 4, `MACHINE_HEX` 6 (`machine_max_cpus()`; no board has QUAD/HEX yet) --
  and Settings > Machine > Processors / Advanced Search follow it (`cpu_smp_machine_max()`). Lab only:
  `BEIGE_SMP_ANY_MACHINE=1` lets any board that takes two run up to 8; the BIOS's MP table then gets the
  extra processor entries (`apic_platform_mp_lab_add_cpus()`: in place or moved to free shadow RAM, a
  clashing I/O APIC ID renumbered), and until it is built only the board's own processors answer a
  STARTUP (`cpu_smp_startup()`, `cpu_smp_lab_open()`): the P65UP5's BIOS runs every AP it starts on one
  stack. The P65UP5 C-P6ND with four Pentium Pro 200s runs Tiny Core on all four in turns and in the
  threaded modes. For every SMP board: a waiting x87 instruction frozen by a pending error (CR0.NE clear)
  ends its block and uses time (an AP's turn never ended), and the port F0h IGNNE# latch reaches every
  processor whose FERR# is up. A fixed message whose vector is already pending in the target's IRR is
  merged and accepted (`cpu_lapic_slot_free_index()`; it was retried for ever: BeOS R5, which polls its
  message vector with interrupts off, hung at the splash on four). BeOS reaches its desktop on four in
  both modes; Windows 2000 Professional boots there but, licensed for two, starts two. Automation
  `regs <n>` / `apic <n>` read any processor's registers and IRR/ISR (a processor past the last answers
  "no such processor"; until 2026-11-07 that reply was never sent and the client read the next one). MSR 2Ah's agent
  ID covers them since the 6X6 (bits 17:16 the cluster, 21:20 the agent, from the board's APIC IDs).
- Acer AcerAltos 19000Pro4, the "X3" board (2026-11-07, `acerx3` in `m_at_eisa_pci.c`; Phase 1 of the multi-CPU
  feasibility report; `MACHINE_QUAD`): four Pentium Pros on the 450GX with its auxiliary PB (bus 1), PCEB/ESC
  (board ID ACR1D51) with the ESC's I/O APIC through the full core (`ioapic_esc_device`, `esc_set_ioapic()`:
  APICBA/PAC act on it), on-board 264VT (`mach64vt_onboard`, its BIOS in the system flash), AIC-7880,
  FDC37C935, Acer's own BIOS (R1B3 default, R1B1, R03A3; `roms/machines/acerx3`). Device numbers are the
  BIOS's, which addresses them by number: PCEB 00h, 264VT 0Ch on bus 0; the 7880s 0Bh and 0Ch on bus 1
  (one modelled). `acerx3_asm` (same file) is the server management the BIOS uses: 4A0h a latch whose bit 5
  swaps the flash halves at E0000h-FFFFFh (the BIOS decompresses the video BIOS and copies the SCSI BIOS from
  the lower half; the mapping needs its exec pointer and `MEM_MAPPING_ROMCS`), the front panel's LCD
  microcontroller at 4B1h/4B7h (A0h text 00h, answered 06h; `BEIGE_ACERX3_LOG=1` logs its "Check Point XX"
  messages: a POST-code log), two LM78s at 4A8h/4B0h (`lm78_isa_device`, base from params; with their busy
  bit up the BIOS halts at 78h), 4A1h-4A7h read 00h. POST runs to the end with "04 Processor(s) in System",
  builds its MP 1.4 table at FD800h (four CPUs, EISA 0/PCI 1, I/O APIC 15), the 7880 BIOS 1.26S2 finds a
  bootable CD. PCI interrupts follow the BIOS's routing table (E000:9410h devices, 9500h links): bus-0 slots
  1-4 (devices 04h-07h) on the ESC's PIRQ A-D, bus-1 slots 5-7 (devices 04h-06h) and the 7880s (0Bh, 0Ch) on
  links 5-9, nibbles of 4ABh (7:4, 3:0), 4AFh (7:4, 3:0) and 4A9h (3:0) holding 8h-Fh for IRQ 3, 4, 9-12, 14,
  15 (`acerx3_asm`, on `pci_irqs[]` lines 5-9); the 264VT has none. The BIOS steers a device only once the
  EISA configuration (Acer ECU 3.02, `Driver ISOs`) gives it an IRQ. Tiny Core boots from the 7880's CD and
  keeps all four busy, in turns and threaded (no lab option). One to four processors POST and boot: the ESC's
  I/O APIC (`ioapic_esc_device`) has the APIC path on with one processor too (`IOAPIC_TOPOLOGY_UP_APIC_DEFAULT`;
  with one the BIOS used to wait for ever at POST E0h on an ICR reading FFFFFFFFh). Settings >
  Machine > Processors keeps the count while its lists fill (it used to save 1). Both 7880s are modelled (bus 1, 0Bh/0Ch, links
  8/9, each on a SCSI bus of its own), the 264VT reports no interrupt pin (`MACH64_FLAG_NO_INT` on
  `mach64vt_onboard`: the BIOS stops at "IRQ Setting Error" for a device with a pin and no link), and the
  board's IDE channel is `ide_isa_device`. Windows 2000 Advanced Server (rig `Work-Rigs\acer-x3\x3-w2kas`, the
  converted Advanced Server disk with `aic78xx` set boot-start and a CDD entry for 9004:8078) boots from the
  first 7880 and keeps four CPUs busy. From IDE its NTFS boot fails ("A disk read error occurred"): this BIOS's
  INT 13h 41h reports only CX bit 2 (no extended reads), so the 16 GB volume's loader cannot be read past
  8 GB. The ECU's EGA splash (mode 10h) shows garbled text on the 264VT, as on every Mach64 from the CT
  on (the GX is right): ATI's BIOSes have no 8x14 font, and in mode 10h point INT 43h at their 8x16 one
  (C000:2363 on the X3's, C000:23B5 on the CT's) with 14 in 40:85h; INT 10h 1130h BH=2 returns the same
  table (hard-coded). ATI's convention: the word before that font is 0010h, and with a height of 14 the
  BIOS's own character code (AH=08/09 in planar modes, CT BIOS C000:6695, 69CA, 6A95) then skips each
  glyph's first row and steps 16 bytes. The ECU knows nothing of it: after setting mode 10h it calls 1130h
  BH=2 five times and draws every character itself (no AH=09/0Eh), 14 bytes a glyph (an INT 10h trace
  with debug_cmd's bp on the BIOS's entry, C000:12A3). So it comes out the same on real ATI cards: the
  ROM's doing, not the emulation's. Its text-mode screens are right. Found on the way, for every SMP board:
  `mem_tlb_invalidate()` re-points the running processor's tables before emptying them (an AP INITing itself
  crashed Beige), and an SMI IPI wakes an AP waiting for a STARTUP, which goes back to waiting at RSM
  (`cpu_smp_smi_wake()`, `cpu_smp_smm_left()`: P6 BIOSes relocate APs' SMBASE that way; the board's SMI still
  passes a waiting AP by).
- ALR Revolution 6X6 tower, system board 10140 (2026-11-07, `alr6x6` in `m_at_eisa_pci.c`; Phase 3 of the
  multi-CPU feasibility report, spec in `Info\Multi-CPU Boards\ALR 6X6 - emulation spec.md`; `MACHINE_HEX`):
  six Pentium Pros on two TRI-P6 cards, APIC IDs 0-2 and 4-6 (`cpu_smp_set_apic_ids()`, the boot processor the
  highest present), the 450GX with both PBs (bus 1 behind the auxiliary one), PCEB/ESC (board ID ALRA441) with
  the ESC's I/O APIC, slots 0Ch-0Fh on both buses (the BIOS's routing table), the AIC-7880 on bus 1 at 0Bh, a
  PC87306 at 398h (`PCX730X_BASE_STRAP`), the PCI IDE a Winbond W83769F at bus 0 device 03h (`ide_w83769f_pci_device`),
  video on a card. ALR's board controller (PIC16C74) answers the BIOS's handshake at C10h/C11h (02 55 AA 01),
  105h reads 00h (`alr6x6_pic`). BIOSes ALR 5.10.13 (default), 5.10.11, Unisys HS6 5.16.11
  (`roms/machines/alr6x6`). POST finds "6 Processor(s) Installed" -- for that the P6 got Remote Read and
  WBINVD a cost by cache use (`smp.md` 5d). Configured with Phoenix Setup's defaults and ALR's ECU 3.20
  (`Driver ISOs\ALR 6X6 EISA Configuration Utility 3.20 (ecu320).img`: the Acer ECU floppy's DOS with ALR's
  CF.EXE, `!ALRA441.CFG`, `ALRA441.OVL`) POST is clean. The on-board AIC-7880's BIOS (Adaptec 1.32S4_B1) is
  in the system flash at file offset 10000h, uncompressed: the BIOS sizes the chip's expansion ROM BAR, maps
  it and copies what it finds there. So a board chip with no ROM of its own still has the BAR, empty
  (`rom_bar_empty`: it read 0, and the BIOS never installed the SCSI BIOS), and `aic7xxx_set_board_rom()` puts
  the flash's 64 KiB behind it. Its serial EEPROM is a 93C46 (`aic7xxx_onboard_seeprom_93c46()` before the
  device is added; file `..._93c46.nvr`): the SCSI BIOS clocks six address bits, and with the 54TDP's 93C56
  read every word two bits out of place, took "boot adapter 3" from bits 9:8 of word 17 and waited for ever
  after its banner on a command to an adapter that is not there. Tiny Core boots from the SCSI CD with six
  CPUs; the X3's Windows 2000 AS disk (rig `Work-Rigs\alr6x6\alr-post`, SCSI 0:00) boots from SCSI.
  IDE boots no CD (A: then C:). The on-board IDE (U58, "SONATA" on the schematic) is a Winbond W83769F, read off
  a photo of the owner's board (2026-11-08), at the device the routing table gives it, with no link (legacy
  IRQ14/15); the BIOS has no code of its own for it (its "Fast DMA"/"PCI Bus Master DMA" items are Phoenix's
  generic ones). MS-DOS boots from an IDE disk on it; Tiny Core 15's kernel binds `pata_acpi` to it (no BAR4)
  and finds no disk -- Linux has no W83769F driver and `ata_generic` does not take unknown IDs. All three BIOSes
  POST with six processors and the SCSI BIOS. Tiny Core with six `yes` loops: all six at 100%, 0% idle, in
  turns (20 emulated s in 57 s) and threaded at 80 or 160 us (13.7 s). Windows NT 4.0 Workstation (the
  P65UP5's converted MPS disk on SCSI, rig `Work-Rigs\alr6x6\alr-nt4`) boots the MPS HAL and runs its
  licensed two; ALR's own NT HALs (`mphal.zip`, `beta2hal.zip`) are 1994 builds for NT 3.1/3.5 and its NT4
  kit (`uptomp40`) installs the MPS HAL, so there is no ALR NT4 HAL to try.
  Its touch LCD front panel ("InforManager", 2026-11-08; `src/device/alr_panel.c`, `alr6x6_panel_device`, added by
  the machine's init): ALR's own firmware (`roms/machines/alr6x6/alrtfp.bin`, ALRTFP.HEX from LCDFL2_1, LCD VER 2.1 of 4/16/97) runs on
  an 80C552 -- `src/device/mcs51.c` is a general MCS-51 core (instructions, timers 0/1, interrupts; the chip's SFRs
  and interrupt sources through hooks) -- 1 us a machine cycle, 1 ms at a time on a timer. Its bus: 32 KB SRAM at
  0000h whose top 16 KB are four screen pages (4000h-7FFFh; P3 bits 1:0 choose the one shown: the menu is kept in
  6000h, other pages drawn in 5000h, a button's press highlight in 7000h; 256 x 128, 1 bpp, shown turned to 128 x
  256), 8000h-FFFFh the flash (P1 5:3 the bank; read from the image, writes ignored), F000h with P3.4 low the 8 x 8
  touch matrix (row on P1 2:0). Its SIO1 (I2C) is master towards the server health monitor at address 01h (the
  board's PIC16C74, also the C10h/C11h controller): command [+ parameters], repeated START, reply [length][command
  echoed][data][sum of length..data], made in `shm_reply()` from the firmware's parsers (checked by drawing every
  page): 02h static information (IFM version/date, PCB number (shown reversed) and revision, BIOS version from the
  machine's BIOS choice, ID, counts of processors/volts/temps/fans/switches/faults), 05h 6-byte processor records
  (temperature, core volts, flags -- bit 7 present, 5:4 alarm --, fan, 2 unknown), 08h/09h/0Ah sensor blocks
  (presence bits for 16, values packed from byte 2, low limits at 14h, high at 24h; volts +3.3/+5/-5/+12/-12/
  peripheral +5, temperatures AMBI/RMT1-3, fans SYS1-8 and DSK8-1), 0Bh switches (present bits, closed bits), 0Ch
  activity (the busy processor's index; disk bit), 0Dh presence bits (1-2 the memory boards) and their alarms -- two
  bytes only: a third overwrites the firmware's valid flag --, 1Ah memory (type/interleave, then 16-bit MB sizes:
  total, banks). Scales: volts 0.029 V (3.3/5 V rails), 0.0585 V (12 V), 5/256 V (cores), fans 60 RPM, degrees C
  about 0.54 raw - 17. The machine's processor count and RAM go in; the sensors are steady healthy readings.
  The window: Qt `AlrPanelWindow`/`AlrPanelManager` (`src/qt/qt_alrpanel.cpp`), opened without focus when a machine
  with the panel starts, Tools > ALR Front Panel; the mouse is the finger (16 x 32-pixel cells: strip m = x/16
  drives matrix row (m + 4) mod 8, bit 7 - y/32). Tests: `BEIGE_ALR_PANEL_DUMP=<file>` writes each new screen as a
  PGM (`%d` = its number), `BEIGE_ALR_PANEL_SCRIPT="ms,x,y;ms,s;..."` taps the screen / saves it (`%d` = ms) at
  those ms of the panel's running. Analysis, the Python simulator and disassembler:
  `Info\Multi-CPU Boards\ALR 6X6 front panel\`.
  The monitor's host side (2026-11-08, `alr6x6_pic` in `m_at_eisa_pci.c`): the mailbox at C10h (data) / C11h
  (status, bit 0 busy) carries target (00h the monitor), command, parameters for the commands InforManager's
  SHMLIB.DLL frames them for (03h, 0Dh-12h, 14h-16h, 19h, 1Dh, 20h, 22h-25h; [n][bytes][sum]), and answers
  [n][data][sum of n and data] or a status byte (00h done, bit 7 an error; 81h no such target here, 82h not ready).
  The command names are SHMLIB's exports (NoOp 00h, Identify 01h -> DEADBEEF, GetStatic, SetStatic, UpTime 04h
  (seconds), ProcData, SysAlive, SysVolts/Temp/Fans (to the host: presence bits and 16 values, no limits),
  SysSwitch, SysActivity(2), SysFault, PassWR/RD, VRM, Set/GetDriver, Set/GetSysRam 19h/1Ah, PCI hot plug...).
  The monitor is a store: the BIOS's POST sends SetSysRam (type 82h, 128 MB, four 32 MB banks on the test rig) and
  SetStatic record 01h (PCB "0410" = 10140, revision 10h = A, BIOS 13.10.5, each processor's CPUID 0617h); GetStatic
  and 1Ah answer from them (the panel shows PCB 10140 rev A, DIMM 4:1), and 1Ah is "not ready" until POST sent it
  (the panel asks at power-on). `alr6x6_shm_payload()` (alr_panel.c) answers both transports (`host` set for the
  mailbox). Target 01h (the monitor's own I2C address) is the monitor too: InforManager probes 01h/09h/11h/19h/21h
  and knows a device by the ID in its static information. 0Ch (two bytes exactly; more is InforManager's error
  3019; Server.exe takes the index & 3) gives the busy processor's index, rotating over those of CPUs 1-4 that ran,
  and a disk bit from `hdd_activity` (hdd.c, bumped by every UI's hard disk light); panel and host keep their own
  samples. The monitor reports firmware 3.0 (the Unisys Aquanta HS6, the same board, shows SHM 3.0), so InforManager reads loads with SysActivity2 (18h) and shows its bar
  view (dialog SYSACTIVITY1): [disk][processor 1]..[processor n], 0-255 each (FFh full), n + 1 entries exactly
  (SHMLIB takes at most 17). A processor's load is the share of milliseconds it ran and ran no PAUSE: the BSP by
  its halted flag, an AP by `cpu_smp_turn_counts()` (cpu_smp.c: its turns, and those that ended in HLT);
  `cpu_smp_pause_count()` reads its `cpu_state.pc_pause_count`, which each PAUSE (F3 90) adds to (opREPE;
  compiled, an ADD on IREG_pause_count). Windows 2000 on this board (MPS HAL, no ACPI) never halts: its idle
  handler stays PopIdle0 (promotion threshold FFFFFFFFh) and KiIdleLoop spins with PAUSE, so without the PAUSE
  test every processor read 100%; with it an idle system reads 0 and one busy thread one full bar. 05h records:
  [temperature][core volts, 5/256 V][flags: 7 present, 6 Pentium Pro VID table (expected core 3.5 V - 0.1 V x VID;
  without it 2.05 V - 0.05 V x VID), 5 internal error, 4 thermal shutdown, 3:0 VID][fan][CPUID low, high], from
  Server.exe; flags C2h (3.3 V) also give the panel's "P6". 1Ah is the BIOS's whole 11 bytes to both (the panel's
  RAM page: DIMM 4:1, banks 0-3). With firmware 3.0 the panel (LCD 2.1) polls 18h instead of 0Ch and takes the
  same [disk][P1]..[Pn] loads (0303h, <= 9 bytes) for its CPU LOADING page (main menu > CPU > left arrow; CHANGE
  SCALE halves full scale) and DISK ACTIVITY bar; its CPU page's BUSY/IDLE still read 0Ch, polled only in the first
  cycle, so they freeze (as the firmware does). Its 0Dh must stay 2 bytes (longer overwrites its next request).
  `BEIGE_ALR_PANEL_SHM_LOG=1` logs the panel's exchanges. InforManager 2.6 rev 3 (`Driver ISOs\ALR InforManager 2.6 rev3 WinNT-2000 (7507668a).iso`,
  installed on `Work-Rigs\alr6x6\alr-post`'s Windows 2000 AS; console `c:\infmgr\server.exe`, Connect, Window >
  Device) fills every view without errors: General Info (f/w 3.0, 11/9/98, I2C 0x01, BIOS 5.10.13, PCB 10140 / A),
  six processors (temperature, 3.32 V, 3000 RPM, family 6-1-7; Cache stays blank, as on a real 6X6: only
  ProcData2, 1Dh, fills it, asked from firmware 4), voltages, temperatures, fans,
  chassis (left cover closed), System Activity (bars p1-p6 and d), DIMM (banks 0-3 32 MB, 128 MB), all green.
  InforManager marks a temperature of 34.9 C "degraded" whatever the limits; the sensors stay at 33 C or below.
  Target 19h is the panel: the mailbox passes the message to its 80C552 as an I2C slave (own address S1ADR 32h,
  from code byte 20h; `alr_panel_host_send()`/`_reply()`): own address + write (60h), the bytes (80h), STOP
  (A0h, the firmware takes the message at 08D5h into 001Dh and has its reply ready at 009Dh), own address + read
  (A8h), the reply (B8h, C0h after the last), when the panel is not a master itself; C11h reads busy meanwhile.
  Messages: [01h] Identify, else [command][n][bytes][sum, FFh -> 0]; replies [n][data][sum] or a status byte
  (00h, bit 7 an error). Identify answers 05h 01h EFh BEh ADh DEh (the canned reply at 0C10h); 0Fh/10h read and
  write its memory (LFLASH's reflash). InforManager only probes it: Inforsrv's device list skips 18h-1Fh.
  `BEIGE_ALR_SHM_LOG=1` (2: every byte) logs the mailbox.
- ASUS PCI/I-P54NP4D (430NX, 2026-11-08): two processors (`MACHINE_DUAL`). Its Award BIOS (IN5I0207, 07/02/96)
  counts them ("Processors Detected : 2") and builds an MP 1.1 table: two P54C (APIC version 11h), the SIO.A's
  I/O APIC (ID 2, FEC00000h) with ISA IRQs 0-15. No 82489DX is involved: the local APICs are the P54C's, the
  I/O APIC the 82379AB's. Windows 2000's MPS HAL starts the second processor (STARTUP to 3700:0000) and BeOS 5's
  kernel too (0100:0000). Not shown to the desktop: the Win2K disk tried was installed on PIIX IDE
  (INACCESSIBLE_BOOT_DEVICE on this board's VLB IDE), and BeOS 5 stops at its last boot icon with one processor
  as with two (an older problem on this board, not SMP). That BeOS stop (2026-11-08, open) needs an Intel P5:
  P54C and P55C, on the P54NP4D and the P/I-P65UP5 (C-P55T2D), stop there; a K6 on the C-P55T2D and a Pentium
  Pro on the C-P6ND, same disk and build, reach the desktop's video mode. Ruled out: SMP, the APICs (also with
  the board's APIC off and BeOS's "Disable multiprocessor support": PIC mode, same stop), the recompiler (the
  interpreter stops too), the video card (S3 964, Riva 128, TNT, fail-safe VGA), add-ons (full safe mode), the
  IDE (every command completes; last a PIO WRITE whose IRQ BeOS acknowledges), the TSC (runs through HLT),
  exceptions (none but #PF/#NM, kernel or user) and MSRs (BeOS uses none). At the stop the CPU idles in HLT
  (EIP 0015A148h), the APIC or PIT timer ticking. The debug patch is the session's beos-p5-debug.patch
  (temporary). The P54NP4's BIOS has the same table, but that board's
  82378ZB SIO has no I/O APIC (it would need one: an 82489DX?), so it stays single.
- Existing boards checked as dual (2026-11-09, branch `dual-check`; details and per-board results in
  `Reports\smp.md` 5e). Local APICs exist only through an I/O APIC device, so a board
  without one cannot start a second processor whatever its flags. Lab switch `BEIGE_SMP_LAB_DUAL=1`: any
  board takes two processors (`cpu_smp_lab_dual()`), the BIOS may start the second itself, `machine_init_ex()`
  adds a plain 82093AA where the board's init added no I/O APIC (`ioapic_present()`), and the MP table stays
  the BIOS's own (no lab entries), to see what a BIOS does with two. Results:
  - Micronics Dual Fortress: flagged dual but had no I/O APIC. It now has an 82093AA (`ioapic_device`,
    ISA/82093AA PIRQ routing) and `piix3_ioapic_device` (secondary IDE on IRQ 15, not MIRQ0),
    `MACHINE_APIC`. Its Phoenix 4.0 R6.0 BIOS (M03) builds an MP 1.1 table with both. Its Setup defaults
    leave every IDE drive at Type None ("Operating System not found"): Main > Secondary Master = CD-ROM
    boots a CD. Tiny Core: 2 CPUs, both busy.
  - AIR P6KDI: dual (AMI 1996: "x2", MP 1.1 table). Now an 82093AA, `MACHINE_APIC | MACHINE_DUAL`.
    Tiny Core: 2 CPUs, both busy. ("(Unknown) x2, 90MHz" was that rig's out-of-spec 90 MHz Pentium Pro
    setting; with Pentium II 233s the BIOS reads "Pentium II x2, 233MHz".)
  - I/O APIC (`ioapic_wire_set()`): an ISA source on an entry programmed level-triggered holds the line
    until the device lowers it (as an ISA IRQ line does), and the EOI sends it again. The Dual Fortress's
    table marks ISA IRQ 6, 7 and 9-15 level, active high (its ELCR reads 0200h: the BIOS's template), and
    as a pulse an IDE interrupt raised while Remote IRR was set was lost ("ata2: lost interrupt"). Edge
    entries keep the pulse.
  - P65UP5 C-PKND and S2DGE (already flagged): verified, Tiny Core on 2 CPUs.
  - One-processor BIOSes as emulated (they never start the second processor, no MP table): Intel
    AP440FX, Zida 6DXP, Gigabyte GA-6GXU, Freeway FW-6400GX, Acer V60N and V62X.
  - Siemens-Nixdorf D823 ("Second CPU installed") and Intergraph TD-3 (2026-11-09, branch `dual-eisa`):
    dual, `MACHINE_APIC | MACHINE_DUAL`. Their MP floating pointers (FEF70h / FBAB0h) declare MPS
    default configuration 6 (EISA + PCI, two processors, no table). With two processors their inits add
    the ESC's I/O APIC (`ioapic_esc_device`, `esc_set_ioapic()`, as the X3); with one, nothing (the
    board as before: the ESC's register file, no APIC path). The D823's POST starts CPU 1 and leaves it
    halted at 1000:004D; the TD-3's starts it at 8000:0000. Linux 6.6 cannot run SMP from a default configuration
    (a guest bug: it never maps the local APIC on that path and faults at FFFFC030h, panicking before
    its console), so the test disk's loader (`Work-Rigs\dual-check\chsboot`, a CHS-only loader: neither
    BIOS boots the isohybrid disk or a CD -- "Operating system load error", the hybrid MBR's own, also on
    the PO-6000) writes the table configuration 6 stands for. Tiny Core then runs both CPUs on each
    board, both busy in `/proc/stat`; one CPU boots in PIC mode as before. The TD-3 boots from its
    on-board NCR 53C810 (its IDE is an ISA card with no autodetect).
  - FIC PO-6000: its BIOS starts the second processor once (8000:0000 -> F000:A033) and never fills its
    MP floating pointer (table FFFFFFFFh); with the SIO.A instead of the SIO.ZB the same. Open.
  - Not settled (they stop in POST or the automation `text` reads their AMI logo screens as blank):
    P/I-P6RP4, D842, GA-586IP, Acer M3A, Intel Performance/AU, AOpen AP61.
- Automation `machine <internal name> <CPU family internal name> <speed index> <processors>` (2026-11-08):
  what Settings > Machine does on OK (the values into the running globals, then `pc_reset_hard()`), to test a
  machine change while running. Checked: the 6X6 with six processors in threads mode 4, switched in POST to
  the P/I-P65UP5 (C-PKND) with two Pentium II 233s, restarts with two and POSTs normally.
- Sampling profiler (2026-11-04, `src/cpu/cpu_profile.c`, Windows): `BEIGE_PROFILE=<file>` samples the
  emulation thread's instruction pointer every ~1 ms and writes `<address> <count>` lines (and the load
  base) at exit; `tools/profile-report.py <file> <Beige.exe>` maps them to functions (generated code
  shows as "outside Beige.exe"). gdb cannot always attach to a running Beige (error 87, notably one
  started from Python's subprocess), hence this.
- Recompiler block lookup (2026-11-04): `codeblock_tree_find()` matches the linear address too.
  Blocks of one physical address and CS base but different linear addresses (a shared library
  placed elsewhere in another process) share a tree key; the walk stopped at the first and missed
  the rest, so each hash-slot miss compiled again. With two processors alternating between two
  processes every 5 us that was every turn: Tiny Core's start-up took 170-250 s instead of 12 s.
- Recompiler IR registers (2026-11-12): `codegen_reg.c` addresses ST(i), its tag and its MMX view by the IR
  register's low 3 bits, so `IREG_ST0`, `IREG_tag0` and `IREG_ST0_i64` must start at a multiple of 8
  (`_Static_assert` in `codegen_reg.h`): add a new IR register at the end of the enum. c19fcefaf put
  `IREG_pause_count` before them and every compiled x87 access used the next slot (in release 0.3.1; the ArcaOS
  installer's texts came out empty), fixed in 60eb14db4.
- Recompiler SSE/SSE2 (2026-11-14; plan and results in `Reports\SSE recompiler plan 2026-11-14.md`,
  `...\SSE recompiler Phase 0 2026-11-14.md`, `...\SSE recompiler arithmetic 2026-11-14.md`, `...\SSE recompiler
  SSE2 2026-11-14.md` and `...\SSE recompiler conversions and the rest 2026-11-14.md`, `...\SSE recompiler FXSAVE, SMP and AMD 2026-11-14.md`): x86-64 hosts compile all of SSE and SSE2 but the few listed below (`codegen_ops_sse.c`; the F3 0F, F2 0F and
  66 0F forms through recompiler tables of their own, `recomp_opcodes_0f_f3/_f2/_66`, filled with the SSE entries of
  `recomp_opcodes_0f`/`_no_mmx` by `codegen_sse_tables_init()`): the moves (MOVUPS/APS/UPD/APD/DQU/DQA, MOVSS/SD,
  MOVLPS/HPS/LPD/HPD, MOVHLPS/LHPS, MOVD/MOVQ xmm, MOVNTPS/PD/DQ), logic, UNPCK, SHUFPS/PD, PSHUFD/HW/LW/W, every
  128-bit integer op incl. the shifts, MOVMSKPS/PD, PMOVMSKB, PINSRW/PEXTRW, SSE's and SSE2's MMX-register ops, and
  the PS/PD/SS/SD arithmetic and compares, the conversions and COMIS/UCOMIS (SS, SD; EFLAGS through the host's
  PUSHF, made concrete as SAHF does), RCPPS/RCPSS/RSQRTPS/RSQRTSS (Beige's approximations bit for bit: 1/x or
  1/sqrt(x) under MXCSR 9FC0h -- nearest, FZ, DAZ, nothing raised -- the low 11 bits cleared but in a NaN; needs a
  host with DAZ, checked through FXSAVE's MXCSR_MASK), MOVNTQ/MOVNTI, MASKMOVQ/MASKMOVDQU (a helper doing the
  handler's byte stores), MOVQ2DQ/MOVDQ2Q, PREFETCHh (0F 18), and 0F AE's SFENCE/LFENCE/MFENCE, LDMXCSR (a helper;
  the block's next SSE arithmetic checks MXCSR again), STMXCSR and CLFLUSH, FXSAVE/FXRSTOR (the address computed in the block, the handler's body through
  `dynarec_fxsave_fxrstor()` in `386_dynarec_ops.c`, `decoded` mode skipping its ModR/M fetch; FXRSTOR ends the
  block). The MMX-register conversions' memory forms too (2026-11-15): the pending x87 check first, the read, then
  the MMX transition (CVT(T)Px2PI only), as their handlers order them. Every SSE/SSE2 instruction is compiled on
  x86-64 hosts. An SSE instruction with an imm8 (SHUFPS, CMPPS, PSHUF*, PINSRW...) is emitted whole with
  `emit_rr_ib()`: a separate 1-byte allocation for the imm8 could put the jump to a new code chunk inside the
  instruction (a crash that depends only on where blocks land in the cache). The x86-64 `UOP_LOAD_FUNC_ARG_0` takes a 32-bit register too (it took only 16-bit ones, dropping others). The
  XMM registers are 128-bit IR registers (`IREG_XMM0-7`, `IREG_SIZE_DQ`, `REG_DQWORD`, `cpu_sse.xmm[]`) in the host XMM registers
  the x87/MMX code uses, plus `IREG_temp0_DQ`/`_1_DQ` in `cpu_state.pc_sse_temp[]`; `IREG_COUNT` must stay at
  most 128 (asserted). 128-bit loads/stores: `MEM_DQ` (inline when aligned and mapped, else
  `codegen_mem_load_dq`/`_store_dq`, the interpreter's SSE_GET128/SSE_PUT128 through `cpu_state.pc_sse_xfer`).
  `codegen_ops_sse.c` keeps each handler's check order: SSE_ENTER once per block (`UOP_SSE_ENTER` inline,
  `codegen_sse_enter()` only when it raises; `codegen_sse_entered`), segment, 16-byte alignment #GP(0), limit.
  Arithmetic (`UOP_SSE_MATH`) is the host's instruction under the guest's RC/FZ and is built only while every
  MXCSR exception is masked: blocks are keyed by `CPU_STATUS_SSE_UNMASKED` (bit 7, refreshed in the dispatcher)
  and the first SSE arithmetic of a block, or after an interpreted 0F instruction, checks MXCSR (`IREG_mxcsr`)
  and leaves the block if one is unmasked (`codegen_sse_math_class`). The host MXCSR is switched to the guest's
  at the first SSE arithmetic of a run and back (flags ORed into the guest's, `old_fp_control` loaded) before
  anything that is not register work (`codegen_mxcsr_before/leave`, from `codegen_ir.c`): reading MXCSR right
  after loading it costs the host ~300 cycles, which per instruction held Sandra 2001's Multi-Media benchmark at
  ~30% of real time (97% with the runs; SSE2 on the Pentium 4 in the report). `UOP_TYPE_SIDE_EFFECT` keeps a dead-result SSE_MATH (its flags).
  `UOP_SSE_INT` does the exact ones: the host's instruction of the guest's encoding, by prefix/op/mode
  (`SSE_INT_IMM`, codegen_ir_defs.h). Compiled MMX-register writes, as compiled MMX's, do not set the x87 exponent
  words (MMX_SETEXP). ARM64/LoongArch: `codegen_direct_read/write_128` are fatal stubs, nothing allocates a
  128-bit register there. Switches: `BEIGE_JIT_INTERP_STATS=1` + debug_cmd `jitstats [reset]` counts what compiled
  blocks hand to the interpreter; `BEIGE_SSE_JIT=<mask>` (1 moves/logic, 2 arithmetic, 4 MMX-register ops;
  default 7). Tests: the P III and P4 test floppies (both passes exact), `Test-Programs\sse-jit\` (`enter-ts`,
  `enter-ud`: CR0.TS / CR4.OSFXSR; `mxcsr-stress`: MXCSR unmasked under compiled code; `fx-stress`: FXSAVE/FXRSTOR
  round trips and misaligned #GP; `cvt-stress`: the conversions' memory forms, faults and #MF, and `cvt-stress.iso`
  for the P4B, whose BIOS boots no floppy here) and stress0; `run_counters.py` boots one and prints its counters; scripts in
  `tools/sse-jit/` (`sandra_time.py` times Sandra on `Work-Rigs\sse-jit\w98-p3`, P III, and `w98-p4`, P4B; `sandra_bench.py` on a running
  rig: `w2k-smp`, two P IIIs under Windows 2000, `w98-k62`, a K6-2 for MMX/3DNow!). A rig's `.stage-keep-images`
  may list an image's path absolute or relative (stage-rig compares both resolved against the rig folder, case ignored).
- Recompiler speed work (2026-11-21; plan, profiles and results in `Reports\Dynarec speed plan
  2026-11-21.md`; rigs and scripts in `Work-Rigs\dynarec-perf`). `BEIGE_JIT_STATS=1` (+ debug_cmd
  `jitstats [reset]`, which logs before it clears) counts block runs from C and by link (the x86-64 link routine's
  hit path gets an INC only then), guest instructions per block, returns to C without a link, link misses by
  reason (`codegen_backend_link_miss_reason()`: the routine's checks again in C, in its order, as the block
  returns), page-tree lookups, first visits, compiles, SMC recompiles/cooldowns, `codegen_check_flush` calls,
  code-memory flushes and resets (`JSTAT_*`, codegen.h). x87 arithmetic under RC other than nearest is compiled
  on x86-64 (`codegen_x87_rc_jit`, `BEIGE_X87_RC_JIT=0` turns it off): it was handed to the interpreter whole
  (Quake's renderer runs with chop: 620 M handovers in 60 s of `timedemo demo1`). The legacy FPU rounds by RC
  as the chips do (owner, 2026-11-21; before, only FADD/FIADD from memory, the FDIV family and FIST did): FADD,
  FSUB, FMUL, FSQRT in every form, the PC24 rounding (`FP_ROUND_PC`) and FST m32 (`x87_to_single`) go through
  `x87_rc_*` in x87_ops.h under RC other than nearest (one asm with LDMXCSR around the SSE op; fesetround
  without inline asm). The recompiler matches: `codegen_fpu_rc_nearest()` marks the rest of the instruction's
  uops (`codegen_fp_rc`, `uop_t.fp_rc`), and the backend runs their FADD/FSUB/FMUL/FSQRT/FROUND_S/single store
  in an x87 MXCSR run on `new_fp_control`, the run-time RC, beside the SSE runs in `codegen_mxcsr_*`; the FDIV
  family goes through `x87_dyn_fdiv` (`x87_legacy_divide`, by RC) instead of the in-block divide. So one block
  serves chop, up and down: the key's RC_NZ class is enough. PC24 rounds without the single's exponent range
  (`x87_round_pc24()`, the compiled FROUND_S the same on x86-64: significand rounded as a single in [1, 2),
  exponent put back as an integer; a double denormal kept). Left approximate: PC64 is a double, and arm64's
  FROUND_S still clamps. Test: `Test-Programs-rc-rc.img` (counters at 7000h; the 12 RC x PC checksums
  must equal a `BEIGE_X87_RC_JIT=0` run's and the softfloat FPU's, 7034h must stay 0).
  Quake 1.01 timedemo on a P55C 233 (Win98): 260% -> 304% of real time.
  Phase 2a-2d (reports `Reports\Phase 2a DIV-IDIV`, `Phase 2b IN-OUT`, `Phase 2c-2d RCL-RCR
  CMOV 2026-11-21.md`), each with an environment switch that turns it off (`=0`): DIV/IDIV compiled on x86-64
  (`BEIGE_DIV_JIT`; uops DIV/IDIV/IDIV_OV, #DE tested before the host divide, the per-CPU flags of
  x86_ops_misc.h set at compile time); IN/OUT (E4-E7, EC-EF) call the interpreter's own handler from the block
  (`BEIGE_IO_JIT`, codegen_ops_io.c, through UOP_CALL_REP_STRING) and leave it on a nonzero answer, a lookup
  flush (`mem_map_gen`, bumped by every `flushmmucache*`), a changed `cpu_cur_status`/`cpu_s`/`cpu_trap`, or
  ports 22h/23h and F0h-FFh; RCL/RCR by imm/CL (`BEIGE_RCX_JIT`) and CMOVcc (`BEIGE_CMOV_JIT`) compiled. The
  interpreter's CMOVcc reads a memory source whatever the condition (it faults either way, as the chips do).
  Phase 2 round 2 (reports `Reports\Phase 2f RDTSC`, `Phase 2g MMX shifts 3DNow`, `Phase 1b-2h
  REP loops 2026-11-21.md`): RDTSC calls the interpreter's opRDTSC from the block as IN/OUT do
  (`BEIGE_RDTSC_JIT`, codegen_ops_io.c, `dynarec_rdtsc_call()`); the MMX shifts by register/m64 and PFACC,
  PMULHRW, PAVGUSB, PI2FW, PF2IW, PFNACC, PFPNACC, PSWAPD compiled on x86-64 (`BEIGE_MMXSHIFT_JIT`,
  `BEIGE_3DNOW_JIT`; the 3DNow! dispatch also needs the CPU's own 3DNow! table to have the op; since 2026-11-27
  PF2IW and PI2FW follow AMD's 22466D, the owner's decision -- PF2IW truncates each single to a signed word
  saturated to 7FFFh/8000h and sign-extends it into its doubleword, infinities by sign, a NaN (undefined there)
  8000h; PI2FW converts words 0 and 2 -- in the interpreter, x86-64 and arm64 alike (arm64 not built here;
  `Reports\PF2IW PI2FW to AMD 2026-11-27.md`, test floppy `Test-Programs\pf2iw-amd`); REP INS/OUTS/CMPS
  loop inside one call up to the cycle budget (`BEIGE_REP_IO_LOOP`, x86_ops_rep_dyn.h; it stops on SMI, NMI,
  reset, STPCLK, a trap, a pending IRQ with IF, a timer event due, and 2b's I/O-change conditions) and REP
  CMPS/SCAS run as host loops over aligned single-page runs (`BEIGE_REP_CMP_JIT`, codegen_ops_rep.c).
  Phase 2e (`Reports\Phase 2e x87 2026-11-21.md`): FLDL2T/L2E/PI/LG2/LN2 inline; FXAM, FRNDINT,
  FSIN, FCOS, FCMOVcc, F(U)COMI(P), FLD/FSTP m80 call the interpreter's own function from the CPU's table
  (`codegen_fpu_call_handler()`, x86-64 only) and the block goes on; an unmasked exception (ES set after the call)
  ends the block past the instruction. Test: `Test-Programs\p2e-x87\p2e-x87.img` (counters at 7000h, dynarec
  0 and 1 must agree, 702Ch must stay 0).
  Phases 1c-1e and 3b (2026-11-22, `Reports\Dynarec Phase 1c-1e 3b 2026-11-22.md`):
  `codegen_link_patch()` returns at once when the slot already holds the same record (jitstats "link patches");
  `codegen_check_flush()` exchanges only dirty words that are nonzero (a plain load first); PREFETCH (0F 0D),
  FEMMS (0F 0E) and the hint NOPs 0F 19-1F compiled on every backend's tables, but only where the running
  processor's own 0F table has the op (`codegen_0f_op_valid()`: the recompiler's tables are the same for every
  CPU, and FEMMS was compiled on a P55C's arm64 path; `BEIGE_HINT_JIT=0` hands them over); a memory uop through
  a flat DS/ES/SS adds no segment base on x86-64 (`codegen_mem_seg()` gives IREG_INVALID under the same
  condition CHECK_SEG_LIMITS skips the limits on; the `uop_gen_mem_*` builders and the backend's
  `codegen_mem_addr_reg/imm()` take a missing base; `BEIGE_FLAT_BASE_JIT=0`). Test:
  `Test-Programs\p1e-hint\p1e-hint.img` (rigs `Work-Rigs\p1e-hint`: P55C, P III, K6, K6-2 on the AX59Pro).
  Phase 3a (2026-11-22, `Reports\Dynarec Phase 3a cold exits 2026-11-22.md`): the branch over a
  Jcc/LOOP/JCXZ exit (MOV_IMM pc + JMP exit) is a branch over a cold region (`jcc_cold()` in codegen_ops_branch.c:
  UOP_TYPE_COLD instead of the order barrier), so only the exit stores the dirty registers and the path that goes
  on keeps them; only the one-branch shape qualifies (the two-branch JBE/JNBE/LOOPE forms and the NO_IMMEDIATES
  exit stay full write-backs). x86-64 only, `BEIGE_COLD_JCC=0` turns it off; jitstats counts it. Quake +5%.
  Phase 4d (2026-11-22, `Reports\Dynarec Phase 4d longer blocks 2026-11-22.md`): a block goes on
  through a taken Jcc (the 12 with an unroll form, not JO/JNO/JP/JNP) or JMP rel8/16/32 whose target is forward
  (or the next instruction) on the block's first page, instead of ending there (`codegen_can_continue()` in
  codegen_ops_helpers.h, `codegen_continue_note()`; the recompile loop in 386_dynarec.c clears the interpreter's
  block end when it took the branch to that target, and ends the block otherwise). The Jcc is compiled in its
  unroll shape (exit to the not-taken pc, `jcc_invert()`). Rules: forward only, so a block's instructions keep
  rising addresses (the unrolling finds a loop's start by pc); first page only; not in BYTE_MASK or NO_IMMEDIATES
  blocks; room for one more instruction. Timing: `codegen_accumulate_continue()` (ACC_CONTINUE, replayed by the
  unrolling) times what follows as a new block: a Jcc takes back the not-taken credit, a JMP charges a block end.
  All backends; `BEIGE_LONG_BLOCKS=0` turns it off; jitstats counts it. Quake +3.5%, 6.0 -> 8.7 ins per block.
  Phase 4a (2026-11-22, `Reports\Dynarec Phase 4a link misses 2026-11-22.md`): every entry to
  ring 3 empties readlookup2 (`flushmmucache_ring3()`), which made the link routine's translation check miss on
  ~58% of returns to C. `mem_xlat_gen` (mem.c) counts real invalidations (`clear_read_lookup()`,
  `mem_tlb_reset()`, every `mem_tlb_select()`), not ring 3's flush nor ring evictions; a link slot keeps it in
  its `rammask` word (union `xlat_gen`, bit 31 = filled outside ring 3, then not taken from ring 3,
  `codegen_link_xlat_key()`), and the x86-64 routine takes the slot's page while it holds, before the
  readlookup2 check. Any new path that changes translations must empty the read table or bump
  `mem_xlat_gen` (`mem_xlat_bump()`). `BEIGE_LINK_XLAT_GEN=0` turns it off. Returns to C halved in Quake.
  Round 2: a two-page target's second page too (slot `two_page` 3, x86-64).
  FDIV fast path (2026-11-22, `Reports\Dynarec FDIV directed rounding 2026-11-22.md`):
  `x87_divide_fast()` (x87.c) also takes chop/up/down at 24 and 53 bits (q truncated to the precision, one unit
  less when q is on the grid and |x| < |q| by r's sign, one unit away when inexact in the rounding's direction);
  Quake's divides are 24-bit chop/up. `BEIGE_X87_DIV_DIRECTED=0` turns it off; `BEIGE_X87_DIV_CHECK=1` checks every
  fast divide against the software one (`x87_divide_soft()`) after a random self-test, logging mismatches.
  Block cap (2026-11-22, `Reports\Dynarec block cap 2026-11-22.md`): a block holds up to
  `codegen_block_max_ins` = 100 guest instructions (was 50; `BEIGE_BLOCK_INS=1..255`; MAX_INSTRUCTION_COUNT 255 is
  only the table bound). UOP_NR_MAX is 8192 and a block also ends at CODEGEN_UOP_BLOCK_END (5120) uops, which keeps
  room for one more instruction and an unrolled loop: before, only the instruction count kept the IR from the fatal
  "Exceeded uOP max". Profiling: `BEIGE_PROFILE` attributes generated-code samples to guest blocks and names the
  shared routines; `tools/jit-block-report.py` reports them (capstone).
  Cheaper link hop (2026-11-22, `Reports\Dynarec cheaper link hop 2026-11-22.md`; x86-64 routine): a
  key the slot's set holds is taken where it is -- RBX points at the set's entry, RAX stays the exit's slot, only the
  set's order byte is written -- instead of the two 104-byte records trading places; a miss from there returns with
  the slot and `codegen_link_patch()`'s `link_set_keep()` makes the trade in C. With processors at the same time the
  set lookup is no longer a miss. `BEIGE_LINK_SET_TRADE=1` trades as before. Also: the event flags read as quadword
  pairs (upstream ea0524179; `cpu_halted` deliberately not read, or every idle HLT would return to C), TOP and
  two_page in one compare, two redundant TESTs gone from the time checks, and `codeblock_t`'s `used`/`runs_left`
  moved beside `link_gen` (asserted) so a hop touches one line of its target. Upstream's f0ea2dd02 (`cpu_events.irq`)
  and 8a1b98ea6 are not taken: Beige's per-processor `cpu_events` has no irq flag.
  x87 blocks (2026-11-22, `Reports\Dynarec x87 block cost 2026-11-22.md`): a wide DS/SS
  (`cpu_wide_status()`) also has `limit_low` 0, so compiled accesses through one test no limit (DOS extenders and
  Win9x DOS boxes: a base with a 4 GB limit); an x87 MXCSR run spans memory accesses and cold branches
  (`BEIGE_X87_RUN_MEM=0`); FROUND_S casts first (`BEIGE_FROUND_CAST=0`); and a memory access through the inline
  lookup (`codegen_uop_mem_inline()`) keeps the FP registers it can (ST with a static TOP, permanent doubles) in
  their host registers: its slow path stores the dirty ones before its C call and loads all back after
  (`codegen_lazy_list_t::fp`, `codegen_mem_slow`; `host_reg_assign()` drops one the access's own allocation
  reuses). With it the access also keeps the cycle count and a static-TOP block's tags in their callee-saved host
  registers (`codegen_lazy_list_t::ik`: stored before the call when dirty, the cycle count loaded back after, as the
  call charges its own cycles); no measurable gain, kept for the fewer instructions. The fault floppy
  `Test-Programs\x87-pf` checks all this against the interpreter. `BEIGE_LAZY_FP=0` writes them back
  at every access, as before. x86-64 only.
  Links and turns (2026-12-30, `Reports\Dynarec deep dive 2026-12-30.md`). Jump cache (x86-64): a key neither the
  slot nor its set holds is looked up in `codegen_link_jcache[]`, 4096 records by target address, filled by
  `codegen_link_patch()` under the code lock and cleared with the sets (`BEIGE_LINK_JCACHE=0`). A stop for a due timer
  or the turn's end alone returns no slot, so `codegen_link_patch()` is not called for it (it still is with
  `BEIGE_JIT_STATS`, which wants the reason). FDIV under any RC finishes in the block on a host with FMA
  (`codegen_fdiv_flags_fma()`, `BEIGE_FDIV_FMA=0`). With one processor a turn is 50 us, not 5
  (`exec386_dynarec_common()`): whatever needs the CPU loop must set an event flag or a timer, not wait for the turn's
  end. debug_cmd `profile write` writes the profile while the machine runs. Tried and dropped, no gain: FROUND_S's rare
  part in a shared routine, cold exits out of the hot path, one compare for JLE/JG after logic ops.
  Fewer timer events (2026-12-30). A periodic timer whose events nobody sees until something is read is armed many
  steps ahead (`timer_set_steps()`, `timer_steps_due()` in `timer.h`); what is due by now is counted at the read. The AT
  refresh toggle: `pitf_refresh_sync()` before `ppi.pb` bit 4 is read or `refresh_at_enable` changes, and
  `pitf_ctr_settle()` before counter 1 is read or changed; the PS/2's is in `port_6x.c`. Sound sources: a card reads its
  clock only with `sound_clock_pos()` or `SOUND_CLOCK()`, never through the pointer, which is stale. Unit tests
  `device_pit_refresh`, `sound_source_clock`.
  Flag operands in place (2026-12-31, x86-64 only). A MOV into `flags_op1`/`flags_op2` is only noted in `lazy_pending[]` as
  another name of the host register its source is in (`codegen_reg_alias()`; `BEIGE_FLAGS_ALIAS=0`: copied). Every place that
  gives an integer host register another value must call `lazy_alias_clobber()` first, and every search for a free one must
  skip locked ones: a register that belongs to nothing can still hold an operand (`lazy_alias_locked`). Not done when the
  source is overwritten within three uops, as ADD and SUB do.
  Phases 3c and 3e (2026-11-28, branch `dynarec-p3c-5`; reports in the coordinator's `Reports\Dynarec Phase 3c-3g`,
  `Phase 4c 4e`, `Phase 5` of 2026-11-28). 3c: R12 is the seventh integer host register (last in
  `codegen_host_reg_list`, NO_BYTE; `CODEGEN_HOST_REGS` 7); a NO_IMMEDIATES block keeps the RAM base there and
  allocates six (`codegen_reg_no_r12`, set before `codegen_reg_reset()`); `BEIGE_HOST_R12=0`. 3e: the inline memory
  access keeps the XMM registers too (`codegen_lazy_list_t::fp[].dq`, `BEIGE_LAZY_XMM=0`); a CMP_JNBE fault check
  (SSE's alignment test) keeps FP/XMM registers and the cycle count, its exit an inline stub that stores the kept
  dirty ones (`codegen_check_exit()`, `BEIGE_LAZY_CHECK=0`); an SSE MXCSR run goes on through integer/XMM accesses
  and those checks, left around the slow path's C call and in the check's stub (`codegen_mem_slow_sse_leave/enter()`,
  `BEIGE_SSE_RUN_MEM=0`). Any new exit from a site with a lazy list must store `fp`/`ik` entries whose `store` is
  set (`codegen_lazy_kept_stores()`). Tests `Test-Programs\sse-mem`, `sse-gp` (compiled = interpreted). Tried and
  dropped (no measurable effect, patches in `Work-Rigs\dynarec`): refilling readlookup2 in
  `codegen_link_patch()` when the target has no entry (the refused patches cost no links), and taking the exit
  slot's block before `codeblock_hash[]` in the dispatcher (the hash line's miss moves to the block's).
- Open upstream PRs 8917/8829, dynarec group (2026-12-02, `Reports\Upstream open PRs 2026-12-02 dynarec.md`):
  blocks are found in a chained hash keyed by physical and linear address (`codeblock_chain[]`; `codeblock_tree_*()`
  keep their names), walked by the lock-free lookup inside its mark as the page trees were; `mem_flush_write_page()`
  visits only used write slots and returns early for a page none of the processor's entries may point to (slot and page
  bitmaps in each processor's `mem_tlb_t`, set where an entry is made: any new place that fills `writelookup2[]` or
  `page_lookup[]` must set them). 8917's `mem_write_page_uncoded()` was reverted on 2026-12-05 (branch `gpf0427`).
  It gave a page whose last block went its tracked write entries back as direct ones, and then a later write to
  that page could go through a direct entry with no dirty bit, while a block compiled on it again went on running
  over the changed bytes. That broke Windows 9x's run-time blit code, a #GP at CS 0427 in Explorer and 3DMark 99
  on the AT3D and the SiS 6326 (`Reports\GPF 0427 (AT3D, SiS 6326).md`); a page now stays tracked
  until it is flushed. #AC is raised (CR0.AM + EFLAGS.AC, CPL 3 or V86) in the
  word/dword/qword helpers, which every misaligned access reaches, and while AC is armed the loop interprets
  (`CPU_AC_ARMED()` in `CACHE_ON`); a PSE-36 4 MB PDE with bits 21:17 set faults with RSVD. Code memory hands out its
  lowest free block first. The pacing loops catch up on up to 250 ms (the Turbo IDE throttle stays at 25 ms).
- Dynamic recompiler: upstream removed the old recompiler ("R.I.P. Old recompiler", f50f8cdf7)
  and so has this repo; `DYNAREC=ON` builds the only one (upstream's `src/codegen`, formerly
  `codegen_new`). There is no `NEW_DYNAREC` option any more: old build trees configured with
  `NEW_DYNAREC=OFF` must be reconfigured. Releases up to 2.1.5.1 (Xeon3D/86Box-Next) used the old one.
- Haiku (2026-11-16, from the Haiku work on the 86Box fork, Xeon3D/86Box `haiku-release`): two builds for
  Haiku R1/beta6 x86_64 -- Qt (`-D QT=ON -D USE_QT6=ON`, package `beige`) and a native Be API UI
  (`-D HAIKU_NATIVE=ON`, `src/haiku/`, package `beige_native`; they conflict, both install /bin/Beige). The native
  UI was written against upstream's newer 86Box and uses Beige's `runctl.c` (its stand-in `haiku_runctl.cpp` is gone since
  2026-12-07) and the platform files of `src/sdl` and `src/plat` (`HAIKU_NATIVE_PATHS` leaves out what
  `src/haiku` has itself). Since 2026-12-22 it has what the Qt UI has (USB, PCMCIA, modems, Guest Tools, I/O boards,
  the software keyboard, Sound Canvas and ALR panels, machine search, playlists, QCOW2 tools, all Preferences pages,
  the speed light, `haiku_speedlight.cpp`);
  both keep the machines in `~/config/non-packaged/data/Beige/Virtual Machines` (the Qt build since 2027-01-01: Qt's own
  `AppDataLocation` there is the system cache, so never use it on Haiku for anything that must last; machines left in it
  are moved when the manager opens, `plat_haiku_move_cached_vms()`);
  put a new Qt feature there too. Still different: flat drive and device lists (Qt sorts and groups them), file
  panels without an "All files" choice, no guest input from secondary monitor windows, no update check and no VNC.
  `src/qt/softkeyboard_layouts.hpp` is shared by both and must stay free of Qt. Build the packages on beta6, not on
  a nightly: the native UI built on a nightly doesn't start on beta6 (`BMenuItem` virtual renamed). ROMs in a Haiku
  VM: mount the original folder read-only (`sftp-server -R` in WSL, `sshfs` in the VM), never a copy, and unmount it
  before deleting the rig (if `unmount` hangs, end its `userlandfs_server sshfs`). beta6 can lose pages of a file
  while it is written (zeros, no error but "Resource busy" in the syslog): `haiku-vm-build.sh` watches for it and
  builds those files again. Keyboard grab: with the mouse captured, both call `BWindow::SetKeyboardGrab()` (looked up at run time;
  only on a Haiku rebuilt with `Docs\doc\haiku-keyboard-grab.patch`, see Xeon3D/Haiku-grab-patcher) so Haiku's own
  shortcuts reach the guest; the native UI otherwise unassigns the Command keys (Preferences > Input picks). Build
  and package with `tools/haiku-vm-build.sh` (a local Haiku VM, QEMU/KVM in WSL; releases: `tools/haiku-release.sh`); `tools/haiku-package.sh`
  runs inside it. Icon: `src/haiku/Beige.rdef`, traced from the 32x32 PNG by `src/haiku/png2hvif.py`.
- CI: `release.yml` (below) and `tests.yml` run by hand; upstream's `cmake_*`/`codeql_*` workflows were deleted on
  2026-11-11. Only `weekly.yml` runs by itself (owner, 2026-12-31): every Saturday it builds what is on GitHub's `master`,
  unless nothing is new, as a pre-release on tag `weekly-YYYY-MM-DD` with a development title bar (`SLUG=Weekly-*` leaves
  `NEXT_RELEASE` unset). Both call `packages.yml` for the builds; `tools/clau-weekly.sh` writes the notes, publishes and
  keeps the newest 8. `tools/clau-weekly-haiku.sh` adds the Haiku packages from the main PC (a scheduled task; the server
  builds them), versioned `<last release>.<date>`: `~git<date>` would sort before the release. A weekly must stay a pre-release: "Latest" and the update check (`qt_updatecheck.cpp`) skip those.
- Title bar: a release build reads "Beige v0.3"; a development build "Beige pos-v0.3
  rev.dc49b10c8" -- the last version released before its commit (the newest `v<version>` tag the
  commit contains, or the project VERSION while no release is tagged) and the commit, `-dirty`
  with uncommitted changes (`cmake/NextBuildNumber.cmake`, every build; `next_version()`). So
  every release is tagged `v<version>` too. The About box shows no version. The build number
  (`.build-number`, git-ignored, repo root: the last successful build; bumped on every successful
  link, so a no-change build still relinks with the next number) is only in the log.
  `LatestVersions/` (repo root, git-ignored) always holds the newest build: after every build the
  `latest_versions` target (`cmake/LatestVersions.cmake`, option `LATEST_VERSIONS`: on for Qt builds
  on Linux and static Qt builds on Windows) replaces `Beige-<os>.tar.gz|zip` (stripped exe +
  COPYING) and writes `BUILD.txt` (build number, commit).
  A release build: `NEXT_RELEASE=1 cmake --build build-static` -- the title bar reads
  "Beige v0.3". It is read from the environment on every build, so the next build without it
  is a development build again. A release (owner, 2026-12-22; `Docs\Markdown\RELEASING.md` is the runbook, follow it
  whenever the owner asks for a release): `tools/release.sh prepare|check|build|publish N`. It tags `release-N` and
  `v<version>` (what development builds count from), pushes them with `master` (only when the owner
  says so), and builds side by side: `.github/workflows/release.yml` -- started by hand (owner,
  2026-11-11: nothing builds on a push or pull request) -- on GitHub's own runners, Windows x64
  (`tools/ci-release-windows.sh`: MSYS2 UCRT64, static Qt, the minimal FFmpeg), a Linux x86_64 AppImage
  (`tools/ci-release-linux.sh`: Ubuntu 24.04, so glibc 2.39 or newer; its own SDL3 and minimal FFmpeg) and a macOS 15
  arm64 .app (Homebrew, ad-hoc signed with `src/mac/entitlements.plist`); and the Haiku packages, `beige` and
  `beige_native`, .hpkg only, on the owner's second PC (`tools/haiku-release.sh` sends the commit over ssh,
  `tools/haiku-release-job.sh` runs in its WSL and builds in the beta6 VM). All carry build number B+1. No self-hosted
  runner: a public repository must not have one. macOS has a run of its own: when no Mac of GitHub's takes it within 10
  minutes (`$MACOS_WAIT`), `tools/release.sh` cancels it and starts it on WarpBuild (`macos_runner`, billed by the minute;
  owner, 2026-12-31). Up to 0.3 it also built
  Windows ARM64, Linux arm64, Intel macOS and Beige ISP; those jobs are in release.yml's history if wanted again.
  Beige ISP has its own releases (BeigeEmu/Beige-ISP). `Versions\Release-N` keeps the packages, notes
  and build number (never overwritten). The website's What's new page (`website/whats-new.html`) gets an article per release.
  `tools/make-release.sh N` still makes a local Windows-only release.
- Building on the second PC (owner, 2026-12-22): `tools/build-on-server.sh [branch|commit]`, in any checkout, builds a
  static Windows development build on the server over ssh (host `server`) and brings back
  `Builds\server\<label>\src\Beige.exe`, with `BUILD.txt` beside it. Without an argument it takes the
  checkout as it is, uncommitted changes included (`git add` new files first). The code goes as a git bundle: nothing
  goes to GitHub. The server keeps a worktree per label (`Worktrees\srv-<label>`), so the next build is incremental;
  `-r` removes it, `-c` builds from nothing, `-g` uses the gate for parallel builds, `-l` names the build.
  `tools/build-on-server-job.sh` is the server's half. No BeigeEmu repository uses self-hosted runners (Beige since that day, Beige ISP since 2026-12-25).
- Datasheet "shared gaps" (2026-11-02; `Info\Datasheet review - Beige.md`). New
  options, all off/old behaviour by default: `[Machine] cpu_pentium_f00f` (LOCK CMPXCHG8B reg hangs
  the bus, `cpu_bus_hung`; Intel Pentium/MMX/OverDrives only), the serial mice's "pnp" (PnP COM ID,
  DSR follows DTR; `beige/serial_pnp.h`, shared with `modem_pnp_string()`), the printers' IEEE 1284
  Device ID (`prt_1284.c`), the GUS's 16-bit daughter card (`daughter`, `codec_base/irq/dma`), the
  AZT2316R's `codec` (CS4231 3, AD1845 9). New devices: write-back Enhanced Am486/Am5x86 families,
  PPro 512 KB/1 MB (619h), PII Xeon 512 KB/2 MB, Cx486SLC/e (Cyrix SMM) / SLC2 / DLC2 / SRx / DRx,
  i386DX B1; `fdc_at_i82078`; RTL8139A/B/C; PRO/100 GD82551ER (last in its table); AC'97 AD1881A,
  AD1885, AD1886A, AD1980, AD1981A/B, YMF743, YMF753. `cpu_flags` (uint8_t) is full: the `CPU_L2_*`
  flags give CPUID leaf 2's L2 descriptor (`cpu_l2_descriptor()`); widen it before adding a flag.
  ATA 48-bit LBA only on disks over 2^28 sectors behind a bus-master controller. svga's
  `dac_render_post(svga, memaddr)` runs after `render` per line (TVP3026 colour key, Bt48x
  signature analysis). Voodoo3 3500 TV: a VPX 3225D, tuner and MSP 3440G (3415D on the PAL boards) on its I2C (2026-12-08, below), the
  Bt869 encoder (`vid_tv_i2c.c`).
  Round 2 (same day), each costing nothing unless armed/used: memory traps (`mem_trap.c`: an armed
  trap proxies the unbacked 4 KB granules it covers, re-added by `mem_mapping_recalc()` only while
  `mem_traps_armed`; PIIX4/4E device 11-13 ranges, VIA VGA activity A0000-BFFFF); 450GX auxiliary
  82454GX at 1Ah (`I450_GX_AUX_PB | (bus << 8)` params; no board uses it); M1543C CAh beeps through
  `speaker_set_beep()` (pitch is ours: counter 2's count, else 896 Hz), `ACPI_HOOK_SOFT_SMI` /
  `ACPI_HOOK_PWRBTN_CLEARED`; Headland CR3 (memory above it goes to the I/O channel); OHCI legacy
  emulation (Appendix B; `io_claim_read_value()`, KBC IRQs through `kbc_at_irq_gate`; A20State drives
  nothing); 82078 FORMAT AND WRITE; 8254 port 43h reads FFh, latch rules; 80186 chip-select waits
  (`cpu_808x_bus_wait`, NULL without an 80186 PCB) and TDRQ; MSR 79h latches a matching P6 update's
  revision (8Bh stays FFFFFFFFh without one, 86Box 8f2585140's workaround); debug_cmd `in`, `out`,
  `rdb`. Video input (`vid_vinput.c`: colour bars or a raw YUYV file, NTSC/PAL; options `vin_source`
  (default none), `vin_standard`, `vin_file`) feeds the Voodoo3 3500 TV's VMI capture (so Bob
  works), CL-GD5446 V-Port (and AccuPak display) and the ViRGE LPB (`virge->lpb`, kept out of the
  reset copy). PGC 3D pipeline, CONVRT, FLAGRD, MATXRD, IMAGEW in lists, TANGLE, TDEFIN, TEXTP,
  IMAGER (the firmware wins where it differs from the Technical Reference); BUFFER (4Fh) stored only.
  ATT20C504/505 extended registers and TEST. AC'97 `AC97_NO_MASTER` (AD1887; master volume is 04h);
  AD198x "jacks" option (default line out: 72h reads 0004h), JSMT muting, MSPLT. The Olivetti EGC
  is the M24's DEB option (PR 8651).
  2026-11-03: the M7101's 77h soft-SMI delay restarts on the 60h-63h standby events, watched only while
  it counts (I/O and memory traps, `pic_set_irq_callback`, `ACPI_HOOK_RING` from `acpi_gpe_event()`; C8h
  bit 0 masks them; USB, PCI_REQ/PHOLD, BUS_ACT, DRQ, GPI, NMI, INIT and SMIJ not tracked). AD198x jack
  pins change at run time (debug_cmd and automation `ac97 jacks <0-3> [codec]` / `ac97 state`,
  `ac97_codec_set_jacks()`): JS timers (278 ms, 250 on the AD1981A; a low counts at once), JSxST, JSxINT
  (status only: no Beige controller reads slot 12/6), AD1980 spread (forces LOSEL 0 / HPSEL 1) and
  down-mix as state only; controllers re-read volumes through `ac97_codec_update`/`_priv`, set beside
  `ac97_codec` (NULL on the CS5530, which reads them per buffer). Headland HT18/HT21 bank layouts: CR0
  bits 7:5, CR1 bit 6 and Rev C's CR6 bit 0 still read the installed memory, but the written values are
  kept and an address goes through `hl_alias()` -- the written layout's bank and RAS/CAS from the HT18
  pp. 69-71 MA tables (the owner's transcription, `Info\registers.xlsx`; C95 "BL0" is BK0, the Rev A/B
  4-way 256K row's T21/T22 are BK0/BK1, Rev C's 18M row taken as not interleaved), the installed devices
  keeping only the address lines they have; EMS pages carry the map register's bank and T14-T22 straight
  through (T = the translated address, HT21 pp. 79-80). Only `dev->alias` on the normal path; code runs
  from RAM (`hl_exec()`) only while written equals installed. Both BIOSes do probe (CR0 04h, CR1/CR6
  cleared, EMS pages past a bank's size): the AMA-932J's and Tandy 1000 RSX's mixed 3 MB now size in full.
  Still open: the AD198x EQ filter and 4:1:1 VMI input (no formula or
  layout in the datasheets), PGC SCAN (5Fh, undocumented). Not known yet: M1543C DDMA (73h),
  Mach64 YUV9, Banshee YUV411, P9100 buffer 1, IBTS/XBTS, YMF752 ID, the DEB's BLINK2 rate.
- Datasheet new devices (2026-11-02/03, section 4 of the same report; details, guest tests and what is
  still open per device are in its Completed list). Every one is new or only on boards that listed it as
  "not yet implemented"; existing machines and saved configs are unchanged.
  - Sound: C-Media CMI8330 (`snd_cmi8330.c`; ISA PnP CMI0001 -- WSS+OPL3, MPU-401 without an IRQ, game,
    SB16 -- card and on-board on the PC Chips M579/M729/M747; the `ad1848` `cmi8330` flag: I12 bit 6 opens
    I16-I31 in `xregs`, the FM-mute and I6/I7 mute bits ignored as C-Media's driver needs). Yamaha DS-1
    YMF724F/740C/744B/754 (`snd_ds1.c`; legacy SB Pro/OPL3/MPU/joystick with D-DMA and PC/PCI, the native
    engine switching banks only on MODE bit 1; PCI card, on-board YMF740C on the SE440BX-2 -- the MA30D's
    BIOS is the OTI-610 one, left alone).
    2026-12-26 (branch `ds1-86box`), from 86Box's DS-1 (dob205) into `snd_ds1.c`: one-shot voices (loop end =
    loop start), the voices' low-pass filter with its state, three effect sends into five slots, recording
    (ADC and REC slots with the loop volumes, the YMF754's direct recording), the rear pair folded into the
    front, S/PDIF registers without a user option, the play control table latched at the bank switch, the SB
    Pro mixer's coefficients (voice 4 dB under the FM) and defaults (99h; also in `snd_ymf7xx.c`). Option
    `sb_dma`: 0 (default) SB DMA works on every board, 1/2 only over the path SMOD selects (43h bits 4:3: 0
    PC/PCI, on a `MACHINE_SBLINK` board and with 1 only; 2 D-DMA). The output is a 48 kHz source of its own
    (`sound_source_add()`): as a stream source it was capped at the host's rate and ran 8% slow at 44.1 kHz.
    Such sources are captured with the main stream now (`tap_cls` in `snd_source.c`). Yamaha's Win98 driver
    4.07.1040 refuses the YMF754's ID 0012h by itself. Test: Sound.ds1_src.
  - Video: C&T 65545/65548 (`vid_chips_6554x.c`, not the HiQV 65554 code; `vid_chips.h` shares the XR15
    mask with the 82C45x; extended modes from XR28 bit 4 and XR06, the CRTC counts bytes; DR registers at
    83D0h, on PCI also at MBASE + 2 MB; on-board OP47 (BIOS in the system BIOS) and AR-B1476 (the
    ProX-1330's C&T BIOS 293)). C&T 69030 (`CHIPS_69030` in `vid_chips_69000.c`, pipeline A only;
    on-board on the RadiSys EM440). SiS 6326 (`vid_sis6306.c` `chip`; 62x5-style 2D, overlay, 3D;
    `sis6326_pci/agp/onboard` (M747); from SiS's driver: BAR2 relocated VGA, cursor mirror 8378h, turbo
    queue room in 82A8h, texture slots after the frame buffer; its 3D optionally on the host GPU: option
    `gpu_raster` "Draw 3D on the host GPU (Vulkan)", off, 6326 cards only, or `SIS6326_GPU=1` -- prepared
    triangles are batched on the accelerator thread and drawn by `vid_sis6326_3d_gpu.comp` (SPIR-V via
    `scripts/regen-sis6326-gpu-spv.sh`; its own Vulkan plumbing `vid_sis6306_vk.c`, a copy of nv_gpu_vk, `need_float64`) on a VRAM mirror,
    a workgroup per row, triangles in order, every float op as the CPU's (`precise`, `fdiv_cr`, x86 casts,
    the LOD's double log2 in fp64 with a status word sending a batch too near a rounding boundary to the
    CPU); drawn synchronously on 2D work, texture uploads, accel_sync, TSTATUS not idle and vblank; a
    triangle whose rows overlap, whose colour and depth meet, whose texture reads its own writes or past
    VRAM is drawn serially on the CPU (reasons logged at close); `SIS6326_3D_VERIFY=1` draws every batch
    on both and logs any differing bytes, keeping the CPU's, and for the first 12 such batches probes the
    first differing pixel on both sides (`sis6326_dbg` / the shader's `DBG` slots: coordinates, LOD, levels,
    texels, colour stages); `SIS6326_GPU_FULLUP=1` uploads all of VRAM each batch. A batch's write ranges
    stay disjoint (`sis6326_gpu_merge()`). Verified bit-exact in Win98 SE (SiS 4.10.1.0905, 1024x768x16):
    DxDiag's D3D7 cube and 3DMark 99 Max (707591 triangles, 14742 batches, 0 bytes differ; 70 batches to
    the CPU for LOD; report `Reports\Vulkan ports\sis6326.md`)) and the SiS 5597/5598 VGA (the 6326 minus
    3D/MPEG/TV/AGP, 1039:0200) with its chipset (`MACHINE_CHIPSET_SIS_5597` on `sis_5581*.c`, frame buffer
    carved from the top of RAM; the ASUS SP97-XV). Matrox G200 (`vid_mga.c` G100 path; WARP: below;
    DSTORG/SRCORG folded in by `mystique_g200_org_apply/undo`;
    `mystique_g200_sysmem_blit`; BES through `svga->overlay` and `mystique_g200_render`; card BIOS taken
    from the MiTAC 6110Zu (`vei8`) system BIOS, which now has it on board). `BEIGE_MGA_WARP_LOG=<file>`
    (branch `g200-warp`, 2026-12-27) logs what a guest gives WARP: drawing registers, program starts, vertices, and
    each different program as `<file>.<n>.bin` (`BEIGE_MGA_WARP_LOG_MAX` lines, 400000): under Windows 98 the
    drivers 4.33 and 5.55 send the same 8-dword vertices (X, Y, Z, 1/W, colour, specular + fog, U, V): on a VIA
    board by secondary vertex DMA, 5.55 on a 440BX through the CPU's pseudo-DMA window (`VERTEX window` lines), and
    5.55's OpenGL also by setup lists. A program loaded through WIMEMDATA goes in at once while its WIADDR start
    waits in the FIFO, so a late start can find the next program half loaded. 1E74h bits 1 and 3 (busy; `REG_WBUSY`) read 0, or 4.33 waits for ever after 3D.
    Since 2026-12-27 (branch `g200-warp-draw`) the triangles are drawn, on the CPU (`vid_mga_g200_3d.c`: `g200_3d_begin/triangle/span/flush`):
    WARP's program is kept but never run, as every known one does the same work; vertices come by secondary DMA, setup lists
    and the pseudo-DMA window. The drivers poll the list DMA with counted loops, so a list the host's thread reads late changed
    what they did (5.55 on a 440BX gave up list DMA and OpenGL, at random): `mystique_dma_poll()` waits for the thread when a
    guest polls PRIMADDRESS or STATUS without progress. PRIMEND written equal to PRIMADDRESS ends a stopped list (Windows 98 hung without it);
    its bit 0 does not restart the channel while a soft trap is pending. D3DCHK: 15 pass, 1 warn (MIPMAP), 0 fail with 4.33 and 5.55 on
    VIA and 440BX. 5.55 on a VIA or SiS chipset can still crash in its own soft-trap code (a wrong address sum in `G200.vxd`): not Beige's.
    Lines (branch `g200-lines`, 2026-12-27): Matrox's OpenGL has two programs for them, told apart by DWGCTL's opcode: AUTOLINE = pairs of
    8-dword vertices, LINE = strips of 4-dword vertices with their count in front, each drawn as two Bresenham lines that share the alpha.
    `mystique_g200_warp_line()` writes the drawing registers, and `mystique_g200_line_3d()` draws all shaded lines on the G200. A line started
    from the vertices must be counted in `blitter_submit_dma_refcount`, or the engine stays busy. WR60 is where pixels are sampled: FFFFh whole
    coordinates (Direct3D), 7FFFh centres (OpenGL). Test: `tools/cardtest` GLCHK (PERSP fails for the reference's fault, TEXWRAP as the
    driver never sets the clamp bits, LINESMST as the two smooth lines differently).
    Speed (branch `g200-speed`, 2026-12-27): pixels go in batches of up to 64 through separate loops (`vid_mga_g200_3d_kernel.h`, compiled for
    any processor and for AVX2; `g200_3d_no_avx2` = 1 forces the first), and up to 3 helper threads (`g200.pool` in `vid_mga.c`) share the rows of large
    triangles; `g200_3d_area()` returns -1, so one thread draws, when a texture, the Z and the colours overlap. A list's end
    (ENDPRDMASTS, soft trap) waits until the real chip would have drawn it (`g200.draw_ns`: 10 ns a pixel, more if its memory is the limit,
    667 ns a triangle; not with the setting `unlocked_3d`, off by default), and a STATUS read costs the guest 1/4 us of bus time, or 5.55's waiting loop eats the host. Test: `test_g200_3d_same()`.
    `Reports\3D and Vulkan\Matrox WARP - can it be emulated 2026-12-27.md`. Matrox Mystique/Mystique 220,
    Millennium II, G100 and G200 option "Draw 3D on the host GPU (Vulkan)" (`gpu_raster`, off; 2026-12-05):
    TRAP with ATYPE I/ZI/RPL/RSTR/BLK and TEXTURE_TRAP with I/ZI go to a compute lane (`vid_mga_gpu.c/.h`, kernel
    `vid_mga_gpu.comp`, SPIR-V `mga_gpu_spv.h`). The CPU walks each trapezoid's rows as `blit_trap` /
    `blit_texture_trap` do (`mga_gpu_walk`, registers left as the CPU leaves them) and hands one span per
    visible row; the kernel shades with doubles (needs `shaderFloat64`, else no lane), bit-exact with the CPU.
    Batches are drawn before any other blit, CPU access to a page a batch touches, VSYNC, and when the FIFO
    empties. Its Vulkan plumbing is its own (`vid_mga_gpu_vk.c/.h`, a copy of `nv_gpu_vk.c` with the
    float64 opt-in, `MGA_VK_*`), so a change to either needs no tests of the other's cards. The 2D TRAPs
    (branch `mga-fix`) are walked by `mga_gpu_walk_2d` as `blit_trap`'s RPL/RSTR/BLK loops (pattern row in
    the span's `z_lo`) and drawn by the kernel's `pixel_2d` (every BOP, TRANSC, the pattern, plane mask).
    Anything else (PWIDTH 8/24, TEXTURE_TRAPs not I/ZI, PWIDTH/TEXFMT/TEXCTL combinations it lacks, a 2D row
    past x 32767, over 4096 rows) is drawn on the CPU, each reason logged once and counted at close. `MGA_GPU_VERIFY=1` draws every batch again on the CPU from a
    snapshot (a cloned `mystique_t` through the real CPU functions) and logs differing bytes; 3DMark 99 MAX's
    whole benchmark on a Mystique: 10.6 M trapezoids, all on the GPU, 0 bytes differed. Its status screens'
    red word-shaped bars on a 4 MB Mystique are the driver's own: at 800x600x16 with Z16 and triple
    buffering no texture memory is left, so the font's quads come as flat TRAPs of pure red (DR4 007F8000h),
    on the CPU path the same. Test `MGA.Gpu3D`
    (`tests/video/mga_gpu_test.c`, random trapezoids on the 1064SG and G100). The 2064W has no 3D: no option.
    A PRIMEND write equal to PRIMADDRESS while a primary list is pending ends the channel with ENDPRDMASTS (branch
    `g100-opmode-dma`, 2026-12-20; an empty list): Matrox's Win98 driver 5.55 starts a list at start-up and
    stops it that way, and when the FIFO thread had not run it yet (busy or single-core host) the next PRIMADDRESS
    write dropped it with no end status and the G100 hung. `AFF` in `Work-Rigs\g100h\ctl.py` puts a rig on one core.
    `Reports\Matrox G100 driver 5.55 hang 2026-12-20.md`.
    Matrox Ultima VLB (MGA-Athena,
    `mga_ultima_vlb`; Matrox's SXCIEXT probe needs the Bt485 status ID 10b: `bt48x_set_id()`, this card
    only; Athena display mode counts start/offset in pixels; ILOAD data may come through the drawing
    registers -- `FIFO_WRITE_ATHENA_LONG`, as MGA24.DRV's REP MOVSD to 1C00h; misaligned VRAM-window accesses
    are split into bytes), Ultima PCI (`mga_ultima_pci`, Atlas 102B:0518; its CL-PX2085 taken as a Bt485,
    inferred) and Ultima Plus PCI (`mga_ultima_plus_pci`, 102B:0D10, `MGA_TVP3020` with
    `vid_ramdac_tvp3020.c`; its I/O0 drives the 8/6 input through `tvp3020_set_gpio()`). 3dfx Voodoo Rush (`vid_voodoo_rush.c` +
    `voodoo_rush_core_init()`, one TMU, CMDFIFO in frame-buffer memory, swaps on the AT25's vsync; card
    `voodoo_rush_at25_pci` in `vid_alliance_promotion.c`; DirectDraw flips poll XR1FC bit 21, which must
    read 0 when idle; any register/status read wakes the FIFO thread; debug_cmd `dev pm rush`). Alliance
    AT3D 3D engine (`vid_alliance_3d.c`, `pm3d_*`, AT3D card only: XR300-3FF, texture LUT at aperture +
    FFF400h; Gouraud colours R=W, G=U, B=V as the driver loads them; debug_cmd `dev pm 3d`). Alliance's
    Direct3D needs an AT3D BIOS: it asks INT 10h AX=3006h for 643Dh, and the AT25 BIOSes (Stingray 4.35,
    GA-RUSH6) answer 6425h, so the driver turns 3D off. The AT3D card defaults to Alliance's own
    `alliance_430` (owner, 2026-11-03; it was `stingray_435`, so a saved config without a `bios` key now
    gets 4.30); the Voodoo Rush card keeps `stingray_435`. XRE0 colour correction
    and the 32-entry secondary palette (3C7-3C9 with XRE0 bit 5) are applied in `dac_render_post`. Alliance's
    own AT3D BIOSes (`alliance_430`, 4.30.00 Build 29; `alliance_230`) give Direct3D too; on the AT3D, XRD0
    bit 6 drives SCL at bit 3's level and bit 5 SDA at bit 4's, bits 3/4 read the pins (both
    BIOS families; it was swapped, from X.org, and the 4.30 BIOS's DDC/I2C probes stalled POST). SR28
    gives PMPOINTER bits 17:10 (the I/O window reaches XR400-7FF); autoreset is done; 3D jitter
    (XR300 bit 5) and dithering (6/7) use our own patterns (the chip's are not known); MIP maps are not
    done (layout not known, the driver never enables them). Option `gpu_raster` (AT3D only, off; 2026-12-04,
    `Reports\Vulkan ports\at3d.md`): the 3D engine's triangles run as batches on the host GPU through
    `vid_alliance_vk.c` (its own copy of the plumbing; `need_float64`: a device with shaderFloat64), kernel `vid_alliance_3d_gpu.comp`
    (`scripts/regen-at3d-gpu-spv.sh`), double precision in the CPU's order, so bit-exact with the CPU
    renderer; each invocation owns pixels x mod g, y mod g (g 64 with tiled Z). `pm3d_sync()` waits for the
    batches before any other VRAM access: `pm_vram_read/write` (2D engine), the LFB's VRAM, the banked window
    (svga handlers wrapped while the option is on), TLUT loads, bounding boxes, vsync. Feed-forward dither,
    bounding box checks, the polygon log, textures or Z overlapping what is drawn and bytes past VRAM stay on
    the CPU (first time logged, counts in `dev pm 3d gpu`); Z exactly on 16-bit colour (Alliance's driver for
    applications without a Z buffer) is batched. `AT3D_GPU_VERIFY=1` replays every batch on the CPU and
    compares; test AT3D.Gpu3D. `vid_alliance_3d.c` is built with `-ffp-contract=off`. S3 Savage4
    (`vid_s3_savage.c`, `savage4_manli_agp`/`_dh_agp`; its own 3D register set at BCI 1Eh-39h, event tag 1
    = BCI 98h bit 22 into status word 1 bits 31:16, the queued flip taken at once). ATI Rage XL (4752h on
    the Rage Pro core, extended VPLL, DDC on LT_GIO) and Rage LT Pro AGP (`mach64_ragelt_agp`, 4C42h,
    `MACH64_FLAG_RAGELT`; `MACH64_LT_REGS()` covers both chips' LCD index/data, VPLL and 4Ch alias; PLL
    reference 29.498928 MHz; the hardware I2C engine's bits from ATI2VXAE.VXD, undocumented; DDC clock on
    GPIO_15, data on GPIO_16 -- the XL's reverse; VGA CR12 aliased into CRTC_V_TOTAL_DISP 23:16; the
    TheRetroWeb BIOS dump's last byte is fixed at load (its upper half sums to 06h and Award skips it)). Oak OTI-087
    (`oti087_vlb/isa` in `vid_oak_oti.c`; index 0 reads revision 2 for Oak's drivers; SC15025 DAC; true
    colour stored G,R,B; cursor not drawn) and on it the Weitek Power 9000 Diamond Viper VLB (`viper_vlb`;
    `p9000_core_*` in `vid_p9100.c`; sequencer 12h shows the P9000, 3CDh pages it at A0000h; the BIOS image's
    A7-A9 unscrambled; the Win3.1 drivers take every mode from `C:\VIPER\VIPER.INI`) and Viper PCI (`viper_pci`,
    100E:9001; Diamond's Win9x drivers refuse a memory base above A0000000h, so it needs a board whose BIOS
    puts PCI memory there, e.g. `plato`). 12h bit 2 (PCI +200h bit 0) opens the A0000h page on both.
  - 3Dlabs Permedia 2 (report section 2): the video streams unit -- VSConfiguration
    modes (a ROM access drops it to mode 0), Stream A capture (VRef/HRef windows, double/triple buffers
    that never take the host's, 2:1-8:1 scaling, mirror, field discard/combine, line interrupt bit 9),
    Stream B TV out (encoder timing, every colour format, interrupt bit 8; `dev p2 tv <file.bmp>`
    saves it, GammaCorrect stored only), the GP bus timing out, the DDC/VS serial-bus monitors (Start/
    Stop/LatchedData/DataValid, interrupts 11/10). Option `vivo` (default None) puts the Voodoo3 TV's
    SAA7114/Bt869 (`vid_tv_i2c.c`) on the VS bus: the decoder feeds `vid_vinput.c` into Stream A. VTG
    InterruptLine raises bit 5; VideoControl reads BypassPending/GPPending. `dev p2 vs` dumps the unit.
    Win2000's perm2 driver passes DxDiag; no Win9x driver fits these boards (Creative's checks its own).
    3D on the host GPU (2026-12-04, option "Draw 3D on the host GPU (Vulkan)", `gpu_raster`, off; report
    `Reports\Vulkan ports\permedia2.md`): a 3D trapezoid or rectangle (`r->use3d`) is walked in
    `p2_raster_start/continue` as `p2_raster_run()` would (`p2g_capture()`: the raster state ends where the
    CPU leaves it; the span error folded into each span's start values) into a batch of register states,
    primitives and spans; `vid_permedia2_gpu.comp` (SPIR-V via `scripts/regen-permedia2-gpu-spv.sh`) is
    `p2_fragment_3d()` per pixel, each row's spans in capture order, byte-masked atomic VRAM writes. S/T are
    integers reproducing the CPU's doubles exactly (`vid_permedia2_gpu_coord.h`, shared by C and GLSL; test
    `Permedia2.GpuCoord`), so the device needs shaderInt64 (`p2_vk_desc_t.shader_int64`, `vid_permedia2_vk.c`, its own copy of the plumbing). A batch runs
    synchronously whenever anything else touches VRAM (`P2_GPU_SYNC`: p2_fb_read/write, the LFB and VGA
    apertures, the video streams, vsync, `dev` dumps, reset, close); only its FB/LB/texture ranges go up and
    its FB/LB ranges come back. Primitives the lane does not take run on the CPU, each reason logged once
    and counted (`p2g_why_names[]`: other primitives, packed reads, host-memory textures, LB source reads,
    odd pitch, x outside [0, pitch), S/T/Q past 2^52, colour/depth/texture bytes that meet). The shader's
    `shade` word holds the shade flag in bits 7:0 and the pixel size in 15:8 (testing the whole word made
    every flat primitive black, alpha 0). `P2_GPU_VERIFY=1` draws every batch again on the CPU from the same
    VRAM, compares and keeps the CPU's bytes; `P2_GPU_VERIFY_DUMP=1` logs the first differing batches'
    primitives, spans and bytes. Verified: Win2000 perm2, Final Reality 1.01 (D3D, P55C 233): 5008 batches,
    2.89 M primitives on the GPU, 373 on the CPU (overlap), 0 bytes differed.
  - NVIDIA RIVA 128 (report section 2): PME is a register file (an idle media port); PMC INTR_EN_0
    is a 0/1/2 field resetting to 0, the INTR_0 SOFTWARE bit is read/write, INTR_READ_0 at 160h; NV_USER reads
    only FREE (10h) and zeros. RAMRO reason codes stay unverified (no document covers PFIFO/RAMRO).
  - NVIDIA RIVA TNT/TNT2 (section 3): PME is `nv4_pme.c` (was `nv4_stubs.c`), an idle media port as on the NV3;
    its INTR_0/INTR_EN_0 feed PMC's PMEDIA bit. The NV5 straps are laid out
    differently (bit 0 PCI pinout, 10:9 AGP 4x/sideband -- the AGP status register follows them -- 14 32 MB BAR1, 15 set);
    the TNT's already matched. Vanta cards `nv5_vanta_pci`/`_agp` (10DE:002C rev 15h, 64-bit, 8/16/32 MB;
    BIOS models Inno3D 3.05.00.10 (default), Gainward 2.05.13, Sparkle Vanta LT, from TheRetroWeb). The
    TNT2/Vanta second serial port (CR37 out, CR36 in) reads back as driven with nothing on it -- BIOSes that
    bit-bang it waited ~1.5 s per SCL edge (ELSA TNT2 first frame 13.5 s, now 2.5 s); the TNT has one port.
    `nv4_pfifo_kick()`: PFIFO writes and PGRAPH writes that resume the pipeline restart the pullers 2 us later,
    not inside the write -- the resman's context-switch handler turns CACHE1 pulling on and then acknowledges
    PGRAPH_INTR as read, so a NOTIFY completed inside that write was acknowledged unserviced and DirectDraw
    spun on its notifier (the old DxDiag hang); DMA PUT writes still run at once. debug_cmd `dev regs N r`
    logs reads too. RIVA 128: RAMRO entries per envytools' rnndb (`nv1_pfifo.xml`, local zip in
    Specs\Video\NVIDIA), one reason each (0 FREE write, 5 reserved, then 1/2/3; the order is inferred,
    "caught lying" not modelled); reading an NV_USER method leaves an illegal-access read entry, returns 0.
  - NVIDIA GeForce 256 (NV10, 2026-11-21; plan and phases in `Reports\GeForce 256 (NV10) AGP
    emulation investigation 2026-11-21.md`): `NV4_CHIP_NV10` in the TNT code: the BIOS, DOS and NVIDIA's Windows
    2D/DirectDraw driver, its video overlay, (phase 3) pre-transformed Celsius 3D and the tile regions. Cards `nv10_geforce256_agp`
    (10DE:0100, SDR: Leadtek WinFast V03.02.2000 (default), ABIT Siluro, ELSA ERAZOR X 7.06 ASN/PSN -- the PSN
    image differs only in its subsystem ID) and `nv10_geforce_ddr_agp` (0101h: ELSA ERAZOR X2 7.02/7.05), 32/64 MB,
    PCI revision 10h. PMC_BOOT_0 is 010n00B1h (chip 10h, device
    id bits 17:16, mask B1); the straps (PEXTDEV_BOOT_0) have AGP 4x/sideband/fast writes at bits 9/10/11,
    DISABLED when set, 17:16 the BAR1 size (128 MB here), OVERWRITE at bit 31 (value 15:0; `nv4_straps_cur()`);
    the AGP status adds FW (bit 4) and the command register keeps FW_ENABLE. PFB is a register file
    (`pfb_nv10[]`, 100000h-1003FFh): CFG0 bit 0 the DDR flag, 10020Ch the memory size in bytes (as nouveau and
    XFree86 `nv` read them), tile regions below. The RMA window reaches 64 MB above the registers. All six
    BIOSes POST (BMP 5.1 init scripts; no register they poll is missing) and boot DOS; Quake 1.08 runs in the
    BIOS's VESA modes (timedemo 640x480 46.9, 800x600 38.3, 1024x768 21.1 fps on a Pentium II 400). Rig:
    `Work-Rigs\nv10\dos-6bxd` (GA-6BXD, DOS).
    Windows (phase 2): 32 channels (`nv4_nchannels()`, 5-bit ids: `nv4_chid_mask()` in PUSH1, RAMHT entries,
    CTX_USER 28:24, the channel areas; MODE/DMA/SIZE 32 bits); RAMFC with REF_CNT at 08h and the rest a word
    down (DMA_INST with the DMA count in 31:16 at 0Ch); method 50h sets the reference counter in the puller
    (CACHE1_REF 3248h, channel area 48h); pushbuffer headers 010 in 31:29 are non-increasing (DMA_STATE bit 0).
    PGRAPH: the NV10's moved registers (CTX_CONTROL 144h, CTX_USER 148h, CTX_SWITCH 14Ch, CTX_CACHE 160h,
    DEBUG_2 620h, SURFACE/STATE/NOTIFY 710h-718h, FFINTFC_ST2 764h) are translated to the TNT's addresses at
    the MMIO entry (`nv10_pgraph_xlate()`), its own registers kept in `pgraph_nv10[]`; TRAPPED_ADDR is method
    12:2, subchannel 18:16, channel 24:20 (`nv4_trapped_addr()`). Its 2D classes are the TNT's renumbered
    (`nv4_class_alias()`, `NV4_GR_CLASS()`: 62h=42h, 93h=53h, 9Fh=5Fh, 94h/95h=54h/55h, 88h=38h, 8Ah=65h,
    89h/63h=77h). Cursor: the driver sets PCRTC_CURSOR (60080Ch, address) and CURSOR_CONFIG (600810h; bit 8
    in the framebuffer, 16 64x64, 28 alpha blend). An NV10 cursor set up there is 32-bit A8R8G8B8 when CUR_BPP
    (bit 12) is set, or on a 32 bpp display with PRAMDAC_GENERAL_CONTROL bit 12 (ALT_MODE) set; else 16-bit
    A1R5G5B5 (`nv4_cursor_bpp()`; inferred, 2026-11-25). Both drivers' resource managers (21.83 nvcore.vxd,
    45.23 nv4_mini.sys) share one cursor routine: CUR_BPP and GENERAL_CONTROL bit 29 only on chips past the NV10,
    so a GeForce 256 always gets 02000100h (32x32) or 04010100h (64x64). 21.83 at 32 bpp sets ALT_MODE and
    writes ARGB images; 45.23 at 32 bpp clears it and writes A1R5G5B5 ones, and at 16 bpp (ALT_MODE = 565:
    the Bubble demo, 64x64) writes A1R5G5B5 too -- each read as 32-bit showed as two half-size copies.
    Shown (`nv4_cursor_shown()`) by CR31 bit 0, as on the TNT, or by CURSOR_CONFIG bit 0: 71.84 (Win9x) leaves
    CR31 at 0 and uses that bit alone, clearing it while Windows draws the pointer itself (dragging an icon).
    21.83 at 16 bpp is unchecked. GENERAL_CONTROL keeps only bits 11131131h of a write (bits 29/30 dropped);
    `Reports\GeForce 256 launch demos 2026-11-25.md`. Also 2026-11-25: cube map faces clamp at their edges
    whatever the address mode (`nv10_cel_tex()`; inferred: Crystal Ball sets wrap and drew dotted face seams).
    A PCRTC_START write with PCRTC_CONFIG bit 0 clear takes effect at once (`nv4_flip()`): svga loads the next
    frame's first line at vertical sync, 45.23 flips later in the blank (line 771 of 768), and the flip came a
    frame late while the program redrew the old buffer (X-Isle's half-drawn frames); the CRTC start registers
    stay latched at vertical sync. GPU lane (same day): each kernel invocation walks to its own next covering
    span (a workgroup shades as often as its deepest pixel is covered: Bubble's sphere 14.9 -> 6.5 ms of GPU
    time a frame), screen-to-screen copies only GPU batches touch go on the GPU queue (`nv4_gpu_copy`,
    `NV4_GPU_NO_COPY=1`), vblank/touch waits stop at the last batch reaching their bytes
    (`nv4_gpu_wait_range`), 8 batches in flight; 'dev 3d' gives GPU waits by cause. T&L on worker threads
    (same day, `nv10_celsius.c`'s T&L queue): vertex methods gather attributes on the emulation thread and queue
    them; chunks of 128 go to `NV10_TL_THREADS` workers (default 3, 0 = none) running `nv10_xf_compute()`
    (`xf_vertex` without the cache, which stays on the emulation thread: hits and repeats within the queue are
    not computed; `nv10_xf_vc_t.pend`). `nv10_tl_drain()` waits for them and runs `exact_out()`, clipping and
    setup in submission order before any other method (`nv10_tl_keeps()` in `nv4_pgraph_method()`), at every
    `nv4_3d_flush()` and at close; a reset drops the queue. Same bytes (Boxster and Fire Truck screenshots
    identical with 0 and 3 workers); Boxster 7% -> 22%, Fire Truck 8% -> 25% (6 workers no better: the
    emulation thread is then the guest's command writes, the FIFO and setup). NVIDIA 21.83 (`Driver ISOs\NVIDIA
    Detonator XP Win9x driver 21.83.iso`) on Win98 SE (`Work-Rigs\nv10\w98-ax59pro`, AX59Pro, P55C 233):
    desktop at 1024x768 in 8/32 bpp, DxDiag "NVIDIA GeForce 256", DirectDraw/Direct3D/AGP texturing enabled,
    DirectDraw test all successful.
    Celsius 3D (class 56h, phase 3, first stage): `nv10_celsius.c` keeps the methods per channel (`nv4->cel[]`,
    `nv10_cel_t`, by method / 4) and assembles primitives (triangles, strips, fans, quads, quad strips, polygons;
    points and lines as screen-aligned quads, POINT_SIZE 3ECh / LINE_WIDTH 380h in eighths of a pixel, never
    culled) from inline arrays (BEGIN_END 17FCh, data from 1800h: a dword per attribute word
    from the HIGHEST attribute down, the position last -- 21.83 sends u, v, specular, diffuse, x, y, z, 1/w),
    vertex buffers (13FCh, BATCH 1400h, element indices E00h/1100h, through DMA_VTXBUF 18Ch/190h; the fetch
    counts VTXBUF_OFFSET from the start of the DMA object's first page WITHOUT the object's adjust,
    `nv4_dma_read_page()`, unlike the pusher: 21.83 puts D3D vertex buffers in a PCI page-table object with
    adjust 100h, and with the adjust added 3DMark 99's game tests drew shards / nothing, 2026-11-22) and
    immediate-mode attributes (DFCh, C00h-CECh, the position's last word sends the vertex; begins DFCh, 10FCh,
    13FCh, 17FCh); an attribute with no fields takes its current (immediate) value (`nv10_attr_t cur`).
    Transform and lighting (phase 4, `process()`; from `Reports\NV10 Celsius reference 2026-11-21.md`, the
    envytools model and Mesa's NV10 driver): TL_MODE (3E8h) bit 0 = pass-through (window x, y, z, 1/w, what
    21.83 sends for D3D TL vertices), bits 1/2 = divide texture unit 0/1 by q (rnndb's "VIEW_MATRIX_ENABLE"
    names are wrong). Transformed: clip = PROJECTION (500h, the whole MVP-viewport product, rows 4 words
    each) x pos; window = clip.xyz / w + VIEWPORT_TRANSLATE (6E8h) + 2047.5 (D3D centres; Mesa's depth range
    in depth-buffer units is scaled back to 0-1 when DEPTH_RANGE far > 1); eye position = MODELVIEW (400h) x
    pos, normal = INVERSE_MODELVIEW rows (480h) x normal. Lighting (314h): ENABLED_LIGHTS (3BCh, 2 bits: 1
    infinite: direction +34h and half vector +28h; 2 local / 3 spot: position +5Ch, attenuation +68h; spot
    factor (s + k0) / (s k1 + k2), s = k3..5 . L + k6, from +40h-+4Ch), light colours (+0, +0Ch, +18h)
    already light x material, scene = LIGHT_MODEL_AMBIENT (6C4h) +
    MATERIAL_FACTOR (3A8h) per COLOR_MATERIAL (298h), specular = the driver's rational fit of s^shininess
    (MATERIAL_SHININESS 6A0h-6B4h), separate specular (294h bit 1). Texgen (3C0h, planes 600h) and texture
    matrices (3E0h, 540h); fog from the eye distance (2A0h, 29Ch, coefficients 680h, Mesa's fits). Primitives
    are clipped (polygon clipping in clip space) against w, the near plane and a guard band; passed-through
    vertices with 1/w <= 0 or z outside 0-1 are made homogeneous ((x, y, z, 1) / (1/w)) and clipped the same
    way. The default T&L path is exact (`nv10_xf.c`, 2026-11-21): envytools' NV10 pipe model (MIT) ported --
    the transform's reduced-precision sums and its RCP/RSQ tables, the lighting unit's own float format, f2b
    colour conversion, vertex blending with MODELVIEW1 (440h/4C0h) and the weight, spotlights, texgen and the
    NV10 texture-matrix q quirk, fog inputs; `nv10_xf_build()` loads the methods into the pipe's registers
    once per state change. `BEIGE_NV10_FLOAT_TL=1` takes the plain-float path above instead.
    Made faster with the same output bits (2026-11-22, branch `nv10-xf-speed`): fast paths for finite operands in the
    multiply/sum helpers (the general code kept for infinities and NaNs), `nv10_xf_build()` working out what a vertex
    needs from the mode words (`need_*`, the lights the loop reaches, texgen modes, spot vectors, matrices by column)
    so `nv10_xf_vertex()` computes only that, SSE2 for the matrix products and the vec4/lighting lane operations
    (`NV10_XF_SCALAR` compiles it out), and a 128-entry vertex cache keyed on the attributes' bits (`vc`, a
    generation `vc_gen` bumped by every build). About 3x per vertex, 7-8x on indexed meshes. Proof:
    NV10.TransformLighting (`tests/video/nv10_xf_test.c`, `nv10_xf_tests [states] [vertices] [bench] [helpers]`)
    compares it with `tests/video/nv10_xf_ref.c`, the engine as first ported (frozen: never edit it), on random
    and realistic states and vertices (memcmp of every output) and the helpers on edge operands, then times both;
    NV10.TransformLightingScalar the same without SSE2. Any change to nv10_xf.c must keep both passing.
    Triangles go through the TNT batch (`nv4_3d_cel_triangle()`, cls 56h) with a draw state from
    `nv10_cel_make_state()`: render target from DMA_COLOR/ZETA + offsets, RT_PITCH, RT_FORMAT (1/2 X1R5G5B5,
    3 R5G6B5, 4/5 X8R8G8B8 -- 21.83 renders D3D's X8R8G8B8 into 4 --, 8 A8R8G8B8), RT_HORIZ/VERT and the eight viewport clip windows (window space biased by 2048; the
    driver's -2047.5 offset makes D3D pixel centres, origin 0); textures 0/1 (swizzled formats, NV10 format 3
    = X1R5G5B5 though rnndb lacks it; DXT, RECT and cube maps below); GL enums mapped to the TNT's D3D codes. Shading:
    `nv10_rc_shade()`, the register combiners (NV_register_combiners: 8 mappings, dot products, mux, scale
    and bias, spare0 alpha from texture 0, final combiner with E*F and spare0 + secondary); RC_OUT_RGB(1)
    29:28 is the number of general stages (envytools' hardware tests: 1 or 2; 21.83 uses 1). The combiners
    work in integers at the hardware's precision (signed 9-bit components, -255..255 for -1..1; products
    rounded as mul8, magnitude-symmetric; bias -128, x1/2 halves toward zero; outputs clamped), mirrored
    operation for operation in the Vulkan kernel (`rc_shade` in `nv4_pgraph_3d_gpu.comp`, the RC words in
    `nv4_gpu_state_t`), so Celsius batches take the GPU lane too (2026-11-21, bit-exact under
    `NV4_3D_VERIFY=1`). `NV10_CEL_DEBUG=n` logs the first n triangles and
    their state; debug_cmd `dev celtris N` does the same at run time, `dev cel` dumps every channel's Celsius
    methods (180h-D3Ch; it has shown power-on values while a program ran, so prefer pick's dump), `dev pick X Y N`
    logs the next N triangles over pixel X, Y (vertex indices, offset, state, r, and the channel's Celsius
    methods as the triangle saw them), `dev vram OFFSET LENGTH FILE` (hex) saves VRAM bytes to a file (textures: swizzled, Morton order
    with x in the low bit). DxDiag's Direct3D 7, 8 and 9 tests all pass (the 8/9 ones through hardware T&L: a lit,
    textured, perspective cube). 3DMark 99 MAX draws both game tests right (2026-11-22; a Riva 128 rig,
    `Work-Rigs\nv10\w98-nv3-3dm`, gave the reference frames).
    Textures (2026-11-22, `nv10_cel_tex()`, report `Reports\GeForce 256 (NV10) textures 2026-11-22.md`): DXT1/3/5
    (0Ch/0Eh/0Fh: 4x4 blocks, linear, decoded per block with a one-block cache in the texel cache; DXT1 with
    colour0 <= colour1 has transparent black), RECT 10h-13h (linear, NPOT_SIZE 240h / NPOT_PITCH 230h, one level,
    clamped, texel coordinates as Mesa's GL_TEXTURE_RECTANGLE uses them; 21.83's Direct3D reports no NPOT, so only
    the unit test covers them) and cube maps (TEX_FORMAT bit 2: six faces +X -X +Y -Y +Z -Z one after another,
    each with its mip chain, 128-byte aligned; the face and its LOD per pixel). Levels follow Mesa's layout (a
    level over 16 bytes 64-aligned), the level count is 15:12 clamped to the full chain, NV10 minify 4/5 are GL's
    order (swapped for `nv4_sample()`). Cube maps need a third coordinate: `nv10_cvtx_t.tex[u][2]`,
    `nv4_d3d_vtx_t.tr[]`, attributes `AT_RT0/AT_RT1` (evaluated per pixel only for a cube state, on the CPU after
    the first `AT_PLAIN` 14; the GPU kernel's record `nv4_gpu_tri_t` carries all `AT_KERNEL` = 16). A cube unit's direction is (s, t, q), undivided: r is not
    used (`TEX_CUBE()` in nv10_celsius.c, inferred from 21.83, which sends q = r for pretransformed vertices and,
    for D3D's CAMERASPACEPOSITION under hardware T&L, eye-linear S/T/R with a texture matrix that makes r = 0 and
    q = eye z, always with TL_MODE's divide on). A vertex format with fewer than 4 coordinates keeps r; the exact
    path hands the undivided coordinates over in `nv10_xf_out_t.texraw`.
    Raster state (2026-12-26, branch `gf256-six`): POLYGON_MODE_FRONT/BACK (38Ch/390h: 1B00h point, 1B01h line, 1B02h
    fill) with EDGEFLAG (CECh; strips and fans draw every edge, a polygon's closing edge comes at its end) in
    `window_polygon()`, after clipping; polygon offset (enables 330h point, 334h line, 338h fill, FACTOR 384h, UNITS 388h)
    as OpenGL's factor * slope + units / (depth steps); CULL_FACE 408h drops both faces. BLEND_EQUATION (350h, `blend_eq`)
    and BLEND_COLOR (34Ch) with the constant factors 8001h-8004h, in the CPU and the GPU kernel. Clip windows 0-7 (2C0h/2E0h,
    CLIP_MODE 2B4h: 0 inside any, 1 outside all): `nv10_cel_windows()`; a write to window i also sets i+1..7; several
    windows cut a row into runs (`nv10_win_runs()`), so the kernel sees plain spans. A colour key per texture unit (2ACh/2B0h).
    `nv4_3d_notify()` (notifies and PFIFO's reference counter, method 50h) submits queued vertices and batches that read
    system memory. PCRTC_START covers the card's whole memory (64 MB), and 2D surface
    addresses are 27 bits wide (`nv4_offset_mask()`): the drivers clear the depth buffer, at the top of 64 MB, as a 2D surface.
    NVIDIA's 21.83 and 71.84 offer no signed texture format for this
    chip (Direct3D 7's list, Direct3D 9's checks) and no public source names one: none is emulated. Tests: NV10.Raster, NV10.ReferenceCounter;
    in a guest `Test-Programs\nv10-raster` (the workspace).
    The GPU lane samples RECT and DXT too (2026-11-22, bit-exact): `texel()` in `nv4_pgraph_3d_gpu.comp` hands
    them to `texel10` (`wrap10` = `nv10_wrap` for any size, RECT's linear addressing, `dxt_texel` decoding the one
    texel per fetch in integers as `nv10_dxt_decode`, DXT1 three-colour mode and transparent black included); the
    arena holds `t->size` bytes, which cover the DXT blocks and every level. `nv4_gpu_tex_t` gained layout, dxt,
    rw, rh and pitch at its end (31 words; the state 127). Their states take kernel variants with V_TEX 3 (both
    stages plus these paths; `gpu_state_key`, 32 variants + serial), so TNT runs compile them out; a bilinear
    footprint's four texels are one `texel()` in a loop, which keeps the SPIR-V near its old size. Cube maps
    too (`nv4_3d_tex_ext()` is gone): `cube_face`/`cube_st` (divides through `fdiv_cr`) and the LOD from the
    face coordinates one pixel over in `cube_coords`, the face reached through `g_face` (`face * face_size` in
    the arena), one `sample_tex` per stage; `nv4_gpu_tex_t` adds cube and face_size (33 words; the state 131)
    and `nv4_gpu_tri_t` grows to 16 attributes (204 bytes). Proof: NV4.Gpu3D (`tests/video/nv4_3d_gpu_test.c`,
    `test_nv10_rect/dxt/mixed/cube/cube_mixed`, the cube ones: A8R8G8B8, R5G6B5, DXT1 and DXT5 cube maps with
    mips under perspective on either unit, five filters, mixed with RECT, DXT and swizzled textures);
    RECT of all four formats at odd sizes and odd pitches with coordinates past
    every edge, DXT1/3/5 with mips (square and not) under all six minify filters, both magnify filters and every
    wrap, a DXT1 of three-colour blocks only (transparent black), and both mixed with swizzled textures in one
    batch, each batch on the lane and on the CPU with no byte differing. `NV10_TEX_DEBUG=1` logs each new texture
    setup. Tests: NV10.Textures (`tests/video/nv10_tex_test.c`); `Test-Programs\nv10-tex` (`Driver ISOs\NV10
    texture test (nv10tex).iso`, a C-runtime-free D3D9 program for a P55C) draws DXT1 mips, DXT3/5 alpha and
    cube maps (pretransformed and hardware T&L, 2026-11-22) correctly on `Work-Rigs\nv10-tiling\nv10-tiling-w98-ax59pro`. INDEX8 (0Bh, 2026-11-22): swizzled 8-bit indices into a
    palette of 256 A8R8G8B8 words at PALETTE_OFFSET (250h + 4n; bits 31:6 the offset, bit 0 the DMA object: clear
    DMA_TEX0 at 184h, set 188h), looked up after the colour-key test and before filtering (`nv10_pal_entry()`,
    cached per `nv4_3d_tcache_t`; on the GPU lane the palette is gathered into the arena as a 1 KB texture of its
    own, `nv4_gpu_tex_t.pal_base`). Seen from 21.83's OpenGL ICD (GL_EXT_paletted_texture: the palette 400h before
    the indices, bit 0 clear); bit 0 selecting DMA_TEX1 is inferred from envytools' valid-bit mask. Tests:
    `test_index8` (nv10_tex_test.c), `test_nv10_index8` (nv4_3d_gpu_test.c) and `Test-Programs\nv10-palette`
    (`Driver ISOs\NV10 palette test (nv10pal).iso`: paletted vs RGBA reference panels, identical pixel for pixel).
    Texture from CPU (class 7Bh, `nv4_class_tfc()` in nv4_pgraph_2d.c, 2026-11-22): how 21.83's OpenGL ICD loads
    every texture level. Surface context 184h (a swizzled or pitch surface), point 304h, size 308h (h 31:16,
    w 15:0), clip 30Ch/310h (x or y 15:0, width or height 31:16), data from 400h: raw texels in the destination
    surface's own format (so format 300h is ignored), written as a straight copy. Inferred from the ICD's pushes;
    without it Quake III drew with stale VRAM. 3DMark 2000 (DX7 hardware T&L, 1024x768x16) scores 3086 and the
    Quake III demo's timedemo (demo001, 640x480) runs at 33.2 fps on the P55C-233 rig, both drawing correctly.
    Inferred rules checked (2026-11-22, `Reports\GeForce 256 (NV10) inferred rules checked 2026-11-22.md`,
    `Test-Programs\nv10-verify`: `nv10v caps|tex|cube|depth [16] [d16|d24|d32]` (D3D9) and `nv10mip [16|32]` (OpenGL),
    `Driver ISOs\NV10 verify test (nv10v).iso`, rig `Work-Rigs\nv10-verify\nv10v-w98-ax59pro`):
    - Textures DO add the DMA object's adjust (unlike the vertex fetch): 21.83 puts D3D textures that no longer fit
      in VRAM in system memory through the same PCI page-table object as the vertex buffers (word 0 10021002h, adjust
      100h; offsets 420400h, 520500h...), and they draw like the VRAM copies only with the adjust (without it every
      texel moved). Palettes, render targets and TFC uploads were only ever seen through adjust-0 VRAM objects.
    - Cube maps under hardware T&L: CAMERASPACENORMAL and CAMERASPACEREFLECTIONVECTOR (also through a texture
      matrix and TTFF_DISABLE) match CPU-computed coordinates pixel for pixel; 21.83 sends REFLECTION_MAP texgen
      with a texture matrix putting r in q. LOCALVIEWER FALSE changes nothing in what the driver sends (the
      chip's reflection always uses the local eye vector), so that panel differs from D3D's non-local formula.
    - TFC (7Bh): every level of 9 GL internal formats, 64x64 and 64x8 chains down to 1x1, at 16 and 32 bpp, draws
      right; the small levels come through a pitch surface (62h) as whole short rows with the clip picking the
      level. TEX_ENABLE's MIPMAP_MIN_LOD (29:26) / MAX_LOD (17:14) are honoured (`nv10_cel_tex()`: the texture is
      described from level min, max - min + 1 levels): the ICD sets min = max = n for GL_TEXTURE_BASE_LEVEL =
      MAX_LEVEL = n, D3D max = levels - 1.
    - Depth follows the colour format: 21.83 accepts X8R8G8B8 + D16 (CheckDepthStencilMatch) but allocates a
      4-byte Z24S8 buffer for it (RT_FORMAT depth field 0, DEPTH_RANGE_FAR 16777215); R5G6B5 + D24S8 is refused.
      The RT_FORMAT depth field stayed 0 in every case.
    - W-buffering (D3DZB_USEW; WBUFFER in the caps): method 290h bit 16. Transformed, the driver scales the
      projection so clip w is in depth-buffer units (w row 65535/far or 16777215/far); passed through, it sets 44Ch
      (1.0 otherwise) to far/65535 or far/16777215. `to_window()` scales 1/w so 1/q runs 0-1 over the buffer and
      the rasterizer's `zfloat` 2 (CPU and lane, `fdiv_cr`) stores 1/q. Test `test_nv10_wbuf` (NV4.Gpu3D).
    - Method 290h (envytools: "config", unnamed) bit 0 is the provoking vertex for flat shading (2026-11-22): set
      (21.83's OpenGL ICD, always), OpenGL's -- the last vertex of each triangle, strip or fan step, quad, quad-strip
      step and line, a polygon's first and a line loop's closing segment's first (`flat_from()`, the `pv` argument
      of `triangle()`/`point_line()` in nv10_celsius.c, which copies its colours onto the primitive's vertices);
      clear (Direct3D), the rasterizer's first as before. Seen with `Test-Programs\nv10-config` (nv10cfg: GL flat
      triangle, strip, quad and polygon of red/green/blue/yellow vertices; before, all four came out red). Bit 20 is
      texture perspective correction (envytools' D3D5/6 emulation sets config B bit 6 from the TNT's BLEND
      TEXTUREPERSPECTIVE, and the per-unit perspective divide follows it), but 21.83 sets it from both APIs always
      (OpenGL's FASTEST perspective hint too), so Beige stays perspective-correct; bits 0 and 20 land in config A
      bit 25 and config B bit 6 (envytools' hwtest). The pixel centre is the drivers' viewport offset (6E8h:
      Direct3D's -2047.53, OpenGL's half a pixel the other way), not a bit: GL edges at x.00-x.99 and 1:1 textures
      shifted by quarter pixels cover exactly what the GL spec says.
    - DMA adjust, settled as far as this driver shows: vertex fetch no, textures yes (above), 2D surfaces yes
      (`nv4_dma_surf()`). Palettes, render targets, depth buffers and TFC destinations: 21.83 never puts one behind
      a non-zero adjust -- palettes stay in VRAM even for P8 textures in system memory, and its OpenGL ICD swaps
      textures through VRAM (nv10pal2: 160 paletted textures, 40 MB, all through the adjust-0 VRAM object, every
      quad right) -- so the chip's handling there cannot be seen; Beige adds it, as for textures. debug_cmd-free
      check: `NV10_DMA_DEBUG=1` logs each distinct (use, DMA object) once with its words and adjust, again
      when the words at an instance change (instances are reused), the DMA pusher's pushbuffers too.
    Three oddities of the capture kit checked, all the driver's (2026-11-22, `Reports\GeForce 256 (NV10) minor
    oddities 2026-11-22.md`): (1) OpenGL 24-bit depth "cleared to 1.0" reads back 0xFFFFF7: 21.83's ICD clears
    depth with a 2D rectangle (62h surface Y32 on the zeta buffer, 4Ah fill FFFFFF00h, stored as sent) and
    otherwise partitions the depth range per frame (eight slices of 2097150, 394h/398h/6F0h move each frame,
    GL_LESS), so its glReadPixels maps raw Z through the current slice (out = 2048 x (raw - near - 9), the
    background clamped to FFFFF700h); same output on a card storing the same raw values. (2) `GeForce 256/PCI`
    on the AX59Pro is the driver's VIA policy: NVDD32 turns `Super7Compat` on for host bridges 1106:0597/0598
    (push buffer in system memory) and the RM makes no AGP DMA object there even with it off; the same disk on
    an AX6BC (440BX) reads `GeForce 256/AGP` with the same picture. (3) nv10tex's 100x60 A8R8G8B8 NPOT texture
    fails CreateTexture because 21.83 hard-codes the Celsius TextureCaps 34C8Fh (POW2, no NONPOW2CONDITIONAL;
    NVDD32's per-architecture caps), so Direct3D 9 refuses every non-power-of-two texture on a GeForce 256.
    - Long runs (2026-11-23, `Reports\GeForce 256 (NV10) long-run crash after textures 2026-11-22.md`):
      nv10cfg's "illegal operation" after `nv10v tex` (c0000006 in-page error at the return from
      glReadPixels) is the guest out of memory, not an emulation fault. 21.83 loses memory for every
      3D context made in a mode other than the desktop's: 8.2 MB of commit per program at 64 MB, 16.4
      MB at 128 MB, with some of it kept locked. It does not depend on the GPU lane or the
      recompiler. Each full-screen test adds to it until Windows thrashes; the cause is not mode
      changes alone or GL contexts at the desktop mode. Every pushbuffer is a PCI DMA object here
      (no AGP-target object, the MVP3's GART base never written): 21.83's own VIA policy (see the /PCI oddity
      above; on an AX6BC it runs AGP) -- in AGP mode (AX6BC) nothing is lost (next paragraph). Tools: `Test-Programs\nv10-memstat` (MEMSTAT, GLLOOP,
      MODELOOP; `Driver ISOs\NV10 kit with memstat (nv10lr).iso`).
    Long runs on the VIA MVP3 (AX59Pro) rigs run out of guest memory (2026-11-23, `Reports\GeForce 256 (NV10) long-run
    hang 2026-11-22.md`): there 21.83 runs in PCI mode by its own chipset policy (NVDD32's Super7Compat for 1106:0597/
    0598; the ICD says "GeForce 256/PCI") and every 3D context made in a mode other than the desktop's leaves its
    DirectDraw driver's PCI vertex/texture buffer (handle D3D00202h, a page-table PCI object of RAM size / 8: 8 MB at
    64 MB) mapped in the shared arena after the program exits -- 8.2 MB of commit per OpenGL program, 16.4 MB per
    Direct3D 9 one -- although every RAMHT object and channel is freed. After a few dozen full-screen tests Windows
    thrashes: windows stay white, programs time out and die with in-page errors. The same disk on the AX6BC (440BX,
    "/AGP") loses nothing. Not Beige: the GPU is idle with nothing pending, and neither `NV4_GPU=0` nor the interpreter
    changes the loss. debug_cmd `dev objs` lists RAMHT's entries per channel and every DMA object of 64 KB or
    more (target, size, a sample of its page frames), to watch what the resman leaves behind.
    Overlay (`nv4_pvideo.c`, 2026-11-21): the NV10's own PVIDEO at 008000h-008FFFh (`pvideo_nv10[]`, routed in
    `nv4_reg_read32/write32` for the NV10 only; the TNT's at 680000h unchanged), as
    21.83, XFree86 `nv` and nouveau program it: two buffers, each BASE (900h) + OFFSET (920h), FORMAT (958h: pitch
    12:6, 16 YUY2 else UYVY, 20 destination colour key COLOR_KEY B00h, 24 BT.709), SIZE_IN (928h), POINT_IN
    (930h, sixteenths), DS_DX/DT_DY (938h/940h, source per screen pixel in 12.20), POINT_OUT/SIZE_OUT (948h/950h),
    LUMINANCE (910h: contrast 12:3, 1000h unity; brightness 25:16, taken as quarter steps -- a guess) and
    CHROMINANCE (918h: saturation x cos/sin(hue), 1000h unity). BUFFER (700h) bit 4n asks for buffer n; at
    vertical blank the scanout takes one (the one not shown first), clears its bit and raises INTR bit 4n (100h,
    write 1 to clear; INTR_EN 140h; PMC bit 16). Any write to STOP (704h) stops the overlay at once (bit 4: at the
    vertical blank): 21.83 hides with STOP = 0 alone and shows with STOP = 0 then BUFFER. Bilinear scaling, source
    clamped to SIZE_IN. debug_cmd `dev pvlog N` logs the next N overlay writes; `dev` dumps both buffers. Verified on
    `Work-Rigs\nv10-overlay\w98-ax59pro`: ovltest (`tools/nv3/ovltest`, `Driver ISOs\OVLTEST DirectDraw overlay
    test.iso`: scaled, 1:1, keyed, hidden) and Media Player with open.avi, keyboard.mpg and mcmi5.avi, windowed
    (keyed, 1:1) and full screen (320x240 to 1024x768, flipping between both buffers).
    Tile regions (2026-11-21, `nv4_pfb.c`; report `Reports\GeForce 256 (NV10) tile regions 2026-11-21.md`): eight in
    PFB (100240h) and eight in PGRAPH (400B00h, routed in `nv4_core.c` before `nv4_pgraph_read/write`), TILE/TLIMIT/
    TSIZE/TSTATUS at 16-byte strides with envytools' NV1x read masks (87FFC000h, 07FFC000h, FF00h; the
    NV20's layout differs) and TSTATUS computed (bit 31 enable, 6:4 power of two, 1:0 odd factor 1/3/5/7; 0 for a pitch
    the NV10 cannot tile). The two sets are separate registers: 21.83 writes PFB then PGRAPH, and reads PGRAPH's
    TLIMIT back masked. VRAM stays linear: every client goes through the same bank interleave on real hardware,
    so it is invisible (PRAMIN sits at the top of VRAM, outside every region). 21.83 tiles the primary surface
    (tile 0 at 0, the screen pitch padded to a tileable one: 848x480x32 gets E00h) and DirectDraw's back buffer
    (tile 1 at 8 MB), and clears all eight at shutdown. debug_cmd `dev tiles [N]` dumps both sets and logs the
    next N writes. 2048x1536x32 (tile pitch 2000h) works since the 2D surface pitches are 16-bit (`nv4_pitch_mask()`).
  - Capture: Brooktree Bt848/848A/849A and Fusion 878A (`vid_bt848.c`, RISC DMA engine, picture from
    `vid_vinput.c`), chosen in Settings > Other peripherals > Capture (`capture_card` in `[Other
    peripherals]`, PCI, one per machine, `vid_capture.c`); Brooktree's 1998 VxD crashes on a shared IRQ;
    `ENABLE_BT848_LOG`.
  - TV boards (2026-12-08, branch `tv-cards`; `Reports\TV capture cards - PCTV Pro, WinTV PCI,
    WinTV-Celebrity plan.md`): Hauppauge WinTV-PCI 60124 (Bt848, FI1216, MSP 3400C, Hauppauge's tagged EEPROM),
    miro PCTV (Bt848, Temic 4002 FH5), Pinnacle PCTV Pro boards 4.0 (878A, FM1216/I) and 2.1 (878A, TSA5523 at
    C0h), both MSP 3451G and FM. Parts: `vid_tvtuner.c` (PLL tuners: divider/control/ports, POR/FL/AFC status),
    `vid_msp34xx.c` (MSP telegrams; a complete write telegram followed by more bytes without STOP/START starts
    over at a device address -- Pinnacle's driver sends its reset, release and first DSP write so), `vid_tvchan.c`
    (channel plans PAL B/G, I, D/K, NTSC air/cable; extended M3U `beige-channel`/`beige-freq`/`beige-band`/
    `beige-input`; FM stations only in 87.5-108.0 MHz: one outside is placed in the band, unplaced ones go from 87.5 MHz in 0.4 MHz steps), `vid_vinput.c` sources (sources count their users) and `vid_vinput_media.c` (FFmpeg:
    files and folders broadcast by emulated time, streams and `dshow:`/`v4l2:` devices live, letterbox to 4:3,
    interlaced pictures scaled field by field, two audio tracks = bilingual; a sound-only source -- a radio
    station -- runs on the sound's clock). FFmpeg is a minimal static build in `Deps\ffmpeg-min`
    (`tools/build-ffmpeg-min.sh`, NASM from MSYS2), linked by full path with `-DFFMPEG_ROOT=...`; without it
    channels get the built-in sources. GPIO straps: Pinnacle's tuner code on GPIO 15:10 (`pctvReadTunerCode`).
    Audio-out (`bt_aout_*`): the MSP's loudspeaker output, the miro's 4052 (GPIO 3:0), the PCTV Pro's switch
    (GPIO 1:0 + 17:16 from io_PCTV.dll's table: 10001h radio from its own FM path, 20001h TV via the MSP, 2
    tuner mono, 0 audio-in, bit 3 mute), the WinTV's 4052 inhibit (GPIO 2) -- into the sound card's line input
    by default (`tv_audio_out`; `sound_set_line_in_filter()` is the CD hook's twin, every card with a line
    input registers one, branch `line-in`: Windows mutes Line-In by default, as on real PCs), CD input, the host
    or nothing; the 878A's audio A/D carries the same sound (mono, A_GAIN). PCTV Pro FM: GPIO 8 selects
    tuned/stereo, GPIO 7 reads it (IO_Radio_IsTuned/IsStereo). Verified: WinTV2000 (WinTV-PCI), PCTV Vision
    (all three Pinnacle/miro boards), PCTV Radio (board 4.0 at 96.40 MHz; its autoscan finds and saves
    stations spaced as on a real band). PCTV Radio's autoscan (PCLEVideo7.ax) gives each station 60 s: the thread at
    1C41E900h waits on the scan's events with WaitForMultipleObjects(..., 60000) and a timeout ends the scan
    ("No radio channels could be found"); the scan steps 50 kHz from 87.50 MHz every ~0.43 s (Sleep(350), the
    AFC read's Sleep(70)), about 7 MHz a minute, so a list whose first FM station is more than ~7 MHz above
    87.5 MHz (or the next more than ~7 MHz above the last) loses it -- real hardware does the same on an empty
    band. FM entries without a frequency are placed from 87.5 MHz and are always found. The tuner's IF reaches the MSP whatever IFORM's MUXSEL shows (`bt_tv_update()` follows
    the tuner always), and a file channel whose picture is no longer shown drops its pictures and runs on its
    sound's clock (`vinput_media_picture_off()`), so the tuner's sound stays with a composite picture. PCTV
    Vision never changes MUXSEL (its Video input setting is saved, IFORM stays 53h). `BEIGE_TV_LOG=1..4`,
    `BEIGE_I2C_TRACE=<bus>`.
    Prolink PixelView PlayTV Pro (2026-12-08, branch `tv-playtv`; `Reports\TV capture - PixelView
    PlayTV 2026-12-08.md`): PV-BT878P+ rev. 9B-9D, 878A, subsystem 1554:4011 (bttv's PV_BT878P_9B), FM1216 at
    C2h, no MSP; a HEF4052 on GPIO 1:0 (0 the tuner's FM, 1 TV sound mono, 2 the stereo decoder, 3 audio-in),
    GPIO 3 its inhibit (mute), undriven = inhibited -- Prolink's TSCTVFM.INI (GPOE 3Fh, FM data 0, mute 8). The
    remote's decoder on GPIO 15:8 idles at 3Fh: GRAPPLER.DLL takes 0 as key 0 every 50 ms (the TV application
    cycles its sources). Verified with Prolink's PlayTV Pro 9.01a (driver 4.1.8.8, `Driver ISOs\PixelView PlayTV
    Pro Bt878 Win9x drivers (InstallShield) + VidCap.iso`, 878VXD) in Windows 98 SE: tuner, channel switching,
    composite, sound, FM radio and the TV autoscan (finds the list's E2 and 21). PIXELFM's FM seek never stops:
    it tests bit 6 of GetTVParam(16h), and GRAPPLER returns only the ADC (0-4, or -1) -- a package bug, not
    the emulation. The tuner's ADC sense (`tvtuner_set_afc()`, 2026-12-08, branch `tv-afc`): 2 on the carrier
    (+-40 kHz), 3 / 4 with the tuner 40-125 / >125 kHz below it, 1 / 0 above it, 0 with no carrier -- as
    GRAPPLER's scan hill-climbs and PIXELFM's seek tables expect; the Pinnacle and Hauppauge scans only want
    2 on the channel's frequency (PCTV Radio's autoscan: 60 s per station, see above).
    More Bt848/878 boards (2026-12-08/09, branch `bt8xx`; `Reports\TV capture - Bt8xx boards
    2026-12-08.md`, the board list with sources): `bt_boards[]` [6]-[18], each a capture card choice -- ATI TV
    Wonder (1002:0001, NTSC) and VE (1002:0003, PAL B/G), AVerMedia AVerTV98 (Bt848), AVerTV Stereo /
    TVCapture 98 (1461:0002), AVerTV Studio / TVPhone 98 (1461:0001, FM), Hauppauge WinCast/TV (Bt848, tagged
    EEPROM), LifeView FlyVideo EZ/II (Bt848) and 98FM (1852:1852), AIMS Lab Video Highway Xtreme (Bt848,
    TEA5757 radio), PixelView PV-BT878P+ rev. 4C/8E, 4E, 2E/2F and PlayTV Pro PV-BT848P+. A board's audio is
    generic: `amask`/`amux[tuner, radio, audio-in, internal]`/`amute` on GPIO with `aflags` (BTA_MUTE, DRIVEN:
    undriven pins read as inhibited, TDA9850 a BTSC decoder at B4h, TEA5757 a 3-wire radio on GPIO, FM_ST,
    INTERN), `stmask`/`st_stereo`/`st_lang2` a stereo/SAP mode on GPIO, `ee41`/`ee42` AVerMedia's EEPROM tuner
    bytes. Older boards [1]-[5] keep their own paths; configs are unchanged. Verified: the AVerTV98 with
    AVerMedia's AVerTV98 CD (VfW driver AVerTV98.INF, AVerTV98 app) in Windows 98 SE -- autoscan finds E2 and
    E21, channel keys switch 2 <-> 21 with the picture following, TV sound through the SB16 Line-In (-49.7
    dBFS). ATI TV Wonder: ATI's WDM stack (BT848.SYS + ATIVTUTW/ATIVXSTW) installs and captures, but ATI's
    MMC TV program exits at start and the launch pad offers Video In only: the stack takes the board's
    tuner and audio from an ATI record in the EEPROM (0Eh points at it: length, [0] tuner type -- 1 NTSC M,
    3 PAL B/G, 4 PAL I --, [1] bit 4 / 3:0 audio, [2] forced to 7), worked out from the drivers' disassembly;
    the record Beige writes is read but the TV program still exits (open; no dump of a real card).
    `BEIGE_BT_EE="<offset>=<hex bytes>"` overrides EEPROM bytes of the ATI boards for such tests. The others
    follow bttv's tables (and the vendors' INFs) without a guest run.
    AIMS VHX (2026-12-10, branch `bt8xx6`, from TVX/RadioX 2.20's disassembly): straps on GPIO inputs
    (`gpio_in` 3000h) -- 15:14 low or "hardware missing", 12 high a Philips tuner (TVX's A0h/90h/30h band
    bytes and AFC; low a Samsung), 13 high a TEA5757 (RadioX puts the oscillator 10.7 MHz above the station;
    low a TEA5759, below) -- so the TEA5757's PLL is (f + 10.7 MHz) / 12.5 kHz again; its bit 22 set
    forces mono, MO/ST is "tuned" with the bus clock high and "stereo" with it low. The TDA9850 resets with
    LMU/SMU set (muted) and no AIMS or Brooktree software addresses it, yet TVX's TV sound on GPIO 0 works:
    the tuner path is the tuner's mono sound and the TDA9850's outputs are the 4052's input 3
    (`BTA_TDA_INT`, inferred). The ATI TV Wonder's TDA9850 stays on its tuner path, used only once written.
    2026-12-10 (branch `bt8xx7`): `vhx_samsung` is the VHX with GPIO 12 low, a Samsung tuner (TVX 2.20's other table:
    NTSC, IF 45.75, band bytes 01h/02h/08h split at 130/364 MHz, at C0h -- the TCPN 2121P30A's, `TUNER_SAMSUNG_TCPN2121`).
    The FM12x6's radio output is stereo on every Bt848 board (`tvtuner_fm_stereo_out()`), mono when the program sets
    ports bits 1:0 to 10 (PIXELFM 4.10's Mono writes A6h, Stereo A5h; `tvtuner_fm_mono()`, which bit counts is inferred).
    Test source `Work-Rigs\bt8xx\media\stereo-lr.wav` (440 Hz left, 880 Hz right).
  - Hauppauge WinTV-Celebrity (2026-12-08, branches `wintv-celebrity`, `celebrity-2`; `Reports\WinTV-Celebrity
    emulation 2026-12-08.md`, the VxP500 register map with confidence): ISA, I/O 51Ch (base-6/-5 the Bt812's
    parallel MPU port, base-2/-1 board latches and ID, base+0/+1 the VxP500 index/data), AuraVision VxP500
    window controller and VRAM frame buffer (no data book exists: registers recovered from PCVID32.DLL), Bt812
    decoder, tuner, TEA6300/6320 audio; the capture row works on 16-bit ISA machines too. Its picture keys into
    the VGA picture through `video_set_overlay()` (`video.c`: drawn into the frame before the blit, the VGA
    pixels put back after, so cards that redraw only changed lines still key) with the board's analogue
    comparators: per channel a lower and an upper TDA8444 threshold (DAC 0/1 green upper/lower, 2/4 red, 3/5
    blue -- WINTV432.EXE's limit dialogs; latch 0 bits 3/2/4 switch the lower ones off) against the frame's
    R/G/B. The window: skews from the emulated CRTC as PCVID32 reads them (htotal - hsync end, x times 2/15
    above 1024 wide; vtotal - vsync end), x step by the desktop's area (1, 1.25, 2, 3); aligned at 640x480 to
    1280x1024 and 8-32 bpp (1280x1024 on the Riva 128 needs WinTV's Window Y = 38, as on hardware). The
    SmartLock PLL word on latch 1 is decoded and only logged. Ext-2 (VID1, TEA input B) is the channel list's
    second composite entry (`tv_chanlist_input_nth()`), S-Video Bt812 reg 5 bit 7; 96h bit 6 + D8h-DDh the
    VxP's chroma key (inferred). Verified in Windows 98 SE and NT 4.0 (ntdrv251's WINTVIO.SYS + cel32's
    WinTV 4.32; its VB control's trial check needs a guest year before ~1998, `time_fixed_year = 1997`):
    detection, tuning, overlay, freeze, BMP save and load, sources, sound, zoom. prism383 (Win3.1) is for the
    SAA7191 boards, not this one. `vid_tvtuner.c`: dividers sent after CB/PB (Hauppauge's DLL tuning down)
    are taken.
  - Hauppauge WinTV-Prism (2026-12-09, branches `prism`, `prism2`, `prism3`, `prism4`; `Reports\WinTV-Prism 2026-12-08.md`):
    in `vid_wintv_celebrity.c` (`wintv_prism`, `dev->prism`), ISA, AuraVision VxP202 with a 16-bit index at
    base+0/1 and data at base+2 (index 7FFFh the word port for host reads), SAA7151B decoder (0Ch bits 6:5
    the source mux, 0Eh bit 2 Y/C), SAA5246A teletext (I2C 22h, `prism_ttx_*`: R0-R11 from a subaddress with
    the data sheet's auto-increment, the page memory through R9/R10/R11, R11B status while R0 bit 0 is set;
    acquisition from the channel's teletext packets (`prism_ttx_field()`, see VBI data below); driven by Hauppauge's WINTEXT.DLL, whose teletext program and VT Plus are not on the 3.83 media),
    tuner, 32 KB memory window banked by a word write
    (bank << 8) | 16h. Register meanings are inferred from Win/TV 3.83's PCVIDEO.DLL (disassembly in
    `Work-Rigs\prism\re`): chip ID 0/1 = 2, the 28h/27h clock counter, 61h's event bits (9Fh set each field,
    a write clears), 97h bit 5 live, 38h bit 3 clear = Stop (freeze), C7h = 08h (WinTV's Standard X = 4),
    B0h-BDh the overlay window (screen x = (xs - 4) * step + 1, end (xe - 3) * step, the step from 95h bits
    5:3 and 98h bit 7 in `prism_step`: bit 5 clear 1 or 2 by 98h bit 7, set bits 4:3 + 1; 4 at 800x600 and
    1024x768, 2 at 640x480x16M, 1 at 640x480x256; D0h/D1h read the VGA line in steps (`prism_line_clocks`),
    which the DLL needs in 16/256 colours or it scales x by 15/12; all six 8/24 bpp modes at 640-1024 line
    up), external register 0 (index 0100h) the audio switch and
    volume pot (bit 7 on, 4 tuner, 3 external, 6 pot pulse, 5 up). Verified in WfW 3.11 (`Work-Rigs\prism\prism-wfw`, the driver ISO in
    `Driver ISOs`): detection, init, channel scan, tuning, the keyed overlay with the channel's picture, and
    Datei > Kopieren, BMP save and freeze (80h = 05h starts a host read of 81h-87h, format 3 = 4:2:2 words Y | U
    << 8 / Y | V << 8, offset binary; formats 0-2 12-bit). The capture is real: the DLL never writes 70h-72h or
    81h-83h, so `cel_capture` fills VRAM from 0 at the overlay window's size (the read is that plus a line),
    gated by 97h bit 5 / 38h bit 3, not 39h (CCh there), and without C8h-CAh (unwritten on the Prism). PAL:
    WinTV Setup with Western Europe in `Work-Rigs\prism\prism-wfw-pal` (board `tv_plan` 1) tunes, scans
    (Europa-5/16/22/37) and shows the channels; nothing PAL-specific needed fixing. A copy while frozen is a
    new frame, as the DLL wants it: its capture (9:0000h) unfreezes (7:019Ch, 38h bit 3), reads, then
    freezes again. The old "Fenster X 5532" was C7h reading 0 (C7h - 4 = FFFCh = 65532, clipped).
  - LifeView FlyVideo 3000 (2026-12-08, branch `tvnew`; `Reports\FlyVideo 3000 and WinTV-Prism
    2026-12-08.md`): Philips SAA7134 (`vid_saa7134.c`, `flyvideo3000`, PCI 1131:7134, subsystem 5168:0138 from
    its EEPROM), the register map from Linux's saa7134 driver (the data sheet has none). Scaler tasks A/B with
    the RGB/YUV/planar formats into page-tabled DMA, the I2C master, GPIO, tuner (FI1216MK2/FM1216/FI1236),
    the audio decoder's carrier/A2 detection, ANALOG_IO_SELECT out to the sound card (`tv_audio_out`) and
    audio DMA channel 6. Inferred from LifeView's driver and app (34API's CVampI2c): AUDIO_MUTE_CTRL bit 6 is
    the analog out's mute (Linux calls it bit 2); an RMW write of the attribute alone with START (the data
    byte unchanged) succeeds without a device; STOP after a read clocks in the last byte; task condition
    0Dh is the second field, 0Eh the first. Verified in Win98 SE with LifeView FlyVideo 20.36P: tuning,
    picture following the channel, snow on empty channels, capture (MPEG-1). Standard Scan (2026-12-09, branch
    `fly2`): the app tunes with VIDEOCONTROL mode 1200h, which leaves CAP7134.SYS's station test (mode
    1000h:1100h) on 216A5h: FL set and the ADC not 4 is a station. So no station reads ADC 4 on this board
    (`tvtuner_set_afc_idle()`; the TDA9887 holds its VCO at the AFC window's border with no IF; other boards
    keep 0), and the tuner's AFC follows a retune at the next I2C START to it, not the next field: the scan
    finds E2/E5/E21/E25/E39 only. LINE2 (the tuner's mono out) and the decoder share one audio reader on one
    source (two readers split its sound and LINE2 was silent); a dual broadcast's mono is language 1. TV sound
    reaches the SB16 line-in in Mono (LINE2) and A2 Stereo (decoder) alike. `BEIGE_SAA7134_LOG=1/2/3`.
    Teletext verified (2026-12-10, branch `fly3`, the report's section of that date): Philips Teletext 1.3
    (TELETEXT.EXE with WSTDEC.DLL; it needs Nogatech's VbiCallback.dll, a copy of the FlyVideo CD's VBICALL.DLL,
    and starts decoding only on its green "start online decoding" button) shows the built-in pages 100-105 and 200
    and a channel's .t42. Fixes: the VBI regions of both tasks raise one RA0 report a field between them (two at
    once made LifeView's driver drop fields and mix rows of other pages); the built-in service closes a magazine's
    last page with a time filling header (page FF, subcode 3F7F) -- WSTDEC ends a page only at the next header of
    its magazine, so 200 never finished -- and a page header ends its field. The viewer caches pages across a
    channel change: restart it after changing channel. NTSC captions (2026-12-10, branch `fly4`): the driver's
    VBI window becomes V 10-21 while a graph runs, so stream row 11 is line 21 (a VBI.BIN dump shows it there); on
    525 lines `saa_task_vbi()` fills the buffers with the previous field's lines (as the AIW needed): with the
    current field the WDM CC Decoder found line 21/CC1 but output nothing, now it outputs CC1 at confidence 99.
    Captions draw since 2026-12-10 (branch `fly5`, the report's fly5 section): RA status bits 3:0 are the reports
    lost since the driver last acknowledged (CAP7134.SYS books that many events back as drops; a running count
    dropped ~6 VBI samples per one delivered), each task's VBI region takes only its task conditions' fields, and
    a VBI region starts at the next frame's field 0 (the driver programs a field's BA only after that field's
    first report, so a field 0 after a field-1 report wrote with BA1 = 0 through the field-1 buffer's page-table
    entries over its heap header: Windows 98 then hung in VMM, 0028:C001549E, when the graph was released).
    `dsprobe ntsc cc route=1`: 0 dropped, captions on the composite input, clean stops. PAL rechecked after it (2026-12-10, fly6): Teletext 1.3 shows the built-in pages and a .t42, two viewer start/stops and a clean shutdown, `dsprobe pal vbidump route=1` 0 dropped. Tuning: the WDM tuner never programs the
    tuner (no I2C to C2h), so dsprobe tests use the composite input (`route=1`) with `beige-captions` on it; the
    decoder runs NTSC only with the driver's Decoder `Preferred Video Standard` = 1 in the registry.
  - ATI All-in-Wonder (2026-12-08, branch `aiw`; `Reports\ATI All-in-Wonder 2026-12-08.md`):
    `vid_ati_aiw.c`, two new cards, `mach64_rage2_aiw` (3D Rage II+DVD, PCI) and `mach64_ragepro_aiw` (Rage Pro
    PCI with a multimedia table patched into the Rage Pro BIOS, `ati_aiw_patch_bios()`); the other Mach64s are
    untouched. Bt829 (Pro: Bt829B) at 8Ah and the tuner at C6h on the DDC bus (FI1236 NTSC on the Rage II card,
    Temic 4002 FH5 PAL on the Pro), the Rage II's ImpacTV on the MPP, the capture unit (CAPTURE_CONFIG,
    CAP_TRIGGER pending/in progress/done, continuous double buffer, the one-shot host capture that ATI's
    ATICAP.DRV asks for by writing ONESHOT_BUF_OFFSET, ONESHOT_CAP_INT), `tv_channels`/`tv_plan`, the tuner's
    sound to a line-in. The Rage II board's PCF8574 latch at 7Ch (deduced from ATI's Video Player 5.2 modules,
    not from a board): bit 6 TV audio (else video-in), bit 4 mute; it reads back tuner type 1. Verified on the
    Rage II card in Windows 98 SE with ATI's w82420 driver + ATI-TV 5.2 (`Driver ISOs\ATI All-in-Wonder Rage
    II and Pro Win9x drivers + ATI-TV 5.2 (Beige test CD).iso`): TV, auto scan, channels, composite and
    S-video, TV sound, mute, and recording to AVI (VCR2 + sound). The Pro (2026-12-09, branch `aiw2`) with Rage
    Pro 4.12.2632's WDM drivers: ATI2VXAE.VXD takes its I2C type from byte 6 of the BIOS's "$ATI" table (ROM
    table +48h): only 2 (type 7, the Rage Pro's I2C_CNTL_0/1 engine) transfers, so the patch sets it (any other
    value: Code 10 with no I2C traffic). The Pro's CAPTURE_CONFIG bit 0 is the continuous mode (65h + OVL_BUF_MODE,
    CAPBUF0/1 interrupts, never a trigger), not the GT-B's one-shot; with no CAPTURE_BUF_PITCH its lines are
    CAPTURE_X_WIDTH apart. Verified with DirectShow (`Work-Rigs\aiw\tools\aiwtv.cpp`; Win98 needs KSCAPTUR.INF's
    KS proxy registration imported): tuner, auto scan (PAL B/G, country 351), preview on the overlay, composite,
    S-video, TV sound at the SB16 line-in, recording (frames, 0 dropped). Open: a 320x240 recording holds the
    top half of the picture (the driver reads 240 lines at X_WIDTH from a frame the unit interleaves; 2026-12-09,
    branch `tvfix`: ATI2VXAE copies them with BM trigger 1 while its overlay reads the same buffers as woven
    frames, so storing whole fields was tried and dropped -- it squashes the preview; see the report. Same day,
    the drivers settle it: ATIVPEAE.DLL maps DDVP_INTERLEAVE to CAPTURE_CONFIG 20h (woven frame; skip-field
    flags give type 0, neither gives 10h + bit 28), and ATI2VXAE's DxTransfer copies (dwEndLine - dwStartLine + 1)
    x dwWidth x bpp/8 bytes from dwSurfaceOffset + dwStartLine x dwWidth x bpp/8, ignoring lPitch and
    interleave; BM descriptors have no stride. So the half picture is ATI's driver with the Overlay Mixer's
    interleaved video port, on a real card too: the emulation is left as it is), and the
    SB16 records only the host's input, so the TV sound is not in the AVI. ATI-TV 5.2 refuses the 4.12 driver.
  - ATI All-in-Wonder 128 Pro (2026-12-09, branch `aiw128`; `Reports\ATI All-in-Wonder 128 Pro.md`;
    `Docs\doc\hardware\ati-rage128.md`): `ati_aiw128pro`, `vid_ati_rage128_aiw.c`, a Rage 128 Pro plus board hooks in
    `rage128_t` (`board_read/write`, `board_xstrap` = CONFIG_XSTRAP bit 12, `board_irq`, `cap_flip_buf`,
    `i2c_nack_halt`). Rage Theater register file over VIPH (BIOS) and MPP 1C8h/78h/7Ch (ATI's VxD), worked out from
    `theatre_reg.h` and the driver's accesses; tuner C6h and MSP 3410D 80h on the chip's I2C master. I2C master:
    SOFT_RST keeps an addressed slave (ATI sends MSP telegrams a byte per transfer), NACK also sets HALT on this
    board. `BEIGE_AIW_LOG=1` (`=2` also the interrupt handler's status reads, `=3` every captured field), `BEIGE_R128_I2C_TRACE=1`. Win98 driver 4.12.6269 + MMC 7.1 (branch `aiw128b`): the TV
    player works (tuner, channel search, picture and MSP sound follow the channel), composite/S-Video and AVI
    capture work in a DirectShow graph. The guest must have `KSCAPTUR.Registration` run once (`rundll
    setupx.dll,InstallHinfSection KSCAPTUR.Registration 132 c:\windows\inf\kscaptur.inf`): ATI's INFs leave it
    out, and without the kstvtune/ksxbar proxies MMC says "failed to initialize the video" -- check this first on
    any ATI WDM TV card. Capture stores UYVY, field lines come from the Theater's V_SCALE_RATIO, CAP0_V_WINDOW is
    in stream line numbers; the capture pin needs frame-to-system bus-master lists on BM_VIDCAP_BUF0
    (`vid_ati_rage128_bm.c`). `tools/dsprobe` (Open Watcom) is a DirectShow probe for Win98 guests: filters, pins,
    mediums, connections, crossbar route, preview or AVI capture, log in C:\DSPROBE.LOG. The Rage 128 register
    harness now links on Windows (`CC=gcc tests/video/rage128/reg-harness/build.sh`; 7337 pass).
    Branch `aiw128c`: MMC's Digital VCR (MPEG with the TV's sound through the emulated line input), stills and its
    input button work, PAL and NTSC; an NTSC plan patches the BIOS multimedia table's tuner (ROM table +38h, byte 0
    4:0) to type 1, FI1236, or MMC offers only PAL countries. VBI_EN stores the window's lines as raw samples
    (`vinput_vbi_raw()`, see VBI data below) and raises VBI0/VBI1.
    Branch `aiw128e` (2026-12-10): TV-on-Demand plays. Its decoder (ATI's MPEG
    playback in MMC) submits indirect buffers at PM4_IW_INDOFF FFC00000h+ with AGP_BASE E3C00000h (the AX59Pro's
    MVP3 aperture is E0000000h, 64 MB): the chip's AGP address is a 25-bit sum inside AGP_BASE's 32 MB block
    (`rage128_agp_bus()`, used by `rage128_pm4_vm_addr()` and the bit-25 surface paths), not AGP_BASE + offset,
    which read the frame buffer's BAR (zeros, so nothing was drawn). Its op-0x31 macroblocks end a block with a
    0xff run or a code-0 record (never both) and send the coefficients before the register list: the MPEG
    assist closes a block on either and keeps the six blocks until the launches come. The time-shift file was
    never the problem (56 MB of valid MPEG-1 in the fourth pass's run). Branch `aiw128f`: frame-mode capture
    (CAP0_BUF_TYPE 2) takes the frame's address at frame start (`cap_frame_latch()`, before the driver hears of
    the frame just done), the odd field at the top, the even field pitch / 2 lower; the top is BUF0 for the
    documented weave (BUF0_EVEN = BUF0 + pitch / 2), else the address last written to the pair: ATI's driver
    re-arms each TV-on-Demand frame one frame ahead through one register, BUF0 or BUF0_EVEN by its interrupt
    phase. The recorded lines are no longer black. Open: the recorded frame is the top half of the picture --
    the driver programs a 320x480 weave and copies 153600 bytes (320x240) of it. ATIDVCR.DLL exits when it finds a debugger (IsDebuggerPresent, SoftICE's BCHK
    int 3, VTUNE.EXE), so SoftICE cannot be used with MMC's TV.
  - VBI data, teletext and captions (2026-12-09, branch `ttx`; `Reports\Teletext and captions
    2026-12-09.md`): `vid_vbi.c`/`vid_vbi.h`. Every source with a picture (`vinput_src_open()`: bars, test card,
    raw, FFmpeg; not blue/black/snow) carries a `vbi_svc_t`: on 625-line ports built-in World System Teletext
    (level 1, serial mode, pages 100-105 and 200, header with the channel name and host time; 12 packets a field
    on lines 7-18), on 525-line ports EIA-608 captions (line 21 field 1, CC1 roll-up 2, built-in lines with the
    channel and time). M3U keys `beige-teletext="x.t42"` (42-byte packets, looped) / `beige-captions="x.txt"`
    (a line each), `"none"` for off; `tv_chan_source()` sets them with the channel's name
    (`vinput_src_set_vbi()`). The port (`vinput_next_field()`) makes each field's data, only while the source has
    a signal: `vinput_vbi()` gives the packets and caption pair, `vinput_vbi_raw(vin, prev, field line, out, n,
    rate, t0 us, blank, white)` the line's waveform (of this field, or with `prev` the one before) (WST NRZ 6.9375 Mbit/s from 10.3 us, 66% of white; CC 7-cycle
    503.5 kHz run-in, start bit 1 at 27.382 us, 50 IRE; raised-cosine edges). Users: the Prism's SAA5246A
    (packets: request match with DO CARE/HOLD, C4 erase, row 0 header, row 25 Table 1 bytes with FOUND/PBLF
    clear, rows until the magazine's next header, rolling header/time, R11B data quality), the AIW 128 Pro's
    VBI window (ATIVRVXX.SYS's KS_VBIINFOHEADERs: 28.636363 MHz from 7.80 us on 525 lines, 29.498 MHz from 7.32 us on
    625; 10h/EBh; stream line n is field line n + 2 -- the driver hands stream lines 8-19 to the codecs as 10-21 --
    and each window gets the previous field's data, as the driver calls our field 0 the second),
    Bt848/878 VBI line capture (8 x Fsc, 244 samples + VBI_HDELAY from 0H, first line 7/10 as bttv; 3Ch/C8h),
    SAA7134 raw VBI tasks (27 MHz from 9.48 us, first line VBI_V_START). Not fed: the MGA RRG's raw VBI
    (Macrovision check only), the TIMO's TPU 3040 (not modelled). `tools/dsprobe` options `cc` and `ttx`
    render the VBI pin into the WDM CC decoder / WST codec and decoder and log the CC Decoder's
    KS codec statistics (lines found, bytes out), `vbidump` saves one VBI buffer as the codecs get it (C:\VBI.BIN),
    `pal` selects PAL-B, `route=N`/`chan=N` the input or channel; KS_VBIINFOHEADERs are logged. Verified
    (2026-12-10): the Prism's TTXTEST (WfW 3.11, `Work-Rigs\prism\prism-ttx`) reads pages 100 and 105 from the
    SAA5246A; on the AIW 128 Pro (Win98 SE) ATI MMC's TV shows the captions with its CC button and dsprobe's CC
    graph renders them. Not verified: teletext on the AIW (its driver refuses the 625-line VBI format to
    ConnectDirect, 80070004; MMC's teletext needs an external browser), Bt848/878 and SAA7134 (no guest program).
    Follow-ups (2026-12-10, branch `ttx2`; the report's section of that date): custom files verified -- a .t42
    made by `tools/ttxtest/mkt42.py` (pages 100 and 150, each followed by filler packets) read whole by the
    Prism's `tools/ttxtest` TTXTEST (`TTXTEST page [ms]`: waits ms after FOUND before reading), and a
    `beige-captions` file shown by MMC's TV on the AIW (NTSC). Bt878 (ATI TV Wonder, ATI's WDM BT848.SYS, rig
    `Work-Rigs\ttx\ttx-tvw`): dsprobe `cc route=0` decodes the composite input's built-in captions on line 21
    and the Line 21 decoder draws them; the tuner input stays snow because the WDM tuner is never programmed from
    a dsprobe graph (put_Channel S_FALSE, no tuner I2C writes). AIW PAL: with MMC's wizard run for Portugal the
    80070004 is gone and MMC's TV sets CAP0_VBI_EN with a 0-24 / 2000-sample window, but no dsprobe graph makes
    the driver capture VBI on PAL (CAP0_CONFIG without bit 13, 0 frames delivered), and the WST Codec does not
    connect to the VBI pin (80004005); a graph with it hung the guest. PAL teletext on the AIW is still open.
    Second pass (2026-12-10, branch `ttx3`): MMC's ErrorLog shows it sets the VBI pin's format first
    (`IAMStreamConfig::SetFormat` with the PAL_B caps: lines 7-23, 29.498 MHz, 2000 samples) -- dsprobe `pal` now does
    too, and then the driver sets CAP0_VBI_EN and delivers 50 buffers a second. On 625 lines ATI's driver hands
    stream lines 7-23 to the codecs as lines 7-23 (`VBI_LINE_OFS`: 0 on PAL, 2 on NTSC), so all of teletext lines
    7-18 arrive. The WST Codec still decodes nothing: kernel-connected (with or without the Tee) the driver never
    starts the VBI stream; through a Sample Grabber (`viagrab`) the stream runs but the codec finds no lines
    (probably no KS_VBI_FRAME_INFO in a user-mode sample). Field order unknown (the driver points both VBI buffers
    at one address).
    Third pass (branch `ttx4`): the kernel path is the guest's software. On 625 lines ATI's driver never starts VBI
    for any kernel-mode consumer (the WST Codec, or MSTEE alone via dsprobe `teegrab`), although the pin is in RUN
    with 8 x 34000-byte framing. It writes no VBI register and polls no status bit. The same driver and emulation
    run kernel VBI on 525 lines (Tee -> CC Decoder) and 625-line VBI into user mode.
  - Video-port decoders (2026-12-08, branch `tv-inputs`; `Reports\TV inputs on video cards
    2026-12-08.md`): `vid_tv_i2c.c` models the Philips SAA7110A/7111/7111A/7113 (`saa711x_*`, option macro
    `SAA711X_DECODER_CONFIG`, key `vin_decoder`, default none) from their data sheets: status from the port's
    source (lock, field rate, CODE), MODE input callback, OEYC; with one, a card's port takes fields only while
    `saa711x_output_ready()`. On the I2C bus of the ViRGE family, Trio3D/2X, Savage3D/4 (serial port 1, CRA0 =
    MMFF20, now a real bus), CL-GD5446/5480, GD5462/5464/5465 and CyberPro (latch 2, ext B6h: cyber2000fb's
    video I2C, a real bus now; the DDC pins stay separate). Ports added: Trio3D/2X and Savage4
    LPB, GD5480 V-Port (CR62 interrupt status, the TRM's widened clips), and the Trio64V+/V2 LPB in `vid_s3.c`
    (`s3_lpb_*`, ported from the ViRGE's). The GD5462 has no video input (its V-Port is HRM 6.9's 10Ch, not
    modelled); nor does the 5465 (its TRM's PV-/VV-Port and VSM blocks are not the 5464's 100h-118h: only the
    5464 has the options). The miroMEDIA TV BIOS makes the Trio64V+ a TV card with miro's TIMO module as its
    photos show it (`Info\Specs\Video\Video Capture\Boards`): a VPX 3220A (or the option's decoder), a Temic 4002
    FH5 (PAL) / FI1236 tuner at C4h, an MSP 3400C at 80h, a "miro" EEPROM at A0h (layout below) and
    `tv_channels`/`tv_plan`; the addresses are the ones miro's MDI (RFMK2V.DLL, `MDI_AutodetectTimoDevices`) probes
    -- it needs A0h and never tries C2h. The TPU 3040 (22h) is not modelled; miro's driver not yet run in a guest.
    2026-12-08, branch `vport-drivers`: the option also offers the SAA7110A at 9Eh (S3 RFMK2V boards), ITT VPX
    3220A and Micronas VPX 3225D at 86h (`vid_vpx3225.c`'s chips through the `saa711x_*` calls; the 3220A's FP
    interface at 26h-29h, part 4680h, window 1 at FP 088h-08Dh scaling the Trio64V+ LPB's lines,
    `saa711x_scale()`). Diamond's DTV 1100 setup is real-driver verified: Stealth64 Video 2001 (`stealth64v_2001_pci`,
    `vin_decoder` 6) in WfW 3.11 with Diamond's 2.19 driver, VfW 1.1e and the DTV disk's STLTHCAP.DRV/STLTHK2V.DLL
    (`Driver ISOs\Diamond Stealth64 Video 2001 + DTV 1100 Win3x capture set ...iso`): VidCap overlay and 16-bit
    frame capture of the colour bars (rig `Work-Rigs\vport-drivers\vpd-s64v-w31`). The Trio64V+ LPB's line mask
    keeps "1 discards" (the driver writes MMFF30 = 0 for a full capture). `BEIGE_S3_LPB_LOG=1`,
    `BEIGE_TV_I2C_LOG=1`, `BEIGE_VPX3225_LOG=1` log the port, the SAA711x and the VPX. The VPX 3220A's window (FP 088h first
    line, 089h/08Ah lines in/out from it) gives the LPB its lines out, blank outside the picture. Cirrus
    54xx: the memory-mapped registers in the linear aperture sit in every copy of the top 256 bytes of
    memory under 4 MB (Cirrus's CIRMM.DRV uses aperture + 3FFF00h on a 2 MB 5446: it hung polling GR31).
    A VPX on the 5446/5480 adds the TVTap board: a CL-PX0002 controller stub at 8Eh (register 3 the board ID, 00h
    = type 0Eh, which TVTDRV.DRV accepts; `BEIGE_PX0002_ID`), a PCF8574 at 4Eh and an FI1216 MK2/FI1236 tuner at
    C2h. `i2c_gpio.c`: a slave NACKed by the master lets go of SDA (the bus stayed busy after Windows' EDID read).
    The ComboTV's TVTap 2.04 detects the board and shows the picture in its window (2026-12-08, branch
    `vport-drivers2`): the `i2c_gpio.c` slave drives each bit at SCL's falling edge (PXI2C.DLL samples SDA with
    SCL low; `BEIGE_I2C_GPIO_LOG` 2-4); the 3220A's FP F2h lattv (bit 4) clears itself (PX322X.DRV polls it);
    the 5446's V-Port capture applies the VPX window (`saa711x_window()`, as the S3 LPB); the overlay zoom resets
    to 256, CR37/CR39 update the window's lines, 15 bpp counts 2 bytes. miro's Win95 driver (rig
    `Work-Rigs\vport-drivers\vpd-miro-w95`, Win95 OSR2) installs and its MDI finds EEPROM, VPX, tuner and MSP; the miro
    display driver at 8 bpp leaves Windows in text mode at boot. MIROTELE runs (2026-12-08, branch `vport-miro`):
    picture, channel search ("Alle suchen" finds the channel list's stations), channel switching and sound. The
    card has no monitor DDC EEPROM: its serial port is the TIMO bus, and an EDID answering at A0h hid the TIMO
    EEPROM (MDI_ReadCheckTimoConfig FFF5h, MCI_OPEN failed). The EEPROM's 77 bytes, as RFMK2V uses them: "miro",
    +07h the devices word (must match what MDI_AutodetectTimoDevices finds, else FFF0h), +09h tuner type (1
    Philips, 2 Temic), +0Bh standards (bit 0 PAL, 1 NTSC, 2 SECAM), +0Fh/+22h/+35h IF table indexes. The MSP
    3400C gets the tuned channel's sound and the TIMO audio-out plays it by the MSP's volume, source and matrix
    (`tv_audio_out`: line in by default, CD in, host, none; "miroMEDIA TV: audio-out" log lines on change).
    `Reports\TV inputs on video cards 2026-12-08.md`, Follow-ups 3 to 5.
    Voodoo3 3500 TV (2026-12-08, branch `v3tv`; `Reports\Voodoo3 3500 TV - VPX, tuner, MSP 2026-12-08.md`): as the
    real board, a Micronas VPX 3225D at 86h (FP 021h insel: 0 VIN3 tuner, 1 VIN2 composite, 2 VIN1 S-Video with
    FP 020h bit 6), a Philips tuner at C0h -- FM1236 (NTSC M, with FM radio when the bandswitch byte has
    `(ports & B4h) == A4h`) on the NTSC/SE/Compaq BIOSes, FI1216 MK2 (PAL B/G) on the PAL/SI ones -- and an MSP
    3440G at 80h (2026-12-09, was 3405D: 3dfxV3TV.sys selects standard 20h, BTSC, which the 3405D lacks, and tests
    product 0Fh for NICAM and 28h/32h with CountryCode 51h for Korea); 3dfx TV (VisualReality, `Drivers\Video\3dfx\Voodoo3 3500 TV\Win9x`) needs
    intrCtrl's vsync interrupts (bits 3:2/9:8, bit 31 the INTA pin): the miniVDD flips the VPE overlay from them; its
    country must match the channel table (a Portuguese guest got American Samoa's: set United States, reboot); the
    tuner's AFC follows a retune at once (`tvtuner_set_retune_hook()`), or its scan ticked the channel after each station; the VPX's lock follows `vinput_has_signal()`, the VMI capture takes the
    VPX's picture. Options `tv_channels`, `tv_plan` (the board's own or another), `tv_tuner`, `tv_audio_out`; the
    old SAA7114 configs keep working. The tuner, MSP, channel file and audio-out live in `vid_tvmod.c`
    (`tv_module_*`, `vid_tv.h`), shared with the miroMEDIA TV (`s3_lpb_t.tv`). Verified in Win98 SE with 3dfx's
    reference driver (`v3tv-w98`, harness `Work-Rigs\v3tv\harness\v3tvtest.c` calling VCAPDEV.DLL/VPXTUNER.DLL):
    channel switching (stations lock, empty channels do not, sound follows), a cable scan finds exactly the
    channel file's stations, FM 94.0/101.1 tune with sound and strength 4 (0 off-station). 3dfx's VPX DLLs:
    VPXVPEHW.DLL loads only at its preferred base 10000000h (relocated, Windows 98 fails its load with error 0),
    so it must be loaded before VCAPDEV.DLL or OpenVCapDevice returns -1; VCAPDEV's SetChannel resets the MSP
    (control 8000h), so a program sets the audio up again after each channel. The board's PLD on the VMI host bus
    (vidSerialParallelPort bits 17:0; 2026-12-09, branch `v3tv4`, idea from upstream PR 9317) must answer: 3dfxv3.vxd
    identifies it (reg 1 bits 7:5 = 100b, reg 3 the revision -> PLDRevisionID), without it DirectDraw offers no
    video port capture and every VCR recording was 0 bytes; its capture IRQ hands buffers over only while PLD reg 0
    bit 5 (stream valid) is set. Video for Windows capture (vpxcap.drv, "3dfx 3500TV VPX Video Capture(VFW)
    1.68.0.0") failed with "Could not Create VideoPort: INVALIDPARAMS" before the PLD and works with it (PAL rig,
    2026-12-09, branch `v3tv5`); recordings' MP2 track carries the TV sound since master's line-in recording (a
    440 Hz source records at -14 dBFS RMS). The overlay left cropped after a VCR recording is 3dfx's software:
    at Stop nobody rewrites overlay A4h/A8h from the recording's 320-pixel set-up; closing and reopening 3dfx TV
    restores it. The black bands above and below the picture in 3dfx TV's window (NTSC and PAL alike) are 3dfx
    TV's too (2026-12-10, report Part 9): Stbtv.exe sizes its skinned video area to width x Y/X + 30 rows (the
    caption allowance of its framed-window formula, 41BF4Eh), so 4:3 at 320 wide is a 320x270 colour-key area
    with a centred 320x240 overlay (9Ch/A0h). The HAL's VMI decimation (3dfx32v3.dll BAA10098h: d1 = 1.2 x dst,
    d2 = src - dst, init 2 x dst - src) gives 494 PAL lines with the chip's Bresenham where its overlay expects
    480: kept as it is. The card resets intrCtrl, its generated interrupts and vidInFormat at PCI reset
    (`banshee_reset()`); `BEIGE_TV_LOG=2` logs the audio-out level and which source channel it carries. Heard
    through it (Part 6): PAL NICAM two languages/stereo (0015h/0011h) with DFP 0008h 0100h/0110h/0120h/0130h giving
    A, B, stereo and the mono mix; NTSC "Secondary Audio" (0310h) records the second language through line-in. The
    WDM
    `*3DFX_I2C`/`3DFXV3TV` files and the VisualReality TV application are not on the driver disk.
    PAL boards (2026-12-09, branch `v3pal`; the report's "PAL board" section; rig `Work-Rigs\v3pal\v3pal-w98`,
    harness `Work-Rigs\v3pal\harness\v3paltest.c`): the PAL and SI BIOSes get an MSP 3415D (product 0Fh, NICAM:
    `MSP_3415D` in `vid_msp34xx.c`), because 3dfx's MSPAPI.DLL runs its PAL sound set-up (STANDARD SELECT 1,
    then NICAM by C_AD_BITS or FM mono; no A2 stereo) only for product 0Fh; a stereo or two-language station
    is NICAM there (7Eh 0008h B/G, 000Ah I, 000Bh D/K; 23h 0011h/0015h), a mono one FM (0003h). 3dfx's software
    tells the board by `HKLM\Software\3dfx Interactive\VisualReality`: `V3TV_ID` (subsystem dword, third byte
    60h NTSC / 61h PAL / 62h SECAM; missing = 60h; written by the TV application's setup, not the driver's),
    `VideoStandard` (10h PAL B; missing on 61h = PAL I, the UK table), `CountryCode`; channel tables in
    `...\TV\Channel Info\<name>\Air|Cable\ChannelNNN` "Frequency" come before VPXTUNER.DLL's own (PAL: IF
    38.875 MHz, bandswitch A2h/94h/34h). The SI BIOS (0061h, `NonUS.Driver.Install`) is the PAL board; the
    "PAL" BIOS image is the NTSC one relabelled and must stay 0060h (its POST does not start the card with
    0061h), so it is a US board to Windows and 3dfx unless V3TV_ID is set by hand. Verified in Win98 SE with
    V3TV_ID 0061121Ah, VideoStandard 10h, CountryCode 351: air scan 2-69 finds exactly the list's E stations
    (dividers 25 kHz under nominal), a registry cable table S1-S41 exactly its S stations, composite (FP 021h
    025h) and S-Video (026h + FP 020h 040h) lock, sound per station NICAM two-language / NICAM stereo / FM mono /
    none. Open: the same VPE INVALIDPARAMS; 3dfx's TV application not run; the NTSC board's MSP is probably a
    34x0G (3dfx writes STANDARD SELECT 0020h/0021h/0030h/0040h, codes the 34x5D does not have).
  - Matrox Rainbow Runner G-series (2026-12-08, branch `rrg`; `Reports\Matrox Rainbow Runner G
    2026-12-08.md`): the G100/G200's video-in port and CODEC interface (`vid_mga_rrg.c`, `vid_mga_rrg.h`; MGABASE1
    3E00h-3E5Fh, hooked first in `mystique_ctrl_read_b/write_b`):
    VINCTL0/1 windows (vincap, vinpitch x 4 pixels, vinbypass = 4:2:2 as is, else RGB 565), VINADDR0/1, VINNEXTWIN,
    VINCTL (vinen 0 resets the block), VSTATUS (vinvsyncpen every field, vincapd/vinfielddetd for the field just
    ended), VICLEAR, VIEN, the video interrupts ORed into `mystique_update_irqs()` (INTA). One-shot and field based:
    a window armed (VINCTLn byte 0 or VINNEXTWIN) is taken at the next vsync and written at the one after. CODEC:
    CODECCTL/ADDR/HOSTPTR/HARDPTR/LCODE; cmdexectrig runs the command qwords (count 7:0, pause 8, stop 9 ->
    cmdcmplpen, addr 13:10, read 15; write words address << 8 | data), placed -- an inference,
    confirmed on the G200 (below) -- at codecstart + the buffer size (128/256 KB), the read area 512 bytes on; a pause
    resumes at the next field end. MJPEG data: see 2026-12-09 below. The add-on is the G100's and the add-in G200 AGP card's option
    `rrg` ("Video add-on": None / Matrox Rainbow Runner G-series; not on the on-board G200), with `tv_channels`,
    `tv_plan` (0 = the board's own, NTSC cable on an FI1236 MK2) and `tv_audio_out` (line in default, CD, host,
    none), the miroMEDIA TV's scheme. Its parts on one I2C bus on the DAC's MISC pins (XGENIOCTRL/XGENIODATA bit 4
    SDA, bit 5 SCL: matroxfb's MAVEN bus, inferred): a Samsung KS0127 at D8h (`ks0127_*`: STAT from the source --
    CHIPID, NOVID, FFRDET, PALDET, lock --, CMDE revision 0, INSEL 1 the tuner / 2 (other composite codes) the
    composite socket / 8-Fh S-Video as RRCTRL.VXD sets them, HSCL and VSCL scale what the port gets, POWDN stops the fields), an FI1236 MK2
    (PAL plans: FI1216 MK2) at C2h and an MSP 3440G at 80h (new `MSP_3440G` in `vid_msp34xx.c`, a G-family part,
    product 2844h inferred); the ZR36060 on the CODEC bus (miscctl bit 2 RESET#, 3 SLEEP#; device ID 33h, revision
    01h, a 1 KB register file then; a real codec since `rrg3`, below). VBI: see `rrg4` below. 2026-12-09 (branch `rrg2`),
    with Matrox's own software (display 5.55, Video Tools 1.54 / PC-VCR Remote, `Drivers\Capture\Matrox\Rainbow
    Runner G`): MGAU.VXD calls the board a Rainbow Runner (ExtEscape 8009h bit 3, without which RRAPI.DLL finds no
    board) only once it finds the MGA-TVO (Maven) at 36h, so the RR-G has one: a register file at 1Bh, version B2h
    = 13h, read the Maven way (address|1, a register byte the master sends and the Maven ACKs, data) -- `i2c_gpio.c`
    hands a byte the master drives during a read (slave sending FFh) to the slave's write and lets it ACK. A STOP
    releases SDA until the next START (RRIOMOD.VXD clocks once more after a KS0127 STOP; the read's slave then held
    SDA low and every later START timed out). Raw VBI (VINCTLn vbicap 01b) writes 16 blank 1440-byte lines at
    VBIADDRn: RRVBI.VXD looks there for Macrovision pseudo-syncs (unwritten memory read as copy protection, and
    PC-VCR refused to record). PC-VCR then finds the tuner, switches channels with picture and sound, shows
    composite and S-Video; recording runs but gets no video frames (no MJPEG). Phase 1's checks:
    `Work-Rigs\rrg\rrg-test.py` (automation memw/memr and the I2C bus bit-banged through the DAC) on
    `Work-Rigs\rrg\rrg-w98g100`. `BEIGE_MGA_VIN_LOG=1`,
    `BEIGE_TV_LOG=1` log it. The Productiva G100 is a normal build option now (`option(G100 ... ON)`, was DEV_BRANCH).
    2026-12-09 (branch `rrg3`): MJPEG. The ZR36060 is a chip model of its own (`vid_zr36060.c`, `vid_zr36060.h`,
    data sheet 544-00019-0): host interface, 1 KB memory (segments as in a stream: SOF 060h, SOS 07Ah, DRI 0C0h, DQT
    0CCh, DHT 1D4h, APP 380h, COM 3C0h), Load, baseline JPEG compression of each field while START is asserted (SOI,
    the Markers Enable segments in the order APP/COM/DRI/DQT/DHT, SOF0, SOS, scan, EOI, FFh padding to 4 bytes; DQT
    x Scale Factor, the host's Huffman tables; ACV, ACV_TRUN 0, SF moved towards TCV_NET unless FSF -- that formula a
    guess, Matrox's driver uses FSF and sets SF itself; MBCV/AF truncation not applied; ISR END/EOAV/ProCnt, WAIT-ISR)
    and decompression (code bytes up to EOI decoded to a 4:2:2 field, scaled up by the Scaling register).
    `BEIGE_ZR36060_LOG=1` (fields, loads), `=2` (registers). On the board, from RRMJPEG.VXD's traffic: the ZR36060
    sees the CODEC address inverted (the driver sends ~a & 7: 4 data, 5/6 host address low/high, 7 the code FIFO =
    codecfifoaddr 7; same on G100 and G200), miscctl bit 2 RESET#, bit 3 SLEEP active high (pulsed after reset, as
    the chip needs), bit 4 START. CODEC interface data transfers (`codec_xfer_in/out`): codectransen with
    codecdatain moves a field's code into the circular area a dword at a time (CODECHARDPTR, blvlpen passing
    CODECHOSTPTR, CODECLCODE at the field's end, stopcodec, a paused command list resuming there); without
    codecdatain the dwords up to CODECHOSTPTR go to the FIFO (stopcodec: FFD9h watch, dcmpeoipen). A field moves at
    once, no bus time. The command area is at codecstart + 2^(17 + codecbufsize) (the inference above
    holds). Playback: RRCTRL.VXD sets the KS0127 to digital input (CMDD 04h INPSL 1, the EXV port)
    and the decoder then scales and sends on the ZR36060's field (`vin_capture`); INPSL 0 is live video. The G200's
    port has no vinbypass and no RGB conversion: always 4:2:2 (`host.g200`). Verified with PC-VCR Remote 1.54 on the
    G100 rig: recording (301 frames in 10 s, 352x240, one field a frame, none dropped; a frame decoded on the host
    with libjpeg is right), playback of that file through the chip (tuner on another channel), back to live TV, the
    snapshot button (688x470 BMP). G200 AGP (`Work-Rigs\rrg\rrg-w98g200`, display 5.55): the board is detected, TV
    tunes and recording gives 230 frames, but the live picture's colours are wrong (blue) and the 5.55 driver's own
    desktop has black fills on the emulated G200 -- both fixed on 2026-12-10 (branch `rrg4`): the G200's TEXCTL tformat
    is 4 bits, with TW422 (YCbCr 4:2:2, Y0 Cb Y1 Cr: the driver scales the captured fields onto the desktop as a 3D
    texture, never with the BES) and TW32; DWGCTL clipdis (bit 31) turns clipping off (the driver's solid fills rely
    on it); system-memory blits (DSTORG/SRCORG bit 0) take monochrome sources (bits, FCOL/BCOL, transc).
    `BEIGE_MGA_TRACE=<n>` / `BEIGE_MGA_TRACE_REGS=<n>` log primitives / drawing register writes. KS0127 VBI
    (`rrg4`): VBICTL 20h and VBIL1-15 (23h-26h; lines 10-24 at 60 Hz, 7-21 at 50 Hz, ODDOS) choose the lines, raw
    capture writes each as 1440 samples at 27 MHz from the source's own VBI (`vinput_vbi_raw`, blank 64, white 200),
    sliced capture 48 bytes a line (bit-reversed slicer bytes, inferred, unused by Matrox), CCDAT1/2 the last pair.
    PC-VCR's caption panel shows vid_vbi.c's captions on the G200 and (since `rrg5`) the G100. The G100's port stores
    the decoder's VBI lines from the second one on (`vin_raw_vbi()`, raw and sliced): RRVBI.VXD reads the first
    stored line as line 11 on the G100 (MGAU chip code 4) and line 10 on the G200 (code 5) for the same VBIL1-12
    window -- inferred from the driver only. The G200's port (`rrg6`) stores an even field's
    raw VBI 604h bytes past VBIADDRn (blanking before it): RRVBI.VXD reads that field (VSTATUS vinfielddetd) from
    VBIADDR + 604h on the G200 only (also inferred from the driver). TV-out: PowerDesk's TV output tab programs the
    Maven register file; nothing shows the TV picture. In TV mode the driver programs CR01 = CR02 = 80h (129
    characters), so the CRTC's picture is 1032 wide -- right by the CRTC's rules (the Maven, not emulated, would
    crop it). `mystique_recalctimings()` takes hblkstr<8> from CRTCEXT1 bit 1 since `rrg6` (it shifted it away).
    Video Tools 1.55 (with display 6.28, G200 only: 6.28 has no G100) runs: PC-VCR live, captions, MJPEG record
    and playback (`rrg6`). PAL: a rig with `tv_plan` 1 and PC-VCR's country Germany tunes and shows PAL sources,
    and raw VBI holds vid_vbi.c's teletext, but Matrox's teletext viewer ("Matrox Teletext Explorer", PC-VCR's
    TTXPath) is in no package here, so nothing decodes it. The grabber is one-shot: only a VINNEXTWIN write
    arms a window (`rrg7`; arming on VINCTLn writes put a field at frame buffer 0 when PC-VCR started on the
    G200, the driver writing VINCTL0 before the addresses). Not done: FRAME pin.
  - Network: VIA Rhine VT86C100A/VT6102/VT6105/VT6105M (`net_via_rhine.c`; the datasheet swaps TX STP/EDP
    -- STP 20h, EDP 40h -- and VIA's drivers set OWN only on a frame's first descriptor).
  - AMD PCnet (`net_pcnet.c`, 2026-11-03, against the data sheets in `Info\Specs\Ethernet\AMD`): chip IDs in
    CSR88/89 per chip, CSR72-78 two's complement, NNRD (CSR36/37). Per-chip PCI table `pcnet_chips[]` (revision,
    ID, FAST family, Magic Packet, PM, PHY address/ID); configuration space per card. The 93C46 EEPROM
    (`pcnet_eeprom_map_t` per chip: 965A, 970A, 971, 972, 973/975; `nmc93cxx_eeprom_<card>_<n>.nvr`, defaults
    = H_RESET values, the Settings MAC wins) loads at H_RESET and BCR19 PREAD, PVALID on a good checksum; BCR19
    EEN bit-bangs it. PCI PM capability at 40h, CSR116, OnNow pattern RAM (BCR45-47), Magic Packet / pattern /
    link-change wake through `acpi_gpe_event(ACPI_GPE_GPI)`. New cards: PCnet-PCI (Am79C970, `pcnetpci_970`),
    PCnet-FAST (`pcnetfast_971`), FAST+ (`pcnetfastplus`), FAST III Am79C975 (`pcnetfast_975`), PCnet-SCSI
    (Am79C974, `pcnetscsi`: the Ethernet here on INTB, the Am53C974 of `scsi_pcscsi.c` on a second IDSEL,
    `am79c974_scsi_add()`), PCnet-ISA II (Am79C961A, `pcnetisa2`, ISA PnP ADV2100 with a serial from the MAC).
    The Am79C961's PnP resources follow its data sheet's sample record. Guest-tested (`Work-Rigs\pcnet\merged`):
    every PCI chip and the PCnet-SCSI get a DHCP lease in Windows 2000, the PCnet-ISA+ and ISA II in Windows 95
    (AMD's Am2100/PCNET-ISA driver), the PCnet-PCI II in Windows 98 SE. Later the same day: the ISA II's
    full-duplex control (ISACSR9 FDEN/AUIFD, port from ISACSR2 MEDSEL / CSR15, FDLSE LEDs, BCR4 read-only, no
    LCAR/CERR in full duplex on AUI/GPSI; option `duplex` = the EEPROM's word 10h); the PCnet-32's VL-Bus side
    (BCR18 2101h, DWIO read only, bursts off above 33 MHz; BCR2 mask 418Fh, IESRWE gates APROM writes, INTLEVEL
    edge/level; BCR16/17 move the I/O space, IOAW24; BCR21 while stopped; Software Relocatable Mode at 378h after a
    bad EEPROM; CSR80 E810h, CSR80/82/100 writable; DWIO CSR88 reads the 32-bit ID; `BCR_IOBASEU` is 17), tested in
    Windows 95 on the PVI-486AP4. A frame gathered from several transmit descriptors was sent with a gap of stale
    bytes after the first buffer (86Box issue 5602: NetWare's ODI drivers); each buffer now follows the last.
  - PC Card: Intel 82092AA (`pcic_i82092aa.c`, 2 or 4 sockets, on the PD6722 socket logic now shared through
    `pcmcia/pcic.h`; `[PCMCIA] controller_type`, absent = PD6722; `PCMCIA_SOCKETS` 4; IDE function not done).
  - CPU: Weitek WTL 3167 (`cpu/weitek3167.c`, `[Machine] weitek_3167`, off; C0000000h-C1FFFFFFh, softfloat,
    IRQ 13 ORed with the 387's; 386DX boards with an FPU socket). VIA C3 Samuel 2 / Ezra / Ezra-T
    (CYRIX3S 670h/678h/680h, CPUID to 80000006h, reserved registers 0; BCR2 stored, its clock change not
    emulated). Pentium III Katmai/Coppermine and the Coppermine Celeron (`CPU_PENTIUM3`, a Deschutes plus
    SSE in `x86_ops_sse.h`; `cpu_sse` holds XMM0-7/MXCSR, reset in `cpu_ven_reset()`; FXSAVE/FXRSTOR with
    XMM state; softfloat with MXCSR rounding/flags, FTZ only while underflow is masked, no DAZ; #XM or #UD by
    CR4.OSXMMEXCPT; RCP/RSQRT within the documented error, not bit-exact; scalar F3 0F forms through
    `x86_opcodes_0f_f3` / `x86_dynarec_opcodes_0f_f3`, NULL on every other CPU, via `opREPE_0F`; the
    recompiler compiles a few SSE instructions (see "Recompiler SSE/SSE2" above) and calls the handlers for the rest,
    `opcode_0f_modrm_sse` in `codegen.c` decoding the ModR/M; serial number leaf 3 on the P III, off by BBL_CR_CTL bit 21). Checked bit for bit against the
    host with a 109-form test floppy, in Win98 SE and Win2000 (`Test-Programs\new-devices\pentium3\sse-test`).
  - More of `CPU_PENTIUM3` (2026-12-31, branch `p3-variants`), told apart by CPUID model, package and family name:
    Tualatin P III (`pentium3_tualatin`), P III-S (`_s`, 512 KB) and Celeron (`celeron_tualatin`), all 6B1h, no serial
    number; P III Xeon with 512 KB, 1 MB, 2 MB (`pentium3_xeon_*`: 673h at 500/550, 6A1h at 700, 6A4h at 900); the Slot 1
    Coppermine (`pentium3_coppermine_slot1`, platform ID 0, which BIOSes choose the microcode by). L2 descriptor
    `p3_l2_descriptor()`, brand `p3_brand_id()`; clock ratios past 8 `p3_high_ratio()` (MSR 2Ah bits 27, 25:22, the table
    in the ASUS and 6A815EPQ BIOSes).
  - Pentium 4 (2026-11-14, branch `pentium4-845`; `Reports\Pentium 4 and Intel 845 2026-11-14.md`):
    `CPU_PENTIUM4`, the Willamette in the mPGA478 (`CPU_PKG_SOCKET478`, bit 31; D0 0F12h, 1.4-2.0 GHz, family
    `pentium4_willamette`; plus 0.6 and 0.8 GHz, 6x and 8x parts Intel never sold, added 2026-12-11 at the owner's
    request: the P4B's BIOS 1013 POSTs both and Linux 6.6 runs on them). CPUID: SSE2, CLFSH, DS, ACPI, SS, TM, brand index 8, leaf 2 665B5001h/007A7000h, the
    brand string (`p4_brand_string()`). Its own MSRs in `p4_rdmsr()`/`p4_wrmsr()` (platform ID 2 = processor
    flag 04h, EBC_*_POWERON, EBC_FREQUENCY_ID ratio in 31:24, MCG_CAP 000A0304h and 180h-18Ah, thermal, MISC_ENABLE,
    LER/LBR, counters/CCCRs/ESCRs/PEBS stored), the rest the P6 code's; no top-bits filter. BIOS updates are
    checked over the header's total size. SSE2 in `x86_ops_sse2.h` (its own 0F, 0F F3, 0F F2 and 0F 66 tables,
    `opREPNE_0F`; a 66 anywhere among the prefixes, F2/F3 win over it, the last F2/F3 wins; no DAZ, MXCSR_MASK
    FFBFh; bit-exact against the host, 227 forms, `Test-Programs\new-devices\pentium4\sse2-test`). Intel 845 SDR
    (`intel_i845.c`, 82845 MCH: PAM 90h-96h, SMRAM 9Dh/ESMRAMC 9Eh with high SMRAM at FEDA0000h, aperture
    APSIZE/ATTBASE, AGP bridge 8086:1A31) with the ICH2 on the ASUS P4B (`p4b`, BIOS 1013 Beta 004, W83627HF +
    AS99127F, ALC100 for its ALC201A; `machine_at_ich2_common_init()` serves it and the 815EP boards). The QDI
    PlatiniX 2I (`p6i845p2i`, 2026-12-28, BIOS V2.0SLCP or V1.1SLCP; no I/O APIC, as its BIOS has no table for one) adds
    an ISA slot behind an ITE IT8888F (`ite_it8888.c`, bus 2 device 6: configuration registers only, ISA cycles reach the
    cards as on every board). ICH2 D3h bit 0 (HIDE_ISA) hides that device: `it8888_set_hidden_hook()`. Its SB-Link header
    is `MACHINE_SBLINK`, and on ICH chipsets a PC/PCI request arrives only on a channel that 90h/91h give to PC/PCI and
    whose REQ/GNT pair is not a GPIO (`pcpci_channel_is_routed()` in `ddma.c`; true where no chipset sets the hook).
    V1.1 skips a DIMM whose SPD offers more than CAS 3 (`spd.c`), and both BIOSes read a Willamette's ratio from MSR 2Ah
    bits 11:8. Tests: ITE.IT8888, Intel810.ICH, Sound.ds1_src; `Reports\Boards and chipsets\QDI PlatiniX 2I 2026-12-28.md`. The 845
    takes 64 Mbit and larger SDRAM only (POST EEh otherwise): `spd_register_ex()` gives it 128 MB modules up, and
    (2026-12-11, branch `p4b-ram`) real row geometries past 128 MB a row (`max_row_bits` 13: 256 MB rows 13 x 10, 512 MB
    13 x 11, as its table 14) and 1 GB modules, so the P4B takes its manual's 3 GB. The generic SPD kept 9 column bits
    and grew the rows (a 256 MB row 14 x 9, no real part), and the BIOS stopped at EEh from 1 GB (two 512 MB modules)
    up. Since branch `spd-rows` (same day) every board's generated SDRAM is capped at 13 row bits (`max_row_bits` 0 =
    `SPD_SDR_MAX_ROW_BITS`), so the 34 boards with 512 MB/1 GB modules get 13 x 10 / 13 x 11 rows too; all of them
    POST as they did before (their BIOSes size by probing; the MS-6318/MS-6321 "loop" past 512 MB was a 66 MHz Celeron's slow four-pass first-boot memory test, not a fault: `Reports\MS-6318 and MS-6321 memory count 2026-12-11.md`). `Reports\P4B more than 768 MB
    2026-12-11.md`, `Reports\SDRAM row bits - all boards 2026-12-11.md`.
    Found on the way, for every board: `atclk_div` and the CPU table's memory/cache cycle counts were `int8_t`
    (the P III 1133's 136 and the P4's wrapped: every ISA I/O or memory access gave cycles back and the TSC ran
    backwards, so Award's IRQ0 test, POST 18h, never saw its interrupt); the ICH2's FUNC_DIS SMB_FOR_BIOS (bit 8)
    and its FREQ_STRAP (D5h, RTC well, 1111b, kept across resets). Not modelled: the P4B's clock synthesizer
    (SMBus 69h) and its device at SMBus 2Bh (the BIOS does without both). Linux (Tiny Core 15) boots to X and
    reports sse2/ss/tm/pebs/bts. Windows 2000 installs and runs on the ACPI APIC HAL: the P4B has the ICH2's I/O
    APIC (`ioapic_ich2_device`, eight PIRQs on INTIN16-23, `IOAPIC_PIRQ_ROUTE_ICH2`; `IOAPIC_PIRQS` is 8) and the
    processor's local APIC (`MACHINE_APIC`), which its MADT lists. Its BIOS steers SCI to IRQ 22 (ACPI_CNTL 44h =
    16h; MADT: ISA IRQ 9 -> GSI 22, level low): SCI_IRQ_SEL 100b-111b drive INTIN20-23 (`ich2_set_ioapic()`, a level
    source of its own, no 8259 line; 2026-12-14). Before, SCI went to IRQ 9, Windows 2000's ACPI HAL never got it,
    never carried the PM timer's bit 23 and its performance counter wrapped every 4.7 s (S3's Savage4 driver then
    refused overlay flips for seconds; the power button did nothing). Its CK-408 clock is an ICS950227
    (`clock_ics950227.c`, SMBus 69h, index block reads/writes of bytes 0-23; frequencies recorded, not
    applied). Its ratio switches are the FWH's GPI[3:0] (`sst_flash_set_fwh_gpi()`, GPI_REG at FFBC0100h, all
    four low): in jumper mode (AS99127F 84h bit 0 set) the boot block takes FREQ_STRAP from them and, when it
    differs, rewrites it and resets through a routine that `call`s on its ROM stack and returns into
    F000:0BD6 -- with GPI unanswered (FFh) every warm boot after an OS restart stopped in the flash's ESCD
    block. JumperFree is the P4B's "JumperFree mode (JEN)" setting (`p4b_device`, off by default; AS99127F 84h
    bit 0 clear, `lm78_as99127f_set_gpi()`): the boot block (F000:6F00) takes AS99127F 82h bit 0 clear for a
    processor just fitted, pulses 80h bit 1 and opens Setup once; Beige keeps that latch in `cpu_latch`, saved
    as byte 1024 of `<machine>_as99127f.nvr`, so no reset or power cycle clears it. The save resets through
    CLKRST (81h bit 4), now `pci_system_reset()` rather than a re-creating hard reset, and the next boot checks
    the clock's byte 10 M/NEN, copied to extended CMOS 4Bh (F000:6C70), to tell that reset from a hang: the
    ICS950227 keeps its registers through system resets. The chosen frequency is applied: with M/NEN the
    ICS950227 makes 14.318 MHz x (N+8)/(M+2) divided by byte 15's CK-408 "2-3-5-7" code (1 = /3, 4 = /4;
    checked against the BIOS's 133.33 and 100.9 MHz settings) and calls `ics950227_set_bus_hook()`'s hook
    at the end of each write, which on the P4B is `cpu_bus_switch()`: the processor keeps its entry and
    multiplier and runs at the new clock times it (a copy of the entry, `cpu_bus_active`, kept through
    `cpu_update_waitstates()` until `cpu_set()`/`cpu_speed_switch()`); PCI and AGP stay at 33/66. 2133 MHz in
    Setup gives a 2000 MHz Willamette 1.5 (15 x 133). SMBus 2Bh is a two-digit POST code display
    (`asus_postled.c`, part unidentified): registers 02h/01h get the high and low digits as 7-segment
    patterns, shown in the status bar ("POST LED: 41") unless a POST card is fitted; the CUSL2-C, CUV4X-LS and
    CUV4X-D BIOSes drive it too (only the P4B has it). The same JumperFree scheme (84h JEN, 82h latch, CLKRST)
    is in every ASUS AS99127F board's boot block. `machine_asus_jen(hwm, clock, flags)` and the "JumperFree mode
    (JEN)" setting (`asus_jen_config`, off by default) give it to the P3B-F, CUBX, P3V4X, CUV4X-LS, CUSL2-C and
    CUV4X-D. ASUS_JEN_BUS: the processor follows the ICS9xxx clock the BIOS programs over the SMBus (P3V4X,
    CUV4X-D, CUV4X-LS apply the speed chosen). The CUSL2-C's firmware hub is a 4 Mbit SST 49LF004, its 256 KB
    BIOS in the top half (`bios_load_linear(..., 0xc0000, 524288)`): its BIOS's flash code knows only 4 Mbit
    parts (82802AB, M50FW040, SST BF58h/BF60h) at FFF80000h and keeps ESCD/DMI in the lower half; with the 2
    Mbit 49LF002 it found no flash ("ERROR -- Can't Write ESCD" at every boot). A saved flash file of another
    size starts again from the BIOS image (`sst_flash_create()`). The CUSL2-C has its own clock part (board photos), the ICS94201
    (`clock_ics94201.c`, datasheet 0428B; `machine_at_ich2_common_init_flash()`'s clock argument, the other
    815 boards keep the ICS9250-08): bytes 0-28 by block writes from byte 0 (command and count ignored), block
    reads give byte 6's count first; byte 0 bit 3 picks FS4-FS0 from byte 0 (bits 2, 7:4) or the latched pins,
    32 settings each a VCO (14.318 MHz x VCO/REF) and a VCO to CPU ratio (6, 2, 3); byte 8 bit 7 takes the VCO
    from bytes 14-15 (REF = byte 14 bits 6:0 + 2, VCO = byte 15 and byte 14 bit 7 + 8) at the setting's
    ratio; 14-15, 16-17, 18-20 load only as sets (at the transfer's stop); FS# readbacks in bytes 1, 4, 7.
    JumperFree, its BIOS steps the AS99127F's 88h counter (FS3-FS0, from 0 at power-on: started at the
    configured pins, the power-on loop of resets looked like a hang and gave safe mode) to setting 0 (VCO / 6)
    and programs the VCO for the speed chosen in 1 MHz steps (402 MHz: VCO 365/13; 582 MHz: 447/11, past the
    datasheet's 500 MHz VCO limit); `ics94201_set_bus_hook()` gives it to `cpu_bus_switch()`. In jumper mode
    nothing changes the bus; the BIOS now reads the bus from the pins and names the processor "600E"/"800EB"
    (it said "600"/"800" with the ICS9250-08). The CUV4X-LS's BIOS sets byte 8 (count) to 21 and programs M/N past the ICS9250-18's six
    registers: `ics9xxx_set_extended()` (32 registers, byte 9 bit 7 M/NEN; ICS's VCO 14.318 MHz x (N+8)/(M+2),
    9-bit N byte 12 with byte 11 bit 7 its low bit, M byte 11 bits 6:0, CPU clock VCO / 2; taken at the
    transfer's end, `ics9xxx_stop()`). Its boot block holds the whole table at F000:CC5E (raw in the ROM): 128
    eight-byte entries, 67-192 MHz in 1 MHz steps (PCI divider 2/3/4, ?, MHz, PCI MHz, bytes 11-14), all within
    0.35% of that reading. The part number is not known: an ICS programmable clock (the equation; byte count in
    byte 8 as the ICS9248-199's); the CUV4X's BIOS lacks the table (its photo shows an ICS 9248AF-1x5); no
    datasheet at hand fits (ICS94201, ICS950201/950227, ICS9248-98/-199, Winbond W83194BR-B/-250). ASUS_JEN_FS_PINS (P3B-F, CUBX): the AS99127F's 88h is
    a counter stepped by rising edges of 80h bit 0 (89h likewise by 87h bit 0, read back rotated), kept
    through resets and latched into the clock's FS pins at each reset (`lm78_as99127f_set_fs_hook()`,
    `ics9xxx_set_fs_pins()`, readback bits only): their boot blocks (P3B-F F000:B54C, F000:C310) set the
    pins that way and loop through CF9h until the clock's bytes 4-5 read them back. They also program byte 0
    over the SMBus (software select): 66.8 MHz (38h) before the reset that latches the pins, Setup's choice
    after (78h for 100.3 MHz), so they get ASUS_JEN_BUS too and apply the speed chosen. The pins reach only
    the inverted readback bits (`ics9xxx_set_fs_pins()` rewrote byte 0's FS bits from them, which the
    BIOS read back as 133 MHz; the clock now follows the pins only in hardware select mode). Parts: P3B-F
    ICS9250-08 (board photo), CUBX W83195R-08 (the owner's identification; `W83195R_08`: the ICS9250-08's
    table and byte 0, FS1# read back in byte 4 bit 3). `lm75_i2c_write()`
    took an 80h+ pointer with bit 2 set (84h) only when the *old* pointer was 80h+ already, so the first read
    of 84h after a reset was the temperature; it now checks the new pointer (the eight AS99127F boards POST
    the same, cold and after Ctrl+Alt+Del).
  - Machines: Tandy 1000 EX (`tandy1000ex`, the SX's BIOS 01.02.00); the 1000, TX, TL and SL have no BIOS.
    Intel 815EP + ICH2 (owner's go-ahead, 2026-11-03): the ICH2's ACPI/SMI, SMBus, two UHCIs (on any pin),
    IDE without an interrupt pin, write-once subsystem IDs, SST 49LF firmware hubs, the W83627HF and
    AS99127F; its AC'97 controller `snd_ac97_ich.c` (NAMBAR and MMBAR reach the same codecs, 00h-7Fh primary,
    80h-FFh secondary; a read of a missing codec sets RCS, which Avance's ALCICH takes as its own timeout:
    Code 10). Boards: ASUS CUSL2-C (`cusl2c`, AD1885), Jetway J-815EPDA (`j815epda`, ALC100: Win98 SE plays
    with ALCICH from the ICH2 driver ISO), 6A815EPQ (`6a815epq`, no on-board sound: its BIOS 2.2 locks AC97
    Audio to Disabled). Award 6.00PG there reports a CMOS checksum error at every cold boot until setup is
    saved. Open: Win2000 (needs 8086:244B in CriticalDeviceDatabase), CUSL2-C sound (no ICH2 SoundMAX
    driver in the library), the J815EPDA's 800 MHz CPU shown as "533E MHz".
    ICH2 completed against its datasheet (290687-002) and spec update (2026-12-14, branch `ich2-complete`; report
    `Reports\ICH2 completion 2026-12-14.md`): revision 05h (B5); write masks and reserved
    offsets for every function (LPC, IDE, SMBus, both UHCIs, AC'97, the hub-to-PCI bridge); RTC 72h/76h always
    decoded, 74h/76h the standard bank or upper bank by RTC_CONF U128E (`nvr_at_set_upper_alias()`; also right on the
    PIIX4/ALi now); GPIO masks, defaults and resume-well bits kept across an S3 wake; BIOS_CNTL BLE gives TCO
    BIOSWR_STS + SMI; GEN_STS TOP_SWAP inverts A16 of the top 128 KB of the SST flash (`sst_set_top_swap()`); GEN_CNTL
    APIC_EN gates the I/O APIC window (both boards' BIOSes set it); the ICH2 I/O APIC (`IOAPIC_VARIANT_ICH2`) is
    version 20h, 24 pins, no SMI pin (INTIN23 was the 82093AA's SMI pin, but only with SMI delivery: Windows' fixed
    entry for USB2 always worked), BOOT_CONFIG and the 20h/40h assertion/EOI registers; TCO: TCO_INT through TCO_CNTL
    to IRQ 9-11 / INTIN20-23 or SCI (TCOSCI_EN), NMI_NOW/NMI2SMI, SW_IRQ_GEN, DAT_OUT, the R/WC masks; SMBus: host
    interrupt on INTB (it shows IRQ 11 in the 815EP POST listing), SMB_SMI_EN, byte-by-byte blocks with BYTE_DONE,
    I2C read, KILL, HOSTC kept in the resume well; the software SMI timer at 64 ms or 1.5 ms (A1h bit 2); device
    activity monitors: DEVACT_STS/DEVTRAP_EN through I/O traps (four IDE drives by the selected drive, LPT/COM/FDC
    by the LPC decode, SB16/MSS, MIDI, AdLib, KBC), monitors 4-7 (C4h-CDh, base + 4-bit mask), DEVMON_STS and the
    bus trackers 4Ch-4Eh. The CUSL2-C's Award BIOS turns PERIODIC_EN on and DEVACT_STS fills (102Fh in DOS). Tests:
    `tests/acpi` (TCO causes, SWSMI rate, device traps, GPIs, PIRQ activity, soft off).
    The rest (2026-12-15, branch `ich2-rest`; report `Reports\ICH2 remaining items 2026-12-15.md`):
    GPIs set GPE1_STS (high-active, GPI_INV inverts; only pins in GPIO mode with IO_SEL input; a status bit stays set
    while its input is active), routed by GPI_ROUT to SMI#/SCI; a board drives a pin with automation/debug_cmd
    `acpi gpi <n> <0|1>`. DEVACT_STS PIRQ bits 9:6 from `pci_pirq_activity_hook`. GEN_CNTL D1h: IRQ1LEN/IRQ12LEN
    are pic.c's keyboard/mouse latches, COPR_ERR_EN gates FERR#'s IRQ13 (`fpu_ferr_irq_off`; the F0h IGNNE latch
    too). SIRQEN (64h bit 7) off blocks the serial IRQs (`pic_set_serirq_block()`: 1, 3-7, 9-12, but those an
    enabled PIRQ, the SCI or the TCO interrupt uses). POS_DEC_EN (D0h bit 0): the Super I/O ranges that LPC_EN
    (E6h/E7h) and GEN1/GEN2_DEC leave off float (`io_set_floated()` in io.c: reads FFh, writes dropped, a hook may
    claim them); sound, MIDI, AdLib and game ranges are not gated (a PCI card's legacy ports look the same). The
    CUSL2-C's BIOS sets POS_DEC_EN itself late in POST; DOS runs normally with it. Monitors 4-7 without MONn_FWD_EN
    (C0h) hold their cycle back (float + SMI). AC'97 AD3/MD3 and Cold Reset# survive an S3 wake. S5: with a
    resume-well wake armed (RTC alarm, GPE0 PME/USB/RI/..., GPE1 GPI[7:0]) the machine stays soft off and the wake
    is a power-on (`pc_reset_hard()`; the S3-style device reset left the CUSL2-C's BIOS on its warm path, hung at
    0000:0010); with none armed Beige exits as before (Windows' _PTS turns off GPEs it does not wake on). The LAN
    (8086:2449 rev 03h behind the hub bridge, 82559 MAC, PME to GPE0) is `ich2_lan_onboard_device`, on the M6TSL
    (Network "internal"). Subsystem IDs 0000h (blank EEPROM word Ah), PHY 82562ET (02A8h/0330h), EEPROM word 5 =
    0201h. Works under Windows 2000 SP4 with Intel's PRO/100 driver 8.0.47.0 (`Driver ISOs\Intel PRO-100 (8255x,
    82562) Win2000 driver 8.0.47.0.iso`): DHCP, ping, live disable/enable. SP4's own e100b.sys has no 2449 entry (forced
    through an edited INF: Code 10). Windows 2000 on the 815EP boards: neither BIOS builds a MADT, so a disk with the ACPI APIC HAL
    halts in early boot as a real board would; with `/HAL=halacpi.dll` (ACPI PIC) the P4B's disk boots to the
    desktop on the M6TSL.
    Intel 810 (2026-12-15, branch `i810`; report `Reports\i810 chipset 2026-12-15.md`; datasheets in
    `Info\Specs\Chipsets\Intel`: 290656/290659, 290676/290694, 290655/290677): the 82810, 82810-DC100 and 82810E GMCH
    in `intel_i810.c` (RID 03h, device 0 only, PAMR in 16 KB steps with the D8/CD holes, GMS below
    TSEG), the DC100's 4 MB display cache in `vid_intel_i81x.c` (`i810dc_gfx_device`: GTT type 01, the GR10 window,
    DRT/DRAMCL/DRAMCH at MMADR+3000h; the window opens on DRT bit 0 for every chip and reads FFh without a cache --
    else the 82810E's BIOS found a cache in VGA memory and Intel's Win2000 driver drew white icons), and the 82801AA
    ICH / 82801AB ICH0 as variants of the ICH2 (`ich_device`/`ich0_device`, `ich_variant_t` in `intel_ich2.c`,
    `acpi_ich_set_type()`): 16-bit SMI_EN/STS, one UHCI, PIRQA-D, two I/O monitors, no TOP_SWAP/FWH_SEL2/XAPIC_EN;
    their GPIs are active low (GPE1_STS while low, or high with GP_INV; 290655 8.8.3.9), unlike the ICH2's code, or
    the MS-6178's pulled-up pins read active and its BIOS slept in S1 during POST. Waking from S3 resets the
    core-well registers (SMI_EN/STS, MON_SMI, DEVACT/DEVTRAP, PROC_CNT, PM1 bits 7:0) on every ICH, ICH2 too.
    Boards: MSI MS-6178 (`ms6178`, 82810-DC100, Award 2.1) and Gainward 3IWM-E (`3iwme`, 82810E, Award V1.2/V1.1),
    W83627HF, on-board AC'97; slots from their `$PIR`. Verified: Win98 SE with Intel i81x 4.13 (1024x768, DxDiag
    D3D7/8/9 on the DC100), Win2000 SP4 with Intel 6.13 (ACPI HAL; power button to S5, Stand by enters S3).
    S3 resume works on the 3IWM-E since 2026-12-18 (branch `s3-prefetch`; report `Reports\S3 resume
    prefetch line 2026-12-18.md`): Award's replay writes PAMR 51h from inside the routine it runs and relies on the
    P6 having prefetched the `ret` after the `out`, then on the code it returns to coming from shadow DRAM. The CPU
    core models that (`mem_prefetch_hold_*` in mem.c, armed by io.c's `outb/outw/outl` when the write recalculated
    the memory map -- `mem_map_exec_gen` -- under a cached code page): the rest of the aligned 16-byte line runs
    from the old bytes, everything after it from the new map (pccache dropped), interpreted while held
    (`CPU_OVERRIDE_PREFETCH`). `BEIGE_PREFETCH_HOLD=0` turns it off, `BEIGE_PREFETCH_LOG=1` logs each hold. The
    MS-6178's BIOS (W6178IMS.210) has no `_S3_` (S0/S1/S4/S5; setup offers only S1 types), so it sleeps in S1.
    Restart after an S3 resume works since 322fdd7398 (`acpi_enter_sleep()` no longer writes FFh to CMOS 0Fh).
    Not a Beige bug: after either wake, Intel 6.13 at 256 colours shows greys. Its display driver copies its gamma
    table (identity) to the miniport at any depth, and the miniport loads that into the DAC when the monitor powers
    on, over the palette GDI has just set (right at 16/32 bpp, grey at 8 bpp; same report).
    Tests: Intel810.GMCH, Intel810.ICH, acpi's ICH variants and `test_ich2_s3_core_well`.
    Biostar M6TSL (`m6tsl`, 2026-11-14; identified from the ROM folder's name, the BIOS's TSL prefix and
    ManualsLib's "Biostar M6TSL 815E" -- the BIOS names no maker): an 815E board (Intel's 810/815 video BIOS
    `d8102182.dat` and a PXE ROM for the ICH2's LAN in its BIOS), an 815E with its on-board graphics
    (`i815_gfx_device`, below; Video "internal") or an AGP or PCI card; the ICH2's LAN since 2026-12-15; audio not emulated. BIOS choice `tsl0425f`
    (default) / `tsl0425b` (the same 04/25/2001 build with a logo instead of the Energy Star), 512 KB on a
    4 Mbit firmware hub (`machine_at_i815_common_init_flash()`); bus 2 slots from its $PIR (devices 07h, 00h,
    0Ah, 05h, 04h, 03h; 08h is the LAN). Super I/O: the National PC87366 (`src/sio/sio_pc87366.c`, SID E9h,
    2Eh/2Fh or 4Eh/4Fh with `PC87366_BADDR_4E`): FDC, parallel (ECP/EPP by its ECR), two UARTs, KBC, and
    runtime spaces it decodes itself -- SWC (32 bytes), GPIO (ports 0-3, pin configuration through F0h/F1h,
    event routing F2h), ACCESS.bus (nothing answers: an address byte gets NEGACK), FSCM (fan monitor speed =
    clock x 60 / (RPM x 2)), WATCHDOG (registers only, never fires), game port and MIDI (read FFh), VLM
    (14 banked channels, 2.45 x VREF full scale: the VREF pin's 1.235 V or the internal 1.211 V when either
    VLM or TMS selects it; VSB/VDD/AVDD halved) and TMS (remote diodes 1/2, local). The legacy devices' A15-A11
    read 0; the SWC's do not (a mask there put its 0840h at 0040h, over the PIT, and Windows 98 hung in its PIT
    calibration). The machine feeds the VLM (`pc87366_set_vlm_input()`, mV at the pin), TMS and fans; the
    M6TSL's PC Health page shows AVI1 +5V/2, AVI2 Vcore/2.513, AVI3 VTT, AVI4 2.5 V/1.735, AVI5 +12V/6, AVI6
    -12V (1.003 - 5 x pin), AVDD 3.3 V, remote diode 1 CPU, local diode system, fan 1 CPU, fan 0 system --
    worked out with `BEIGE_PC87366_PROBE=<mV>,...` (inputs on channels 0-13, the machine's ignored) and two
    runs. `BEIGE_PC87366_LOG=1` logs every access. The BIOS hides the ICH2's SMBus (FUNC_DIS F2h bit 3) with
    SMB_FOR_BIOS (F3h bit 0) and keeps using it at 5000h ("Verifying DMI Pool Data" polled it for ever):
    `intel_ich2.c` now keeps the SMBus I/O decoded in that case (`ich2_smbus_remap()`), as the datasheet has it.
    Verified (rig `Work-Rigs\i810\m6tsl`, Cirrus GD5446 PCI): Tiny Core 15 (COM1, LPT with `lp`
    loaded, floppy read/write, PS/2 wheel mouse, keyboard) and the "Windows 98 SE 2" image to its 1024x768
    desktop -- after its new-hardware wizards are let run (Next/Finish); cancelling them left the ICH2 IDE with
    PCICMD 0 and Windows polling 1F7h in the BIOS's INT 13h for ever. Report:
    `Reports\m6tsl board bring-up 2026-11-14.md`.
  - Test guests: the "Windows 98 SE 2" source image already has six TCP/IP-bound adapters (a new NIC needs
    old ones removed); the MS-DOS and WfW 3.11 images use the US keyboard layout, not PT.
  - Intel 810/815 graphics (`vid_intel_i81x.c`, `vid_intel_i81x_3d.c`; devices `i815_gfx`, `i810_gfx`,
    `i810e_gfx`; the GMCH side in `intel_i810.c` / `intel_i815.c` as `i815e_device`; 815 PRM in Specs). GFX mode (APCONT 51h
    bit 0, GMS in SMRAM 70h) hides the AGP bridge and takes the stolen block out of the CPU's map; the VGA
    buffer is that RAM. Intel's Win9x driver 4.13.01.3004 works at 1024x768x16: DVMT (GTT and status page in
    OS memory), command rings and batch buffers, the 2D blitter, the 32x32/64x64 cursor, page flips at
    VSYNC (the flip's status bit is cleared on the status page then: DirectDraw polls it), and the fences --
    the memory hub's linear-to-tiled translation (2 KB tiles, 128 bytes by 16 lines) applies to every client
    before the GTT, since the driver maps a narrow surface's unused tiles to one dummy page. Ring 0 (2030h)
    is the low-priority ring; its head goes to status DWord 1. The GUI-mode display reads linearly
    (`force_old_addr`); a start address taken at VSYNC applies to the frame starting then.
    The 3D engine (PRM ch. 13) follows the RIVA TNT's split: state frozen into draw states, setup into
    triangle records and per-row spans, shading at a flush -- before 2D, CPU aperture access to the bytes a
    batch draws into or samples (`i81x_3d_touch`), GTT/fence changes, a queued flip, VSYNC. Options
    "Render threads" (default 2; rows y mod n, bit-exact) and "Draw 3D on the host GPU (Vulkan)" (off;
    `I81X_GPU=1`): `vid_intel_i81x_3d_gpu.comp` (SPIR-V via `scripts/regen-i81x-gpu-spv.sh`) mirrors the
    64 MB graphics address space, ranges copied in and out through the fences and the GTT, only dirty pages
    uploaded; its own copy of the plumbing, `vid_intel_i81x_vk.c`. `I81X_3D_VERIFY=1` compares every parallel or GPU flush with serial CPU
    shading (none differed in DxDiag's D3D 7/8/9 tests and 3DMark 99's game tests). `I81X_TRACE=1` logs
    (buffers, flips, fences, per-render-target stats); `I81X_TRACE_FRAME=n` logs frames n..n+2 by primitive.
    3D takes emulated time (option "3D drawing takes emulated time", `timing_3d`, on): each 3D instruction
    charges a clock per DWord plus the engine's estimate (`i81x_3d_take_clocks()`: 40 clocks a primitive, per
    pixel the longer of the pipeline -- 1, +1 for a second map, +1 per trilinear map -- and memory, bytes / 4;
    core 133 MHz on the 815, 100 on the 810, no document gives one) and the parser waits on `ip_timer` once
    20 us are owed; batch buffers are a resumable stack (`bst`), so a wait or that pause inside one goes on
    from the same place (before, a WAIT_FOR_EVENT in a batch dropped the rest of it). 3DMark 99: 6035 -> 4364.
    Colour dither (BOOLEAN_ENA_2 bit 8; a 4x4 Bayer pattern, the PRM gives none), 4:2:2 destinations (formats
    4-7, BT.601, channel select DEST_BUFFER_VARIABLES 13:12) and maps tiled by MAP_INFO without the fences
    (bits 9/8) are in the CPU path and the Vulkan kernel alike. The overlay (PRM ch. 15, `i81x_ovl_*`): the
    register image at the OV0ADD / OVERLAY_FLIP address is a *physical* address (the buffers are graphics
    addresses), loaded at VBLANK (IIR bit 9 for a flip packet); RGB 555/565, YUV 4:2:2 (four byte orders),
    planar 4:2:0/4:1:0; scale factors 4.12, interpolation or nearest by the filter fields, field mode,
    mirroring, contrast/brightness/saturation, the GAMC gamma curve, destination key (the primary as RGB 888:
    Intel's driver keys 565 with 080008h mask 070307h), source key, constant alpha in the alpha window; drawn
    over each rendered line. DirectShow's MPEG playback (PlayWnd) shows video in it at 8, 16 and 24 bpp; the
    DX8 SDK's OverlayAnimate cannot create its surfaces: it asks only for an RGB 565 overlay, and the driver's
    CanCreateSurface (i81xdd.dll B00BAD1A) returns DDERR_INVALIDPIXELFORMAT for every non-FourCC overlay, so
    real hardware refuses it too. Alpha, fog and specular dither (BOOLEAN_ENA_2 bits 14/12/10): the interpolated
    value rounded with the 4x4 pattern's offset instead of a half (`i3d_clampd`). Anti-aliasing
    (ANTI_ALIASING, PRM 13.26): triangle edges flagged in the first vertex's X bits 2:0 (or all, Edge Flag
    Enable) get a fringe of half the polygon region width, the bounding box grows by the expansion value, and
    per pixel the product of clamp(distance / width + 1/2) over those edges scales the alpha before the alpha
    test (`i3d_cov`, `aa`/`ne`/`iw` in the triangle record, the same in the kernel); lines widen by half the
    line region width with each pixel's coverage in its alpha. GFXBLOCK (PRM 13.3, `i3d_gfxblock`): MPEG-2
    Y/Cr/Cb blocks into the 8-bit destination, intra-coded or predicted from map 0 (forward) and/or map 1
    (backward; the PRM implies, not states, which), 1/2-1/8 pel bilinear with rounding, frame/field
    structures, single/halves/quadrants correction data; no guest has exercised it. On the CPU lane with 2+
    render threads a triangle's spans are found by the threads for their own rows (`defer`, `i3d_tedge_t`,
    span x0 = `I3D_DEFER`; `I81X_DEFER=0` turns it off), and every triangle's time is its area capped by its
    clipped box. The 810 and 810E run on the 3IWM-E and the MS-6178 (2026-12-15). 8 bpp GUI modes
    render with `i81x_render_8bpp_gui`: svga's indexed renderer applies CR17 bits 0/1 even with
    `force_old_addr`, and Intel's driver leaves them clear (rows showed memory 32/64/96 KB lower).
    debug_cmd `dev ovl` logs the active overlay registers. Not done: YUV 4:1:1 overlay sources, the macroblock
    GFXBLOCK type (reserved). Rig `Work-Rigs\i810\m6tsl-gfx`;
    report `Reports\i815 graphics 2026-11-14.md`.
  - 3dfx Voodoo 3D on the host GPU (2026-12-04, branch `vk-voodoo`; `vid_voodoo_gpu.c`, `vid_voodoo_gpu.h`): option
    "Draw 3D on the host GPU (Vulkan)" (`gpu_raster`, off; `VOODOO_GPU=1`) on the Voodoo Graphics, Voodoo 2, Rush,
    Banshee and Voodoo3 configs (also the Alliance ProMotion + Rush). It forces one render thread and no odd/even
    split; without Vulkan, or with the option off, the CPU/JIT renderer runs as before. The render thread hands each
    triangle to `voodoo_gpu_queue()`. CPU setup (`voodoo_gpu_setup()` in vid_voodoo_render.c) makes its spans, and
    a batch keeps one drawing target. Rows are counting-sorted by real y; the shader `vid_voodoo_gpu.comp` (SPIR-V in
    `voodoo_gpu_spv.h` via `scripts/regen-voodoo-gpu-spv.sh`) shades 64 pixels of one row per workgroup, the
    pipeline of the CPU's interpreter bit for bit (shaderInt64 on). The frame buffer is mirrored: the byte ranges a
    batch reads or writes (tiled pieces, SLI, the Rush's aux rows) go in and out merged through staging. Textures go
    into a 128-slot arena (TMU x 64 entries, from the triangle's lod_min level), re-sent when the entry's `gpu_gen`
    changed; the dither tables sit first. The CPU still keeps the statistics counters, `dirty_line` and the deferred
    `refcount_r`. A new drawing target submits the batch and starts another. A triangle the lane cannot take
    (pixels outside 0-4095, a row wider than its pitch, rows that pass the frame buffer's end, colour and
    depth bytes that meet, too big for a batch, out of memory) first submits the batch before it, then draws on
    the CPU; the
    first of each reason is logged, totals at close. A failed submit draws the batch on the CPU. `VOODOO_GPU_VERIFY=1`
    replays every batch with the interpreter, compares the written bytes and the counters (only when no nopCMD reset
    them meanwhile: nopCMD clears them from the FIFO thread, `stats_reset`), keeps the CPU's result and logs every
    1024 batches. 3DMark 99 MAX on a Voodoo 2 (Win98 SE, 3dfx's driver), the whole benchmark: 6.86 M triangles in
    7239 batches, none on the CPU, 0 bytes different. Its Vulkan plumbing is its own, `vid_voodoo_vk.c/.h` (a copy
    of `nv/nv_gpu_vk.c` renamed `voodoo_vk_*`, with an `int64` option for shaderInt64 and no NV fallback
    counters), kept apart on purpose (owner): a Voodoo change needs no NV3/NV4 regression run, and an NV change
    none on the Voodoo; don't merge them back. `VOODOO_GPU_TELEMETRY` (voodoo-gpu-telemetry.log in the VM folder),
    `VOODOO_GPU_SLOTS`, `VOODOO_GPU_NO_IMPORT`.
    A row's start is masked as the CPU's (`fb_row`/`aux_row`), the rest unmasked: a 2 MB Voodoo Graphics at 800x600
    puts its depth buffer at 1EE000h and its rows wrap at 2 MB (they went to the CPU until 2026-12-05). Every card
    verified 2026-12-05 (Win98 SE, 3DMark 99 MAX, about 300 s each, 0 bytes different): Voodoo Graphics 2 MB 7.38 M
    triangles on the GPU, 212 K on the CPU (wrapped depth meeting colour; small batches, ~49 triangles); Banshee AGP
    2048+ batches, none on the CPU; Voodoo3 3000 873 K, none on the CPU; Rush (AT25, 640x480: 800x600 does not fit
    its 4 MB beside the desktop) 7.43 M, none on the CPU. The AGP Banshee's options were never read before
    1857702e9: upstream's migration renamed its section `[3dfx Voodoo Banshee]` (its own name) to `[3Dfx Voodoo
    Banshee]` at every load; it goes the other way now. Report `Reports\Vulkan ports\voodoo.md`.
- **Intel 740** (`src/video/vid_intel_i740.c`, `intel_i740_agp`, "Intel 740", 2026-11-23, second stage; third and
  fourth stages 2026-11-28, branches `i740-stage3`/`i740-stage4`): the AGP
  card (8086:7800, revision 21h = A2, subsystem 8086:0100), 2/4/8 MB (default 8) in one DRAM row (8 MB = 16 Mbit
  parts: with two 4 MB rows the BIOS found 8 MB in row 0 and only 4 MB answered), from the i740 datasheet (PCI
  space, the DRAM XRs), XFree86 3.3.6's i740 driver (XR/CR extensions, VCLK formula, cursor, BLT registers, the
  6000000Ah full BLT load) and Intel's own BIOS and Win9x driver PV2.1 (GFXDRV.DRV, GFX.VXD, gfxdd32.dll --
  reverse engineered: what is not in a document is marked so in the source). BARs: LMADR 16 MB prefetchable
  (local memory; the window above the memory reads FFh), MMADR 512 KB (VGA/XR/MR registers at their port
  offsets, LP FIFO 1000h, HP FIFO 2000h, status page 3028h + HWSTAM 302Ch, interrupts 3030h-3036h, COMPARS
  3038h, FWATER_BLC 6000h, BLT registers 40000h, BLT host data 50000h), a 256 KB ROM BAR. BIOS choice (`bios`):
  Intel reference VB239 (default), VB233, 231, 230, 220, 212, 195, Leadtek WinFast S900, ZIDA ZL-V3I1
  (`roms/video/intel/`; the A-Trend ATC-6250/7110 images there are motherboard BIOSes, and the STB LightSpeed 740
  image is a dump of a shadowed ROM whose init entry is a RETF: neither is offered). All POST with the right size
  at 2/4/8 MB. The Leadtek BIOS runs only on Leadtek boards: its init (7EB6h) reads the subsystem vendor through
  PCI BIOS B109h and returns to a garbage address unless it is 107Dh, so with that BIOS the card reports
  107Dh:2900h (the ID inferred from its "Model:2900-2903"). It also writes MMIO 301Ch/304Ch through the A0000h
  window with XR0A bit 3 (not modelled; the 69000 calls the bit reserved).
  HiQV-style VGA extensions: XR index/data 3D6h/3D7h and MR 3D2h/3D3h -- these stay put when MISC bit 0 moves
  the CRTC to 3Bxh (the BIOS sizes memory with MISC = 02h; the moved writes left XRE0, the BIOS's memory size
  scratch, at its 1 MB default and the driver refused 1024x768x16) --, CR30-33/35/39/40-42/70 (XR09 bit 0), XR0E
  the A0000h page in 16 KB units, 64 KB with XR0A bit 2 (the sizing's packed mode), XR40 bit 0 GUI mode (linear
  scan-out from the CR0C/0D/40/42 start address, latched at VSYNC; pitch CR13/CR41 in QWords; SR01 bit 3 halves
  the dot clock there too -- the driver's 320x200/320x240 DirectDraw modes), XR81 3:0 the depth
  (2 8 bpp, 4/5 15/16, 6 24, 7 32), XR80 bit 7 8-bit DAC, bit 4 cursor on, bit 0 the extended palette at the DAC
  ports (cursor colours 4-7), XRA0-A7 the cursor (modes 1, 2-6; XRA2 address bits 15:8, as the 69000),
  XRC0-CB VCLK0-2 (66.67 MHz reference), XR50-56 the DRAM rows (the window shows only enabled rows, each
  wrapping at its real size), XR62/63 GPIO: DDC on GPIO2 (data) / GPIO3 (clock), XR62 drives a pin low, XR63
  reads them (the BIOS's VBE 4F15h; Windows finds the EDID monitor), GPIO0/1 the empty TV/decoder I2C bus
  (XR1C bits 3/6 drive them). XR00-03 read 86h 80h 00h 78h, XR04 the revision ("1.2"), XR05/06 and XR0C/0D
  mirror LMADR's and MMADR's bits 23:16/31:24 (INT 10h 5F10h/5F11h). No legacy C0000h ROM decode: the AX6BC's
  Award BIOS takes a ROM already at C0000h for an ISA VGA and turns every PCI/AGP display off. MR1C/1D read the
  scan line (1C bit 0 vertical blank, 7:1 line 6:0; 1D 2:0 line 9:7: gfxdd32's GetScanLine). The overlay: the
  MRs are the 69000's (vid_chips_69000.c's overlay ported): MR1E/1F control/format (YUV 4:2:2, RGB 555/565),
  MR20 buffer, MR22-27 two buffers, MR28 pitch, MR2A-31 window, MR32/33 zoom, MR3C-42 colour key (Intel keys 565
  with 080008h/070307h). Instructions (LP/HP FIFO, batch buffers): bits 31:29 the client -- 3 2D (bits 23:16
  which registers follow: 00 the full load BR00-07,09,0A,08; 02 BR03,06,07,08; 03 BR00,01,02,04,05; 04
  BR06,07,08; 05 host data, a 16-bit count), 4 parser (8000000xh store DWords at an address -- the driver's
  counters in its status page; 8002xxxxh batch buffer of xxxx+1 QWords at an address, nested -- one that is
  its batch's last instruction (an A0000000h pad aside) chains instead: gfxdd32 links a submission's 128 KB
  buffers so, more than six of them under the 3D timing, and the old six-deep stack dropped the rest; 8009xxxxh waits
  for a queued flip; 8007/8008xxxxh flush markers), 5 no-op, 0/1/2 3D. Batch buffers run from a stack and FIFO
  DWords queue behind a stalled parser; instruction buffers grow as needed. 2D: a load ending with BR08 starts
  the BLT, run at once (ROP3, solid/mono/colour patterns, colour or mono sources from memory -- mono with BR00's
  source pitch: DrawState's disabled text and the 8 bpp title bars -- or host data, BR03's left/right clips
  being data pixels outside the BLT (a glyph cut by a window edge), transparency, both directions, depth from
  BR04 bit 23 or XR20). BLT and parser addresses below 16 MB are local memory, above it system (AGP) memory.
  Status page (3028h): DWord 0 the interrupt status unless HWSTAM masks a bit (the driver unmasks the flip).
  Interrupt bits as XFree86's i740_reg.h names them (2000h VMI ... 0001h 3D pipe flushed); raised: VBLANK,
  VSYNC, flip, 3D pipe flushed (a flush marker with the engine idle, or the timing model's end) and FIFO empty
  (the parser run dry) -- when the chip raises the last two is inferred.
  3D (gfxdd32.dll's Direct3D HAL, all reverse engineered; summary at the 3D section of the source):
  2SSxVVVVh states (mostly the D3DRENDERSTATE values; from 80h on with DWords: 80 texture [levels, format,
  log2 height << 16 | log2 width (b00cf9f8; the second stage had them swapped, unseen on square textures),
  level addresses], 81 colour buffer, 82 flip, 83 Z buffer, 84 fog colour), 4BBBnnnnh state blocks
  (0 stipple, 1 texture palette), 0000nnnnh triangle lists of D3DTLVERTEX (the next DWord the count - 1).
  Texture formats (gfxdd32's texture creation, b00cf850): bit 18 RGB/YUV -- 21:19 0 1555 (also 555), 1 565,
  2 4444, 3 UYVY, 4 YUY2 -- else palettized with 17:16 the index size (1/2/4/8 bits, 565 palette; sub-byte
  indices first texel in the high bits, inferred); bit 8 tiled; 25:23 a 1-64 log2 code from the driver's
  context, always 5, meaning unknown. The SDM's compressed AYUV formats are never made by this driver.
  Software rasteriser into RGB 565 with 16-bit Z: Gouraud/flat (state 1Ch is the mask of attributes shaded
  flat: gfxdd32 sends 0Fh for D3DSHADE_FLAT, 0 for GOURAUD; read the other way round until 2026-12-05),
  coverage decided on the three edge functions with the top-left rule, so shared edges are watertight
  (2026-12-05: deciding on 1 - b0 - b1 left grid rows and diagonals undrawn -- the black lines of 3DMark 99's
  bump-mapping test and the "stippled" title screens, both screen-space grids with vertices on whole pixels;
  `Reports\i740 bump-mapping and stipple.md`; the stipple block 0 is still ignored), 1/w texture
  coordinates, the level of detail
  per pixel from the perspective-correct derivatives plus the LOD bias (state 13h: gfxdd32 sends trunc((-1 -
  bias) x 16), FFF0h = 0), the D3DFILTER modes (MIPNEAREST/MIPLINEAR the nearest level, LINEARMIP* two levels
  blended; magnification level 0), wrap/mirror/clamp, the map blends, specular, fog, alpha test, the D3DBLEND
  factors, D3DCMP Z, culling, colour key. Textures (always AGP) are tiled by the driver: 8-byte (QWord) columns
  of 32 rows side by side along the level's width, by bytes whatever the texel size -- 3DMark 99's 128x128 4444
  font, dumped as the driver left it (debug_cmd `dev texdump n prefix [address]`: PPM, raw bytes and the AGP
  pages), is clean only so; the stages before had 16-byte columns and every texture smeared in 8-texel runs
  (3DMark's status text and HUD, TR2's title, GLQuake's text). `I740_TILE_COL=16` gives the old layout. A flip
  (state 82) shows its buffer at the next VSYNC and stalls the parser until then (the flip counter stored after
  it is what DirectDraw waits on); a flip redraws every line. 3D timing (on by default, `I740_3D_TIMING=0` off;
  SDM 290617-001 Table 4-1's measured rates: max(1480 ns, 290 ns + pixels x 15.2-21.7 ns) a triangle): the
  engine stays busy that long on a timer, and a flip waits for the first VSYNC after it is idle. XR0A bit 3
  maps 64 KB of the registers at A0000h, XR0E picking which (inferred; Intel's BIOSes reach MMIO 3000h-304Ch
  so). Verified (rig `Work-Rigs\i740\i740-w98`, AX6BC, Win98 SE with DirectX 9.0c, driver `Driver ISOs\Intel
  i740 Win9x driver PV2.1 (21win9x).iso`): 640x480 to 1024x768 at 8/16/24 bpp (1152x864x16 offered), DDC
  monitor, DxDiag's DirectDraw tests all pass and its Direct3D 7 cube, a full 3DMark 99 Max run (2323
  3DMarks, 3621 CPU 3DMarks at 800x600x16 on a P II 300 with the timing; 3529 without), Tomb Raider 2 and
  Turok in Direct3D, GLQuake through Intel's OpenGL ICD (GFXGLICD.DLL), Moto Racer at 320x240, Media Player's
  MPEG in the overlay, Windows' restart. NT4 (rig `i740-nt4`, the NT4 Workstation source image on the P6BAP):
  Intel's gfx40 (pv30w-nt) installs but NT keeps VGA: the RTM HAL (see the Savage3D's NT4 and AGP note). With
  SP6a on the P6BAP the miniport loads but the display driver stops the system (0x1E, a write to 3D0h in
  gfx40.dll): gfx40.sys knows only Intel's AGP host bridges (8086:7180/7190/71A0 on bus 0; it claims their
  aperture and builds its own GART there), so on the VIA Apollo Pro 133A its batch buffer in AGP memory is
  never made -- Intel's driver, not the emulation. On the AX6BC (440BX) with SP6a (`Work-Rigs\nt4agp\na-i740-bx`)
  gfx40 runs accelerated (2D BLT engine). Not done: video capture, stretch BLT (gfxdd32 only ever sends 6000000Ah full BLTs), 3D lines/points
  (the driver sends triangles), 80010000h (one DWord, ignored: the first DWord of the batch with which gfxdd32
  (b00b6500) and Intel's Win2000 i740dnt5.dll move the overlay window -- it is followed only by 8000000xh stores of
  MR2A-31 through MMIO 3D0h -- so most likely a wait for vertical blank, inferred; 2026-12-03 follow-up). 80040000h
  is only in GFXVFW.VXD (video capture), which no test has run. Any other parser instruction is logged with the 15
  instructions before it and the 8 after (the first 64). Windows 2000 (`Work-Rigs\i740\i740fu-w2k`, AX6BC): the
  inbox "Intel740 Compatible Graphics Adapter" (5.00.01.0604) runs 1024x768 at 8/16/24 bpp with DirectDraw but
  reports no Direct3D -- the driver's doing, not the emulation's (2026-12-13, `Reports\Intel i740 - Win2000 Direct3D
  2026-12-13.md`): its HAL is DirectX 6 level (no GUID_Miscellaneous2Callbacks/CreateSurfaceEx, no DRAWPRIMITIVES2(EX)
  caps, no DDSCAPS_3DDEVICE), and Windows 2000's win32k.sys (SP4, A00B0D99h) wipes a driver's D3D global data,
  callbacks and Callbacks3 when GetDriverInfo does not answer GUID_Miscellaneous2Callbacks; no register is read on
  the way. Intel's 5.1.00.1404 (`Drivers\Video\Intel\i740\Win2000`) passes DxDiag's DirectDraw and
  Direct3D (HAL) tests. Neither offers 32 bpp: the chip has none (datasheet table 1-1: 8/16/24). `I740_TRACE=1` (2: every MMIO access and XR read) logs; debug_cmd `dev` dumps the XRs, BLT, 3D and
  parser state, `dev trace on|off`, `dev 3dlog n` logs the next n 3D instructions. Reports: `Reports\Intel i740
  - first stage 2026-11-23.md`, `... - second stage 2026-11-23.md`, `... - third stage 2026-11-27.md`,
  `... - fourth stage 2026-11-28.md`.
  The 3D rasteriser is `vid_intel_i740_3d.c` (`vid_intel_i740_3d.h`; the card calls `i740_3d_draw()` per triangle).
  Option "Draw 3D on the host GPU (Vulkan)" (`gpu_raster`, off; `I740_GPU=1` too, 2026-12-04, branch `vk-i740`):
  triangles are queued in batches as the i81x's lane does -- draw states (the state bytes up to `tris`, decoded,
  their textures copied into the batch: AGP pages through `agpgart_bus_ptr()`, else byte by byte), triangle
  records, per-row spans of covered pixels -- and `vid_intel_i740_3d_gpu.comp` (SPIR-V via
  `scripts/regen-i740-gpu-spv.sh`) shades them, one invocation per pixel walking its row's spans in order, on
  `vid_intel_i740_vk.c` (its own copy of the plumbing), 4 batches in flight. The timing model's pixel counts are still found on the CPU at
  once. With the lane on both sides take the level of detail's log2 from `i740_log2_det()` (an atanh series,
  constants by bit pattern; the kernel's copy is the same), as GPUs' log2 is not reproducible; off, the CPU
  path is the old one exactly (libm `log2f`, each triangle drawn at once). Copied textures are copied again
  (an epoch) when the parser goes idle, after a BLT or a parser store to system memory. A batch is handed over
  when the parser stops with at least `I740_GPU_KICK` pixels queued (4096), and finished before any CPU
  access to the local memory it draws into (`I740_3D_TOUCH` in the LFB handlers), a BLT, VSYNC, reset and
  texdump. Left to the CPU, with the reason logged (first 4 of each; counts in debug_cmd `dev`): a batch with
  more than 8 surfaces, aliasing surfaces or rows, a surface past local memory or at an odd address; a
  triangle with a texture in local memory, too big for the batch's 8 MB copy, or mip-mapped with no levels.
  `I740_3D_VERIFY=1` shades every batch on the GPU and again on the CPU and compares (and each texture copy
  with what the CPU reads): a full 3DMark 99 Max run, 19 678 batches, none differed, nothing left to the CPU
  (2324 3DMarks / 3624 CPU, as the CPU renderer's 2323 / 3621: the timing model sets the pace). Test
  `tests/video/i740_3d_gpu_test.c` (I740.Gpu3D, skipped without a Vulkan device): random scenes with every
  format, filter, wrap mode and blend through the verified lane, the lane alone and the CPU; the three memories
  must end the same. Report: `Reports\Vulkan ports\i740.md`.
- **Rendition Verite V2100 and V2200** (`verite_v2100`: Diamond Stealth II S220, BIOS 1.36,
  `video/verite/v2100_s220_136a.rom`, 4 MB; `verite_v2200`: QDI Vision-1 as a PCI card, BIOS 1.44,
  `video/verite/v2200_qdi_144.rom`, 8 MB; `verite_v2200_agp`: the same board on the AGP bus, `DEVICE_AGP`,
  `PCI_ADD_AGP` -- the V2200 is a 66 MHz PCI device with no AGP capability, config 34h reserved, so the QDI
  "AGP" card is that chip in an AGP slot), on the V1000's core (`vid_verite.c`,
  `verite/verite_core.c`).
  `verite_core_set_v2x00()` makes the BIOS image the RISC's ROM, word-swapped (the RISC reads its words
  little-endian): its reset code at FFFFFFF0h stores the sub-vendor ID to FFE00700h (the board's register
  E0h, config 2Ch) and spins; no microcode loader. The BIOS finds the chip through VGA ports 3DEh/3DFh (the
  memory and I/O bases' high bytes, table 11g) -- without them it wrote to FFxxh and left Mode 01h, and
  Windows' VGA output went to the native window. Triangle Engine (`tri` FEh, `tri_draw`): %128-%175
  shadowed while DrawCtl[3:0] = Bh (writes also set the pixel engine's Z/U/V/R/G/B/A/F; the mono bit fans
  colours out), the long edge from (XTop, YTop) to YBot, the other from XTop to YMid then XMid, pixels and
  scan lines from the first edge (included) to the second (not), sub-pixel steps for Z/Q/U/V only, dX bit 31
  span direction, bit 0 walk direction (lines walk up), bit 5 or DrawCtl bit 12 swapxy; type 3 is a dot,
  others drawn as triangles (the microcode draws lines and blits as thin triangles); DrawCtl enables Z 4,
  Q 5, U 6, V 7, RGB 8, A 9, specular 10, F 11, mono 14; specular added when SrcMode bit 17 is set; the
  pixel engine's iterators are put back afterwards. Fill Engine (E7h-EFh, `fill_op`): a0 format, a1 write
  mask (per bit: MemCtl reports SGRAM), a2 colour/key, a3 offset, a8-a15 brush/source; mbltf/mbltfo/cbltf
  take their bits from the input FIFO as it comes (`fill_t`, the RISC stalls meanwhile; Flag bit 1 and
  Status bit 3 show it). Board: device 2000h, MMIO BAR 18h (256 KB: FIFO apertures, registers from
  20000h), 128 KB ROM BAR (32 KB mapped at C0000h), refresh from PClkPLL (14.318 MHz x M / N / P), CRTCCtl
  bit 23 (256-byte FIFO), the 64 x 64 cursor read from CursorBase into the Bt485 model's cursor data
  (`bt48x_cursor64_data`), DDC on CRTCCtl bits 7:5 (EDID through `ddc_init`). Windows 98 SE with the QDI
  driver 4.10.01.3581 (`Driver ISOs`): the desktop, DxDiag's Direct3D tests, Turok (800x600, textured)
  and Tomb Raider II (title ring, attract demos, Lara's Home; point-sampled because TR2 asks no filtering)
  draw right on both boards, as does the 16 bpp desktop after a restart (the driver ignores a colour
  change without one). Scalar steps take the odd parameter (y, v, u, b, a) when S2 *or* S1 is odd: the
  2D microcode's colour blit (V20002D.UC 1EC4h, V10002D.UC 1AB0h) sets V = 0 with `step %0,%0,%1`
  after SrcMask's VMask = 0; taken as `step r`, rows read a stale V once a 256-colour app had moved it,
  and radio buttons (AND/XOR ROP blits) drew black. Inferred; no other microcode has such a step.
  The S220 BIOS shows its size as one digit (8 MB reads "0 MB"). debug_cmd `dev trace N` traces the
  RISC (fill and tri with their registers), `dev io N` logs host register writes. Rigs
  `Work-Rigs\verite-v2x00\w98-v2200` and `w98-v2100`; report
  `Reports\Verite V2x00 port 2026-11-20.md`.
  2026-11-21 (`Reports\Verite V2x00 tests 2026-11-21.md`): FFE00704h bit 0 (66 MHz) is the
  board's register E4h and sets config status bit 5 (the QDI BIOS leaves it clear); the log names each `tri`
  type the first time it is drawn. Forsaken, Incoming, Final Reality (all tests, "Visual appearance 100%") and
  GLQuake through the driver's VERITEGL.DLL (as its opengl32.dll; the RISC's `tri` draws the world) run right;
  every one draws only type 0 (triangles): no driver, D3D or GL program was seen using line, span or aaedge.
  DOS: VBE 2.0 reports 8 MB, VIDSPEED sets and writes every VESA mode up to 1280x1024x16. The AGP card
  (rig `w98-v2200-agp`, bus 1 behind the MVP3's bridge) is found and installed by Windows and runs Direct3D
  as the PCI card does.
  Video input (2026-11-21, later; `Reports\Verite V2200 video input 2026-11-21.md`): the V2200
  cards' option "Video capture decoder" = ITT VPX 3225D (`video_decoder` 1, with the `vid_vinput.c` options
  `vin_source`/`vin_standard`/`vin_file`) puts `src/video/vid_vpx3225.c` (Micronas VPX 3225D, data sheet
  6251-432-2PD, `Info\Specs\Need Sorting\vpx322xd.pdf`) on the DDC lines at 86h, as on the Hercules Thriller 3D,
  whose capture driver (I2CREND.DLL) bit-bangs CRTCCtl (I/O base + 84h) bits 7:5. The VPX: chip ID ECh/7230h,
  FPSTA never busy, FPRD/FPWR/FPDAT 16-bit high byte first with auto-increment, sdt/insel bit 11 and the
  control word's and vbicontrol's latch bits (the driver polls FP 138h bit 11) clear themselves, windows 1/2
  latched by 140h bits 5/6, asr/nlpf/vcnt from the source; it cuts and scales vid_vinput.c's picture per
  window (vbeg, vlinein/out line dropping, npix scaling, hbeg/hlen crop, contrast, brightness -- default taken as
  no offset, the data sheet's 0 would be -127 --, peaking bit 8 chroma swap) and sends it chroma first (8-bit
  double clock, fig. 2-24; the shuffler, 150h bit 2, swaps), Cb first. The V2200 side (`verite_vin_field()`):
  a field timer at the source's rate copies each line to VInEvenBase/VInOddBase + scan line x VInStride, the
  scan line counted from the end of VREF (field line - 10 for 525 lines, - 7 for 625; the line address moves
  on blank lines too), scissored to VInStride and VInMaxVert, bytes placed by VInOrder at the chip's byte
  addresses (vram index ^ 3, as the core's mem_write8()), VInNoOdd; then Intr bit 8/9 and riscintr 2/3 (bit 14
  odd-last, `verite_core_vin_field()`). Not modelled: VBI capture, the store queue, WriteIntr0/1. Verified:
  Win98 SE, Hercules Thriller 3D capture driver 1.52 (`Driver ISOs\Hercules Thriller 3D video capture 1.52
  Win9x (VPX3225D).iso`, Add New Hardware > Sound, video and game controllers > Have Disk): its VPXTV demo
  shows the NTSC colour bars live and in the right colours, windowed and full screen ("3D"); its default
  standard is PAL (with an NTSC source the lower lines then stay empty: set VideoIn > TV Standard > NTSC).
  `BEIGE_VPX3225_LOG=1` logs the I2C and FP traffic. A hand-written cfg section for a "Vérité" card must
  carry the name as Beige writes it (UTF-8 read back through the C locale: `VÃ©ritÃ©`, plus ` #1`).
  2026-11-23/24 (branch `verite-stage-next`; report "Rendition Verite - improvements 2026-11-23"):
  BIOS choices (`bios`, CONFIG_BIOS first, files by their ROM-set names under `video/verite/`): V1000
  phx49 (default), Rendition 2.105 (`phx2105`), Canopus Total3D, Intergraph Intense 3D 100 (74, 1.03a),
  miroCRYSTAL VRX 1.00 (the file named "Hercules Thriller 3D V1000 MIR379" is Miro's); V2100 S220 1.36
  (default)/1.35/1.31; V2200 QDI 1.44 (default), Rendition 1.61 (AxlePCI .vbi), Hercules Thriller 3D 1.41
  (8 MB, 8 MB sub-ID 0004, 4 MB; sub-vendor 4843h). All POST on the AX59Pro; Win98's QDI driver runs on the
  Hercules BIOS. The V2x00 ROM is sized from the image; an image whose last 64 bytes are blank (a .vbi
  holds only the x86 BIOS) gets the reference BIOS's RISC reset code (`v2x00_reset_tail`, inferred).
  Engine clocks (`engine_clocks()`, `te_wait()`): parallel draws 4/sizeof(pixel) pixels a
  clock, draw 3, rdraw 2 + 2 x pairs + pixels, the RISC waiting; tri 4 + scan lines + pixels, run beside
  the RISC until it writes a shadowed register or DrawCtl, or reaches a tri/draw/fill (`te_busy`);
  `BEIGE_VERITE_TIMING=0` = draws take one clock. A V2x00's RISC runs at SClk from SClkPLL (`core_mhz()`;
  the QDI driver programs 43/50 MHz, the S220 55; logged as "RISC clock"), the V1000 at 25. Final Reality
  on the V2200: 3D 2.07 -> 3.06, overall 2.54 -> 4.30. V1000 16 bpp: the Bt485 decodes the pixels, so
  CR1 bit 3 picks 555/565, not CRTCCtl's format (Scorched Planet sets CRTCCtl 565, Bt485 555, draws 1555;
  its colours were pink/olive). debug_cmd `dev state` logs RISC/FIFO/DMA/engine state. Verified: Rebel
  Moon (Speedy3D and `-3dblaster` CGL) and the Scorched Planet demo in Win98's MS-DOS mode; in a Win98 DOS
  box Rebel Moon's start hangs at times and Scorched Planet's DMA-uploaded textures and text come out white
  (its command lists point at memory the DOS box does not map 1:1; as Flight Unlimited, run them in DOS).
  NT4: not verified -- on the NT4 Workstation source image (P6BAP, AHA-2944UW) every CD/floppy access
  from the Have Disk dialog hangs, so no Rendition NT4 driver was installed (`Driver ISOs\Rendition Verite
  NT4 drivers (...).iso` holds S220 1381.0101, Thriller 3D 0.65.5127 and the 3D Blaster PCI's).
- Creative 3D Blaster PCI, CT6240 (2026-12-14, branch `verite-ct6240`, upstream PR 9693 on Beige's own Verite;
  `creative_ct6240`, 4 MB V1000, PCI 1163:0001 revision 3; report `Reports\Creative 3D Blaster PCI CT6240
  port 2026-12-14.md`). ROM `video/creative_ct6240/ct6240-cgl-rev3.rom`, upstream's 128 KB paired image (SHA-256
  a382436e...), rebuilt byte for byte by `tools/rendition/creative_cgl/creative_cgl.py --option-rom` from Creative's
  1.10.03P3 rev >= 3 option ROM (`BIOS\VGA\Rendition\Verite V1000 (Creative 3D Blaster PCI)`): the x86 BIOS in its
  first 32 KB, upstream's reconstructed CGL 1.70 loader at 10000h, a reset idle loop at 1FFF0h. The whole image is the
  RISC's ROM (`verite_core_set_flash()`, in place of the synthesized loader stub: FFF00000h, mirrored over the ROM
  area). VGA 3DEh/3DFh read back BAR0 31:24 and BAR1 15:8 (Creative's BIOS). Creative's Win9x driver (3DBPCI.DRV,
  3dpw95r5) reads 8 bytes at FFF11000h through the debug port and wants "htaKlaka" there (else "adapter type
  incorrect"); the image has them erased, so `ct6240_load_image()` puts them in (inferred from the driver). Not taken
  from 9693: its DMA-busy sampling order and pixel-SPR bounds check (Beige's core differs). Verified: POST, Fatal
  Racing's CGL (VRITE170.CGL) in MS-DOS, Creative's driver in Win98 SE at 640x480 and 800x600 in 256 colours (rig
  `Work-Rigs\ct6240\ct6240-w98se`); open: its High Color (16 bpp) does not apply (Windows falls back to 256 colours).
- IGS CyberPro 2000 (2026-11-22, `src/video/vid_igs_cyberpro.c`, `cyberpro2000_pci`, PCI 10EA:2000, 1/2/4 MB,
  default 2): ExpertColor BIOS 2.01 (`roms/video/igs/cyberpro2000_expertcolor_v201.vbi`). No CyberPro 2000
  datasheet exists; the registers come from the CyberPro2010 programmer's guide (the 2010 has a 2000 mode),
  Linux cyber2000fb and the NetWinder XFree86/svgalib drivers (`Info\Specs\Video\IGS`), and what the
  BIOS and drivers were seen to need. Extended registers are 3CE/3CF index 10h and up; 40h-4Fh are banked by
  FAh; B0h-B2h with BFh bit 0 are the "XB" page, B0h there the DDC port (bits 0/4 pull SCL/SDA low, 2/6 read
  them; the shared DDC monitor). Chip ID 91h-93h = A1/07/00 (2010: 08). The 16 MB BAR0 holds the frame buffer
  below 8 MB and the MMIO space above (+0 the I/O ports, BC000h-BEFFFh stored only, BF000h the 2D engine);
  3CF/33 bit 0 enables it, bit 2 also puts the engine at AF000h/BF000h (bit 3) in the legacy window. Display:
  10h start address 19:16 (bit 4 enables), 11h overflow/interlace, 15h pitch 9:8, 77h the packed modes, VCLK
  14.31818 MHz x (B0h+1) / (B1h[4:0]+1) >> B1h[7:6] (clock selects 2/3). Sprite 50h-56h, 7Eh/7Fh its address
  in KB, 2 bpp from the low bits, 16-byte rows in both 32x32 and 64x64 (IGSMINI's 32x32 arrow needs that);
  56h bit 2 puts the hidden RAMDAC control on 3C6 (bit 1 8-bit DAC, bit 4 bypass) and the two sprite colours on
  3C8/3C9; without the bypass high colour goes through the palette by component (5-bit red/blue at index c << 3,
  6-bit green at g << 2: cyber2000fb's direct colour; `cyberpro_conv_16to32()`, and the core's LUT at 24/32 bpp).
  BIOS details: it sizes memory through 64 KB banks with 72h at 4 MB, so addresses past the fitted memory must
  read FFh (a wrap passed a 2 MB card as 4 MB); it samples BEh bits 6/5 as monitor sense at POST, and with them
  clear takes the CRT for missing, writes CBh to FBh and drives the TV, after which IGA2K.DRV's ValidateMode
  allows only 640-wide modes -- BEh reads both set. The 2D engine (XGA-derived: mixes, step codes, Bresenham
  terms; IGS's linear pointers +170h/+174h/+178h in pixels -- bytes at 24 bpp -- widths +18h/+118h/+218h less
  one, sizes +60h/+62h, command +7Ch started by writing +7Fh): status +11h bit 6 idle/ready, bit 7 busy during a
  host transfer (IGA2K.DRV waits for 40h before a command and for 47h clear before host data); host data goes
  through the frame buffer window (33h bits 1/5 clear). Colour expansion (bit 20, transparent with bit 22) sends
  packed rows, the whole transfer padded to a dword (13Ch = bytes less one), or with +130h bit 4 clear whole
  dwords a row (IGA2K.DRV's mono bitmap blits, used after a dynamic colour depth change; bit 4 set at reset);
  colour host data sends each row as whole dwords. Text out (pattern 1/5) sends command dwords instead, each
  dword's bytes taken by address in any order (IGA168X.DRV writes the high word first): 04h pixels (23:16 count less one; the first 16 bits from bit 15
  down, then the low words of further dwords), 01h a gap of count pixels, 08h end of row, 0Fh end of data; only
  the height bounds it (IGA168X.DRV leaves +60h as the last operation set it). The ternary op (Bh) indexes its
  ROP with the source as the top bit (S.4 + P.2 + D: the driver sends ACh for GDI's B8h), one ROP (+48h) for
  a mono source's 0 and 1 bits alike; its source is the host data or the second map (+174h/+118h), its pattern
  the foreground, a tile or with pattern field 8 the first map as a pixmap (IGA168X.DRV's screen copies send GDI's ROP, CCh, that way). The 32x32 sprite (3CF/56 bit 1 clear)
  is the last 256 bytes of the 1 KB block, 8 bytes a row; 64x64 the whole block, 16 a row.
  Commands run at once, then +11h reads busy (80h) for the time they would take: 16 MCLKs plus 4 bytes a clock
  for every byte written or read, MCLK from B2h/B3h (an estimate; `BEIGE_CYBERPRO_NOTIMING=1` turns it off; a
  write of 0 to +11h, cyber2000fb's reset, ends it). Step draw (codes 2/4) runs the four +2Ch vectors as the
  XGA's short strokes when +2Fh is written; lines and steps take drawing mode bits 5:4 (first/last pixel null).
  Stage 2 (2026-11-27, branch `igs-stage2`): the video window (C0h-DCh) is drawn after each rendered line
  (`cyberpro_render_post()` as `dac_render_post`; every line redrawn while it is on), as Windows 95's DirectDraw
  HAL (DD2IGS32.DLL) programs it: C0h-C2h[3:0] start in dwords, C2h[7:5] pixel phase, C3h/C4h[1:0] pitch and
  CDh/C4h[5:4] fetch in qwords, C5h-CCh first and last + 1 pixel/line (halved interlaced), DDAs D1h-D8h
  (increment (source - 2) * 1000h / destination, 1000h 1:1; linear interpolation unless DBh 4:3 or DCh bit 5),
  DBh format (YUV 4:2:2 in YUY2 order, 555, 565, 24, 32, 3:3:2, 4444, palette; bit 6 doubled pixels, 7 signed
  U/V), DCh (7 on, 1 no colour compare, 2 no 16-235 clip, 4 signed Y, 6 full window). The colour compare
  CEh-D0h is of the raw graphics pixel as the HAL splits DirectDraw's key (index in all three at 8 bpp; 16 bpp
  bits 15:11/10:5/4:0 in CEh[7:3]/CFh[7:2]/D0h[7:3]; bytes 0-2 at 24/32 bpp); EAh bit 5 a chroma key on the
  video's RGB against the 8Ah-8Fh high/low ranges (inferred); ACh/ADh with Y41h/42h/45h/46h double buffering,
  flipped at vertical display end (FLIPSTAT/FLIPIRQ, CLRFST). The V2/X2 windows (banks X/Y/J/K) are the 2010's
  and stored only. Capture (`VINPUT_CONFIG` options: the shared `vid_vinput.c` source) writes each field while
  E8h bit 0 is set and no freeze (bits 2/3, E5h bit 1 reads it): window 60h-67h, scaling-down DDAs 68h-6Fh
  (keep a pixel at each carry past 1000h), start EBh-EDh[3:0] in dwords, pitch EEh/EDh[7:6] in qwords, EAh
  bit 1 interlaced, A4h bits 5-7 swap U/V and mirrors, A6h bits 6/7 RGB 555/565; YUY2 otherwise. PIP (80h-87h,
  88h bit 7), the second capture area and the VAFC display path are stored only. Interrupts: 3CF/12 bit 0 puts
  the VGA retrace interrupt (CR11 4/5, 3C2 bit 7), the video interrupt (EAh bit 6 at each vertical display end
  and, with 89h bits 0/1, after captured fields; E5h bit 5; cleared by writing EAh with bit 6 clear or by
  writing E5h, inferred) and the bus master's on INTA. Bus master (BC040h video address, BC080h system address,
  BC088h length, BC08Ch control: start, interrupt, reset count; BC090h count) copies system memory into the
  frame buffer at once when 3E bit 0 and the PCI master bit are set -- direction and units inferred, no driver
  uses it. `cyberpro2010_pci` (10EA:2010, 92h = 08h) uses the 2000's BIOS with its PCI data structure's
  device ID patched (37h; checksum byte 7FFFh adjusted): POST, DOS and VBE work. Not modelled: TV encoder,
  colour pattern tiles beyond what the drivers used. `BEIGE_CYBERPRO_LOG=1` logs the
  engine's commands (with +4Ah/+4Ch and the plane mask), unknown registers (with CS:EIP), video window and
  capture changes; 2 also register reads, engine and extended register writes and host data (from power-on;
  the debug command file's `dev log N` arms the next N later); 3 frame buffer writes. Verified (rigs `Work-Rigs\igs\`,
  formerly `Work-Rigs\igs-cyberpro\`; stage 2's in `Reports\CyberPro 2000 - second stage 2026-11-27.md`:
  Windows 95's DirectDraw overlay with ovltest -- scaled, moved, destination-keyed, hidden -- and the window,
  scaling, colour compare, capture and retrace interrupt from DOS through automation), driver CD `Driver ISOs\IGS CyberPro 2000 drivers (Win31
  Win95 NT351 NT4).iso`): DOS VBE 2.0 modes 640x480-1280x1024 at 8/16/24 bpp (`VBET.COM`, 1024x768x24 and up
  need 4 MB); Windows 95 OSR2 with IGA2K.DRV 2.06 at 640x480 and 1024x768x16, accelerated, DDC monitor; NT4 with
  IGSMINI 4.0.100 at 640x480x8 and 800x600x16 (test bitmap, menus, hardware cursor); Linux 6.1 cyber2000fb
  (Slax 32-bit, rig `igs-cp2k-linux`: modprobe it, twice if the first prints nothing) at 640x480 in 8/16/24/32 bpp
  and 800x600x16 set through FBIOPUT_VSCREENINFO (fbcon pans and fills; 6.x fbcon no longer copies), and X
  (Xorg fbdev on /dev/fb0: Slax's 01-xautodetected.conf moved aside, a Device/Screen section for fbdev) drawing
  Slax's desktop and launcher; Windows 95 also at 1024x768x8 and 800x600x24 (BitsPerPixel/Resolution set in
  HKLM\Config\0001\Display\Settings; its palette box does take the keyboard when keys are held ~80 ms); NT 3.51
  (its startup "service failed" is the image's VMware PCnet driver, AMDPCN, finding no card; rig `igs-cp2k-nt351`,
  the VMware image converted to VHD on a BusLogic BT-958D with its BIOS on, driver floppy `Driver ISOs\IGS
  CyberPro 2000 NT 3.51 driver.img`; the image's layout is UK) with IGA168X.SYS at 800x600x8 -- an unaccelerated
  ET4000-sample miniport on Microsoft's VGA/VGA256/VGA64K DLLs; it reads 92h, any value is accepted. Windows 3.1
  (WfW 3.11, rig `igs-cp2k-w31`, IGA168X.DRV installed with DOS Setup's Other display from C:\IGS31\DISK1\WIN31;
  EMM386 must exclude B000-BFFF, IGAVDD.386 refuses to start otherwise) at 640x480x8: Program Manager, menus,
  dialogs, window restore and Solitaire, text, icons and the hardware pointer. There is no OS/2 driver for the
  CyberPro 2000 (13xos2.zip is IGS's 1994 IGA168x one).
  EFh bit 7 (undefined in the 2010 guide) is IGA2K.DRV's "video window in use" semaphore, plain storage: set when
  it hands out the overlay (segment 1, CC90h), cleared on release (D090h); neither the BIOS (cold or warm) nor
  Windows 95's CPU-only restart touches it, so a semaphore left set stays set until power-off, as on a real board.
  Reports: `Reports\CyberPro 2000 emulation 2026-11-22.md`, `...\CyberPro 2000 - second stage
  2026-11-27.md`, `...\CyberPro 2000 depth change and overlay flag 2026-12-03.md`.
- Cirrus Logic Laguna (2026-11-23, first stage; `src/video/vid_cl_gd546x.c`, not the 54xx code): CL-GD5464
  (`cl_gd5464_pci`, 1013:00D4; BIOSes CL 1.63a default, CL 1.45a 5934-1, DSystems Wizard 3D 1.44a) and CL-GD5465
  (`cl_gd5465_agp`, 1013:00D6, AGP 1.0 capability at 80h; CL 1.70d default, Chaintech 1.62c, PINE PT-5965 1.71e;
  `cl_gd5465_pci`: Cornerstone ImageAccel 3 2.00 b1 default, CL 1.70d), 2/4/6/8 MB (default 4), ROMs in
  `roms/video/laguna/`. CL-GD5462 (`cl_gd5462_pci`, 1013:00D0, 2026-12-03): its only BIOS is CL 1.47a from the Teknor
  TEK935 board BIOS 2.0 (`B935_20.BIN`'s first 32 KB); the 3D register space is not cut off, though a real 5462 has
  no 3D engine. Its PCI revision is 01h (the others 00h): Cirrus's Win9x drivers (Windows 98's cirruslg.drv,
  Cirrus's 546X.drv 1.30) refuse a 5462 of revision 0 before touching it (Windows then fell back to VGA, and every
  later load of the driver crashed); the real value is not known. Each BIOS looks for its own device ID: the
  5462 and 5464 BIOSes do not cross-load. Verified: Win98 SE's inbox "Cirrus Logic 5462 PCI" at 1024x768 16 bpp,
  a live change to 8 bpp, the Start menu (`Reports\Cirrus Laguna GD5462 card 2026-12-03.md`). References: the GD546x hardware/software manuals
  (`Info\Specs\Video\Cirrus\cl-gd546x_manuals.zip`) and Xorg's lg driver. VGA core plus SR6 (12h), SR7 bit 0
  (packed 8 bpp), GR9/GRA offsets (GRB bit 0 dual, bit 5 16 KB granularity -- the BIOS's VBE 4F05h), CR19-CR1E;
  everything else in the 32 KB MMIO BAR (4 KB apertures with byte swaps; 4000h-7FFFh the 3D engine, stored only).
  The 5465 swaps the BARs (BAR 0 frame buffer 32 MB, BAR 1 registers). VRAM is kept in the linear layout: tiling
  is transparent to the LFB, the engine and the display; only the hardware cursor address (E8h) is physical and is
  found back through the Xorg driver's tile formulas (5465: bank = (xt + yt) mod IL, 1 MB banks). Display: the
  format register (C0h) drives the depth with VS_CONTROL (PCI FCh) EXT_DISP, or with GR5 bit 6 / SR7 bit 0 when it
  names more than 8 bpp (the BIOS's banked VBE hi-colour modes); tiled pitch from DTTC (5462/4) or TileCtrl 2C4h
  (5465); CR1B bit 5 blanks on display enable. The BIOS sizes memory over the Rambus registers (200h-240h):
  emulated 16 Mbit RDRAMs answer DeviceId/Mode/DeviceType through the SIN/SOUT chain; 5462/4 acknowledge in RIF
  bits 15:14, on the 5465 those bits read back (concurrent RDRAM). DDC at 280h. 2D engine: byte-based (OPn_opRDRAM
  and BLTEXT X are converted by the pixel size on write; opMRDRAM/MBLTEXT not), three operands from RDRAM, SRAM,
  host data or a fill, LSB-first mono expansion, 8x8 patterns with PATOFF, ternary ROPs, BITMASK, colour/mono
  transparency, results to RDRAM, host or SRAM, the 5465's clip rectangle (590h-597h, DRAWDEF bit 11); a blit
  latches its registers when it starts (the Win9x driver sets up the next one before sending host data).
  Second stage (2026-11-23, branch `laguna-stage2`): the 5465 driver's DirectDraw (CLGDD32.DLL) runs through
  display lists in host memory, so the prefetch unit (4400h-4480h) executes them at once when a BRANCH/CALL is
  written to PF_INST_3D: WRITE_REGISTER, WRITE_DEV_REGS (module 25:21, byte enables 20:17 active low, the
  register's MMIO offset in 16:6, count 5:0), READ_DEV_REGS to PF_DEST, TEST/WAIT on the CRT and engine events
  (engine events 5-9 read true when idle: lists end with WAIT_AND 3E0h), BRANCH/CALL/RETURN, IDLE/IDLE_INT,
  WRITE_PREFETCH_CONTROL (the driver retires lists by the sequence number it writes to PF_CTL 15:8); PF_STATUS
  bit 12 reads 1 while idle (the driver kicks with a BRANCH only then, else chains onto the running list), bit 0
  vsync; HOST_3D_DATA_PORT (4800h) takes the same stream. 2D COMMAND port 480h-4FCh: (16-bit register index
  from 400h) << 16 | data. Resize BitBLTs (BLTEXTR/MBLTEXTR 608h/708h/628h/728h): DDAs MIN/MAJ/ACCUM_Y at
  500h/502h/504h and _X at 508h/50Ah/50Ch, LNCNTL 50Eh or STRETCH_CNTL 510h (the last written wins; formats
  15:12/11:8), quarter-phase interpolation, SHRINKINC 582h, SRCX 580h, CHROMA_CNTL 512h; YUV 4:2:2 is UYVY.
  Media Player plays AVI/MPEG through them (YUV 4:2:2 offscreen to RGB 5:6:5). The 5465's scanline/secondary
  start/multi-buffer registers are C4h/D8h/ECh (140h/144h/148h on the 5464); the secondary start address counts
  1 KB units (2026-12-03: both Windows 98's cirruslg.drv and Cirrus 1.71 write back buffer / 1 KB; only the inbox
  driver sets 148h bit 1, so 1.71's flips never showed the old 128-byte units' TR2 roll). 3D engine: control registers on the
  5465 map are CONTROL0 4104h, BASE0/1 4114h/4118h, TX_CTL0 4120h, X/Y_CLIP 4160h/4164h (not
  410Ch...); DRAW_POLY spans from the main slope (X_3D bit 31 the side), Y_COUNT area 1 in 10:0 and area 2 in
  26:16, WIDTH2 the width area 2 starts with; textures from RDRAM (TX_XYBASE) or host memory (HXY_BASE1 +
  OFFSET0) in 64-byte tiles of 16 bytes x 4 lines, texel modes 0 4-bpp TLUT, 2 8-bpp TLUT, 3 3:3:2, 4 5:6:5, 5
  1:5:5:5, 6 8:8:8:8; second-order texture deltas (D2*, *_ORTHO_ADD) 8.24, first-order 16.16; Gouraud, Z
  (16-bit, compare modes), lighting, alpha (constants in DA_MAIN/DA_ORTHO 24:16). Interrupts: CR11 vertical
  interrupt (3C2h bit 7) and IDLE_INT / PF events on INTA#. Not done then (see the third stage): the TLUT (palettized textures show grey),
  dither/pattern/stipple, texture filtering, the 5465's own video windows/overlay registers (no guest path seen:
  the driver plays video by resize BitBLTs), auto-BitBLTs, V-Port, NT4/Win3.x drivers, the 5464 under Windows.
  Verified: POST with all seven BIOSes (AX6BC); Win98 SE with Cirrus's 5465 driver 2.00 (`Driver ISOs\Cirrus
  Logic Laguna GD5465 Win9x driver 2.00 (w98-2-00).iso`) at 1024x768 in 8, 16 and 24 bpp, accelerated, hardware
  cursor; DxDiag (DirectX 9.0c) DirectDraw and Direct3D 7 tests all successful (textured, lit, perspective
  cube); DOS VBE modes banked and LFB 640x480-1280x1024 in 8/16/24 bpp (`Test-Programs\laguna-vbe`). With the
  merged master DxDiag reports DirectDraw enabled from the start (the first stage's "Disabled" was most likely
  DxDiag's own bypass after an earlier hang); its test hung only because display lists did not run. Rig `Work-Rigs\laguna\lag-w98` (was `laguna-gd546x\laguna-w98`)
  (screenshots in `stage2-shots`). `BEIGE_LAGUNA_LOG=1..4`, debug_cmd `dev log N` / `dev state`. Reports:
  `Reports\Cirrus Laguna GD546x - first stage 2026-11-23.md` and `... - second stage 2026-11-23.md`.
  Third stage (2026-11-27, branch `laguna-stage3`): TLUT_LOAD 9Ch (index 31:24, RGB 23:0, as CLVMD3D.DLL
  writes it; B0h bit 3 toggled around loads, meaning unknown) and TX_CTL0 Texel_Lookup_En/offset; Fil_Tex_En
  (5464: the HRM's quarter-texel merge; 5465: bilinear -- its driver also sets TX_CTL0 bit 23 and TX_CTL2
  26:24 = TextureJet level, not modelled); 5465 Texel_Mode is 11:8, mode 12 = 4:4:4:4, Alpha_Mode 01 = the
  texel's alpha (Turok); DITHER (21, PATTERN_RAM 8x8 nibbles, added as eighths of the dropped LSB --
  inferred), PATTERN (20, COLOR_REG1 for 1 bits -- inferred), STIPPLE (19, line mask on lines), FETCH_COLOR
  pixel masks, destination and texture colour compares (TX_CTL1 27 mode, 26:24 B/G/R), colour saturate,
  CONTROL_MASK_3D write protection (HRM 9.2.1's list), Z_Hit/collision with CONTROL1 masks (STATUS0_3D bit 0
  cleared by a read, Z_COLLIDE_3D), 8-bit Z stride, colour/Z buffers in host memory (HXY_BASE0 + Host
  YPitch), components expanded by replication, Z written only for drawn pixels, lines stepped by DX_MAIN and
  DY (DWIDTH2) per the manual. Y_COUNT: both chips' drivers put Area 1's count in 10:0 and Area 2's in 26:16
  (the HRM says the opposite) and Area 1 is that count + 1 lines (TR2's 256-line tiles: 0FFh); the 5462/5464
  take WIDTH2 only with INITIAL_WIDTH. The texture cache follows RDRAM writes into the map (`laguna_mark`) and
  drops host maps at each display list. AR13 writes are logged (the 3-pixel shift: AR13 6-8 is a 3-pixel pan
  at 16+ bpp; the BIOS leaves 08h in text mode). Verified: 5465 DxDiag D3D7 (filtered, dithered), Tomb Raider
  II (title, Lara's Home; Z, 1555 alpha-masked textures, dither, bilinear) and Turok (4:4:4:4, texel alpha,
  fog by COLOR_REG0) from `Work-Rigs\n9\n9-3d-tests.iso`; the 5464 under Windows 98 SE with its own
  cirruslg.drv 4.10.1637 (DirectDraw + Direct3D, DxDiag cube). Cirrus 1.71 (`Driver ISOs\Cirrus Logic Laguna
  GD5464-GD5465 Win9x driver 1.71 (Laguna_171).iso`) also lists 00D4, not tried. NT4 (`Driver ISOs\Cirrus
  Logic Laguna GD546x WinNT4 driver (nt4).iso`, 1.71a) installs but its miniport never touches the card (PCI
  5465, P6BAP): NT stays on VGA. The 5465 driver's VxD imports no VPICD service: Win9x never uses the card's
  interrupt (why CR11 stays 83h). DirectDraw reports one overlay (FourCC UYVY/YUY2/CLPL) but OVLTEST's
  overlay CreateSurface gets DDERR_CURRENTLYNOTAVAIL (CLGDD32 b00bd7ba's window-in-use check). Not done: the
  overlay/video windows, mipmaps, the TextureJet levels, palettized textures in a guest (no TLUT user found),
  NT4. Rigs `Work-Rigs\laguna\lag-w98` (5465 AGP), `lag-w98-64` (5464 PCI), `lag-nt4`, `lag-post`; shots in
  `Work-Rigs\laguna\stage3-shots`. Report: `Reports\Cirrus Laguna GD546x - third stage 2026-11-27.md`.
  Fourth stage (2026-11-28, branch `laguna-stage4`): the 5465's register BAR is 64 KB (its NT4 miniport maps
  40 KB; with 32 KB its VideoPortVerifyAccessRanges failed and NT stayed on VGA) and MMIO 8000h-8FFFh holds the
  video windows (window n at 8000h + 100h n, CLGDD32.DLL's register use; meanings inferred from its UpdateOverlay
  and OVLTEST's rectangles): 00h/04h X start/end, 06h source width, 08h/14h X/Y steps (16-bit fractions), 0Ch/18h
  phases, 10h/12h Y start/end, 20h source address, 28h/2Ch CLPL's U/V planes, 40h pitch, 44h/48h destination
  colour key range, E4h control (bit 0 a register load completed at vertical blank, bit 1 on -- the driver takes
  a window whose bit 1 is clear, which is why every overlay CreateSurface failed with DDERR_CURRENTLYNOTAVAIL
  while 8000h+ read FFh --, bit 4 the destination key, 11:8 format: 0 UYVY (DirectDraw's YUY2 surfaces are
  locked through the 16-bit swap aperture), 3 CLPL, 8 RGB 565, 9 RGB 555 (inferred), B RGB 8888). The window is
  drawn over the primary line by line (`laguna_vw_render`, svga's `dac_render_post`). Display lists: a NOP with a
  count (6880000Bh) skips that many words (the 5465 driver puts data behind it; inferred) and TEST/WAIT event bit
  11 (the event mask is 12 bits) reads as engine idle -- 3DMark 99 hung at "loading" on both. The format
  register's YUV 4:2:2 (16 bpp) and AccuPak (8 bpp) graphics formats display. Mip-mapping needs nothing more:
  CLVMD3D.DLL picks a level per triangle and reprograms TX_CTL0/HXY_BASE1 itself. Verified: OVLTEST (scaled
  overlay, colour key; its 1:1 phases are refused by the driver, min stretch 1.3x), Media Player MPEG, 3DMark 99
  Max complete on the 5465 (3129 3DMarks; Game 1's sky opening shows flat grey), NT4 with cl546x 1.71a at
  1024x768x16 (dynamic mode change), WfW 3.11 with the 1.70 Win3.x driver at 640x480x8 (installed from `Driver
  ISOs\Cirrus Logic Laguna GD546x Win3.x driver (win3-x, disk 1 only, font lines removed).iso`: the library has
  only disk 1, so its INSTALL.INF's disk 2/3 font lines are commented out). Open: at 8 bpp under NT4 and Win3.x
  the drivers draw unexpected palette indices (WfW's title bars index 9; palette and pixels read back as
  written), cause not found. Rig `lag-wfw` (430VX, GD5465 PCI); shots in `Work-Rigs\laguna\stage4-shots`.
  Fifth stage (2026-11-28, branch `laguna-stage5`): NT4's 8 bpp colours were the VGA attribute controller: its
  miniport sets extended modes leaving the text mode's AR10 = 0Ch (blink on) and the generic paletted renderer
  XORed 88h into every pixel -- with VS_CONTROL EXT_DISP the card's pipeline is in charge (`svga->native_crtc`).
  WfW's 8 bpp colours were never wrong: the Win3.x 1.70 driver's own default scheme (OEMBIN resource 8001h:
  desktop A0A0A4h, title bars and highlight A4C8F0h, black title text). svga: pel panning 8-15 in 256-colour/
  packed modes uses bits 2:0 (was clamped to 7: the 3-pixel shift with the BIOS's AR13 = 08h). 3D: the Z buffer
  has no X offset (HRM 9.2.6/9.2.7; NT4's OpenGL MCD keeps its back buffer at X 640 bytes, Z at X 0: FlowerBox
  now draws). 3DMark 99 Game 1's grey roof opening is the Cirrus 2.00 driver putting the roof texture at
  TX_XYBASE line 2544, past a 4 MB card's 2520 lines at the 1664-byte tiled pitch (its heap arithmetic seems to
  use 1600): it wraps into the front buffer; with 8 MB it is right (driver behaviour, inferred; nothing changed).
  5462/5464 (HRM ch. 5/6/8, appendix C2, SRM 4.6-4.8): auto-BitBLTs (RESIZEA/B/C_opRDRAM 408h/40Ch/410h: bit 31
  TRIGGER runs the 68-byte header at X bytes/Y lines -- the SRM's autoblt_regs, X values in STRETCH_CNTL's
  formats, bit 6 resize, bit 7 chain to NEXT_HEAD; bit 30 ARM runs it once in the window's safe time
  START_BLT..STOP_BLT (DEh/DFh, D4h/D5h, CAh/CBh, 64-line units, ENABLE bit 7), then clears; CONTROL bit 8
  gates all); window 2 (CCh-D2h, START_BLT_2 bits 7/6) shows the video format of C0h 5:0 with the internal
  overlay (B4h 7:6 00/11), a 16 bpp video window in 8 bpp graphics two pixels a YUV pixel; windows 1/3 need
  9-bit RDRAM: always graphics. 5464 V-Port (100h-118h) captures Beige's video input (`vin_source`, 5464 only):
  DCLK mode, capture modes, window in PCLKs, display-pitch lines, double buffering, X decimation, teletext,
  110h status bits 17/16/11/10/5, external IRQ on INTA# with bit 19, arms window 2's auto-BitBLT (even field from
  RESIZEB Y + 1). Signature generator SR18-SR1A (also MMIO 90h/94h/98h): one frame of the selected pixel bit
  into a CRC-16 (polynomial inferred, values will not match a real card). GPIO: timing 1FCh stored, data
  180h-1FBh reads FFh (strapped off). No TV-out registers are documented (only the GD1052/1053 encoder pins).
  debug_cmd `dev pix X Y` (how one displayed pixel was made), `dev pix3d X Y` (the 3D pixels drawn there).
  Verified: NT4 1024x768x8 colours, FlowerBox through the MCD at 16 bpp; direct register tests of the 5464
  features from DOS (VBE 101h, automation memw/iow); Win98 on the 5464 and 5465 unchanged. Shots in
  `Work-Rigs\laguna\stage5-shots`. Open: Cirrus 1.71 on the 5464, Win3.x at 16 bpp (not tried), the 5462's
  auto-BitBLT header layout, V-Port feature-connector/overlay modes.
  Follow-up (2026-12-03, branch `followup-laguna`): the 3DMark roof was the emulation, not the driver. The
  RDRAM's tiles come in groups of interleave (TILE_CTRL 7:6, 4 on 4 MB) tile rows sharing one range of tile
  numbers, so the last group is partial: only its first (tiles / interleave) % TILES_PER_LINE tiles across exist,
  but all its 64 lines (800x600x16, 4 MB: lines 2496-2559 below X 640 bytes), where a 4 MB linear layout wraps
  at line 2521. VRAM is now twice the RDRAM (`phys_size` the RDRAM) and every RDRAM access goes through
  `laguna_va()`: linear below the RDRAM's size, the partial group's tiles kept past it (`laguna_partial_ok()`),
  everything else wrapped as before (a whole tile row past the end aliases the top one on a real card too; Win98
  2.00's Explorer toolbar text needs that at 1024x768x16). Fixed: Cirrus 1.71 on the 5464 at 800x600 (offscreen
  cache fragments at the top of the desktop, blank Start button at 24/32 bpp) and 3DMark Game 1's roof at 4 MB.
  Verified: 1.71 (4.10.1.1713) on the 5464 at 800x600 and 1024x768 in 8/16/24/32 bpp, DxDiag DirectDraw and
  Direct3D 7 (cube) pass; WfW 3.11 with the 1.70 driver at 640x480x16 and 1024x768x16 (Write, Paintbrush,
  Solitaire, Clock, DOS box full screen/window and back); the TLUT, first used by a guest: Forsaken (HW exe,
  Select Texture Format: 8-bit palettized) draws its menus and levels through TX_CTL0 mode 2 with
  Texel_Lookup_En like its 5550 and software renderers. `dev state` counts TLUT loads and textured primitives
  by texel mode. Report: `Reports\Cirrus Laguna follow-up 2026-12-03.md`; shots in
  `Work-Rigs\laguna\followup-shots`.
  Shared edges (2026-12-03, branch `laguna-shared-edges`): WIDTH1/WIDTH2 count pixels, 1.0 being one (the SRM's
  sample code keeps WIDTH1_3D at 1.0, "reset initial width back to 1"): a span covers X .. X + W - 1, pixels
  int(X) to int(X + W - 1) (drawn leftwards int(X - W + 1) to int(X)); without INITIAL_WIDTH the width starts
  from WIDTH1_3D as it stands. CLVMD3D.DLL gives triangles that share an edge the same real X and sets Right
  Edge Disable on every one, so each pixel is drawn once (Forsaken's 320x200 intro mesh and its level frames:
  64000 pixels, none twice, no holes). An edge disable drops a pixel, the interpolators still step through it.
  The old span, one pixel wider, drew every shared edge twice: the light lines in Forsaken's intro videos,
  which it draws with fixed alpha 255/255 (additive). Report: `Reports\Cirrus Laguna shared
  edges 2026-12-03.md`.
  GPU lane (2026-12-05, branch `vk-laguna3d`): device option `gpu_raster`, "Draw 3D on the host GPU (Vulkan)", off
  by default, on the 5464/5465 (`LAGUNA_GPU=1/0` overrides it). `laguna_3d_draw()` now only sets a primitive up into
  spans (`laguna_span_t`: row, X range, walk order, start values; the per-pixel deltas in its state), drawn at once
  by `laguna_3d_span()` without the lane, or kept in a batch (`laguna_b3_t`: states, spans, an arena with each map
  and TLUT the batch uses, snapshotted by `tex_gen`/`tlut_gen`). A batch shares one colour/Z geometry and is drawn
  by `vid_cl_gd546x_3d_gpu.comp` (SPIR-V in `laguna_3d_gpu_spv.h`, `scripts/regen-laguna-gpu-spv.sh`; through
  its own copy of the Vulkan plumbing, `vid_cl_gd546x_vk.c`/`.h`, not the NVIDIA lanes' `nv_gpu_vk.c`): a workgroup
  per row walking the row's spans in submission order, so the bytes are the CPU's; the changed VRAM pages go up, the
  drawn lines come back. `laguna_3d_sync()` flushes before every other
  RDRAM access (frame buffer and VGA window, BitBLTs, resize/auto BLTs, host data, V-Port, display-list frame buffer
  writes, reset), at vblank, when full, on a geometry change and before a map is read from lines the batch draws.
  On the CPU, logged once each by reason: primitives with host-memory colour/Z buffers, Z collision/Z_Hit, 8-bit Z
  below 32 bpp or with COLOR_OFF (its Z byte lands in a later pixel), maps over 1 MB, debug pix3d; batches whose
  pixels pass the pitch or the RDRAM, whose colour and Z lines meet, or with rows past 8191. `LAGUNA_3D_VERIFY=1`
  redraws every GPU batch on the CPU, compares the bytes ("Laguna 3D verify (GPU)") and keeps the CPU's. The CPU
  texture cache's invalidation range now covers the map's X byte offset (it can reach past the line). Test
  Laguna.Gpu3D (`tests/video/laguna_3d_gpu_test.c`: random primitives on a CPU and a GPU card, compared at every
  flush). 3DMark 99 Max on the 5465 (Win98 SE, 800x600x16) with the lane and the verifier: 305836 batches on the
  GPU, none differed, 3131 3DMarks (3129 on the CPU). The lane is synchronous (one batch in flight, the drawn lines
  read back each time): correct, not faster. Report: `Reports\Vulkan ports\laguna3d.md`.
  Remaining items (2026-12-13, branch `laguna-1213`): auto-BitBLT headers per the 5465 TRM's table 14-5 -- the
  5462's is 56 bytes (14 dwords), LNCNTL first (bit 8 resize, bit 9 chain, 6:4 its one format), the 5464's layout
  without the chroma words; X values are converted by the resize formats only in a resize header, else by CONTROL's
  depth (both chips). TextureJet = TX_CTL2 (TRM 10.2.11): Tex_Fractional_Mask 26:24 (mask 3Fh >> n, 0 from 6: edge
  regions use one texel, the middle interpolates), 27 smooth ((4f - 1) / 2), 28 step (fraction masked; no regions,
  inferred), 31:29 Filtered_Mask_Threshold (interpolated mask OR 7Fh >> n must give FFh to write), `laguna_tj_frac()`
  and the GPU shader alike; CLVMD3D.DLL 2.00 sets them per context from registry "Speed Control" 0-9 (0-3 smooth n 0,
  4 default n 3, 5-9 n 7; HKLM\Software\CirrusLogic\Laguna\Performance; verified in Win98 SE DxDiag: TX_CTL2
  03000000 / 08000000 / 07000000 at 4 / 0 / 9). TX_CTL0 bit 23 UV_Precision: D2*/ *_ORTHO_ADD are s.7.24 only with it (5465), else s.9.16
  (always on the 5462/5464, HRM 9.1.27). V-Port DCLK mode 00b (feature connector) takes no field, no external
  VSYNC/IRQ; the external overlay (B4h 01b/10b) has no source in Beige (graphics shown). Signature generator: no
  polynomial in any Cirrus manual; the CRC-16 stays (inferred). Report: `Reports\Cirrus Laguna -
  remaining items 2026-12-13.md`.
- **Number Nine Revolution 3D and Revolution IV** (2026-11-23, `src/video/vid_n9_i128.c`, first to third stages;
  reports `Reports\Number Nine Revolution 3D and IV - first stage 2026-11-23.md`, `... - second
  stage 2026-11-23.md`, `... - third stage 2026-11-23.md` and `... - fourth stage 2026-11-27.md`): the Imagine 128 Series 3
  "Ticket to Ride" (`n9_revolution3d`, 105D:493D, PCI, 4/8 MB; BIOS 3.03.04 SGRAM default, 3.03.03 WRAM) and Series 4
  "SilverHammer" (`n9_revolution4_pci` / `n9_revolution4_agp`, 105D:5348, 8/16/32 MB SGRAM; BIOS 3.06.04 default,
  3.06.00), ROMs `video/numbernine/`, register usage as in X.Org's i128 driver. BARs: T2R 10h/14h memory windows (32 MB), 18h XY window
  (4 MB), 1Ch unused, 20h 64 KB registers, 24h 256 bytes of I/O; T2R4 the same but an 4 KB XY window and 1Ch reserved
  (BAR0-4 in the chip's own numbering). Register BAR writes are shadowed into RBASE_G/W/D/C/I (+0/8/16/24/32 KB), but the
  RBASE_x I/O registers move each block (256-byte granules) anywhere: both BIOSes put them at A0000-A04FF to reach
  them from real mode, so all blocks go through one dispatcher (`n9_blk_find()`; RBASE_C, I/O 0Ch, last: the driver
  points it at the interrupt block), and an address no block takes falls to VGA memory. CONFIG1 decoder bits: EG 8,
  EW 9, ED 10, EC 11, EI 12, EE 13, EW0 16, EW1 17, EXA 20. ID: T2R4 HBT (bit 3) the host bus strap, 0 AGP, 1 PCI
  (the BIOS signs on "on AGP"/"on PCI" from it); T2R revision 1 (REV3D.DRV's stack is balanced only
  for 0/1: a GPF at 034F:231C otherwise), banks in bits 10/31 (the BIOS's memory size), CONFIG2 bits 2:1 the memory
  type (00 WRAM, 01 SGRAM); the subsystem ID is the memory size strap (T2R4: MB/4 - 1). VGA: Beige's core behind
  VGA_CTRL (vga_en 1, mem_en 3, vde 7; the VGA drives the DAC with vid_mux bit 2 on the T2R, vga_mux bit 0 on the T2R4,
  `n9_vga_shown()`), A0000 window re-gated after every GDC 6 write. Memory windows MW0/MW1 (MWx_AD/SZ/ORG/PGE/MASK; MW1
  also through I/O 40h-64h, the BIOS's banked VESA window at A0000 and its LFB at BAR0's address) with the host data
  format swaps of MWx_CTRL 18:16 -- the driver loads its glyph cache through MW1 with the bit swap. RAMDAC: Beige's
  IBM RGB528 for the T2R's RGB526 (ref 25.175 MHz) and the T2R4's internal DAC (programmed as an RGB52x, ref 37.5 MHz),
  its 16 register selects at I/O 80h+, RBASE_G+0 (0-7) and +70h; its cursor is the hardware cursor
  (`ibm_rgb528_hwcursor_draw`); native timing from CRT_HAC.. in VCLKs of (pixel port width / bpp) pixels, the port
  width from the DAC's Misc Control 1 bits 1:0 on the T2R (the BIOS leaves 32 bits on SGRAM boards, the driver sets
  64), 64 on the T2R4 (`ibm_rgb528_ramdac_get_indexed()` / `_get_port_bpp()` added); the pixel clock from PLL pair 2;
  CRT_ZOOM the line repeat; DB_ADR taken at vblank. `svga->native_crtc` (Beige, `vid_svga.c`): the card's CRTC ignores
  VGA CR17 bit 7, which the driver clears. 8 bpp goes through `svga_render_8bpp_highres`: under
  `native_crtc` the shared code ignores the VGA's state -- `svga_do_render()`'s `render_line_offset` (VGA retrace start
  minus CR04, which shifted every 8 bpp line: the first stage's "wrong colours"), and in `svga_render_indexed_gfx()` AR12
  plane enable, AR10 blink and CR17 bits 0/1 address substitution. A DB_ADR flip taken at vblank sets `fullchange` (lines
  of the other buffer were left unredrawn). Drawing engine,
  synchronous: BITBLT (a frame buffer copy reads its whole source first: the Win9x drivers move the tray clock with an
  overlapping left-to-right copy, XY3 0, which the chip's source cache gets right -- pixel by pixel it smeared the digits,
  the second stage's "16:34" drawn "1E 34"; ROPs as a 4-bit truth table, directions, plane mask, KY_CTRL keying as the Series 4 has
  it, clipping inside/outside), packed stipple from memory (SORG + XY0.y x SPTCH, rows packed per byte or dword, bits
  least significant first, DIR ignored), 8x8/32x32 area patterns (stipple: from the row's start, screen locked;
  colour: a guess, unseen), LINE/ELINE/PLINE (Bresenham, LPAT/PCTRL), WXFER/RXFER through the XY window (HDF swaps), the
  2D cache (BUF_CTRL SEN 3: 4 KB loaded through the XY window while no transfer runs, XY0's x a byte offset, rows packed,
  bits per CMD_HDF; the T2R driver draws text from it once DirectDraw took its video-memory glyph cache), the display list
  processor (DL_ADR/DL_CNTRL run at once, but an instruction with WV, bit 31, waits for the next vblank and the lists
  given meanwhile queue behind it, `dl_q` -- the Direct3D HAL flips through DB_ADR, then a WV instruction heads the next
  frame; a direct DE register write while lists wait runs them first; DL_STP reads bit 31 and 10 when idle, BUSY DL_ADR 30
  and FLOW DEB while waiting: the 16-bit driver spins on bit 31; register, XY, text and DMA formats -- DMA: source, the
  destination and a DMA_CMD word) -- both drivers draw text with DLP text lists. T2R4 host DMA: DMA_CMD (I/O or RBASE_I
  D8h) copies QWORDS x 8 bytes from DMA_SRC (system memory, `dma_bm_read`) to DMA_DST at once, DMA_CMD reads idle; the
  T2R's DMA block (D0h-E0h, undocumented) reads back as written (with D8h reading idle its driver stopped drawing text).
  3D (`n9_trian3d`/`n9_line3d`, both chips): CP1-CP24 floats per vertex X, Y, Z,
  W (1/w, as D3D's RHW: u*W, v*W and W interpolate linearly), ARGB, FRGB specular (F the vertex fog factor), U, V;
  3D_TRIG (or XY1) with TRIAN_3D 09h / LINE_3D 08h; edge functions with the top-left rule, SSC pixel centre (3D_CNTRL
  21), RSC texel centre (26), backface cull (23/22), rectangle mode (28), Gouraud (24) else vertex 0's colour, SOLID the
  FORE colour, specular add (25), fog / texture composite (27) towards FOG_COL, Z 16/24 bit at ZORG/ZPTCH with ZOP/YON/
  HITH compares, ZS scaling (30), read-only Z (1), 3D colour key range on the nearest texel (15/14, KEY_3D_LO/HI),
  ACNTRL blending (SRC/DST factors, SRE/DRE constant alphas), alpha test, alpha select/modulate/decal, GLBLENDC texture
  blend, ROP and plane mask, destination 332/1555/8888/565 by BUF_CTRL DSIZE; textures (TEX_CNTRL): every TSIZE format
  (palettized from TPAL_ORG, OpenGL alpha/luminance/intensity), UVS scaling (31), perspective (6), bilinear or nearest
  (2/4; Series 3: bit 4 for both, mirror 10/11, MMN 15:13, TSIZE 28:24), wrap/clamp/border (8/9/7), mipmaps (LOD0_ORG at
  D0h on the T2R4, 104h on the T2R; the LOD by the larger derivative; MLM two-pass linear mipmap by composite weight),
  TPTCH halved per level (the T2R driver leaves TPTCH 0: rows then packed at the level's width, 16-byte aligned); 16-bit
  texel expansion through tables. The FP colour registers 130h-15Ch write a vertex's channel (0-1 taken as 0-255,
  unverified). Memory windows: MWx_CTRL CSC_EN (20) converts YUV 4:2:2 (Y0 U Y1 V; 23 4:4:4; 22 full-range YUV, else
  YCbCr) to PSIZE 16 (MD16 565/555) or 32 bpp, the address scaled by the output size -- the T2R4's Media Player AVI path
  (ctrl 08120000h); its HDF swap is ignored there (colours come out right). INTP/GINTP with vblank, PCI
  INTA. Third stage: MWx_CTRL bit 8 (BSY) reads 1 on the T2R, 0 on the T2R4 -- the T2R's REV3DD32.DLL (not
  REV3D.VXD) spins on `test [regs+2000h],100h` until it is set before each MW0_CTRL write that starts or ends a YUV
  surface (the second stage's "hang at E93FF000" was this loop; the T2R4's SHD32.DLL never polls), so Media Player
  plays AVI and MPEG on the T2R. The T2R's DAC is an RGB526 (`ibm_rgb526_ramdac_device`: the RGB528 code with
  revision C0h, ID 02h, X.Org IBM.c's values; the T2R4 keeps the RGB528). Series 3 3D differences (REV3DD32 at B00CD130): no TPTCH -- the texture pitch is SPTCH (40h), loaded beside LOD0_ORG, and
  every LOD has that pitch (the driver lays a mipmap chain out in 2D: LOD1 right of LOD0, LOD2 under LOD1...; the T2R4
  halves TPTCH per level); 3D_CTRL 17:16 DOP dither (0 off, 2x2, 4x4, 8x8; the Series 4's bit 17 ABS does not exist
  there -- taken as ABS it inverted every alpha-tested texel), 21 reserved (no SSC), 26 AMSK alpha fog (not RSC),
  15:14 keying (01 inclusive, 10 exclusive). Both chips: ordered dither (the Bayer 2x2/4x4/8x8 corners) before
  332/1555/565 stores; the fill rule is top-left like the bounding box (it took the bottom-right edges: a 1-pixel grid
  between adjacent quads in 3DMark 99's polygon tests); an infinite LOD derivative no longer indexes LOD INT_MIN (a
  crash in 3DMark 99's race); cheaper software 3D with the same arithmetic (edge constants per row, planes only when
  used, key texel only with keying, direct 16-bit bilinear fetch). 3DMark 99 Max runs on the T2R (race, first person,
  CPU, texture filtering, polygon and image tests; ~40% of real time in the race, 3D ~40% of host time); on the
  4 MB T2R its fill-rate and texture-rendering tests draw black (800x600x16 with three buffers and Z leaves no room
  for their textures and REV3DD32 then draws untextured: TEX_CNTRL 0); with 8 MB they draw (rig now 8 MB). On the
  T2R4 3DMark 99 exits silently when the benchmark starts (mode set to 16 bpp and back, no 3D drawn: open; fourth
  stage, traced with debug_cmd bps in SHD32.DLL: the flip chain, the 16-bit Z buffer and the D3D context are all
  created without error -- ContextCreate B00B7860 returns at B00B7B49 -- and then no further HAL call comes, no C++
  exception is raised, no unhandled-exception filter runs; the context goes at DLL detach). Fifth stage
  (2026-11-28): only with triple buffering -- with Frame Buffer "Double" 3DMark 99 runs on the T2R4 (race and first
  person drawn right); triple stays open. Banked VESA (4F05h) works on both chips from DOS (VBET.COM 101/111):
  both BIOSes spin on MW1_CTRL bit 8 read through I/O 40h (T2R C000:072F, T2R4 C000:0748) before each window
  move, so that I/O read goes through `n9_w_read()` and bit 8 reads 1 on the T2R4 too (it read 0: every banked
  mode hung black). The T2R BIOS leaves DAC entries 40h-FFh black after a VESA 8 bpp mode set (VBET's 101 shows
  only its first 64 colours; not checked against a real card). Tomb Raider II runs Direct3D on both chips (title,
  demo; the fourth stage's T2R4 "hang" was a debug_cmd spin breakpoint left armed on RaiseException); Turok 1.0's
  Direct3D faults in its own VIDEO_D3D.DLL (1000AD47, a null table) identically on both chips (the game, run from
  the CD copy, not the card). Sixth stage (2026-11-28): with triple buffering the HAL sees CreateSurface (flip
  chain, Z) and ContextCreate, then only DestroySurface at process detach -- no Flip, Lock, Blt, GetFlipStatus,
  GetBltStatus, WaitForVerticalBlank or GetScanLine call comes; 3DMark's "Texture Memory Available 13956 KB" is
  DirectDraw's free memory with the 800x600x32 desktop allocated (15831 - 1875 KB), not an over-report. Seventh
  stage: followed through 3DMark's own DLLs (e2mfc.dll at its 10000000h base, e2_d3d_driver_mfc.dll and grphmfc.dll
  relocated -- 01570000h / 00540000h in that run; breakpoints on return addresses taken from the stack while the CPU
  was parked at ContextCreate): the D3D device, viewport and the rest of P_D3D::setFullscreenMode all succeed and
  return to e2mfc (1003001D); the next call, P_D3D::DRV_setGamma -> G_DisplayDriver::setGamma(1.0) (grphmfc
  +3360h), builds a ramp and calls IDirectDrawGammaControl::SetGammaRamp on the primary (DDRAW.DLL BAAFCF60), which
  never returns -- ring-0 and 16-bit work (SH.DRV segments among it) follows and the process is gone, through none
  of KERNEL32's ExitProcess/termination entry points. The T2R's REV3D.DRV takes the same DDIGAMMARAMP path and
  works; SH.DRV's gamma escape is where to look next. Eighth stage (2026-11-28, branch `n9-gamma`; report
  `Reports\Number Nine T2R4 gamma ramp 2026-11-28.md`): closed as a driver bug, not emulation. SH.DRV 2.14's
  DDIGAMMARAMP (ordinal 32, segment 5 offset 064Eh, selector 034F in this rig) with a 565 mode ([7196h] = 1)
  loads 64 palette entries in a loop that steps the red/blue index by 8 entries (DI += 10h) for all 64 passes, so
  it reads the blue table at ES:[DI+400h] up to offset 7F1h of the 600h-byte ramp (REV3D.DRV loads 256 entries,
  DI += 2, in bounds). The ramp is DirectDraw's copy in its shared heap: with triple buffering at 82BC3910h, ending
  at 82BC3F10h before an uncommitted page, so pass 48 (DI = 2F0h) page-faults at 82BC4000h and Windows removes the
  process (the seventh stage's "never returns"); with double buffering one surface fewer puts it at 82BC2788h and
  the overread ends at 82BC2F7Ah inside committed memory. Checked: GDI's first two calls (get) return; the set
  call's loop logs DI 0..2E0h and never reaches 0794h/080Eh. Patching that one read in memory to ES:[SI+400h]
  (byte 85h -> 84h at segment 5 0783h, file offset 24C63h) let 3DMark 99 run triple-buffered (race 35.4 fps, first
  person); double buffering runs unpatched. The SH.DRV code and DirectDraw's heap layout decide it, so a real T2R4
  with the same software would fault the same; nothing changed in the emulator. Workaround: Frame Buffer "Double".
  The 565 gamma load sets DAC 0Ch to 06h (indirect, sparse) while loading entries 0-63 contiguously -- not
  looked into.
  The DLP's DMA instruction (IW[25:24] = 01, SRC, DST, the DMA_CMD word) was run directly
  from a list in the frame buffer through automation (`n9dt.py dlpdma`, DOS, T2R4): 512 and 4096 bytes copied from
  system memory, DL_CNTRL reading idle (bit 31, bit 10) afterwards.
  Windows 2000's inbox drivers (n9i3d/n9i3disp 5.01.103, t2r4mini/t2r4disp 5.01.104) pass DxDiag's DirectDraw tests
  on both chips at 1024x768x16; they have no Direct3D ("Not Available"). The T2R shows "IBM RGB526 SGRAM" there now.
  Display stage and 3D extras (sixth stage, no driver seen using them; checked by direct
  register writes through automation on the T2R4 in DOS, `n9dt.py` in the session scratchpad): CRT_1CON INL
  (bit 3) doubles the frame's lines (the vertical registers count field lines, CRT_VAC "Vertical Field Active";
  shown progressively); CRT_1CON SM (bit 30) + DB_ADR2 (RBASE_G 60h) line sequential stereo (output lines
  alternate DB_ADR / DB_ADR2, row displine/2; `n9_render_ext()` wraps the renderer); CRT_ZOOM HSFT (19:16)
  shifts the horizontal parameters right and shows each fetched pixel 2/4/8/16 wide; TRIAN_3D/LINE_3D with CMD
  PATRN APAT take an 8x8/32x32 pattern at SORG locked to the screen -- with STYLE STPL a 1 bpp screen door (0 bits
  leave the destination with TRNSP, else BACK), otherwise a colour tile replacing the shaded colour (the 2D
  engine's layout). TEX_CNTRL 30 "Texture Cache Tile Mode" only arranges the texture cache: nothing to draw
  differently; VQ textures and what the T2R's DMA block (D0h-E0h) does are not known.
  Fourth stage (2026-11-28; report `Reports\Number Nine Revolution 3D and IV - fourth stage 2026-11-27.md`): the
  T2R's BAR3 (1Ch, XYW_AD[B], "reserved") is a sized 4 MB memory BAR that decodes nothing (4-32 MB by CJ[7:6]) -- NT's VideoPortGetAccessRanges packs the BARs it finds and n9i3d.sys maps ranges 4
  and 5 as registers and I/O; T2R subsystem ID bit 4 = SGRAM (n9i3d.sys 5.01 names the DAC "IBM RGB526 SGRAM" with
  it, "WRAM" without; set unless the WRAM BIOS is chosen; inferred). T2R4 PCI bus master status write (PCI_BMWA
  E0h / PCI_BMTM E4h in RBASE_I): on an unmasked edge (mask bit 0; reset all masked) of a status bit
  the status dword with bit 31 is written to BMWA through `dma_bm_write`, with PCI command bit 2; engine commands
  are DEB/MCB/PRV/RPB busy pulses, list runs DLPB, host DMA the DMA-idle bit, VBLANK from vblank start and a
  line callback; the mask table's bit order taken from its names. No Number Nine driver programs it. The 3D state
  log shows CMD STYLE/PATRN (no 3D stipple or area pattern seen from any driver yet).
  Software 3D keeps its exact per-pixel rounding (owner, 2026-11-27): no incremental span interpolation or other
  change of the arithmetic, even for speed; speed work only if bit-exact.
  Debug: `BEIGE_N9_TEXDUMP=<dir>` writes each new texture's LOD0 (PPM + alpha PGM), `BEIGE_N9_LOG=1` logs each new
  texture set-up and 3D state and the DAC's indexed writes with CS:EIP, debug_cmd `dev log <n>` sets the log level
  while running, `dev dac` dumps the RAMDAC, palette and display state. Not done: the T2R's PCI DMA (no Win9x
  driver code uses it), area patterns and stipple in 3D, VQ/tiled texture cache, interlace, stereo (DB_ADR2),
  zoom, the virtual buffer. NT4: the `n9i3d.sys`/`t2r4mini.sys` that sat in `WinNT\Revolution*_nt4` are Windows 2000
  miniports (subsystem 5.0, a 50h-byte VIDEO_HW_INITIALIZATION_DATA passed once, which NT4's videoprt refuses: NT
  kept vga.sys), now in `Drivers\...\Win2000\` and on `Driver ISOs\Number Nine Revolution 3D and IV Win2000 drivers
  (n9i3d 5.01.104, t2r4mini 5.01.105.01).iso`; Number Nine's NT4 drivers (`410338.exe` 4.103.38, `04062027.exe`
  04.062.027) are on `Driver ISOs\Number Nine Revolution 3D and IV WinNT4 drivers (4.103.38, 04.062.027).iso` and
  run on NT4 (rig `Work-Rigs\n9\n9-nt4`, P6BAP): the T2R at 640x480x8 and 800x600x16 (test bitmap right), the T2R4
  PCI at 640x400x8 and 800x600x16. Windows 2000's own inbox driver ("Number Nine Visual Technologies Revolution
  3D" / "... Revolution 4") runs both at 1024x768x16 (rig `Work-Rigs\n9\n9-w2k`). Verified (rig
  `Work-Rigs\n9\n9-w98`, until 2026-11-27 `Work-Rigs\n9-revolution\n9rev-w98`, AX6BC, Win98 SE, drivers on
  `Driver ISOs\Number Nine Revolution 3D and IV Win9x drivers (...).iso`): both POST with their sign-on, VGA text and
  graphics, VESA 101h/105h/111h/112h/114h with the LFB from DOS, Win98's REV3D 06.061.201 at 640x480x8 and
  800x600x16/32, REV4 2.14 at 800x600x32 and 800x600x8; second stage (DirectX 9.0c's DxDiag): DirectDraw tests on the T2R4
  (windowed, full-screen flipping), Direct3D 7 test on both (textured cube, flips at vblank), Media Player AVI on the
  T2R4 (YUV memory window), the tray clock right, the T2R4 PCI card and the T2R WRAM BIOS to the desktop. `BEIGE_N9_LOG=1` (2: every drawing command and register write) logs.
  The 3D engine on the host GPU (2026-12-04, branch `vk-i128`; report `Reports\Vulkan ports\i128.md`): the 3D engine
  lives in `vid_n9_i128_3d.c` (`vid_n9_i128_3d.h`), working on a context (`n9_3d_ctx_t`: registers, frame buffer,
  dirty pages), not the card; `n9_3d_init()` takes every register a pixel needs into the state, and TRIAN_3D is split
  into `n9_tri_setup()` / `n9_tri_span()` / `n9_tri_row()` with the old expressions. Option "Draw 3D on the host GPU
  (Vulkan)" (`gpu_raster`, the T2R and T2R4 configs, off; `N9_GPU=1` forces it): TRIAN_3D sets up on the CPU and records each
  row's span in a batch; a flush shades it on the GPU (`vid_n9_i128_gpu.comp`: a workgroup per row and 64 pixels, each
  invocation walking its row's spans in order; `scripts/regen-n9-gpu-spv.sh` makes `n9_i128_gpu_spv.h`), the LOD from
  a table of the host's `log2f` built at open. The batch keeps ranges (colour, Z, each texture level; ranges of one
  buffer are joined until none meet); a triangle meeting them otherwise (another pitch or origin, a texture drawn into)
  flushes first, and what the GPU cannot take (area pattern/stipple, past VRAM, misaligned, rows wider than the pitch,
  colour meeting its own Z or texture) is drawn at once on the CPU, its reason logged once. Every other frame-buffer
  access calls `n9_touch()` first (MW reads/writes, CSC, DLP, host DMA; 2D commands, VGA ports and memory, reset do
  a whole flush); a batch is submitted at vblank and left in flight, one at most. `N9_3D_VERIFY=1` shades every batch
  on the CPU too and logs any byte that differs. The Vulkan plumbing is the I128's own, `vid_n9_i128_vk.c` (a
  renamed copy of `nv_gpu_vk.c`: `n9_vk_*`, environment `N9_VK_NO_IMPORT`/`N9_VK_SLOTS`/`N9_VK_TELEMETRY`), so a change
  to either needs no test of the other. Test `tests/video/n9_i128_3d_gpu_test.c` (N9.Gpu3D): random TRIAN_3D states
  on both Series, a CPU context against a batching GPU context, byte for byte. Verified: 3DMark 99 Max under Win98 SE
  on the Revolution 3D (REV3D driver, 800x600x16, Z16, triple buffer) with the option and `N9_3D_VERIFY=1`: 20,004
  batches, all on the GPU, 21.96 M triangles, 0 differed.
  2026-12-27 (branch `t2r-pr10505`, report `Reports\86Box and upstream\Number Nine Revolution 3D - 86Box PR 10505 compared
  2026-12-27.md`): Series 3 (`N9_T2R`) only, rules 86Box PR 10505 measured on an 8 MB PCI card (its author's claim, not
  checked on a card here); where they disagree with the text above, these hold. INT_VCNT; YUV windows: the window's swap,
  then U Y V Y, the card's tables, never stretched; a stipple in video memory starts at XY0's x in pixels, area patterns
  too, and applies before SOLID; 2D blending (ACNTRL bit 10); FLOW bit 2 / INTP bit 1 after a clipped command; TEX_CTRL
  bit 11 flips every copy left-right (`mirror_u = 2`), bit 10 nothing, bit 3 the 50/50 second
  trilinear pass (`fade`); 3D_CTRL bit 26 set = alpha not fogged; 32-bit Z at 32 bpp without 3D_CTRL bit 2 (drawn on the
  CPU, `N9FB_Z32`; Number Nine's driver always sets the bit); line patterns in LINE_3D. Lines (`n9_s3_line()`): a tie
  steps across when drawing right; ELINE has its own terms (XY2/XY3) and its tie goes by the major axis (right or down) --
  not the PR's rule: Windows 2000's driver draws its lines with it, and only so do steep lines get the pixels GDI asks for
  (Mystify replayed from the log against video memory: 0 pixels off). Its picture rules are the option
  `authentic` ("Authentic rendering (as on a real card)", off; same day, branch `t2r-authentic`): `n9_auth_*` in
  `vid_n9_i128_3d.c`, `auth_*` in the kernel, in integers modulo 2^32 so both give the same bytes; exact spans. At 16 bpp a
  colour used as a blend factor is not scaled, so multiplied passes are almost black (3DMark 99's walls and sky; a real
  card's Half-Life shot shows it): not a bug. Fog takes alpha along at 32 bpp only -- not the PR's rule: a real card's Turok
  keeps its cut-outs' holes at 16 bpp. The dither matches real-card shots. Its command times are the option `timing`
  ("Drawing speed of a real card", off; same day, branch `t2r-timing`): everything is still drawn at once, only the status
  registers show the engine busy (FLOW, BUSY, DL_ADR 30, DL_CNTRL's STOP bits) until `busy_until`, and only to the processor
  (`n9_de_read_cpu()`): `n9_de_write()` merges partial writes with `n9_de_read()`, where a cleared STOP bit would start a list.
  DD_INT still comes at once; host transfers and 3D lines take no time (not measured).
  Imagine 128 (2026-12-04, branch `n9-imagine128`; report `Reports\Number Nine Imagine 128
  2026-12-04.md`): the same file, `N9_I128` and `N9_I128_2` beside the T2R/T2R4, sharing their engine, windows and
  register blocks. Series 1 (`n9_imagine128`, 105D:2309, 4/8 MB, BIOS 1.02.04): its VGA is a CL-GD5424 on the board
  (512 KB; the VESA list VESATEST shows matches a real card's report exactly), `vid_cl54xx.c`'s companion
  (`gd5424_companion_add()`: no BIOS or ports of its own; the n9 card decodes 3B0h-3DFh and keeps 3C6h-3C9h for the
  DAC), and a TI TVP3025 (`vid_ramdac_tvp3020.c`; XFree86's i128: one bank -> TVP3025) at RBASE_G +00h-1Ch and, with
  SOFT_SW bit 6 as RS2, at 3C6h-3C9h (inferred from the BIOS); its VGA pass-through decides which picture shows.
  Series 2 (`n9_imagine128_2`, 105D:2339, 4/8 MB, BIOS 3.02.01; the copy under `video\cirruslogic\` is not used):
  the T2R's internal VGA and an IBM RGB526 (RGB528 at 8 MB, XFree86's rule). ID straps, as Number Nine's drivers and
  BIOS read them: 2 MB, doubled by bit 15 and again by bit 10 (4 MB = bit 15 alone); Series 1 revision 0, Series 2
  revision 1; subsystem 0, the Series 2 at 8 MB 000Ah (inferred: the NT4 miniport takes 0Ah/0Bh for an RGB528, below). Inferred, both series: the register blocks and memory windows decode whatever
  CONFIG1's enables say (the Series 2 BIOS clears bits 8-12/16/17/20 at every VGA mode set, and I2.DRV sets mode 3
  through INT 10h and goes on using them) -- but a window at the top of the address space (BAR sizing) stays
  undecoded. Series 2 only (inferred): the RGB526's PORT SEL (71h bit 0) picks the picture, VGA_CTRL staying EFh
  after the driver's INT 10h; a packed stipple source takes XY0's x in pixels of the buffer's depth (byte x * bpp;
  I2.DRV's glyph cache). Verified: both POST, DOS text and VGA modes, VESA modes from VESATEST and banked
  8/16/32 bpp patterns; Windows 95 with Number Nine's 2.09 package (`Drivers\Video\Number Nine\Imagine 128\Win95`;
  I128.DRV/I2.DRV with their mini-VDDs) at 1024x768 in 8, 16 and 32 bpp on both, drawing through the engine; the
  inbox Windows 95 I128 driver at 1024x768x16 on the Series 1. Rigs `Work-Rigs\n9\n9-i128-dos`, `n9-i128-w95`,
  `n9-i128s2-w95`. Second stage (2026-12-05, branch `n9-i128-stage2`): the Series 2 board with a CL-GD5424 VGA,
  "#9 I2 EXTVGA BIOS 3.01.03" (`n9_imagine128_2x`, "Number Nine Imagine 128 Series 2 (CL-GD5424 VGA)", same 105D:2339,
  `N9_EXTVGA` beside `N9_I128_2`): the Series 2 straps, engine and RGB526 with the Series 1's companion GD5424
  (512 KB, inferred); 3B0h-3DFh to the GD5424 but 3C6h-3C9h, the RGB526's VGA palette ports (RS2 low), whose writes
  also reach the GD5424's svga; the picture is the RGB526's PORT SEL alone (inferred). Its BIOS is Cirrus's GD54xx
  BIOS (VBE 1.02 from the GD5424, the Series 1's mode list) with Number Nine's code at C000:4AAF-4F26: at POST it finds
  the card through INT 1Ah, writes CONFIG2 byte 2 = 53h and VGA_CTRL = 8Ah once (C000:4BF9), clears PORT SEL and
  sets up the RGB526 (4B6A: 03h bit 7, 02h bit 0, PLL 20h-23h, 10h, 08h, 15h/16h); VBE 4F10h (DPMS) goes through
  RGB526 71h bit 4 and 03h. Its per-mode VGA_CTRL bits 9:8 routine (C000:4CC7: 300h modes 0-6, 200h mode 7, 100h
  above -- the GR06 memory map) is never called. Inferred too, both series: a register block or memory window in
  the first megabyte follows its CONFIG1 enable (the Series 2 BIOS puts RBASE_G at A0000h for a moment at each mode
  set with EG, and window 1 at A0000h with EW1 in banked modes; decoded regardless, window 1 hid the global block
  and a second VESA mode kept the first's timings). The Series 2 BIOS's VESA modes do not reload the DAC (a native
  8 bpp mode keeps the palette there was: after POST entries 40h-FFh are black; the BIOS's doing). Verified on the
  3.01.03 board: POST, DOS, VESATEST, banked 101h-104h, 10Fh, 12h, 13h, 132-column text (pixel-identical to the
  Series 1), Number Nine's 2.09 Windows 95 driver at 1024x768x8/16/32 with full-screen DOS boxes.
  Windows 3.1 and NT drivers (2026-12-05, same branch; `Driver ISOs\Number Nine Imagine 128 and Series 2 Win3x and
  WinNT drivers.iso`). Fixes: colour area patterns are 8x8 tiles at XY0, row n at line sy + n of the source pitch
  (I128.DRV 2.32's brush cache; inferred); the RGB526's Misc Control 1 VRAM SIZE is bit 0 alone, bit 1 reserved (the
  NT 3.5 driver 2.01.01 writes 03h and programs a 64-bit CRT; only the RGB528's 11 is 128 bits); the 8 MB Series 2
  reports subsystem 000Ah, which Number Nine's NT4 miniport (N9I128V2.SYS 4.102.30, `I128_dac_type`: PCI 2Eh = 0Ah/0Bh
  an RGB528, else an RGB526) needs to program the RGB528's 128-bit port (with 0 the picture came out twice, 2048
  wide; the value inferred). Verified: Windows 3.1 (`Work-Rigs\n9\n9-i128-w31`) with I128 2.32 on the Series 1 at
  every depth, I2 3.404 on the Series 2 at every depth with DOS boxes and on the 3.01.03 board at 8 and 32 bpp (2.32
  refuses the Series 2: it predates its ID); NT 3.51 (`n9-i128-nt351`) with 128N3115 on the Series 1 (1024x768x8,
  16 bpp desktop, test bitmaps at 16/32 bpp, full-screen console and back) and I2NT201 2.01.01 on the Series 2 and
  the 3.01.03 board (desktop 1024x768x8, test bitmaps at 8/16/32 bpp, full-screen console and back); NT4
  (`n9-i128-nt4`, from Source Images' NT4 Workstation) with I2N4230 (IMAGINE2.INF, via a folder floppy) on the
  Series 2 at 4 MB (test bitmaps 1024x768 at 8/16/32 bpp, live switch to 16 bpp, full-screen console), 8 MB ("IBM
  RGB528, 8 MB", 1600x1200x32 test bitmap, console) and the 3.01.03 board (desktop, console). Guest-side: I2NT201
  2.01.01's `I128_dac_type` always returns 0 and its modes stop at 4 MB's, so on the 8 MB board (RGB528) it still
  shows the picture twice -- it predates that board. Guest-side too (traced 2026-12-05, branch
  `n9-i128-dosbox`): on the 3.01.03 board under Windows 3.1 (I2 3.404) a full-screen DOS box exits Windows with
  32 MB of RAM and works with 64 MB. It dies on the way in, not on the return. VDDI128.386 calls a per-board hook
  through its table (`call [edi+10h]`, file offset 1835h; also at 21E1h), and only on this board does that hook
  run (the routine that hands the picture to the GD5424: RGB526 PORT SEL off, CONFIG1, VGA_CTRL, 3C2h = 67h). It
  passes its delay counts in BX (`mov bx,953h` / `mov bx,4AAh`, then `shl bx,1`) and never saves EBX, which
  holds the VM handle. The caller then reads `[ebx+4]` (CB_High_Linear) from (handle & FFFF0000h) | 0954h. That
  is random RAM, so the outcome depends on what happens to be there. At 32 MB it holds FF000000h: the VDD
  faults at FF000460h, its fault handler writes through a null pointer (linear 70h), and VMM gives up. At 64 MB
  it holds FFFFFFFFh: the VDD reads the current VM's BIOS data area, harmlessly. Patching the guest's call site
  in memory to `push ebx / call [edi+10h] / pop ebx` makes the 32 MB DOS box and its return work. No emulation
  change; the rig stays at 64 MB. NT setup from the ISO fails on the ISO9660 names
  (no Joliet: `#9I128V2.35` becomes `_9I128.35`): mount the driver folder as a floppy (`fdd load 0 wp://<folder>`).
- **NVIDIA NV1 / SGS-Thomson STG2000** (2026-11-24, first stage; `src/video/nv/nv1/nv1_core.c`, standalone, not the
  NV3/NV4 framework; report `Reports\NV1 first stage 2026-11-24.md`): "NVIDIA NV1 (Diamond Edge 3D
  3400)" (`nv1`, 10DEh, 2/4 MB VRAM) and "SGS-Thomson STG2000 (Diamond Edge 3D 2200)" (`stg2000`, 104Ah, 1/2 MB),
  BIOSes `video/nvidia/nv1/Diamond Edge 3D 3000|2000 ... 1.00.bin`. Sources in `Info\Specs\Video\NVIDIA\NV1 (STG2000)`
  (STG2000 datasheets -- the 102-page early edition, VL-Bus and Sound Blaster emulation, also as `stg2000.pdf`; rev C
  preliminary; Sep 1996, as text in `stg2000_sep96.pdf` and as a scan -- XFree86 3.3.6's nv1ref.h/nv1driver.c, envytools). Two PCI functions (datasheet A): 0 the VGA
  (device 0008h, class 030000h, no BARs), 1 the NV engine (0009h, class 048000h, BAR0 32 MB: registers to FFFFFFh, VRAM
  from 1000000h); one ROM BAR (4 MB aligned) for both. The VGA is Beige's VGA core (on the chip it is emulated: PRM's
  access log, TRACE 6C1F00h bit 0, is replayed by the BIOS's INT 1Ch handler into PFB/PDAC); `nv1_native()` shows PFB's
  native scan-out only while TRACE and PRM CONFIG_0's TEXT bit are clear. The VGA function's legacy decode ignores its
  command register (the P/I-P54TP4XE's Award BIOS writes 0 there; every datasheet edition says IO_SPACE gates it).
  PSTRAPS (608000h) holds the datasheet's power-on strap byte MD[4:0] (section 7: 04h NV1, 07h STG2000; placement inferred). The BIOS's real-mode window: B0000h-B1FFFh = PRM's
  first 8 KB, B1E40h selects an 8 KB NV page shown at B2000h, live only between "GoNV" and "NoNV" dword writes to B1E04h
  (else VGA memory); the BIOS sizes VRAM through PFB BOOT_0 and FB dword banks (`nv1_fb_present()`). PDAC is the
  STG1732/1764 (palette through the VGA core's, 6/8-bit by RGB_PAL_CTRL and PRM CONFIG_0 bit 4; VPLL = N / (M * P) x
  12.096 MHz), RAMIN at the end of VRAM in reversed dwords. Interrupts: each engine's INTR (write 1 to clear) and
  INTR_EN at +40h (PAUDIO, PDMA, PFIFO, PGRAPH and its INVALID, PRM, PTIMER) gather into PMC INTR_0 and INTA as PMC 140h
  enables; PGRAPH's VBLANK (bit 8, set every vblank) goes to PMC line 24 (envytools). PTIMER counts nanoseconds
  (TIME_LOW/HIGH 101400h/101404h, ALARM 101410h raises INTR bit 0). The engine is `nv1_engine.c` (2026-11-24, third
  stage): PFIFO -- USER writes into a 32-entry CACHE1 whose PUT/GET are a Gray code that is also the entry index
  (3300h + 8 x code, as NVRM reads them), CACHE0 for NVRM's own methods, RAMHT by XFree86's hash (row = handle bytes
  XORed ^ channel, 2 << PRAM size columns of {handle, context}), RAMRO with envytools' reasons, RAMFC; a hash miss or a
  software object (context device bits 22:16 not a PGRAPH class 41h-5Eh) stops the puller with CACHE_ERROR and the
  subchannel in PULL1 for NVRM. PGRAPH -- object options (CTX bits 15:0: operation, chroma, plane, clip, notify-valid,
  colour format/buffer, alpha, bitmap order, subcontext) per envytools; a new object of another channel (or with
  CHID_VALID clear) traps CONTEXT_SWITCH and puts the new object and channel in CTX_SWITCH (NVRM reads it there to
  know what to load; inferred); ACCESS's write gates; the 2D classes and ITM through DMA objects (FLAGS, LIMIT, 4 KB
  page entries; instance = RAMIN address >> 4), NOTIFY written after the next operation through NOTIFY's instance
  (bit 16 pending); the per-pixel stage is envytools' nvhw model ported. XY logic simplified (relative to CANVAS_MIN,
  canvas and user clip). The VGA function's command register reads I/O and memory as enabled (with
  them clear Windows 95 marks the display "disabled in the hardware", Code 29). Verified (rig `Work-Rigs\nv1\nv1-w95`,
  P/I-P54TP4XE, the true Windows 95 disk `Source Images\Windows 95\Alternative\Windows 95 Hard Disk.vhd` -- the Source
  Images' old `vhd01.vhd` is a Windows 95 OSR2.1 pre-release (4.03.1132), not used for tests; US layout; logon password unknown, Cancel logs on): the
  Edge 3D sign-on with "4 MB VRAM Installed", DOS text, Windows 95's VGA desktop; Diamond's driver (Edge 3D CD 1.0
  `DRIVERS\WIN95`, display INF only: NV1MM.INF needs the 6 MB MIDI bank) installs through New Hardware Found > "Driver
  from disk"; at 256 colours NVRM.VXD starts (reads its register table from the ROM at PROM+1950h, turns PRM's VGA
  emulation off, services the vblank and timer interrupts) and NVDISP.DRV runs the Windows 95 desktop at 640x480x8
  drawn by the emulated engine (BITMAP text, IFC images, RECT, BLIT, ROP/PATTERN/CLIP), and Windows shuts down cleanly
  back to VGA. PGRAPH must trap INVALID_METHOD for the methods a class does not do in hardware (below 300h but NOTIFY):
  NVRM does them in software, among them the patch connections (SetImageOutput 200h); dropped, NVRM's patch check
  (C0061120h -> C0060BAFh -> C00615CDh in NVRM.VXD) failed and it kept every drawing object in software (black screen).
  IFC/BITMAP data comes in vertical stripes SIZE_IN wide (inferred from NVDISP's 11-wide glyphs with SIZE_IN 8).
  640x480, 800x600 and 1024x768 work at 8, 16 and 32 bpp. NVDISP draws desktop icons with TEXLIN (class 0Dh): texels
  pushed T-first over 2^S_LOG2 x 2^T_LOG2 cells, each filling its cell of the quad (bilinear; TEXQUAD's 9-point patch
  form is a guess). The BETA texture classes interpolate their VTX_BETA (1.15, two per word) over the quad as each
  texel's blend factor (BLEND_PS_B draws Virtua Fighter Remix's fighters; without it they are black). TEXLIN/TEXQUAD
  COLOR words carry two A1R5G5B5 (or four Y8) texels, as IFC. TRI has TRIMESH (a strip), TRIANGLE32, TRIMESH32,
  CTRIANGLE, CTRIMESH. 32 bpp scan-out is D1X1R10G10B10, and ITM converts framebuffer pixels to the object's colour
  format (NVDISP saves screen areas by ITM and restores them by an A8R8G8B8 IFC; inferred). PMC_BOOT_0 revision is
  03h (B03): Diamond's 4.02.101 NVRM.VXD accepts only 2-4 and deadlocks at boot on anything else; the 1.00 one takes
  1-3. Tested with the 4.02.101 driver (Edge 3D CD 2.00): Virtua Fighter Remix and Panzer Dragoon run on the native
  3D classes, NASCAR Racing stops at joystick calibration (no NV1 game port); DirectX 2 DirectDraw works (DDCAPS,
  FoxBear at 60 fps on hardware BLIT/CHROMA/RECT, STRETCH, whose 3x3 Blt stretches through TEXLIN). The NV1 adds a
  game port at I/O 201h (gameport_201_device; PRMIO 201h and PDAC GAME_PORT 60901Ch forwarded). Diamond's NVJOY.VXD
  ("NVidia Digital Gameport") reads the stick through NVRM from the DAC's indexed registers instead: 3Eh a port-201h
  style byte, 3Fh status, 40h-4Fh eight 16-bit axis counts, re-armed through 30Bh (NVRM C00594F3h, C0058A97h); they
  come from gameport_snapshot() (counts in us of the one-shot; absent channels FFFFh), and NASCAR calibrates 24/578/1133
  through it. PAUDIO 300500h/10h/20h/30h is the AD1848-class codec (index, data, status, PIO; datasheet section 6),
  modelled enough for Diamond's probe (I12 ID 8Ah, MODE2, I25); the driver runs it in PIO mode, so the STG2000 audio
  engine feeds samples (`nv1_audio.c`, below). Diamond's multimedia driver (NV1MM.INF, PCI function 1)
  installs and works with the codec answering; with all-zero codec reads it fails its probe and Windows flags it
  FAILEDINSTALL (Code 28) for good. NVRM double-buffers when VRAM allows (DOUBLE_BUFFER, START flipped 0/half at vblank);
  when a client starts using both buffers it copies buffer 0 into buffer 1 through the direct class window UBLIT
  (BAR0 500000h; C0054D09h). BAR0 410000h-5EFFFFh are those per-class windows (envytools UBETA..UTEXQUADBETA): offset 0
  loads the object, methods from 300h run at once (nv1_pgraph_direct); dropping them made NASCAR flicker outside its
  window. Digital game port buttons (DAC 3Eh) are active-high. TEXQUAD control points are S-fastest (t*3+s), as
  NASCAR's 3D track shows. IFM (13h) is the reverse of ITM;
  nothing tested uses it yet. The Windows driver uses the DAC's 32x32 hardware cursor (nv1_cursor_draw: CTRL_A 20h
  type 1 three-colour, 2 Windows, 3 X; X/Y 22h-25h signed top-left; colours 50h/54h/58h; planes 100h/180h, bit 0
  leftmost, value plane1<<1|plane0): without it there is no mouse pointer. Automation `joy <n> <x> <y> <buttons> [<z> [<pov>]]` drives a game-port joystick without a host one. The two Sega Saturn ports (`nv1_saturn.c`, options `saturn_a/_b` device and `saturn_a_joy/_b_joy` the emulated joystick feeding it) are DAC registers 300h/302h (data: TH 40h, TR 20h out; TL 10h, D3-D0 in) that NVRM bit-bangs: it tells devices apart by the Saturn ID (D3|D2, D1|D0 with TH high, then TH low/TR high: Bh the Control Pad, read in TH/TR mode; 5 a handshake device), then reads the type nibble on the first TR edge and the size, which it takes as the byte pairs to read -- so the IDs are the Saturn's own, 13h Arcade Racer, 15h Mission Stick, 16h 3D Control Pad (Ymir's 1,5 for the Racer would be wrong here). Windows button n is host button n (A B C X Y Z R L Start, NVSGAPD1's order: its code maps NVRM's bits 20h 40h 80h 100h 200h 400h 800h 1000h 1 to Windows buttons 1-9; all nine checked on both pads in NVRM's player records). All four verified in Win95's joy.cpl through NVIDIA's minidrivers (Gamepad, Mission Stick with throttle, Arcade Racer 1- and 2-axis -- the latter's Y is the gear paddles, Up/Down); the 3D pad in analog mode works as a Mission Stick, the Gamepad driver calls it not connected (likely because NVRM tags a handshake device 600h in its status word, a pad 500h; unchecked). A port may hold a multi-tap instead (device Multi-tap, `saturn_a_tap/_b_tap` the type of its devices): NVRM's type 4 (C005A215h) -- nibbles 4, 1, 6, 0, then per port a type (0 pad, 1 analog, Fh none) and size header and the bytes; tap port n is emulated joystick `saturn_x_joy` + n while present. NVRM keeps the players in slots (records of 6Ch bytes at C00701ACh, filled in port order -- a tap takes six; status 500h pad, 600h analog, FF00h none, the port in the low byte: port B's lone pad after port A's is slot 1, 501h); NVIDIA's minidrivers read only the first player of their port (A or B), so players 2-6 of a tap reach no Windows joystick -- verified in that table (four pads, two 3D pads). Virtua Fighter Remix reads the pads itself once its F6 Configurations set Player 1/2 to Saturn Pad 1/2 (default keyboard): VS mode, player select and fights with both pads verified. Windows
  falls back to VGA (and Safe Mode) after a forced stop: shut it down from the Start menu. debug_cmd `dev` dumps the state (and PFIFO/PGRAPH),
  `dev log N` the next N NV register writes, `dev rlog N` reads, `dev vlog N` VGA port writes, `dev mlog N` the next N
  methods PGRAPH executes (with hash misses, traps, runouts, notifications), `dev view vga|native|auto` forces the
  picture; `BEIGE_NV1_PCI_LOG=1` logs PCI configuration writes.
  GPU lane (2026-12-04, device option `gpu_raster`, "Draw 3D on the host GPU (Vulkan)", off by default, or
  `NV1_GPU=1`): TRI's triangles and TEXLIN/TEXQUAD(BETA)'s texel cells are no longer drawn pixel by pixel as their
  methods arrive. Their coverage is found as before on the CPU (`nv1_triangle()`, `nv1_texel()`, doubles), and
  `nv1_emit()` puts the pixels into a batch (`nv1_batch_t`, nv1_engine.c) as spans, each primitive with its colour,
  PGRAPH_BETA and a state record of everything `nv1_put()` reads (CTX_SWITCH, PFB CONFIG_0, CANVAS_CFG, pattern, ROP,
  DEBUG_A, chroma, plane, clip rectangles). A flush draws it with a Vulkan kernel (`nv1_gpu.c`, `nv1_gpu.comp`: the
  per-pixel stage -- `nv1_put`/`nv1_rop` and helpers, all integer -- ported line for line; one invocation per pixel
  walking its row's spans in order; SPIR-V regenerated by `scripts/regen-nv1-gpu-spv.sh`; plumbing from
  `nv_gpu_vk.c`, one slot, synchronous: rows up from VRAM, kernel, rows back) or, when it cannot, on the CPU by
  replaying the spans through `nv1_put()` with each record's registers put back (the same calls in the same order as
  drawing at once). Flushes: before every other drawing operation (RECT, POINT, LINE, BLIT, IFC, BITMAP, IFM, ITM:
  `nv1_batch_sync()`), every VRAM access from outside the engine that meets the batch's rows (`nv1_batch_touch()`:
  the FB and PRAMIN windows, the real-mode window, PRM's ISA emulation, PAUDIO's RAMIN and frame-buffer samples,
  RAMIN reads in the engine; PRMFB, the VGA window, always flushes), each vertical sync and mode change, a PFB layout
  change between primitives, and a full batch. A batch with a pixel past its canvas row or past VRAM (addresses
  wrap, so two pixels could share one) goes to the CPU (logged, the first 20). `NV1_GPU_VERIFY=1` draws every GPU
  batch on the CPU too from the same VRAM and logs differing bytes (the CPU's are kept). Without Vulkan the option
  logs and the CPU draws as before; with it off nothing changes. Test `NV1.Gpu` (`tests/video/nv1_gpu_test.c`:
  random TRI/TEXLIN/TEXQUAD(BETA) workloads with RECT/BLIT between, 8/16/32 bpp, double buffering, every operation
  class, lane on vs. off byte for byte). Virtua Fighter Remix under Windows 95 (rig made from `Work-Rigs\nv1\nv1-w95`,
  attract demo) 4407 batches and Panzer Dragoon (3D title flyover, title, first level) 13383, all on the GPU, none
  different under `NV1_GPU_VERIFY=1`. No speed change was measured (December 2026): each
  flush waits for the GPU (one slot, VRAM rows staged both ways).
  The audio engine (PAUDIO, 2026-11-25, `nv1_audio.c`; report `Reports\NV1 audio 2026-11-25.md`), as Diamond's NVRM
  drives it -- read from the CD 2.00 NVRM.VXD, which carries Watcom symbols (`auInitXferOut_`, `auServicePlayLists_`,
  `auInitXferNote_`...): every codec frame it walks three lists of objects in RAMIN (instance n at n << 4), headed by
  PAUDIO 800h (capture), 804h (wave out) and 808h (wavetable notes, which NVMM.DRV's MIDI and NVMPU401.VXD's DOS-box
  MPU-401 both use: no MIDI hardware is involved). Wave out/capture objects are 64 bytes (00h status, 04h frame, 0Ch
  link + acknowledges, 10h/18h gains with 1000h unity, 14h 16.16 step, 1Ch control: 29:28 format 0 = 16-bit, 3 =
  8-bit unsigned, 30 stereo, 24/25 buffer handed over; buffers at 24h/30h: DMA object, start, end frames); a buffer is
  the engine's while bit 24+n of 00h and 1Ch differ, and once played the engine toggles it back, toggles event bit
  20+n and raises INTR_0 bit 0; INTR_1 bit 0 is raised per pass while enabled (NVRM reclaims objects then). Capture
  objects: control 10h, step 18h (auLoadSampleRateIn; 14h is not the step), buffers 1Ch-24h / 28h-30h; they record the
  host's input (`DEVICE_AUDIO_IN`, opened while the capture list has objects; the codec's I0/I1 gain applies), checked
  with Sound Recorder and automation `audio tone`. Notes are 128 bytes: 0Ch the step played, 50h the step asked for
  (NVRM's pitch changes, auLoadSampleRateNote: 0Ch glides to it at the portamento rate 68h 31:16, a retreat code, 0 a
  jump), 48h/24h gains, 2Ch DMA object (control bit 31: the samples are in the frame buffer, no DMA object: Diamond's
  DOS support loads its bank there), 4Ch/5Ch sample, 54h/58h loop, 60h-68h envelope codes (NVRM's
  auConvertAttack/RetreatRate inverted; its tables taken as 100 ns), start / stop-looping / release times as PTIMER
  bits 63:16 (all ones none), vibrato/tremolo (auLoadTremoloVibrato): 6Ch depth 15:0 and attack 31:16 (10000h /
  frames), 70h the vibrato's 15:0 and tremolo's 31:16 frequency (Hz x 2^22 / codec rate), 74h tremolo depth 15:0 and
  FFFFh - depth/2 31:16, starting at 3Ch 15:0 / 40h (all ones at once). Budget (datasheet: "350MIPS", 32 wavetable
  voices or 50 streams): a frame whose busy objects cost more falls behind; INTR_1 bit 8 while the lag is within 400h
  frames, bit 12 (frame lost) past it -- NVRM moves 400h (+10h / -1, seen) and kills its quietest voice, RM.EXE lowers
  its polyphony; `BEIGE_NV1_AUDIO_MIPS=<n>` shrinks the engine for tests. The mix goes to the host at the codec's I8
  rate, converted to 48 kHz. Inferred: the envelope's shape (attack linear, decay/sustain/release exponential), the gain
  scale of notes (DOS-box drums clip), mu-law/A-law for formats 1/2, triangle LFOs, the vibrato depth's unit (+/-
  depth/2 in 1/10000h of the step: the bank's flute gives ~6 cents, the modulation wheel ~4%), the cost model and what
  400h counts. Seen in use: Doom 1.2's General MIDI title song through the DOS SB TSR reaches 33-36 voices; the engine
  falls behind (bit 8, latched, not enabled in DOS), loses 11 frames, and the TSR's bit 12 handler halves its polyphony
  -- the TSR allows more than 32 voices and relies on that. `dev audio` prints budget counters since the last dump
  (frames over, lost; peaks of streams, notes sounding/waiting/listed, cost).
  `BEIGE_NV1_AUDIO_WAV=<file>` writes the engine's output; debug_cmd `dev audio` dumps the lists, `dev
  audio log N` logs buffers and notes, `dev audio wav <file>` starts a new capture.
  Real-mode DOS sound (`nv1_prm_isa.c`, 2026-11-25): the chip has no Sound Blaster or MPU-401; PRM decodes their ports
  and logs the accesses for software. Diamond's DOS support RM.EXE (Edge 3D CDs, "allows general MIDI MPU-401 to work";
  nothing of Diamond's does Sound Blaster) sets ALOG 1F00h = 3, IGNORE 1F20h/1F24h = 233h/3330333h (MPU writes only) and
  PRM INTR_EN 101000h when Windows exits; each logged access (FB E0000h + 4 x ALOG_POS: data 7:0, bit 14 read, port
  31:16) raises PRM INTR bit 12, and its handler feeds 330h data to its MIDI code (the same wavetable notes) and rewinds
  ALOG_POS. MPU_STATE (PRM 400h): 7:0 what 330h reads, bit 16 set once read; 331h reads bit 7 from bit 16. RM answers
  commands but FFh/3Fh with FEh there; the chip acknowledges FFh/3Fh itself (inferred). A class is decoded while the log
  is on and its writes are not ignored; the Sound Blaster/FM ports keep rnndb's RM_STATE layout (FB F0000h) but no
  software uses them (untested). RM.EXE also needs the real-mode window's other pages (PRM 1E50h/1E60h at
  B4000h/B6000h: the window is B0000h-B7FFFh) and PCI configuration through PBUS (1800h function 0, 1900h function 1;
  RM reads the interrupt lines at 183Ch/193Ch). Verified in MS-DOS mode (rig `Work-Rigs
v1-audio
v1aud-dos`, F8 ->
  Command prompt only, RM.EXE + NVMIDISM.BNK from a floppy): MPU probe, scale/chord/drums, vibrato and pitch bend.
  debug_cmd `dev isa` dumps PRM's ISA state, `dev isa log N` logs the next N port accesses.
  Sound Blaster Pro and OPL2 in DOS (2026-11-25): NVIDIA's unsupported DOS TSR, the RM.EXE "FCS 2.00SB" in the
  `DOS_SB` folder of Diamond's driver packages 2.21/2.30 and `nv1d3d.zip` (filed in `Drivers\Video\
  NVIDIA\NV1 (Diamond Edge 3D)\DOS`; it needs NV_FM.BNK and NVMIDISM.BNK in `\WINDOWS\CONFIG` and `BLASTER=A220 I5 D1
  T4 P330`), logs FM/SB writes and SB reads (IGNORE_1 3330022h). It sets what the ports read by writing their PRMIO
  addresses (BAR0 6D0000h + port) from the NV side (22Eh = FFh: data available; taken as RM_STATE 310h + port - 220h),
  raises the game's IRQ in software (special mask mode, `pushf; call far` to the vector), fakes terminal count with the
  8237's software request, and takes the game's DMA from an ISA DMA snoop: PBUS 1480h (address, page 19:16, bit 24 the
  channel masked -- the TSR pauses as for DSP D0h --, bit 25 auto-init) and 1484h (count, bit 28 "programmed", cleared
  by writing back 31:28 clear), latched here from the CPU's writes to the 8237 (channels 1 and 3, the last whose count
  was written; later address/page/mode/mask writes refresh 1480h; inferred). Also verified: auto-init (1Ch, DAh) and
  high-speed (91h) DMA, and Doom 1.2 in MS-DOS mode (Sound Blaster effects with OPL or General MIDI music). The early 102-page datasheet's Appendix C only lists a Sound Blaster
  Pro register set (mixer, DSP, OPL). Verified (`Work-Rigs\nv1-audio\nv1aud-dos`, floppy `nv1-audio-sb.img`, SB.BAT):
  DSP reset AAh, version 3.01, an 8-bit DMA block played exactly with IRQ 5 at its end, AdLib timer detection 06h/C6h,
  an FM note in tune, MPU-401 through the same TSR. The codec's I6/I7 DAC attenuation and mute apply to the engine's
  output (the TSR sets -6 dB).

- **PowerVR PCX1/PCX2** (`src/video/vid_powervr_pcx.c`, `powervr_pcx`, an add-in PCI 3D card beside the 2D card:
  `[Video] powervr = 1`; the Matrox/VideoLogic m3D as measured). The PCX2 draws frames with the ISP ("SABRE",
  hidden surfaces) and TSP ("TEXAS", shading/texturing) of the released simulator in `vid_powervr_pcx_render.c`
  (no Beige dependencies): `pcxr_prepare()` decodes the tile list, `pcxr_render_tiles()` runs each tile's spans
  (32 pixels of a row, one per ISP cell) on the render thread and its helpers (option "Render threads", default 3;
  tiles shared by index, bit-exact). The PCX1 (2026-12-05, option "chip": PCX1 = 1033:002A, revision 0; public, no
  longer a developer option) has its own formats, as simulat2's hwsabren.c and pkisp.c give them (`pcxr_frame_t.flags`,
  `PCXR_F_*`): 3-word fixed planes -- A and B 20-bit "SABRE floats" (`pcxr_sabre20()`: 15-bit magnitude, sign bit 15,
  shift 19:16, units 2^-39 like the float path's), instruction in word 0 bits 29:26, the tag in word 0 25:20 + word 1
  31:20, C 32-bit -- no perpendicular rescaling, no linked lists, no masking plane (tag 1 is drawn: the PCX1 driver
  draws its D3D background there as a flat colour), BILINEAR as 2 and no fast fog; a tile list with OBJECT_OFFSET bit 0
  clear is in physical memory (512 KB copied per frame, `obj_buf`). A PCX2 with IEEEFP bits 0/1/2 clear takes the
  fixed format / no rescaling / no links the same way. The GPU kernel gets the masking choice in header word 7.
  Verified with Win98 SE's PowerVR 4.1.1 PCX1 driver (Apocalypse3D) and 3DMark 99 MAX's benchmark
  (`Work-Rigs\_results\pcx1-w98`): 1132 3DMarks on the CPU, verify 1133 frames 0 differ. Developer options (frame dumps,
  `tools/pcx_dump.py`) need `cmake -D POWERVR_PCX_DEV=ON`.
  GPU lane (2026-12-04, option "Draw 3D on the host GPU (Vulkan)", `gpu_raster`, off): `vid_powervr_pcx_gpu.c`
  (Beige-free, on `vid_powervr_pcx_vk.c`, its own copy of the plumbing) with the kernel `vid_powervr_pcx_gpu.comp` (SPIR-V via
  `scripts/regen-powervr-gpu-spv.sh` into `src/include/beige/powervr_pcx_gpu_spv.h`). The chip is tile based
  and deferred, so a workgroup is one span and its 32 invocations the 32 cells: each runs the tile's planes over
  its own pixel with the schedule `pcxr_gpu_build()` expanded for that span (the instruction decoder's state runs
  on from span to span, so it is worked out on the CPU in span order), then shades its own pixel at each
  translucent object and region end -- no barriers, no atomics. The CPU's span-wide shortcuts (a dead polygon,
  an edge outside every cell) are taken alike by every cell. Plane sums are 64-bit two's complement in `uvec2`
  (no `shaderInt64`); the rest is the renderer's integer arithmetic, `uint8_t` stores masked. Texture memory is
  mirrored: BAR1 writes mark 4 KB pages (`tex_dirty`), STARTRENDER copies them into the staging snapshot the
  frame is drawn from, the next GPU frame uploads them. A frame goes to the render threads, the reason logged
  once and counted (totals at close), when two tiles cover one span, a record is full or the submit fails.
  `PCX_3D_VERIFY=1` draws every GPU frame again serially on the CPU from the snapshot and logs differing pixels.
  `PCX_GPU_CAPTURE=<dir>` (`PCX_GPU_CAPTURE_EVERY` 100, `PCX_GPU_CAPTURE_N` 8) writes frames for the replay test
  `tests/video/powervr_pcx_gpu_test.c` (PowerVR.Gpu3D, `PCX_GPU_REPLAY_DIR`; skips without captures or a Vulkan
  device). Verified (rig `Work-Rigs\vk-powervr\vk-pvr-w98`, Win98 SE, m3D driver, 3DMark 99 MAX's full benchmark
  at 800x600x16): 2031 frames on the GPU with `PCX_3D_VERIFY`, 0 pixels different, none left to the CPU; a second
  run 3661 frames, none left to the CPU. Speed (2026-12-05, P55C 233, 3DMark 99 MAX's benchmark, 600 emulated s, no builds
  running): 310% of real time off, 299% on -- no gain on this machine; but 3DMark's
  score is 1205 off, 1381 on: a frame's end of render is 7.6 ms of emulated time or,
  if the host is not done by then, held back until it is (`pcx_render_done()`), so the guest sees the host renderer's speed:
  the lane draws a frame in ~4-9 ms against ~17-19 ms on the default three CPU threads (captured frames). The host is not
  faster because the raster never ran on the emulation thread; the lane frees the render threads' cores. Report: `Reports\Vulkan ports\powervr.md`.
- GPU lanes' Vulkan plumbing (owner, 2026-12-05): only the NVIDIA cards (NV1, RIVA 128, RIVA TNT/NV10) use
  `src/video/nv/nv_gpu_vk.c`. Every other card has its own renamed copy, `src/video/vid_<card>_vk.c` with
  `src/include/beige/vid_<card>_vk.h` (`<p>_vk_*` functions and types, `<P>_VK_*` constants and environment --
  `<P>_VK_SLOTS`, `<P>_VK_NO_IMPORT`, `<P>_VK_TELEMETRY`, telemetry file `<p>-gpu-telemetry.log`): Alliance AT3D
  (`at3d`), Rage Pro (`mach64`), Intel 740 (`i740`), 810/815 (`i81x`), Permedia 2 (`p2`), PowerVR PCX (`pcx`), ViRGE
  (`virge`), and before them Matrox (`mga`), Voodoo (`voodoo`) and Imagine 128 (`n9`). A new GPU port starts from a
  copy of its own, never by linking `nv_gpu_vk.c`, so a change to one card's plumbing needs no tests of another's.

- Oak Spitfire, Real Vision RV111 (OTI-64111) and Warp 5 (OTI-64317) (2026-12-08/09, branch `oak`,
  `vid_oak_spitfire*.c`, `oti64111_rv111` / `oti64317_warp5`, add-in PCI, 104E:0111/0317; BIOSes
  `roms/video/oti/Real Vision RV111 (OTI64111) 111.18.bin`, `Oak OTI-64111 Spitfire 1996-11-05.vbi`,
  `Oak Warp 5 (OTI64317) 1997-11-24.bin`). The 64107 book covers the VGA core, 3DE/3DF and the MMIO co-processor
  (10h-7Fh); everything else of the 64111 is read out of Oak's Windows 3.1 drivers (OAKVGA.DRV 2.403, OAKCAP.DRV,
  TVAPP1/TVTUNER2/OAKDET16) -- there is no 64111 register book: pixel mode in 3DF 38h bits 3:0 (2 = 8 bpp, 5 hi-colour,
  7 24 bpp, 8 32 bpp), DAC format extended I/O XR30 (11h 5:5:5, 22h 5:6:5), cursor layout (per 32-pixel half an XOR
  then an AND dword), colour compare 06h = off, co-processor function D = PxBlt; capture port MM 9Ch-A3h (address in
  dwords, pitch x16, packed size, A3h bit 0 on and 2:1/4:3 decimation; lines counted from the vertical sync, 19/22
  blank ones first); two video windows MM B0h/C0h (start in quadwords, 1/512 up-scale steps, bit 23 on) with colour
  keys D0h/D4h and format D3h (90h UYVY, 98h YUY2); indexed 16-bit registers at extended I/O C8h-CFh (181h/182h/184h
  used), video interrupt port A0h (unused by the driver so far). Straps 3DF 0Dh = FDh (a guess: bit 1 clear so TVAPP1
  looks for a tuner). SAA7110A at 9Ch (tuner 20h = B8h, AV D9h, S-Video 06h bit 7: `saa711x_mode()`), FI1216 at C4h
  that also answers C2h, tuner ADC 4 with no station (`tvtuner_set_idle_afc()`, Oak's scan). The application's audio
  chip is a TEA6320 at 80h (the board photo shows a TDA8425, which nothing addresses); since 2026-12-10 it is emulated as
  the tv_module audio-out's processor (volume 00h, 0 dB = 43; switch 07h bit 7 mute; input A the selected video
  source's sound, B the tuner's; Oak's default preset 87h, the TV application writes 07h to unmute), and the tuner's
  sound reaches the sound card's Line-In (`sound_ain_write`), recordable. Verified in WfW
  3.11 (rig `Work-Rigs\oak\oak-rv111-w31`, US keyboard; `SYSTEM.INI [drivers] DCI=display`, not the image's RFMDCI):
  640x480 to 1024x768 at 8 bpp, 640x480 at 15/16/24/32 bpp, 800x600x16; TV Viewer picture, channel entry, AutoScan,
  full screen, at 8 and 16 bpp; MediaCapture overlay and single-frame grab. Under Windows 3.1 the Warp 5 only POSTs and boots DOS
  (the 64111's registers under its ID; OAKVGA.DRV 2.403 refuses it; `Drivers\Video\Oak\Eon (GM6431)` has a Win9x/NT
  driver naming 0317: see below). Windows 98 SE (rig `Work-Rigs\oak\oak-rv111-w98`) runs Oak's Win95 driver (OAK.INF) at 1024x768x16 and, from W9X\WIN9X.NEW\CAPTURE.TV,
  TVAPP32 (picture, channels, volume and mute through the TEA6320; Sound Recorder records the tuner on Line-In) and
  the VfW capture driver OAKCAP.DRV 4.04 (its INF is Class=MEDIA, ID OAKCAP: Add New Hardware > Other devices > Have
  Disk): streaming capture 70 frames in 10 s, none dropped. That driver (chip 111h) takes a field interrupt on ER0Ah/0Bh:
  ER0Bh bit 5 (bit 1 in one mode) enables, each field sets ER0Ah bits 4:3, writing ER0Ah with bits 6:3 clear
  acknowledges; INTA is the OR of that, extended I/O A0h (the 64107's, chip 107h) and the co-processor
  (`spitfire_update_irq()`). Co-processor function C is Fast Pattern Copy (the 8-byte 8x8 pattern at map C's base):
  Windows 98's Shut Down dimming. MM FEh/FFh read as a word is the scan line counter: bits 10:0 the CRTC's line,
  bit 15 the vertical retrace -- OAKDD32.DLL's retrace wait for chips up to 112h polls only bit 15, and with a plain
  register Media Player 6 (DirectShow, every AVI/MPEG, captures too) hung at "Opening..." after the first frame
  (the old "No Device" wedge). Now open.avi, mcmi5.avi, keyboard.mpg and a capture play, and DxDiag's DirectDraw
  tests all pass. For chips above 112h the same wait writes 17h to 3DEh and, if it reads back, polls ER17h bit 1
  (the 64317's retrace bit, emulated; not yet exercised by a guest). The Warp 5 under Win98 SE (rig `oak-warp5-w98`)
  takes the GM6431 driver's OAK3D.INF ("Oak WARP 5 (PCI) OTI64317", OAKVGA.DRV): the desktop, windows and fills draw
  through the co-processor (functions 8 and C), and its text since 2026-12-10: on the 64317 MM 30h-3Fh is a short
  command block -- 30h the pattern X/Y pointer (74h), 34h the dimensions (60h), 38h the destination (78h), 3Ch the
  pixel operation (7Ch; its top byte starts it) -- through which the driver (chip ID above 217h) sends its glyph
  cache's TextBlts (pattern map C at Y=1F0h); emulated as aliases. Menus, title bars, a DOS box (window and full
  screen) and 1024x768x16 / 800x600x8 draw right. Its other text path, TextBlt from host data (map format 88h, bit
  7 = system memory, glyphs written to the start of the LFB with ER22h bit 1 set), is used while Direct3D is open and is
  emulated since 2026-12-28 (`spitfire_cop_host_write`).
  3D engine (2026-12-28, branch `warp5-3d`, `vid_oak_spitfire_3d.c`), from what Oak's 1998 Windows driver does: registers at BAR 0
  + 1000h, 8 KB BAR, revision 1. The driver sends edge lists (a byte stream over two buffers, by bus mastering; it ends at a
  header without edges) and a 64-byte plane record a polygon, in system memory pages listed in video memory. No Z buffer:
  the nearest polygon is found a scan line at a time, with 8 parts a pixel. A picture starts at 124h bit 0 (windows; ER33h
  bit 5 set) or at a page flip (bit 5 clear): the list finished when CR0C/0D is written is that flip's picture, and the next one
  may be read before it (`other`). Co-processor copies with pixel operation bits 31 and 29 wait for the picture (`held`).
  It is drawn at once by 4 threads in 8-line strips; timers raise the interrupts. Tests: `OakSpitfire.Engine3D`.
  DirectDraw on the Warp 5 (2026-12-10, branch `oak5`): ER17h bit 0 is the display start latch, set at the
  vertical retrace and cleared by writing CR0C/0D or ER31h (OAKDD32's flip status for chips above 112h waits for it;
  DxDiag's full-screen test hung on DDERR_WASSTILLDRAWING); in packed-pixel modes the display start counts 8 bytes
  like the row offset (Flip writes the surface offset >> 3; a CR0C/0D write now recomputes it with ER31h's bits);
  co-processor colour compare 4Ah condition 2 is "equal" and bit 3 compares the source (OAKDD32's source
  colour-keyed blits, 4Ah = 0Ah, key in 4Ch). The 64317's MMIO 100h-1FFh is stored (`mm_hi`; the YV12
  chroma addresses at 1B8h/1BCh, 1C8h/1CCh: V/U low 16 bits, then bits 19:16 in 7:4/3:0); its RGB overlay (D3h =
  20h) is 5:5:5, YV12 (B0h) reads its chroma planes (untested: nothing produced YV12). DxDiag's DirectDraw tests
  1-3 pass, the DX8.1 SDK's WindowedMode, FullScreenMode and SpriteAnimate run, Media Player 6 plays through the
  YUY2 overlay; OverlayAnimate's 5:6:5 RGB overlay is refused by OAKDD32 itself (5:5:5 only above 112h).
  Video window keying (2026-12-10, branch `oak6b`): control bit 22 (BEh bit 6) turns the colour key on
  (DDOVER_KEYDEST/KEYDESTOVERRIDE; Windows 3.1's and 95's OAKVGA.DRV always set it); bit 10 (BDh bit 2) is a key
  range instead (D0h-D2h: top four bits a channel, low key in 11:0, high in 23:12); bit 11 (BDh bit 3) a source
  key (not emulated: shown unkeyed). With none set the window is shown over the graphics: OAKDD32 rewrites bits
  22:16 on every UpdateOverlay, and MCI's Indeo playback on the 64111 shows an unkeyed overlay (before, Beige
  always keyed and drew nothing there). YV12 on the 64317 checked with `tools/ddyv12` (a DirectDraw test that
  shows a known YV12/YUY2/UYVY pattern): colours and chroma placement pixel-exact at 1:1 and 2x; OAKDD32 offers
  YV12 only when its overlay width limit is above 400 (not at 1024x768x16, so Media Player picks YUY2 there).
  Oak's 1997 Win95 OAKDD32 offers the 64111 only YUY2 and UYVY. The "fine streaks" in Media Player's video on the
  Win98 RV111 rig are the guest's 1024x768 interlaced 43 Hz mode (ER30h bit 7; "Default Monitor"): each field is
  drawn at its own time and the fields of two video frames interleave, as on a real interlaced screen.
  `BEIGE_SPITFIRE_LOG=1..4`, debug_cmd `dev`, `dev log N` (the log level while running). Report:
  `Reports\Oak RV111 and Warp 5 2026-12-08.md`.
- New VGA core (2026-12-18, branch `vga-core`): `src/video/vid_vga_core.c` / `vid_vga_core.h`, written from IBM's EGA
  and VGA manuals (`Reports\VGA core - IBM EGA and VGA rules 2026-12-18.md`: every rule with its page,
  and the choices made where they are unclear). It works on `svga_t`; a card opts in with `vgacore_init()`, which sets
  `svga->vgacore`, and `svga_recalctimings()`/`svga_set_poll()` hand over to it. The beam position comes from time
  (one timer event a line), drawing catches up to the beam before every register/DAC change (`vgacore_catch_up()`),
  the whole raster with borders is drawn. Users: the IBM VGA (`vga_init`; the PS/2 P70's plasma machines too since
  branch `vga-next`, below; the JVGA and TI CF62011 since `vga-next2`) and the IBM EGA (`ega_device` through `vid_ega_ibm.c`). Every other card is on the old
  code until it is moved. `BEIGE_VGA_LEGACY_CORE=1` puts both IBM cards back on the old code, for A/B tests. Tests:
  `tests/video/vga_core_test.c` (Video.VgaCore). Report:
  `Reports\VGA core - IBM EGA and VGA on the new core 2026-12-18.md`.
  2026-12-18, later (branch `ega-64k`): the IBM EGA now finds its memory (64/128/256 KB). `vgacore_init()` stops the
  svga timer so `vgacore_set_poll()` starts the sequencer (it never did: no catch-up within a line on real machines,
  and the line start a line ahead of the clock), each line event takes its own time as the next line's start, the
  EGA takes attribute writes at 3C1 (its BIOS's POST uses them), and EGA plane addresses past the fitted memory
  drop writes and read FFh. Harness setup now starts the core as `svga_init()` leaves the timer.
  2026-12-18, branch `ega-clones`: every EGA clone of `vid_ega.c` (Compaq, Iskra, ET2000, C&T SuperEGA, ATI EGA
  Wonder 800+) runs on the core through `vid_ega_ibm.c` (`ega_core_t.card` = info->local), with card hooks in
  `vgacore_t` (`clock_hz`, `timing_hook`, `card`) and `VGACORE_BLANK_CLIP` (ATI). Report:
  `Reports\VGA core - EGA clones on the new core 2026-12-18.md` (also the clean speed run: new core
  9-16% slower).
  2026-12-18, branch `vga-speed`: as fast as the old code (boot, text, modes 12h/13h within 2%; a screen redrawn every
  frame 2% slower). The serializer decodes its registers once a `draw_chars()` call (`ser_ctx_t`), looks the attribute
  palette up in 16-entry tables and gathers planar pixels by table; status reads divide in 64 bits. A line that shows
  what it showed last frame is not drawn (`line_rec_t`, `vgacore_setup_line()`): same registers (`reg_gen`: every port
  write through `vgacore_out()`, every `vgacore_recalctimings()`, a screen size change), address, row, panning, blink
  phases, and no CPU write since into the 1/64ths of plane memory it reads (`bucket_gen`, set in `write_byte()`; text
  lines include both character maps). A write into its memory, a port write or a catch-up during the line draws it after
  all. A card that changes the picture any other way (its own registers: `ega_core_out()` does it; memory written
  without `write_byte()`, as the tests do) calls `vgacore_invalidate()`. `BEIGE_VGA_NO_SKIP=1` draws every line. Tests:
  Video.VgaCore's `test_line_skip` (random sessions with and without the skip leave the same screen). The ATI EGA Wonder
  800+ has a "Monitor" option (`monitor`: EGA, MultiSync), set at every start into its EEPROM's monitor bits
  (`ati_eeprom_ega800p_monitor()`: BIOS word 1 = the part's word 8, bits 15-12 = 8), as ATI's missing ESETUP would; only
  a MultiSync gets modes 11h, 12h, 53h, 54h (800x600) and 6Ah. Its old "800 dots and wider: vertical values doubled"
  rule is gone from the core: the BIOS's modes use CR17 bit 2 (54h: 800x600; 132-column 23h: 1056x350, the old code
  700). Reports: `Reports\VGA core - speed and ATI MultiSync 2026-12-18.md`,
  `Reports\ATI EGA Wonder 800+ - MultiSync and the EEPROM 2026-12-18.md`.
  53h and 6Ah verified too (same 800x600 as 54h), and the Monitor option through Settings. The ET2000's blank text on
  the MS-DOS rig is not a bug: its 1986 BIOS passes text and CGA-mode character output (modes 0-7, INT 10h 09h/0Ah/0Eh)
  to INT 42h, the motherboard's own CGA/MDA code at F000:F065, which the TC430HX's BIOS (like most 1990s BIOSes) has
  reduced to an IRET; on an IBM PC AT it shows text. Test it in a PC/XT/AT-class machine. Report:
  `Reports\ET2000 blank text and ATI MultiSync checks 2026-12-18.md`.
  2026-12-18, branch `vga-next`: the Amstrad PC1640's built-in EGA, the JEGA (AX cards and the OKI if386's on-board
  one) and the PS/2 P70 plasma VGA run on the core. PC1640 (`m_amstrad.c`): an `svga_t` in `amsvid_t` on the core with
  `VGACORE_EGA` beside the CGA it powers up as; port 3DBh swaps them (timers and memory mappings), the CGA sharing the
  EGA's memory. JEGA (`vid_jega.c`): its EGA is a master made by `ega_core_create_master()` (`vid_ega_ibm.c`, no ROM,
  no ports of its own; the JEGA forwards them through `ega_core_out/in()`); its text plane is the core's `line_render`
  hook (`jega_core_line()`, drawn into the core's character cells from `vgacore_char_addr/ma/cell()`, with the EGA's pel
  panning; the shared row drawing is `jega_draw_row()`); the old core drew it a dot to the left, its first column cut.
  P70 plasma (`vid_ibm_plasma.c`): `ps1vga_mca_legacy_device` is gone, both P70s use `ps1vga_mca_device`; the panel is
  the core's `line_hook` (`ibm_plasma_core_line()`), remapping each output row from the attribute indices the core keeps
  when `keep_idx` is set (`line_idx`, `VGACORE_IDX_BLACK` while blanked), half-toning included; the external monitor
  gets the plain rows. Core fixes found on the way: switch sense with no monitor cable (`cable_connected` clear, as the
  P70's panel) trips from a level of 10 on any gun, as the old code (the POST reads it to find the panel); Screen Off
  (SR01 bit 5) blanks the picture but Input Status 1 bits 4-5 still follow the attribute output (the P70 POST's
  E000:4FAB check blanks the screen, waits for them to toggle, else error 14901); the VGA's status MUX is 00 P2/P0,
  01 P5/P4, 10 P3/P1, 11 P7/P6 (the EGA keeps its own). Report:
  `Reports\VGA core - PC1640, JEGA and P70 plasma 2026-12-18.md`.
  2026-12-18, branch `vga-next2`: the OKI JVGA (`jvga`, the AX VGA card) and the TI CF62011 (the IBM PS/1 2121's
  on-board SVGA, `ibm_ps1_2121`) run on the core. JVGA (`vid_jega.c`, `jega_t.vga_core`): its own VGA on the core, the
  JEGA text plane through the same `jega_core_line()` (`jega_core_svga()` names the svga_t), coloured through its DAC.
  TI (`vid_ti_cf62011.c`): the VGA ports go to `vgacore_out/in()`, the TI's own (100h-102h, 2100h-210Bh) stay its own.
  First SVGA pieces in the core: `svga->read_bank/write_bank` added to the CPU offset in the A0000h maps, the card's
  `ven_mem_enabled()` standing in for Misc Output bit 1, and with more than 256 KB a one-to-one chain 4 layout
  (`chain4_offset()`: A16-A17 XORed into offset bits 0-1, A18 and up above 64 KB; the doubleword CRTC address the same,
  `crtc_maddr()`), the first 64 KB staying IBM's; a 256 KB card is unchanged. Without it the PS/1's POST memory test (8
  banks in chain 4) failed with 2401. Also tested: the PC1640's CGA and the 3DBh swap at run time, the JEGA on the AX
  card. The PS/2 P70 runs WfW 3.11 on its plasma (both cores the
  same); it needs its Reference Diskette run once (`BIOS\Motherboard\IBM\PS2 Model P70 386 (8573)`) before its BIOS
  sees the ESDI disk, whose INT 13h geometry is 64 heads x 32 sectors
  (give the drive at most 16 heads in the config, e.g. 32, 16, 4000 for 1000 MB: more are cut to 16, with a log line).
  Report: `Reports\VGA core - JVGA, TI CF62011 and SVGA banks 2026-12-18.md`.
  2026-12-18 (branch `vga-next3`): the Realtek RTG3105/3106, the ET3000AX and the ATI 18800s (Wonder, VGA88, Edge-16) run on
  the core. A card's `timing_hook` sets `c->ext` (reset to IBM's values before each call): `ma_mask`, `start_hi`,
  `cursor_hi`, `start_shift`, `row_mul`, `hmul` (16 dots a character), `ilace` (fields drawn into alternate rows), `pix8`,
  `pix4p`, `pix2`, `half_dots`, `chain4`, `spare_disp`, `expand`; it also runs when GR05 bits 5-6 or GR06 bit 0 change.
  `VGACORE_PACKED_C4`: chain 4 packs (offset A >> 2) instead of IBM's doubleword places. Realtek's BIOSes draw 256-colour
  text with a colour expansion in no document: GR0C bit 3, colours GR0D/GR0E, a nibble for four pixels. ATI's enhanced
  modes have no BIOS pixel/text support on some boards (61h on the Edge, 65h/67h): wrong pixels there are the BIOS's; modes
  54h and up need a monitor type in BBh bits 0-3 (ATI's setup program stores it in the EEPROM).
  2026-12-18 (branch `vga-next4`): `ext.hicolor` (15/16: a high colour DAC takes two bytes of `ext.pix8` as a pixel, low
  byte first) and the RTG3106's `ramdac` option (Sierra SC11487, new core only; default the 256-colour DAC). CR1E bit 3
  turns it on (no document; inferred from the BIOS), the DAC's command register only picks 5-5-5 or 5-6-5: Realtek's
  Windows 95 driver writes A0h there and nothing ever resets it, so taking the command alone gives wrong colours in text
  and 256 colours. ATI monitor type (BBh): the V3 Wonder uses bits 0-3, the Edge-16 bits 0-4, so with bit 4 set the Edge
  refuses every mode. ATI 65h: the even pixel is bits 0-3 (VGADOC; the old code has them swapped).
  2026-12-19 (branch `vga-writes`): redrawing made faster. `write_byte()` works on the four planes at once, with short cuts
  for plain writes (`plain_write()`: chain 4, planar words on the VGA); `fast_char()` draws unpanned 8-dot 256-colour and
  planar characters straight from memory (`keep_idx` takes the long way). Video.VgaCore compares both with the long way:
  a new register or `ext` field that changes a write or a pixel must be added to `plain_write()`/`fast_kind()` and the test.
  2026-12-19 (branch `vga-trident`): Trident TVGA8900B/8900D/8900D-R/9000B/SV9000 (and the on-board 8900D) on the core
  (`tvga_core_*` in `vid_tvga.c`). New `ext` fields: `hicolor` 15/16/24 with `hicolor_lut` (colours through the palette),
  `dot_skip`, `pan_lo`, `row_hi`, `pix2 == 2` (mode 60h on the 8900B and 9000: 16 pixels in a 16-clock character). Old mode
  registers show after a write to SR0B, new ones after a read. Only the 8900D family has the high colour DAC: the 8900B's
  BIOS never resets its command register. A line total below the display's end counts 256 more (modes 6Bh, 70h).
  Report: `Reports\VGA core - Trident TVGA8900 and 9000 2026-12-19.md`.
  2026-12-19 (branch `vga-et4000`): Tseng ET4000AX and ATI 28800, all versions, on the core (`et4000_core_*`,
  `ati28800_core_*`). Korean text is a `line_render` hook in `vid_vga_ksc5601.c`. New `ext` fields: `hicolor` 32,
  `hicolor_rgb` (red first), `start_add`, `cursor_add`, `col8_ar14`, `mem_map` (memory set up as another size). The SC1148x,
  SC1502x and Bt481 DACs tell the core their format. ATI start address: B0h bit 6 is bit 16, A3h bit 4 is bit 17 (the old
  code has them swapped). `FAST_HI` draws unpanned high colour; `line_flags()` counts the cursor's blink in text only.
  Report: `Reports\VGA core - Tseng ET4000AX and ATI 28800 2026-12-19.md`.
  2026-12-19 (branch `vga-wd-oak`): Western Digital PVGA1A, WD90C11, WD90C20, WD90C30 (`paradise_core_*`) and Oak OTI-037C, 067,
  077, 087 ISA/VLB (`oti_core_*`), boards' on-board versions included, on the core. The WD90C31/C33 followed on 2026-12-25
  (branch `vga-wd90c3x`). WD's memory organizations (PR1 bits 7-6, PR16) are
  `ext.mem_org` (`VGACORE_ORG_*`: `org_maddr()`, `org_chain4()`, `org_oddeven()`); with one, SR04 bit 1 clear drops A14-A15 only, as the
  OEM BIOSes size memory through PR0A in that state. For every VGA on the core: CR15/CR16 hold the line minus 1 (EGA does not), and a
  frame shorter than 2 ms is not shown (a CRTC with all registers 0 made 300,000 a second). The OTI-087's clocks 0Ah/0Dh are 78/72 MHz
  and the VLB card's aperture is at 64 MB up too. The PVGA1A BIOS 003056-007 needs its ROM laid out with a 4 KB hole at C6000h.
  Report: `Reports\VGA core - Western Digital and Oak 2026-12-19.md`.
  2026-12-19 (branch `vga-ht-ncr`): all Headland/Video 7 cards (`ht216_core_*` in `vid_ht216.c`: GC205, HT208, HT209, HT216) and the
  NCR 77C22E (`ncr_core_*`) on the core. Headland addressing is `VGACORE_ORG_V7` with the `ext.org_v7` bits; `ma_wrap`/`ma_hi`,
  `split_hi` and `font_hi` hold its 64K display banks. New hooks: `card_write`/`mem_write`/`mem_read` (a chip's own drawing registers),
  `pointer` (draws the hardware cursor on the finished line; `vgacore_idx_rgb()`), `cur_xor`, `xattr`. F6h bits 5:4 pick the display
  bank, which the old code ignored. GC205: switch 4 reads 1 (F7h = 08h) or its BIOS skips the extended modes; F8h bit 3 is
  taken as interlace, clock selects 2 and 4 as 44.9 and 50.35 MHz (all inferred from its BIOS). The HT208 has Video 7's own clocks
  (VGADOC), not the CH9201's. NCR 256-colour modes ran at half their rate on the old code. Windows on a PS/2 rig without a
  reference diskette: `Work-Rigs\_results\vga-ht-ncr\pos.py` switches the ESDI card on during POST; start with `win /b`.
  Report: `Reports\VGA core - Headland and NCR 2026-12-19.md`.
  2026-12-19 (branch `vga-fill`): the CPU's path to memory is worked out once (`vgacore_path_t`, `path_build()`) and kept until one of its
  registers changes; `mark_write()` tracks 2^bucket_shift blocks, fonts and cursor apart. A line skipped as unchanged must be undone by
  everything that changes it in mid-line (`line_skip = 0`); `BEIGE_VGA_NO_SKIP=1` draws every line, and the unit test's random traffic
  compares the two. The VGA 1024i is revision 42h (V7VGA.EXE checks it) and has the CGA/Hercules emulation (`ht216_emu_*`).
  Report: `Reports\VGA core - Faster filling and Video 7 emulation 2026-12-19.md`.
  2026-12-19 (branch `vga-ct`): C&T 82C450/451/452 (`chips_core_*` in `vid_chips_45x.c`) on the core. New `ext` fields: `row_step`,
  `font_rows` (the 82C452's text font by row), `pix2` 3 and 4 (CGA 640x200, Hercules), `win_b0_64k`. The 450's and 451's BIOS switches
  emulation with INT 10h AX=5F01h, BL=2 CGA, 3 MDA, 4 Hercules, 5 EGA, 6 VGA; the 452's does not. The PC5086 wants a one-byte sum
  of CMOS 10h-31h at 37h and an XT keyboard. Report: `Reports\VGA core - Chips and Technologies 82C45x 2026-12-19.md`.
  2026-12-19 (branch `vga-ct6554x`): C&T 65545/65548 (`chips_core_*` in `vid_chips_6554x.c`) on the core. `vgacore_writel`/`readl`
  (and `_at`) do 32 bits as one access. One bank over the whole window goes in `svga->read_bank`/`write_bank` with `cpu_bank` NULL
  (`chips_core_set_banks`); the hook is for the rest. Both BIOS dumps boot for a flat panel (1024x768 at 18 Hz):
  `chips_6554x_boot_crt` sets the image's OEM "CRT Boot" bits (card option `boot_crt`, default on; not on the OP47).
  Report: `Reports\VGA core - Chips and Technologies 65545-65548 2026-12-19.md`.
  2026-12-19 (branch `vga-spitfire`): Oak Spitfire, RV111 (OTI-64111) and Warp 5 (OTI-64317), on the core. New `ext` values: `pix8` 3
  (a pixel a dot whatever its bytes: the way for accelerated cards), `pan_off`, `border_hi`; `vgacore_vretrace()`. Banks past the fitted
  memory read nothing. Both cores: the Warp 5's engine has a 24-bit format (map format 2: X in bytes, fg/bg as COLORREF, bitmaps blue
  first) and its video window's left edge is 3 too far at 24/32 bpp, as its driver compensates. A port handler that re-registers a port it
  has twice frees the node `outw()` goes to next: 3DEh did, and crashed DOS runs now and then; never register a port of 3C0h-3DFh again.
  Report: `Reports\VGA core - Oak Spitfire 2026-12-19.md`.
  2026-12-19 (branch `vga-vis`): the Tandy VIS, on the core. `ext.col8` (a byte two dots, four an address, whatever GR05, AR10
  and CR14 say) is SR1F bit 4's mode, `ext.vdouble` shows a field's lines twice. Dot clock 14.318 MHz, 28.636 with SR1F bit 4
  (from the firmware's tables; the 16-colour modes ran at 120 Hz before), both paths. YUV goes through `line_render`.
  Report: `Reports\VGA core - Tandy VIS 2026-12-19.md`.
  2026-12-19 (branch `vga-qvision`): Compaq QVision 1024/I and /E, on the core. The Bt48x DACs serve cards on the core
  (`vgacore_pal_out/in()`, `bt48x_cursor_line()`, `bt48x_interlaced()`); `ext.pix4p` 2 is a DAC's packed 4-bit port. GR40 bit 0 with
  63CAh bits 0-2 picks the Bt484's pixel port, else the AVGA modes 29h/2Eh go through the VGA port; a synchronous reset clears GR42,
  GR51 and 63CAh. Clock 3 is 50.35 MHz (from mode 6Ah). Core fixes: the line record's cursor range takes in the character panning
  shows the start of, and blanked characters are blacked before a mid-line change of layout.
  Report: `Reports\VGA core - Compaq QVision 2026-12-19.md`.
  2026-12-20 (branch `vga-bochs`): `ext.fb` is a plain frame buffer by a card's own registers (1 packed pixels, 2 planes; `fb_start`
  any byte, latched at vertical retrace, `fb_step` a line): the CRTC's addresses and the sequencer's and graphics controller's modes
  have no part in it. It was made for the Bochs VBE adapter (`bochs_svga`), removed on 2026-12-25 (owner); accelerated cards use it.
  Report: `Reports\VGA core - Bochs VBE 2026-12-20.md`.
  2026-12-20 (branch `vga-et4000w32`): the Tseng ET4000/W32 family (W32, W32i, W32p; ISA, VL-bus, PCI), on the core, the first
  with an accelerator. `vid_et4000w32.c` has the core's path (`et4000w32_core_*`, `et4000w32_aper_*`, `et4000w32_decode()`) beside the
  old one; accelerator and MMU registers are shared, but the old core keeps its 5Ah pattern-row heuristic. The core maps 3B0h-3BBh and
  3BFh always (the key is written there whatever the Misc register says) and decides in `et4000w32_core_decoded()`. Sprite: a dot
  clock is a byte to the RAMDAC, 16 bits with AR16 bit 5, so x counts 1, 2 or 3 a pixel; the plain W32 with EE = 2 reads four bits a
  pixel, the shape in the low byte of each word, and blanks one character after CR2 in 256 colours (both from its Windows driver;
  no W32 data book). The ATT49x, SDAC and STG170x DACs serve cards on the core. Test: ET4000W32, ET4000W32.OldCore.
  Report: `Reports\VGA core - Tseng ET4000-W32 2026-12-20.md`.
  2026-12-20 (branch `vga-chips69000`): the Chips and Technologies 65550 (PCI, VL-bus), 65554, 69000 and 69030, cards and on-board
  (NuPRO-592, AW-O671R, EM440), on the core (`chips_core_*` in `vid_chips_69000.c`). With any of XR0A bits 2:0 set the memory is
  packed whatever the sequencer says: the BIOSes draw with 01h, the Windows drivers with 02h. XR0E pages are never wrapped at 256 KB
  by XR40 bit 1 clear (the BIOSes size the memory that way); the linear window and the CRTC are. Both cursors in all six modes, with
  positions taking effect at the vertical sync once all four registers were written in order. `vgacore_set_border()` gives a card a
  border colour of its own (XR80 bit 1). Fixed on both cores: commit a92ccd5685 had moved `svga` from the start of
  `chips_69000_t`, so `priv` pointers were off by a member; BitBLT's 24 bpp mono pattern column, left clip on the first line, right
  clip (BR03 13:8) and addresses past 4 MB, which reached the registers. Packed 16-colour modes 22h/24h show nibbles on the 65550
  too. Test: Chips69000, Chips69000.OldCore. Report: `Reports\VGA core - Chips and Technologies 65550-69030 2026-12-20.md`.
  2026-12-20 (branch `vga-cirrus54xx`): the Cirrus Logic GD54xx family (GD5401/5402 to GD5480; ISA, MCA, VL-bus, PCI, on-board) on
  the core (`gd54xx_core_*` in `vid_cl54xx.c`), and with it the GD5424 companion of the #9 Imagine 128 (`vid_n9_i128.c`). Memory map,
  banks and wraps follow the data books (SR07, GR0B, CR1B, chain-4 with A16/A17 at `ext.c4_a16`). The GD5401/5402 follow the Acumos
  data sheets: four fixed clocks on the 5401, the 132-column fonts by SR03 (`ext.font_sel`), and on the 5402 interlaced modes without
  border or line compare, with the field in 3DAh bit 6. Extended modes set `ext.spare_disp` (the 5480's Windows driver ends 1600x1200's
  blanking past the line). Fixed on both cores: the memory-mapped long read used a wrong `priv` pointer; the video window's YUV formats
  had red and blue swapped and 309 for BT.601's 409 in the red term (`vid_s3.c`, `vid_s3_virge.c` and `vid_mga.c` still have 309: check
  it when they move); CR37-CR39 count the scanline counter, so CR17 bit 2 doubles them (1280x1024); GR10-GR4F read back (the 5480's
  driver reads GR18); the fourth 4 MB aperture of the 5446/5480 (`gd54xx_video_ap_*`), CR5D, every window format and the 5480's YUV
  4:2:0 window. New core only: the 5480's gamma palette (SR12 bit 6, `gd54xx_core_dac_width()`). The 5480's doubled clock (GR18 bit 5)
  halving the window's zoom is inferred from its driver.
  Test: CL54xx, CL54xx.OldCore. Report: `Reports\VGA core - Cirrus Logic GD54xx 2026-12-20.md`.
  2026-12-20 (branch `vga-tgui`): the Trident TGUI cards (9400CXi VL-bus, 9440AGi VL-bus/PCI/on-board, 9660XGi, 9680XGi) on the
  core (`tgui_core_*` in `vid_tgui9440.c`). PCI INTA is the VGA retrace interrupt (CR11), level-triggered, through the core's
  new `irq_hook` (a card whose retrace interrupt is not ISA IRQ 2/9 gets 1 while it is out, 0 once not); the old code raised
  INTA while old-mode SR0E bit 6 was clear and never dropped it, which hangs the Oak CD-ROM driver's shared handler in WfW
  on the 9440 PCI (the old core still does). The 96xx 16-bit pixel bus in 256 colours (`tgui_core_bus16()`: CR38 bit 0,
  GR05 bit 6, CR2A bit 6) keeps the full pixel clock despite 3DBh bit 5 and carries two pixels a clock (9660 mode 107h
  75 Hz; the old core garbles 1280x1024x256). 9440 high colour by CR29 bits 4/5; the 9400CXi's paging, DAC, old-mode 64 KB
  banks and VL-bus banks follow the books. Test: TGUI, TGUI.OldCore. Report:
  `Reports\VGA core - Trident TGUI 2026-12-20.md`.
  2026-12-21 (branch `vga-virge`): the S3 ViRGE family (ViRGE, /VX, /DX, /GX, /GX2, /MX, /MX+, Trio3D and Trio3D/2X, the Ruby's
  and TC430HX's on-board chips) on the core (`s3_virge_core_*` in `vid_s3_virge.c`). `s3_virge_core_format()` gives the pixels a
  DCLK: 15/16 bpp on the ViRGE and DX (and the own primary stream but on the VX) is a byte a DCLK with the byte clock twice the
  PLL (the BIOSes' 110h/111h: 25 MHz, 200 characters, 60 Hz; seen in the BIOSes only); clock-doubled 8 bpp only on the GX2/MX with
  SR18 bit 7; CR67 0001 on the ViRGE to the GX is plain 8 bpp (BIOS 107h, 78.75 MHz). The streams processor's primary stream is
  `ext.fb` (CR67 bit 2 alone on the GX2/MX, MM81C0/81C4 by CR67 bit 3); the overlay, colour key and cursor
  go through the `pointer` hook. The core cuts a line wider than its 2048-dot output by dropping border characters before picture
  (STB VX / Stealth 3D 4000 1600x1200, whose short blank leaves 66 characters of border). Test: S3.VirgeCore,
  S3.VirgeCore.OldCore. Report: `Reports\VGA core - S3 ViRGE 2026-12-21.md`.
  2026-12-21 (branch `vga-bank-limit`): a bank past the card's memory reaches nothing, as in the old core: with a bank
  (not 0) set, an offset whose byte address (times four outside chain 4) through `decode_mask` is at or above `vram_max`
  is a lost write and an FFh read (`past_mem()`, `vgacore_path_t.olimit`/`oshift`), logged once per card ("VGA core: ...
  past the N KB"). Before it banks wrapped (`pmask`), and the ELSA Winner 2000AVI/3D's BIOS, sizing its memory with CR6A
  7Fh/5Fh/3Fh and a walking bit, found 8 MB on a 4 MB card (CR36 68h; a black 64x64 pointer in Windows). Cards whose
  `decode_mask` is their memory (the C&T 65550/65554, whose BIOSes size it by the wrap) still wrap; EGA and the cards' own
  `ext.mem_org`/`ext.mem_map` are untouched. On master the wrap had S3 BIOSes (928 to Trio64V2, ViRGE) report too much
  memory in CR36 (34 boards); now as the old core. The TGUI's core register path applies every CR21 write (its 2 MB VLB card
  starts with bit 4 set and `decode_mask` unset). Report: `Reports\VGA core - missing BIOSes and bank limit 2026-12-21.md`.
  2026-12-21 (branch `vga-verite`): the Rendition Verite (V1000, V2100, V2200, CT6240) on the core (`verite_core_*` in
  `vid_verite.c`). The native CRTC (CRTCCtl bit 12 outside VGA mode) is `ext.fb` with CRTCHorz's porches
  (14:9 back, 23:21 front); the RISC's big-endian pixels need the core's `ext.fb_swap` (display reads swap
  bytes within the word: 3 at 8 bpp, 2 at 15/16); CRTCStatus is read from the core's beam in native mode;
  the Bt485 / V2x00 pointer through the pointer hook. On the core 3B0h-3BFh stay installed (the old svga remaps them at
  each Misc write, the core decodes them itself; the AGP V2200's mode Fh lost its CRTC writes) and `VGACORE_BLANK_CLIP`
  (the V2x00 BIOS's mode Dh blanks at the display end with a skew of 1). Test: Verite.VgaCore, Verite.VgaCore.OldCore.
  Report: `Reports\VGA core - Rendition Verite 2026-12-21.md`.
  2026-12-22 (branch `vga-cyberpro`): the IGS CyberPro 2000 and 2010 on the core (`cyberpro_core_*` in
  `vid_igs_cyberpro.c`). The 3CE index keeps all eight bits (`cp->gr_idx`): 10h and up stay the card's extended registers.
  The timing hook gives 3CF/11's tenth vertical bits and interlace (`ext.ilace`), 3CF/10 the start address's 19:16, 3CF/15
  the offset's 9:8, 3CF/77 the packed depths (8 bpp `pix8` 1, high colour `pix8` 3 through the palette by component unless
  the RAMDAC bypass is on). Interlaced vertical registers hold a field's lines, as IGS's NT4 driver programs them. The
  sprite and video window come through the pointer hook, the VGA retrace interrupt through `irq_hook` to INTA. Old-core
  bugs found: Linux `cyber2000fb` at 8 bpp (3CF/77 = 01h with AR10 = 01h) runs its pixels through the attribute palette,
  and NT4's pointer is striped in interlaced modes. Test: CyberPro.VgaCore, CyberPro.VgaCore.OldCore.
  Report: `Reports\VGA core - IGS CyberPro 2026-12-22.md`.
  2026-12-22 (branch `vga-rage128`): the ATI Rage 128 family (Xpert 128, Rage 128 Pro, All-in-Wonder 128 Pro, Rage Fury
  MAXX) on the core (`rage128_core_*` in `vid_ati_rage128_display.c`; `dev->core`). The extended CRTC is `ext.fb` (4-32 bpp,
  borders in OVR_CLR, the palette in the path at every depth, double scan, interlace as frame counts halved per field);
  CRTC_OFFSET loads at vtotal (or vsync start with CRTC_GEN_CNTL bit 18), FLIP_CNTL flips at a horizontal blank from the
  line callback, VLINE/VBLANK/VSYNC come from the core's callbacks and beam. The core gained `fb_map` (`ext.fb_mapped`,
  `ext.fb_mask`): a card maps each display word the core walks, for tiled scan-out and the GPU backend's present
  snapshots past the guest's memory. 320x200 double-scanned modes keep the old code's doubled pixels (`dot_div` 2, clock
  halved). 3B0h-3BFh stay installed on the core, which gets the port as it came. The A0000h window's handlers charge the
  card's bus time themselves before the core's `*_at()` helpers, which charge nothing (as the Mach64's): a new card that
  calls them must too. Tests: Rage128.Core, Rage128.Core.OldCore. The MAXX needs the `RAGE128_MAXX` CMake option.
  Report: `Reports\VGA core - ATI Rage 128 2026-12-22.md`.
  2026-12-22 (branch `vga-savage`): the S3 Savage3D (STB Nitro 3200 PCI/AGP) and Savage4 (every board of `savage4_agp`) on
  the core (`savage_core_*` in `vid_s3_savage_core.c`, #included by `vid_s3_savage.c`; `dev->core`). Enhanced modes are
  the core's packed path; the primary stream (CR69 bit 7) is `ext.fb` with the start from MM81C0/81C4 by PBS (bit 23 on the
  Savage3D, bit 25 on the Savage4: the old code's MM81CC bit 0 was wrong, fixed on both cores) and tiled scan-out through
  `fb_map` (`savage_tiled_addr`); the PSFC 2x stretch is a `line_render` hook; the cursor and the overlay
  (`savage_overlay_compose()`, shared with the old code) are the pointer hook. The engines mark `changedvram`, so the
  pointer hook asks the core to redraw lines whose pages are marked and `savage_core_vsync` ages them. The Savage3D's CR67
  20h/40h keep the old code's two clocks a pixel (`dot_skip` 2, clock x2). CR31 bit 3 addresses the display by dwords in
  graphics modes only (the STB BIOS leaves it set in its 132-column text modes). SR1B bit 3 (gamma) uses the core's
  `hicolor_lut` 2: a 15/16 bpp field indexes the palette widened by repeating its top bits (S3's driver loads an identity
  ramp). The VGA retrace interrupt now reaches INTA (CR32 bit 4); SR29 bit 4 is N bit 6 on both chips (fixed on both cores).
  The core keeps AR index bit 5 (PAS) in `attraddr`: a card's "index above 14h" test must mask it (the ViRGE port had the
  same bug). The Savage4's BCI page flip (A0000000h) is taken at once on the core too, as the old code takes it (S3's
  Direct3D driver redraws the old front buffer right after: latched at VSYNC, the cube showed in bands); the line under
  way keeps its frame start (`core_line_fb`). Tests: S3.SavageCore, S3.SavageCore.OldCore. Report: `Reports\VGA core - S3 Savage 2026-12-22.md`.
  2026-12-22 (branch `vga-i740`): the Intel i740 on the core (`i740_core_*` in `vid_intel_i740.c`; `dev->core`). The card
  keeps the CRTC index's eight bits (CR30-CR70 its own, with the old masks), the GR index's (GR10 and up), XR/MR and the
  extended palette. The timing hook gives, under XR09 bit 0, CR30-33's vertical bits 11:8, CR35/CR39's horizontal bits,
  CR41's offset bits, CR70 interlace and `spare_disp` (the BIOS's extended modes start blanking at CR02 = CR01 with CR39
  clear); in GUI mode (XR40 bit 0) `ext.fb` from the extended start, XR81's depth and XR82 bit 3 through the palette
  (`hicolor_lut`). The start is loaded in the svga's vsync callback into both `ext.fb_start` and `fb_latch` (the core
  latches `fb_latch` just before calling it). The cursor and overlay come through the pointer hook; no VGA interrupt
  (`VGACORE_NO_IRQ`, the HiQV's "phantom" one). Old-core bugs found: VESA 121h garbled, Windows 2000's 1280x1024 split by
  a line compare the old code applied to the frame buffer, XR82 ignored. Tests: I740.VgaCore, I740.VgaCore.OldCore.
  Report: `Reports\VGA core - Intel i740 2026-12-22.md`.
  2026-12-22 (branch `vga-laguna`): the Cirrus Logic Laguna (GD5462, GD5464, GD5465 PCI/AGP) on the core (`laguna_core_*`
  in `vid_cl_gd546x.c`). With VS_CONTROL EXT_DISP, or a format above 8 bpp in the BIOS's banked VESA modes, the screen is
  `ext.fb` (start from the CRTC or the secondary start in KB, pitch from CR13/CR1B/CR1D or the tile pitch); cursor, YUV and
  AccuPak screens, video windows, signature generator and the auto-BitBLT poll go through the pointer hook
  (`laguna_overlays()`, shared with the old core's `laguna_vw_render`). The core follows the books where the old code did
  not: CR1E bit 4 HSS[8], CR1B bit 5 blanking by display enable, CR1B bit 1 clear a 16-bit character counter, the 5465's
  Format 15:14 a VCLK postscale (inferred to matter nowhere: its drivers write 0). 3B0h-3BFh stay installed on the core.
  The 2D/3D engines, host data, display lists, V-Port and the GPU lane's read-back mark or invalidate what they write.
  Test: Laguna.VgaCore, Laguna.VgaCore.OldCore. Report: `Reports\VGA core - Cirrus Laguna 2026-12-22.md`.
  2026-12-22 (branch `vga-sis6326`): the SiS 6326 (PCI, AGP, the M747's on-board), the 530/620's 6306 and the 5597/5598's
  VGA on the core (`sis6306_core_*` in `vid_sis6306.c`; `dev->core`). The timing hook takes SR0A/SR12's extended counts,
  SR06 D5 interlace (a write that changes it recomputes the timing), SR38 D2 (no line compare), CR02 = CR01 as `spare_disp`,
  and the enhanced modes (SR06 D[4:1]; the 530's 32 bpp by SR09 D7) as packed pixels; SR0B D7 clear is red first. SR07 D2
  is the reverse of the books: *set*, the palette corrects high colour (`hicolor_lut` 2, the fields widened as the old
  code indexed the driver's ramp; every BIOS high-colour mode leaves it clear with a 6-bit palette, SiS's Windows driver
  sets it with an identity ramp). Start bits from SR27/SR26; banks by SR0B D3. Cursor and video window through the
  pointer hook (`sis6306_overlay_line()`/`sis6326_overlay_line()`, shared with the old code), the retrace interrupt to
  INTA. The card decodes 3A0h-3DFh by the PCI I/O enable alone, so 3B0h-3BFh needed nothing. Old-core bug found: VESA
  10Dh/10Fh (SR01 bit 3) shown as 640 single pixels. Text modes are 720 wide on the core (9-dot characters), 640 on the
  old. Tests: SiS6326.VgaCore, SiS6326.VgaCore.OldCore. Report: `Reports\VGA core - SiS 6326 2026-12-22.md`.
  2026-12-22 (branch `vga-permedia2`): the 3Dlabs Permedia 2 (every BIOS of `glyder_max2_pci` and `glyder_max2_agp`) on the
  core (`p2_core_*` in `vid_permedia2.c`; `p2->core`). The VGA unit: SR05 bit 3 clear blanks the VGA's picture, bits 4/5 send
  3C6h-3C9h to the TVP4020's other groups, bit 2 the CR11 retrace interrupt (IntFlags bit 31 and INTA; the old code has none),
  bit 7 reads 0; GR09 bit 7 Mode640: BankA/BankB for A0000h/B0000h (`cpu_bank`), bit 6 the start's bit 16, chain-4 256 colours
  as `col8`. SR01 bit 3 with a clock above 40 MHz is the DAC's divider: half the dot clock, a dot a pixel (`half_dots` made
  VESA 101h 1280 wide). The VTG (VideoControl Enable with the DAC's graphics mode, as the old code decides) is `ext.fb` from
  ScreenBase (64-bit units, latched at vblank), its raster from HbEnd/VbEnd as lengths (the drivers'), vsync VsStart + 1 lines
  past the display, no border; the TVP4020 cursor through the pointer hook. Every BIOS reports 512 KB and modes 100h/101h only
  to VBE on both cores (the BIOS's). Win2000's shadowed pointer (render 3040h: SyncOnHostData with Texel0 words) goes through the 3D units, the host texel in place of the texture read (branch `p2-host-texel`, both cores; it was a black square).
  Tests: Permedia2.VgaCore, Permedia2.VgaCore.OldCore. Report: `Reports\VGA core - Permedia 2 2026-12-22.md`.
  2026-12-23 (branch `vga-i128`): the Number Nine Imagine 128 family (Series 1, Series 2, Series 2 EXTVGA, Revolution 3D,
  Revolution IV PCI/AGP) on the core (`n9_core_*` in `vid_n9_i128.c`). The internal VGA's ports and memory go to the
  core (3B0h-3DFh all registered: the core decodes the mono CRTC itself; MODE MONO and VESA 10Fh were 320 wide without),
  the GD5424 companion boards keep it. The I128 CRT is `ext.fb` through the timing hook: horizontal values in VCLKs of
  (the DAC's pixel port / bpp) pixels, HSFT as a doubled dot, CRT_ZOOM, DB_ADR at the vertical blank (at once before the
  sync), DB_PTCH, interlace, stereo and zoom beyond 2 through the pointer hook, which also draws the RGB52x/TVP3025
  cursors (`tvp3020_cursor_line()`, new). High colour: RGB52x indirect (0Ch DCOL 00, SPR/CNT 0) is `hicolor_lut` 1, or
  2 with ZIB/LIN (Number Nine's I2 writes 06h with an identity ramp: white 255); the Revolution IV is direct at 15/16
  bpp whatever 0Ch says (REV4 writes 06h but loads no ramp); both inferred. Memory windows, engines, DLP, host DMA and
  the 3D engine mark the core's buckets (the 3D context's `mark()` callback). Tests: N9I128.VgaCore, N9I128.VgaCore.OldCore.
  Report: `Reports\VGA core - Number Nine Imagine 128 2026-12-22.md`.
  2026-12-23 (branch `vga-banshee`): every card of `vid_voodoo_banshee.c` (Voodoo Banshee PCI/AGP, Voodoo3 1000-3000 PCI/AGP,
  the MS-6168's on-board one, the 3500 TV, Velocity 100/200) on the core (`banshee_core_*`; `banshee->core`). The desktop
  (vidProcCfg bit 0) is `ext.fb` from vidDesktopStartAddr, the stride 15 bits (x128 tiled, the 128-byte x 32-line tiles through
  `fb_map`); 16 bpp through the CLUT unless bit 10 bypasses it, the CLUT's upper half by bit 12 (core `ext.lut_base`), 2X mode
  `hmul` 2 with the dot clock doubled, half mode each line twice (core `ext.fb_half`, which stands in for CR09's double scan, not
  on top of it: VESA 10Eh/10Fh set both). CR1A bits 0/2/4/6 are bit 8 of the horizontal total, display end, blank and sync
  start, CR1B the vertical bit 10; vgaInit1 bit 20 packed chain 4; Misc clock 3 the PLL. The cursor (top left at hwCurLoc - 63;
  the old code - 64) and the overlay (the old code's drawing) through the pointer hook; vidCurrentLine from the
  beam; the retrace interrupt stays the card's (`VGACORE_NO_IRQ`); 3B0h-3BFh always installed. The old code swaps red and blue
  in 16 bpp through the CLUT. Tests: Banshee.VgaCore, Banshee.VgaCore.OldCore. Report:
  `Reports\VGA core - Voodoo Banshee 2026-12-22.md`.
  2026-12-23 (branch `vga-i81x`): the Intel 810/815 graphics (`i815_gfx`, `i810_gfx`, `i810e_gfx`, `i810dc_gfx`, on-board) on the
  core (`i81x_core_*` in `vid_intel_i81x.c`; `dev->core`). The card keeps the CRTC and GR indexes' eight bits; CR80 bit 0 gives
  CR30-33/35/39/70 (vertical bits 11:8, total bit 8, blank end bit 6, interlace) and `spare_disp`, CR41 the offset's 11:8
  always; CR80 bit 1 as PRM 9.6.39 has it (set: 3C0h the index alone, 3C1h the data; clear: 3C1h writes nothing). GUI mode
  (PIXCONF bit 0) is `ext.fb` from CR42:CR40:CR0C:CR0D (latched at VSYNC after CR40 bit 7), depth PIXCONF 19:16, bit 27
  through the palette at 16/24 bpp (`hicolor_lut` 2; the old code ignores it). The frame buffer is behind the fences and the
  GTT: the pointer hook gathers each display line into a shadow at draw 0, which the core reads through its new `fb_mem`
  (in place of `vram[]`; lines read from it are never skipped), then draws the overlay and cursor at draw 1.
  `VGACORE_NO_IRQ`, `VGACORE_PACKED_C4`. Black 32x32 pointer at 8 bpp under Win2000 on both cores (CURBASE physical, open).
  Tests: I81x.VgaCore, I81x.VgaCore.OldCore. Report: `Reports\VGA core - Intel i81x 2026-12-22.md`.
  2026-12-23 (branch `vga-nv`): the NVIDIA family on the core -- NV1/STG2000 (`nv1_core.c`), RIVA 128/128 ZX
  (`nv3_vga_core.c`), TNT/TNT2/Vanta/GeForce 256 (`nv4_vga_core.c`); `dev->core`. Their timing hooks give the extended
  CRTC (CR19 start and offset, CR25 vertical bits 10 and, with CR1A bit 2 clear, the blank end's bit 6, CR2D, CR41) and
  the extended depths as `ext.fb` (`pix8` 3, the CRTC's pitch, start latched at the vertical sync, `spare_disp`); CR1A
  bit 2 clear turns line compare off, and in frame-buffer modes the line compare restarts from address 0 (the new core
  option `ext.fb_split`). The RIVA 128 decodes 3B0h-3BFh on the core (until then every mode after 7 stayed 720x400),
  and indexes its gamma ramp at 15/16 bpp by the widened field (`hicolor_lut` 2: one colour step off the old code's).
  The NV1's native scan-out is `ext.fb` with `no_pas` (no palette address source), 32 bpp D1X1R10G10B10; its VGA
  function has no bank register, so DOS VESA 100h/101h/103h show only the first 64 KB on both cores. Cursors and
  overlays through the pointer hook. Tests: NV.VgaCore, NV.VgaCore.OldCore, NV3.VgaCore, NV1.VgaCore. Report:
  `Reports\VGA core - NVIDIA 2026-12-22.md`.
  2026-12-23 (branch `vga-xga`): the IBM XGA (`vid_xga.c`: the MCA XGA, `[Video] xga = 1`, and the INMOS XGA ISA card) on the
  core. One `svga_t`, the VGA's (the host card's for the MCA XGA, its own for INMOS), with the XGA on `svga->xga`. The XGA
  takes the monitor from inside the VGA's timing (`svga_coproc_recalctimings()` -> `xga_recalctimings()`, its own poll on
  the timer): the core then stops its line (`line_running` 0, or catch-up drew VGA lines into the XGA's frame) and starts
  its poll again when the XGA lets go. The XGA's "give the VGA its handlers back" is `xga_vga_mapping()`: the core's
  (`vgacore_restore_mapping()`) on a core card. The core's memory handlers call the XGA's memory size test through
  `vgacore_xga_write_test`/`_read_test` (set by `xga_init()`), its GR06 64 KB A0000h map turns the XGA off as the old
  `svga_out()` does, and its 3BAh/3DAh read takes the MCA XGA's 8 ISA cycles. The INMOS card's VGA is
  `vgacore_init()`ed in `svga_xga_init()` and its ports go to `vgacore_out/in()`; the MCA XGA is on the core whenever its
  host card is. Display code unchanged. WfW 3.11 needs its own XGA.DRV/VDDXGA.386/V7VGA.3GR (Windows 3.1's VDD under WfW
  gives "Incorrect system version" at every DOS box). Test: XGA.VgaCore, XGA.VgaCore.OldCore. Report:
  `Reports\VGA core - IBM XGA 2026-12-23.md`.
  2026-12-22 (branch `vga-p9100`): the Weitek P9100 boards (Diamond Viper SE, DSystems Papilio) on the core (`p9100_core_*`
  in `vid_p9100.c`; `p9100->core`; the Power 9000 Viper VLB stays on the old code). The timing hook picks the display by
  CONFIG65 MODESELECT: the W5286 VGA (CR08 bit 7 a 128K-word wrap, SR05 bit 3 or RGB528 71h bit 5 interlace with the
  vertical counts halved to a field's and the blank end clamped to it, SR05 bit 7 the dual start address from CR1A-1C,
  GR0C's packed formats) or the native CRTC as `ext.fb` (a CRTC clock one 64-bit word, blanked by SRTCTL bit 5 clear). The
  RGB525/528 pixel port's formats are the core's `hicolor` fields, SWAP_WORD (72h bit 4) the `fb_map` (`ma ^ 1`), the
  cursor and the coprocessor's `changedvram` marks the pointer hook. 3A0h-3BFh stay installed on the core; RGB528 palette
  reads step the core's DAC address back and on again. Old-core bug: VESA 105h (1024x768 interlaced) black below line 512.
  Windows 98 SE with Weitek's p9x00 2.24 at 800x600x8/32 and 1024x768x16 the same on both cores. Tests: P9100.VgaCore,
  P9100.VgaCore.OldCore. Report: `Reports\VGA core - Weitek P9100 2026-12-22.md`.
  2026-12-25 (branch `vga-wd90c3x`): the Western Digital WD90C31 (with its SpeedStar 24X BIOS and the Sensation!'s on-board
  one) and WD90C33 (ISA, VLB, the TriGem 486G's on-board one) on the core (`paradise_core_*`; the engines in `vid_wd90c31.c`,
  `vid_wd90c33.c`). The display, the CPU and the drawing engine share one address rule, exported as `vgacore_org_addr()`; the
  engines address memory through it and mark what they change with `vgacore_mark()`. New core options: `ext.org_a16` (word mode's A16 to
  MA0), `ext.ma_19` (the C33's second megabyte), and `ext.packed` with a WD organization (the C33's doublewords are linear).
  Both pointers are the core's `pointer` hook, latched per frame. PR18's bits lock with PR3/CR11, PR20 unlocks on X1X01XXX.
  PR11 bits 7-4 are straps: F0h on ISA, 70h on the local bus and on board (bit 7 low = local bus; the C33 BIOS then drives
  2DF1h). With the ISA straps the C33 BIOS picks its 72 Hz tables where the old code gave 60/70 Hz. 512 KB on a C30/C31 sits on
  half the bus (`paradise_core_half_bus()`: maps 2 and 3 empty on the 32-bit path; the BIOSes size memory by it); a 512 KB C33
  fills the bus. A 256 KB C31 and a 512 KB C33 say so in their BIOS's configuration byte (119h, 146h, patched at init). PR11
  bit 5 also makes WD's Windows drivers send colour patterns through the C31's data port, a doubleword a line.
  Tests: WD90C3x.VgaCore, WD90C3x.VgaCore.OldCore. Report:
  `Reports\VGA core - WD90C31 and WD90C33 2026-12-25.md`.
  2026-12-23 (branch `vga-matrox`): the Matrox cards on the core. The Mystique family (Millennium 2064W, Mystique
  1064SG/220, Millennium II 2164W, G100, G200; `vid_mga_core.c`, included by `vid_mga.c`) and the DUBIC-less boards (Ultima,
  Ultima Plus = Atlas/Athena: `vid_mga_athena_core.c`; Impression Plus, PC-9821A-E11: `vid_mga_impression_core.c`; their
  CRTC rules shared in `vid_mga_crtc.h`); `mystique->core`. Power Graphic mode is `ext.fb` (pitch, start, maxscan and
  XZOOMCTRL zoom, interlace from the CRTC and CRTCEXT; from the 1064SG on a new start counts from the next line, through
  `fb_latch`); VGA mode is the core's own, CRTCEXT4 the bank. The card raises its own vertical interrupt (`VGACORE_NO_IRQ`).
  High colour through the palette is `hicolor_lut` 1 on the TVP3026, 3 on Matrox's DAC (new: each 5/6-bit field through the
  entry of that number). In Power Graphic mode the A0000h window is direct access (new core option `ext.direct`: no bit
  mask, map mask, write or read modes): the Millennium II's and G100's BIOSes leave the line's length in GR08 at 1280x1024
  and up, and the old core lost the masked bits. The G200's CRTCEXT7 keeps only bit 0 and CRTCEXT6 bits 77h (both cores): its
  BIOS writes A0h there and refuses every VESA mode if it reads back. 800x600 modes 6Ah/102h blank from their last character
  (`spare_disp`). On ISA and VLB boards the Power Graphic window sits at AC000h while the VGA is off or at B0000h: a DOS
  program that fills A0000h-AFFFFh in text mode writes the card's registers. The Ultima boards on both cores: ports 3B0h-3DFh
  only while CONFIG `vgaen` is set (Matrox's MGA.VXD tests 3C4h before it switches to VGA: DOS boxes stayed blank), and a
  STATUS read in DMA BLIT Read mode waits for the FIFO (NT4's driver takes busy after a one-dword IDUMP for a failure).
  Athena VGA modes (`mga_athena_crtc_vga()`): with HR256 the address counter counts 8 pixels (MGAVESA.COM's 100h-105h),
  CR02 = CR01 keeps the last character, and outside the 256-colour modes the page register's bits 3:2 pick the 64 KB page
  (`mga_athena_vga_bank()`, both cores: 104h had no rows from 512 down). The old core draws 100h, 101h, 103h, 104h wrong.
  Tests: MGA.VgaCore, MGA.ImpressionCore and
  their .OldCore. Report: `Reports\VGA core - Matrox 2026-12-23.md`.
  2026-12-25 (branch `vga-neomagic`): the NeoMagic MagicGraph 128ZV (NM2093; the add-in card, in the card list since
  2026-12-26, and the on-board version, in no machine yet) on the core (`neomagic_core_*` in `vid_neomagic.c`; `dev->core`). GR90's packed modes are
  chain 4 memory (`VGACORE_PACKED_C4`) with GR0E/GR0F start and pitch; CRTC bits past CR18 as neofb and XFree86 have them;
  15/16 bpp fields are widened by their top bits. Memory: 1152 KB fitted, 2 MB decoded (`ext.vram_limit`); GR15 is the bank
  in 16 KB units, and with GR11 bits 1:0 = 01 GR16 the write bank (both cores). The chip's planar reads: a wide one takes the
  latches of one lane, and GR05 bit 4 alone drops A0 for the latches (`neomagic_core_planar()`; IBM's needs GR06 bit 1).
  3C8h names the next palette entry while one is read. `spare_disp` always: the VBIOS starts blanking at the last character
  of its 800x600 and 1024x768 modes. The panel path keeps its own frame, scaling, centring and DSTN simulation: the core
  draws the picture and `svga->panel_blit` (optional, in `blit_frame()`) puts it on the panel. The low resolution bits
  (SR01 bit 3, AR10 bit 6) show doubled pixels, 640 wide. No vertical interrupt (`VGACORE_NO_IRQ`). Tests:
  NeoMagic.VgaCore, NeoMagic.VgaCore.OldCore. Report: `Reports\VGA core - NeoMagic 2026-12-25.md`.
  2026-12-25 (branch `vga-gfx-blink`): graphics with AR10 bit 3 blink on every card and the EGAs, as on the old core
  (`ser_ctx_build()`: pixel bit 3 blinks where plane 3 is set or AR12 leaves it out, and is 1 where it is clear), so mode Fh
  blinks; before, plane 3 only came and went, and mode Fh stood still. Not in a card's own frame buffer (`ext.fb`), in pixels
  of two bits (`ext.pix2`) or in high colour. Matrox's VGA modes and Tseng's
  16-colour modes blink too (the old core never blinks them: `disable_blink`, `svga_render_4bpp_tseng_highres()`).
  Test: `test_graphics_blink()` in `vga_core_test.c`. Report: `Reports\VGA core - graphics that blink 2026-12-25.md`.
  2026-12-26 (branch `vga-mono-ports`): on the core a card keeps 3A0h-3BFh installed whatever Misc Output bit 0 says (the core
  decodes 3Bxh and 3Dxh itself; the old core maps them again at each Misc write): Mach64, S3, ViRGE, Mach32 PCI, C&T
  65550-69030, OTI-067/077 (46E8h) and WD90C20 (3C3h) now do (the NV4 maps its own again when bit 0 changes). The C&T's own registers at 3D0h-3D3h don't move
  with bit 0 (`chips_69000_mono_port()`): its BIOSes blank through them, and modes 7 and 0Fh stayed black on both cores.
  Tests: `test_io_map()` with `tests/video/vid_io_count.h` (counts what a card installs) in the tests of these cards.
  2026-12-25 (branch `vga-p9000`): the Diamond Viper VLB (Oak OTI-087 + Weitek Power 9000, ICD2061A, Bt485) on the core.
  The core's timing hook asks the Power 9000 first (`p9000_core_vgacore_timing()` in `vid_p9100.c`): while SR12 bit 4
  shows it, its screen is `ext.fb` from HRZT/HRZBR/HRZSR and VRTT/VRTBR/VRTSR in 32-bit CRTC clocks (4/2/1 pixels at
  8/16/32 bpp by the Bt485's depth), the pitch from SYSCONFIG, `c->fb_mem` its own frame buffer (so the drawing
  engine's writes need no marking: lines from `fb_mem` are never skipped), blanked while SRTCTL bit 5 is clear;
  otherwise the OTI-087's timing. The dot clock is the ICD2061A's by Misc bits 3:2, doubled by the Bt485; the
  Bt485's cursor through the pointer hook in either picture. The Viper keeps its own sequencer index for SR12 (the
  core's is 3 bits). Fixed on both cores: the 3CDh window at A0000h opens only while SR12 bit 2 is set (the BIOS
  leaves 3CDh = 10h and closes the window with that bit: DOS 12h/13h and Windows 95 Safe Mode were garbled), and the
  Oak's screen off (SR01 bit 5, set by Diamond's Windows 3.1 driver) does not blank the Power 9000's picture (core
  `ext.no_scroff`, old code `svga_t.no_scroff`). Tests: P9000.VgaCore, P9000.VgaCore.OldCore. Report:
  `Reports\VGA core - Weitek Power 9000 2026-12-25.md`.
  2026-12-26 (branch `sp-p273`): the Viper PCI on the core too, the same code; its ports go through `viper_pci_out/in()`, which
  ask `viper_seqaddr()` for the sequencer index (the core's keeps 3 bits). Fixed on both cores: with memory off in PCI Command a
  write to 3C2h or GR06 opened A0000h again. The same test runs both Vipers (`viper-pci-1mb/2mb`, `test_pci()`). Not Beige's:
  in 16 colours Windows 9x's desktop is striped and 1280 wide after a full-screen DOS box, because Diamond's VIPERMIN.VXD puts
  SR11's value back into the sequencer index, and vga.drv then writes its map mask into SR01. Report:
  `Reports\Small points - P273 2026-12-26.md`.
  2026-12-26 (branch `sp-p302`): `p9100_cmd_quad()` takes pixel centres at whole coordinates (it took y + 0.5 and x + 0.5, so
  slanted edges were a pixel off: NT 4's driver draws polygons with quads). A set bit of the Power 9000's quad pattern is a
  source of 1 (`test_quad_pattern`): NT's driver and XFree86 agree. Diamond's Windows 9x driver 2.15 loads the two colour
  registers the Power 9100's way round for it, so its opaque hatch and mono pattern brushes have swapped colours on a
  Power 9000 at 8 bpp: not Beige's. `VPRMODE SVESA` wants `memconfig=2` in its VIPER.INI; it doesn't ask the card. Report:
  `Reports\Small points - P302-P304 2026-12-26.md`.
  The choice of core is the user's: Preferences > Cores (`qt_preferencescores.cpp`; `vga_legacy_core` in `[Emulator]`, default 0 =
  new), read through `vgacore_legacy_forced()` when a card is made, so at the next hard reset. `BEIGE_VGA_LEGACY_CORE` (1 old, 0 new)
  wins over it. The page is not in the VM manager's window. A card moved to the core must keep its old path and ask
  `vgacore_legacy_forced()` at init.
  Report: `Reports\VGA core - Realtek, ET3000AX and ATI 18800 2026-12-18.md`.
- Speed light in Settings (2026-12-20, branch `speed-light`): green, orange or red at the bottom left for how likely the host is to
  keep the chosen machine at 100% (`qt_speedlight.cpp`, in the dialog's footer: `PagedDialog::setFooterWidget()`). The test is a hidden
  `Beige.exe --host-speed <file>` (`hostspeed.c`: a bare CPU and 16 MB, no ROMs or board; about 2 s; `--host-speed-check` compares the
  recompiler with the interpreter), as the emulator's state is global. Its guest code is `tools/hostspeed/` (`build.sh` makes
  `hostspeed_guest.h`), its Vulkan test `video/hostspeed_gpu.comp` (`scripts/regen-hostspeed-gpu-spv.sh`). The result is the host's, not a
  machine's, so it is kept in `host-speed.ini` in the per-user Beige folder, not in `beige.cfg`. The estimate and the video cards' figures are in `hostspeed_estimate.c`: add a
  card there when it has been timed (3DMark 99, `gpu_raster` off and on; the RIVAs, Rage 128, i81x and G100 on 2026-12-20, report
  `Reports\3D card timings for the speed light 2026-12-20.md`). The G200 stays unmeasured: its 3D is drawn
  since 2026-12-27 (GLQuake 640x480 at about a fifth of real time on the i7-12700K) but was not timed with 3DMark 99. A script that sets a card's option writes it to `[<card> #1]` (onboard: `[<card>]`): without the
  `#1` an add-in card ignores it once the numbered section exists. Changing the guest code, the shader or the recompiler's speed needs `HOSTSPEED_VERSION` raised and
  the `HOSTSPEED_REF_*` values measured again on the i7-12700K with no build running. The timer list may not go empty: a bare CPU
  needs two timers. Test: HostspeedEstimate. Report: `Reports\Speed light in Settings 2026-12-20.md`.
- Sega Teradrive / IBM Teradrive, the PC side (2026-12-24, branch `teradrive`; machine `teradrive`, 286 at 10 MHz; report
  `Reports\Teradrive stage 1 - PC side 2026-12-24.md`, the plan for the rest in `Teradrive integration
  feasibility 2026-12-24.md`). `src/device/teradrive_bus.c` is the IBM 79F2661 bus switch, ports 1160h-1167h, with an 8 KB
  window at CE000h onto the 512 KB ROM or the 68000's address space (the bridge: below). ROMs `machines/teradrive/bios-27c010.bin` (system and
  video BIOS) and `tru-27c800.bin` (font, ROM disk with the Sega menu). The KBC (8042, IBM 1513) is not dumped: generic.
  RAM is 512 KB on board (bank 0) plus a 128 KB, 512 KB or 2 MB card (bank 1): 512, 640, 1024 or 2560 KB; a size
  between is the lower one (`wd76c10_teradrive_banks()`), and a 2 MB card comes first in the address space.
  WD76C10LP (`wd76c10lp_teradrive_device`): 9872h, A072h, and FC72h bit 0 = 1 (the BIOS halts on 0; not in the data sheet).
  For every WD76C10 machine (the MegaPC too): F073h takes DAh as a byte or a word and any other value locks again (byte
  and word had separate locks and both had to be set), and FC72h floats while locked, as the data sheet has it: Quadtel's
  SEGAEMS.SYS tells the chip by its bit 15 toggling and said "Not a WD76C10 system board"; an odd word access to
  RAM is two byte cycles. WD90C10 (`paradise_wd90c10_teradrive_device`): the WD90C11 without the name in CR31-CR37 (FFh) and
  with SR10 bit 2 fixed at 0; its clock select is wired so that the IBM modes get 25.175 and 28.322 MHz (70.09 and 59.94 Hz).
- The Teradrive's Mega Drive (2026-12-24, branch `teradrive-md`; report `Reports\Teradrive stage 2 - Mega
  Drive 2026-12-24.md`): BlastEm (GPL 3 or later, libretro/blastem b910633) in `src/device/blastem/`, used only through
  `megadrive.h`. **Never add that folder to the include paths** (its `io.h` hides the system's); `names.h` is put before
  each of its sources and renames every global, so a new global function there needs a line in it. `m68k_ops*.c`,
  `m68k_table.c` and `z80.c` are generated: change `m68k.cpu`/`z80.cpu` and run `gen_m68k.py` (about 30 s; the same
  output every time). Chips as in the machine: discrete YM3438, 315-5313, 128 KB of video RAM (BlastEm's 128 KB mode was
  wrong and is corrected against Nuked-MD), 16 KB of Z80 RAM.
  It starts when the BIOS writes 1164h bits 0 and 1 (07h), which it does with the front switch on Mega Drive (the
  machine's Configure, `panel_switch = 0`, 1165h bit 0), and runs in 2 ms steps of Beige's timer (`tera_md_tick()`), 1 ms
  ahead so that the sound never runs short. 1164h bit 2 gives it the monitor (`svga_set_override()`). One cartridge slot
  (`machine_has_cartridge()` returns the number of slots; .md/.bin/.gen/.smd, up to 8 MB; a change is a hard reset);
  battery RAM is `nvr\<cartridge>.srm`. Pads are the joystick types `megadrive_3button`/`megadrive_6button`
  (`md_buttons`, no game port added); the keyboard is pad 1 too (`keyboard_pad`). Test cartridge, its generator and the
  rig scripts: `Test-Programs\Teradrive`.
- The Teradrive's bridge, one side at a time (2026-12-24, branch `teradrive-bridge`; report `Reports\Teradrive
  stage 3 - bridge 2026-12-24.md`). 1164h bit 0 stops the 286 (`cpu_hold`, looked at only by `exec386_2386()`: time goes on to
  the next timer) and lets the 68000 out of reset at 0, which is the ROM's page 21h (offset 43000h, Sega's own firmware: logo,
  licence check, unlock, reset) or, with bit 1, the cartridge; the 68000 gives the bus back by clearing it. While it is held
  the PC drives the Mega Drive's chips through the window (1163h bit 1; its words are byte-swapped against the 68000's), and
  the video and sound chips run on, about 35 ms of host time per emulated s on the i7-12700K. The keyboard is pad 1 only while the
  68000 has the bus. The front switch is live, not a reset setting: the toolbar's PC / Mega Drive pair
  (`src/qt/qt_teradrive_switch.cpp`, two buttons on Haiku; only on this machine) changes 1165h bit 0 and resets the machine at
  once. `BEIGE_TERADRIVE_LOG=1` logs the ports, `=2` the window too.
  Hard disk: `teradrive_hdc_device` (`hdc_xta_ps1.c`, 320h, IRQ 14, DMA 3; the Internal controller, fitted only with an XTA
  disk, since without a drive the BIOS stops with 1790). It is the PS/1's but for status byte 0 bit 5, which this BIOS
  (E000:1694) wants set. The BIOS knows drive types by geometry: use 921/2/33 (type 35, the Model 3's 30 MB drive). An IDE
  controller must be a card (the WD76C10LP leaves the IDE ports alone): `xtide_at` with XTIDE 2.x works from Sega's menu;
  `xtide_at_ps2` (1.1.5) hangs the menu's DOS, because the BIOS's ROM disk becomes drive 81h and that BIOS answers INT 13h
  AH=8 with its own count.
- The Teradrive's 68000 in the PC (2026-12-24, branch `teradrive-68k`; report `Reports\Teradrive stage 4 -
  68000 in the PC 2026-12-24.md`). While the 68000 has the bus: PC ports at AF0000h, PC memory at B00000h (the 1 MB bank in
  AE0003h), or at 0 with AE0001h bit 7 and the cartridge hidden; words are byte-swapped; the VDP's DMA and the Z80's bank
  window reach it as well. Time: `cpu_hold_run()` (`tera_hold_run()`) lets the Mega Drive run up to 2 ms ahead of the held
  286, and each access first moves the PC's TSC and timers up to the 68000 (`tera_pc_time()`), so that timers, retrace and
  interrupt requests are seen to the cycle; never go back to running it behind the PC. The waits (`HOST_DELAY`,
  `TERA_IO_WAIT`) are not measured on a machine, nor is DMA from PC memory without waits.
  Leaving `svga_set_override()` invalidates the VGA core's kept lines, or the other picture's stay on the screen.
  Tests: `Test-Programs\Teradrive\stage4`.
- The Teradrive's both processors at once, TV and back switch (2026-12-24, branch `teradrive-both`; report
  `Reports\Teradrive stage 5 - both at once and the TV 2026-12-24.md`). 1164h bits 1 and 3 (8Ah: F2 held at
  power-on with the back switch on RGB) run both, whatever bit 0 says; going between that and the 68000 alone resets nothing.
  The 68000 then reaches of the PC only AE0000h-AE0003h (AE0001h and 1163h: two handshake bits each way), the rest gives no
  DTACK and stops it; the 286's window times out. The 68000 runs at the 286's clock (`megadrive_dual()`, 10 MHz as Japanese
  Wikipedia has it; only the 68000, an assumption): BlastEm's divisor is whole, so it alternates 5 and 6 a quarter line
  (`md_dual_clock()`). `megadrive_run()` returns what it did not run when the 68000 itself switches to both.
  TV: a second monitor (`video_monitor_create_named()`, settings name "Teradrive TV") in View > Non-primary monitors, made
  and closed while the machine runs (`teradrive_set_tv()`, on the CPU thread; `tv` in the bus switch's section). RGB: the
  Mega Drive's picture always; VIDEO: what the VGA connector has, through `video_monitor_mirror()` at any line rate (a real
  TV shows only the 15 kHz modes; the BIOS picks 200-line modes there). 1165h bit 2 is the switch. All three (front, back,
  TV) are controls, not device options: there is no "Start as". Automation `monshot <n> <path>` takes a second display's picture.
  RetroSwim's C "hello" cartridge puts the VGA back on the monitor by itself (1164h = 83h). Tests: `Test-Programs\Teradrive\stage5`.
- The Teradrive's details (2026-12-24, branch `teradrive-details`; report `Reports\Teradrive stage 6 - details
  2026-12-24.md`). An access of the 286's to the 68000's bus that nothing answers costs it `TERA_TIMEOUT_CLOCKS` (8.3 us, an
  assumption: no source has the length) and sets 1165h bit 3; so does the PC's own memory or ports through that bus (`pc_dead`,
  only for the PC's own address: the Z80's bank window may ask for PC memory during the same access). While the 286 has the bus
  (`md->held`) refreshes and the Z80's bus use cost time only in an access of its own; they used to pile up for the next one.
  Z80: Toshiba's CMOS part. `q_op`/`q_prev` in `z80.cpu` keep this instruction and the one before for SCF/CCF
  (`z80_flags_3_5()` in `z80_util.c`: bit 5 ORed unless the one before set the flags), OUT (C),0 sends FFh, IN r,(C) sets its
  flags (BlastEm had left that out). The original Model 3 disk (921/2/33, DOS J5.0/V) boots from `teradrive_hdc_device` as it is.
  The keyboard port is PS/2: `machine_takes_keyboard()` keeps the AT and AX keyboards out of Settings and moves an old config to
  PS/2, so Teradrive rigs have `keyboard_ps2`, not the AT keyboard other rigs get. Tests: `Test-Programs\Teradrive\stage6`.

## Layout and the staged rig
The workspace is the folder this repository is checked out in (as `Github\`). Paths in this file such as `Reports\...`,
`Info\...` or `Work-Rigs\...` are in the workspace, not in the repository; `Beige-roms\` and `Roms\` are beside it.
The owner's ground rules, `Instructions\ground-rules.md`, take precedence over
anything here. Beside the repository:
- `Docs\` holds the working notes (`Markdown\`: NEXT-ADDITIONS, RELEASING, handoffs) and the hardware and
  specification documents (`doc\`), which left the repository on 2026-12-25. Neither they nor ROMs go back into it.
- `Rigs\` holds the owner's test rigs, one folder per machine; `Work-Rigs\` the rigs made for a
  piece of work under way (emptied after Release 0.2; test programs and test disks the work rigs
  held are kept in `Test-Programs\`, under their old `Work-Rigs\` paths). New rigs are made from `Source Images\` (disk images, a `Beige.cfg` and
  an `nvr\` folder per OS; the originals stay untouched): copy the disk image and its `nvr\`
  together, or the machine stops at boot with an invalid CMOS. New rigs get a 3-button mouse with a
  wheel where the machine and guest allow it.
- A rig's `roms` is a directory junction to the shared ROM set, `Beige-roms\GitHub\Roms`
  (a clone of BeigeEmu/Beige-roms), never a copy: `mklink /J "<rig>\roms" "<full path of Beige-roms\GitHub\Roms>"`.
  New ROMs go into that set, never into a rig only.
- `Versions\` keeps every released version; none is ever overwritten (`tools/make-release.sh N`
  writes its zip there).

**Never delete anything in a rig** but the exe being replaced -- `beige.cfg`, `nvr/` and disk images
are its own. Beige reads only `beige.cfg`: a rig holding only an `86box.cfg` starts blank until the
owner renames it. `tools/stage-rig.sh [build-dir]` (from the repo root or a worktree's root -- it finds
the workspace through `git rev-parse --git-common-dir`; restage after every change)
puts the build's `Beige.exe` in every rig of `Rigs\` and `Work-Rigs\`, and in the rigs of a folder
there that is not a rig itself (`Work-Rigs\<work>\<rig>`) (`$BEIGE_RIGS` overrides; a
rig's `.stage-branch` keeps it for that branch's builds), and
gives every rig its `roms` junction (`$BEIGE_ROMS` overrides the set): a rig whose `roms` is still a
real folder first copies the ROMs the shared set lacks into the clone (uncommitted, logged in
`Beige-roms\GitHub\new-roms.log`) and, only when every file is then there byte for byte,
gives up the folder for the junction; a file that differs keeps the folder and is reported. When it
copied ROMs, tell the Beige-roms session (ground rules). It drops a `uuid` line that isn't the
rig's own folder's (v5 over the canonical path + '/', as `generateUuid()`; since 2026-11-28), so a
moved or copied rig with a network card never meets the "moved or copied" box. It also removes every CD/DVD and floppy
image from a rig's `beige.cfg` (`cdrom_NN_image_path`/`_iso_path`, `fdd_NN_fn` and their
`_image_history_NN`; the drives stay); a rig anywhere under `Work-Rigs\` (also `Work-Rigs\<work>\<rig>`) keeps the paths listed in its
`.stage-keep-images` (absolute or relative to the rig, `/` or `\`; compared resolved, case ignored, since 2026-12-06). A development build gives every rig a `Beige-Debug.bat` (removed for a
release build): it starts the rig with `--logfile beige.log`, `BEIGE_DEBUG_CMD=debug_cmd.txt` and
`--automation tcp:<port>` (47000 + cksum of the rig's name mod 1000, in the file; token in the rig's
`automation.token`) -- what a running machine is inspected through. It refuses while Beige runs from a rig.
A clean checkout's staged exe is also kept in `Builds\<hash>\` (below), so bisects of recent history
need no build. `BEIGE_ONLY_RIG=<rig folder>` stages that one rig and no other (and only a Beige running
from it blocks the copy).

New rigs (2026-11-28): `tools/new-rig.sh [--full] <Source Images machine> <new rig folder>` copies the
machine's `beige.cfg` and `nvr/` (no uuid) and stages the build in it alone. A hard disk with a base in
`Source Images\Bases\` (same name, `.vhd`) is not copied: the rig gets a differencing VHD on it
(`hdd_NN_fn` a `.vhd` in the rig that does not exist yet, `hdd_NN_vhd_parent` the base's absolute path),
which Beige creates at the first start (`hdd_image_load()`, MiniVHD `create_sparse_diff()`) and which
holds only the sectors the rig writes. Other disks, or all with `--full`, are copied whole. A base is a
read-only fixed VHD made by `tools/make-base-vhd.py <raw image> <base.vhd> <spt> <heads> <cylinders>`
(the raw image plus a footer with the rig's own geometry; the source is not changed). Never write to a
base: every rig on it reads it, and a changed base breaks them all. MiniVHD's
`mvhd_file_mod_timestamp()` used the 32-bit `_wstat`, which fails on a file over 2 GB, so no
differencing disk could be made on (or opened with) a parent that size; an exe from before that fix
(2026-11-28) silently makes an empty dynamic disk instead (`retry_vhd`) -- stage a newer build.

## Bisecting a regression
`tools/bisect-*.sh` (Git Bash, repo root; shared code in `tools/bisect/common.sh`) find the commit
behind a regression, by hand or automatically. Beside the repository:
- `Bisect\src`, a detached git worktree where the bisect runs, and `Bisect\build`, its one build dir
  (configured as build-static, `-DAUTOMATION=ON`), so after the first full build (~3 min) each step
  is incremental (~1.5 min). `Builds\<hash>\Beige.exe` (9 hex digits, stripped) keeps every exe built
  there or staged by stage-rig.sh, and is reused whenever that commit comes up again; a commit that
  doesn't build gets `FAILED` and its `build.log` there and is skipped (exit 125; `BISECT_REBUILD=1`
  tries again). `tools/bisect-build.sh [-v] [<commit>]` does just this and prints the exe's path.
- `tools/bisect-rig.sh <rig>` copies a rig of `Rigs\` to `Work-Rigs\<rig>-bisect` (the `hdd_NN_fn`
  images, `nvr\`, `beige.cfg` without CD/floppy images; `roms` junction), keeps a pristine copy in its
  `.bisect-pristine\` and makes it the bisect rig (`Bisect\rig`). Every step restores the disk, nvr and
  cfg from there (an image only when it changed). Its `.stage-branch` names no branch, so stage-rig.sh
  never touches it.
- By hand: `tools/bisect-step.sh start <bad> <good>` builds or fetches the first commit, puts it in
  the rig and starts it with its `Beige-Debug.bat` (log, debug_cmd.txt, automation); look, then
  `tools/bisect-step.sh good|bad|skip` closes it and starts the next, until it names the first bad
  commit. Also `again`, `status`, `reset` (ends the bisect).
- Automatically: `tools/bisect-step.sh start -n <bad> <good>`, then `tools/bisect-run.sh <test>
  [args]` (`git bisect run` with `tools/bisect/test-commit.sh`): each commit starts held with
  `--automation`, the test (a `.py` runs with Python) drives it through `$BEIGE_PORT` /
  `$BEIGE_TOKEN_FILE` and exits 0 good, 1 bad, 125 skip; output, Beige's log and screenshots go
  to `Bisect\results\<hash>\`, verdicts to `Bisect\results\summary.txt`. `tools/bisect-run.sh --once
  <commit> <test>` tries a test on one commit. `tools/bisect/beige_automation.py` is the client
  (`Beige.cmd/step/status/screenshot/key`, `run()`); `tools/bisect/tests/desktop-size.py
  [--expect WxH]` is the example: boot to a graphics desktop (frame taller than 400 lines, steady
  10 s) and check its frame size, ~30 s a commit on the Windows 98 SE rig. The frame it sees is
  the emulated card's output (`automation_frame()` from `video_blit_memtoscreen_monitor()`), before any
  renderer: a renderer-only fault doesn't show there.

## Building (Windows)
Static (the default, and what gets staged): MSYS2 UCRT64 with `qt6-static`, `libtiff`,
`libwebp` and `libusb` installed:
`MSYSTEM_PREFIX=C:/msys64/ucrt64 cmake -S . -B build-static -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT=ON -DSTATIC_BUILD=ON -DAUTOMATION=ON -DFFMPEG_ROOT=<workspace>/Deps/ffmpeg-min && cmake --build build-static`
(`FFMPEG_ROOT` is required: without it CMake finds MSYS2's FFmpeg, whose static link line wants `ggml`, `whisper`
and `dl`, which have no static libraries, and `Beige.exe` fails to link; checked 2026-12-10).
(`AUTOMATION` for the rigs' `Beige-Debug.bat`. release.yml's builds, Windows and macOS, have it on too since
2026-12-11: without it `--automation` was an unknown option, so a release build showed its usage box and quit,
which looked like a missing-ROMs failure. The socket opens only when `--automation` is given).
A dynamic `build/` (`-DSTATIC_BUILD=OFF`) links faster while iterating; run it with
`C:\msys64\ucrt64\bin` on PATH, or Windows loads a mismatched Qt6Core.
Tests live in their own tree, `build-tests` (`-DBUILD_TESTING=ON -DQT=OFF -DSTATIC_BUILD=ON`,
GTest from `mingw-w64-ucrt-x86_64-gtest`): build a suite's target there, then
`ctest --test-dir build-tests -R <Name>` (ours: `Modem|Network`). Keep build-static's
BUILD_TESTING off: some upstream tests (pcjx, fdc_read_id) do not build, which breaks a full build.
Qt 6 only: Qt 5 support is removed, upstream's included (2026-10-19) -- no `USE_QT6` option
(CMake stops on `-DUSE_QT6=OFF`), `QT_MAJOR` is 6, and no `QT_VERSION_CHECK(6, 0, 0)` / 5.x
fallbacks in the sources (checks for Qt 6 minors, e.g. 6.7, stay). Write Qt 6 code only. Upstream
still supports Qt 5, so its syncs can conflict where it touches those fallbacks: take the Qt 6
branch and drop the Qt 5 one. Upstream's CI scripts (`.ci/`) still name Qt 5;
they never run here and are left as they are.
