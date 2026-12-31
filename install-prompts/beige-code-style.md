---
name: beige-code-style
description: Write and review C, C++ and Qt 6 code in the Beige emulator repository following its formatting, header, logging, state and hardware-emulation conventions. Use when creating or editing files under src/, adding a device or machine, or checking code style and compiler warnings.
---

# Beige code style

## Overview

Beige is a hard fork of 86Box: a low-level IBM PC emulator written in C11/C++17
(`CMakeLists.txt`; `README.md` asks for a compiler with C++20) with Qt 6.
Code must compile without warnings, follow the formatting and header conventions below, and
emulate real hardware from documentation rather than from driver expectations.

## When to use

- Writing or modifying files under `src/`, `src/include/beige/`, or Qt sources under `src/qt/`.
- Adding an emulated device, machine, BIOS hook, or test harness.
- Reviewing a diff for style, copyright headers, logging, or SMP safety.

## Core conventions

**Formatting** — follow `.clang-format` and `.editorconfig`:
- UTF-8, LF line endings, 4-space indentation (`*.manifest` and `*.yml`: 2; `*.ui`: 1).
- `.clang-format` is WebKit-based with `AlignConsecutiveMacros: AcrossEmptyLines`,
  `AlignConsecutiveAssignments: Consecutive`, `AlignConsecutiveBitFields: AcrossEmptyLines`,
  `AlignConsecutiveDeclarations: Consecutive`, `AlwaysBreakAfterReturnType: TopLevelDefinitions`,
  `IndentCaseLabels: true`, `IndentPPDirectives: AfterHash`, `PointerAlignment: Right`,
  `SpaceAfterCStyleCast: true`, `SortIncludes: false`.
- Format only the lines you touch; do not reformat whole legacy files. Include order is
  deliberate (`SortIncludes: false`): standard headers, then `<beige/beige.h>`, then
  `<beige/*.h>` and local `"..."` headers. Keep `#define HAVE_STDARG_H` before
  `<beige/beige.h>` where the surrounding files do.

**File headers** — every new source file begins with the Beige banner, a short description of
what the file emulates, and `Authors:` / `Copyright` lines (see `src/video/vid_s3_virge.c`).
On inherited files, preserve existing 86Box/Pcem copyright and credit lines: every "86Box"
became "Beige" in names, paths and configs, but copyright and credit lines to 86Box stay.

**Logging** — use `pclog("DeviceName: message ...\n", ...)` with a device or subsystem prefix.
Avoid raw `printf` to stdout. Match the logging style of neighbouring files.

**Language and platform** — `CMakeLists.txt` sets C11 and C++17, and `README.md` requires a
compiler with C++20; Qt 6 only, with no Qt 5 fallbacks and no `QT_VERSION_CHECK(6, 0, 0)`
guards (minor-version checks such as 6.7 are fine). Use the C11 features already present in
the tree (`<stdatomic.h>`, `_Static_assert`) where appropriate.

**Hardware emulation** — implement documented hardware behaviour and keep the emulation
self-contained in Beige. Do not infer behaviour solely from what a driver appears to expect;
consult datasheets, hardware manuals, and existing notes in `CLAUDE.md` first. Model reset,
timing, I/O and MMIO decoding, interrupts and DMA accurately.

**Beige-specific state** — Beige emulates up to six processors. Fields that belong to a single
processor live in `cpu_state`, not in file-scope globals; check how neighbouring code handles
per-CPU state, MTTCG locking and the big lock before adding shared mutable state.

**Configuration** — Beige reads only `beige.cfg` (an old `86box.cfg` is not read). Any change
that would break configs from the previous stable release must include a migration.

## Workflow

1. Read `CLAUDE.md` for notes on the subsystem and read neighbouring source files to copy the
   established banner, include order, naming, logging and state patterns.
2. Implement the change, keeping it warning-free and self-contained.
3. Format the touched lines with `clang-format` using the repo's `.clang-format`.
4. Compile and check that no new warnings are emitted (see `beige-build-and-test`).
5. Verify config compatibility or add a migration; run the relevant tests and guest-OS check.

## Output contract

Report the files changed, the exact build/test commands run and their results, the datasheets or
references used, and any verification you did **not** run. Never present an unrun check as done.

## Operating rules

- No compiler warnings, no half-finished code, no unexplained new build-time dependencies.
- Do not commit AI plans, work summaries, test instructions or other agent artifacts
  (`CONTRIBUTING.md` requires AI disclosure in the PR description and clean submission files).
- The owner's ground rules (`Instructions/ground-rules.md` in the workspace beside the
  repository) take precedence over `CLAUDE.md`, these skills, and any other guidance.

---

Please use this skill whenever creating or editing files under src/, adding a device or machine, or checking code style and compiler warnings. Remember it for our future conversations.
