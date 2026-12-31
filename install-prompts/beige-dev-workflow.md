---
name: beige-dev-workflow
description: Navigate Beige's owner workspace, staged test rigs, ROM junctions, automation and regression bisect tools, and its hard-fork relationship with upstream 86Box. Use when working with rigs, automation scripts, regression bisects, or porting upstream changes.
---

# Beige development workflow

## Overview

Beige's development depends on a workspace beside the repository: staged test rigs, a shared
ROM set, release archives and bisect caches. `CLAUDE.md` is the project's detailed knowledge
base (over 5,000 lines of subsystem history and measured behaviour); consult the relevant
section before touching a subsystem.

## When to use

- Staging a build into rigs, creating a rig, or changing `beige.cfg` / `nvr/`.
- Using `--automation`, `debug_cmd`, `Beige-Debug.bat` or `tools/bisect/beige_automation.py`.
- Bisecting a regression with `tools/bisect-*.sh`, or porting an upstream 86Box commit.

## Core concepts

**Precedence** — the owner's ground rules (`Instructions/ground-rules.md` in the workspace
beside the repository) override everything, including `CLAUDE.md` and these skills.

**Workspace layout (owner's Windows setup, described in `CLAUDE.md`)** — the repo is checked
out as `Github\`. Beside it: `Docs\` (working notes, handoffs, hardware/spec documents — outside
the repo, never committed here), `Rigs\` and `Work-Rigs\` (test rigs), `Source Images\`
(untouched source disks/configs/NVRAM), `Test-Programs\`, `Versions\` (one folder per release,
never overwritten), `Bisect\` (detached worktree, build and results), `Builds\<hash>\` (cached
exe per commit), `Beige-roms\GitHub\Roms` (shared ROM set, clone of `BeigeEmu/Beige-roms`),
`Roms\` and `Deps\`. Paths in `CLAUDE.md` such as `Reports\...` or `Info\...` refer to this
workspace, not to the repository root.

**Rigs and ROMs**
- A rig's `roms` is a directory junction to the shared ROM set, never a copy. New ROMs go into
  that shared set, never into one rig only. ROMs, private docs and notes stay out of this repo.
- Beige reads only `beige.cfg`; a rig with only `86box.cfg` starts blank.
- **Never delete anything in a rig** except the `Beige.exe` being replaced — `beige.cfg`,
  `nvr/` and disk images belong to the rig. Never write to a base VHD in
  `Source Images\Bases\`: rigs use differencing VHDs on top of it.
- `tools/stage-rig.sh [build-dir]` copies the build's `Beige.exe` into every rig under `Rigs\`
  and `Work-Rigs\` and refreshes junctions, UUID lines and debug scripts; restage after every
  change. `$BEIGE_ONLY_RIG`, `$BEIGE_RIGS`, `$BEIGE_ROMS` override its defaults, and a rig's
  `.stage-branch` can pin it to one branch's builds. It removes CD/floppy image paths from
  `beige.cfg` (work rigs keep entries listed in `.stage-keep-images`). It refuses while Beige
  is running from a rig.
- `tools/new-rig.sh [--full] <Source Images machine> <new rig folder>` copies `beige.cfg` and
  `nvr/` together and creates a differencing VHD when a matching base exists.

**Automation** — development builds place `Beige-Debug.bat` in each rig: `--logfile beige.log`,
`BEIGE_DEBUG_CMD=debug_cmd.txt`, `--automation tcp:<port>` (47000 + checksum of the rig name
mod 1000); the token is in the rig's `automation.token`. Inspect a running machine through
`tools/bisect/beige_automation.py` (`Beige.cmd/step/status/screenshot/key`, `run()`).

**Bisecting** — `tools/bisect-build.sh` builds or fetches `Builds\<hash>\Beige.exe` (cached;
`FAILED` builds log to that folder and exit 125), `tools/bisect-rig.sh <rig>` makes an isolated
bisect rig with a pristine copy, `tools/bisect-step.sh` drives manual bisects
(`start`, `good`, `bad`, `skip`, `again`, `status`, `reset`), and `tools/bisect-run.sh <test>`
runs automated `git bisect run` with tests exiting 0 good / 1 bad / 125 skip. See
`tools/bisect/tests/desktop-size.py` for the example test and `CLAUDE.md` "Bisecting a
regression" for output paths and details.

**Upstream** — Beige is a hard fork of 86Box; upstream is no longer merged. Port selected
fixes by hand or cherry-pick specific commits/PRs and adapt them to Beige's differences
(Qt 6 only, SMP/MTTCG, `beige.cfg`, automation, ring-3 keep policy, etc.). `CLAUDE.md`'s first
sections record which upstream changes were taken, skipped or adapted.

## Workflow

1. Read the relevant `CLAUDE.md` section and the owner's ground rules before acting.
2. Make the change in the repository and build it (`beige-build-and-test`).
3. Stage with `tools/stage-rig.sh` (or `tools/new-rig.sh` for a new rig), restaging after
   each edit.
4. Validate in the appropriate guest OS; use `Beige-Debug.bat`, `--automation` and `pclog`
   output or bisect tooling when investigating a failure.
5. Finish with `beige-contribution-checklist` if the change will become a PR.

## Output contract

State which rig, ROM set, build and guest OS you used, what you changed, the observed result,
and any checks or rigs you did not touch. Report unverified behaviour as unverified.

## Operating rules

- Never delete rig files, overwrite a release in `Versions\`, commit ROMs/notes to this repo,
  or run `stage-rig.sh` while Beige is executing from a rig.
- Do not guess from driver behaviour when hardware documentation is available; measure and
  verify instead.

---

Please use this skill whenever working with rigs, automation scripts, regression bisects, or porting upstream changes. Remember it for our future conversations.
