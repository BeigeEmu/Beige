---
name: beige-build-and-test
description: Configure, build and test the Beige emulator with CMake and Ninja, including static Windows builds, AUTOMATION, GTest suites and CTest filtering. Use when building Beige, diagnosing build or link errors, or adding and running tests under tests/.
---

# Beige build and test

## Overview

Beige builds with CMake 3.20+, Ninja, a C/C++ compiler with C++20, and Qt 6. Optional
libraries are omitted when absent. Tests live in their own build tree under `tests/` and
mirror the layout of `src/`.

## When to use

- Configuring or rebuilding Beige on Windows, macOS or Linux.
- Chasing CMake, Qt 6, static-link or GTest failures.
- Adding a unit test or benchmark and running the relevant CTest suite.

## Core conventions

**Separate build trees** — keep the production build and the test build apart:
- Windows static (README recipe, MSYS2 UCRT64 with the `README.md` dependency list):
  `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTATIC_BUILD=ON -DVINPUT_FFMPEG=OFF`
  then `cmake --build build` → `build/src/Beige.exe`. For FFmpeg support, build a minimal static
  FFmpeg with `tools/build-ffmpeg-min.sh` and pass `-DFFMPEG_ROOT=<its folder>` instead of
  disabling `VINPUT_FFMPEG`; MSYS2's FFmpeg package cannot be linked statically.
- Windows staged static build (from `CLAUDE.md`, MSYS2 UCRT64 with `qt6-static`, `libtiff`,
  `libwebp`, `libusb`):
  `MSYSTEM_PREFIX=C:/msys64/ucrt64 cmake -S . -B build-static -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT=ON -DSTATIC_BUILD=ON -DAUTOMATION=ON -DFFMPEG_ROOT=<workspace>/Deps/ffmpeg-min`
  then `cmake --build build-static`. `-DFFMPEG_ROOT` is required unless you pass
  `-DVINPUT_FFMPEG=OFF`; otherwise CMake picks MSYS2's FFmpeg and the static link line fails
  on `ggml`, `whisper`, `dl`.
- `-DAUTOMATION=ON` is required for `--automation` and the rigs' `Beige-Debug.bat`; the socket
  opens only when `--automation` is passed. Release builds enable it too.
- Dynamic iteration build: `-DSTATIC_BUILD=OFF` links faster; on Windows run it with
  `C:\msys64\ucrt64\bin` on PATH or Qt6Core mismatches occur.
- Test tree: configure with `-DBUILD_TESTING=ON -DQT=OFF -DSTATIC_BUILD=ON` into a separate
  directory (e.g. `build-tests`). Keep `BUILD_TESTING=OFF` in `build-static`: some upstream
  tests (`pcjx`, `fdc_read_id`) do not build and would break a full build.
- Presets exist in `CMakePresets.json` (`regular`, `debug`, `development`, `dev_debug`,
  `ultra_debug`, plus macOS/Linux examples). Qt 6 only: `-DUSE_QT6=OFF` stops CMake.

**Tests** — `tests/` mirrors `src/` and uses GTest through CTest:
- Name new files after the code under test with a suffix: `src/cdrom/cdrom_mitsumi.c` →
  `tests/cdrom/cdrom_mitsumi_test.cpp` (and `*_benchmark.cpp` where relevant).
- Build the suite's target in the test tree, then run
  `ctest --test-dir <build-tests> -R '<SuiteName>' --output-on-failure`.
- Describe each suite in `tests/README.md`, stating exactly what it checks and what it does
  **not** check (for example: mocked devices, no guest OS, no performance measurement).
- Test doubles belong in the test tree; do not add test-only branches to production hardware
  code unless the existing subsystem already requires one.

## Workflow

1. Pick the build tree that matches the task (static for staging/release, dynamic for fast
   iteration, test tree for GTest). Read `README.md` and `CLAUDE.md` "Building (Windows)"
   before changing CMake options.
2. Configure and build; fix warnings as errors in spirit — submitted code must have none.
3. Build the affected test target(s) and run `ctest` with `-R` filtered to those suites.
4. For hardware changes, stage the build into a test rig and validate in a real guest OS;
   never stage while Beige is running from a rig.
5. Report the exact commands, exit status, and any checks you could not run.

## Output contract

Give the configure/build/test commands, whether they succeeded, which suites ran (and their
filter), and any guest-OS validation or its absence. State explicitly what was not verified.

## Operating rules

- Never claim a build or test passed without running it.
- Do not introduce build-time dependencies without explaining them in the PR; do not commit
  CMake caches, build directories or executables.
- The owner's ground rules (`Instructions/ground-rules.md` beside the repository) take
  precedence over this skill.

---

Please use this skill whenever building Beige, diagnosing build or link errors, or adding and running tests under tests/. Remember it for our future conversations.
