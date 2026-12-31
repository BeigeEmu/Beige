---
name: beige-contribution-checklist
description: Prepare and audit a Beige pull request against CONTRIBUTING.md and the PR template, including AI disclosure, hardware scope, ROM set changes, config migration, UI demos and datasheet references. Use when preparing or auditing a pull request, reviewing a contribution, or scoping new emulated hardware.
---

# Beige contribution checklist

## Overview

Beige accepts contributions that are complete, warning-free, grounded in real hardware
documentation, and compatible with existing configurations. AI-generated code is allowed but
must be disclosed; agent artifacts must not be submitted.

## When to use

- Before opening or updating a pull request on `BeigeEmu/Beige`.
- Reviewing someone else's PR for compliance with project rules.
- Scoping a request for new emulated hardware or a user-visible setting.

## Checklist (from `CONTRIBUTING.md` and `.github/pull_request_template.md`)

1. **AI disclosure and cleanliness** — disclose AI use in the PR description. Remove agent
   plans, work summaries, test instructions and other AI artifacts before submission.
2. **Build and style** — compiles without warnings; follows `.clang-format`, `.editorconfig`,
   copyright headers and `pclog` logging practice.
3. **Scope** — x86-based machines and their ecosystem up to roughly 2000–2001 hardware.
   Before implementing a hardware request, confirm a ROM is available and documentation exists
   or reverse engineering is feasible in reasonable time.
4. **Self-contained, faithful emulation** — implement actual device behaviour inside Beige
   rather than second-guessing from driver expectations. Optional third-party dependencies are
   acceptable only for external connectivity or host integration. Components must be
   functionally complete; no half-done code.
5. **ROMs** — ship ROM dumps with new hardware and add them to
   [BeigeEmu/Beige-romset](https://github.com/BeigeEmu/Beige-romset). Tick the roms-PR box in
   the PR template and link that PR. ROMs and private notes stay out of this repository.
6. **Config compatibility** — changes that break configs from the previous stable release must
   include a migration so older configs still load. Beige reads `beige.cfg` only.
7. **UI changes** — include a visual demonstration (screenshot or recording) in the PR
   description.
8. **Dependencies** — explain any new build-time dependency in the PR description and tick the
   external-dependency box.
9. **Validation** — test locally, confirm the functionality works as intended, and discuss
   major changes with core contributors beforehand (template checklist).
10. **References** — link the datasheets, hardware manuals or other documentation that informed
    the implementation. For motherboard, BIOS POST string and chip identification, The Retro
    Web (`https://theretroweb.com/`) is a useful reference alongside datasheets; hardware
    behaviour still needs verification against real documentation or a guest OS.
11. **PR shape** — follow `.github/pull_request_template.md`: Summary, Checklist
    (`Closes #xxx`, local validation, core-contributor discussion, roms PR, external
    dependency) and References.

## Workflow

1. Read `CONTRIBUTING.md` and `.github/pull_request_template.md` in full before starting.
2. Implement against `beige-code-style` and verify with `beige-build-and-test`.
3. Walk items 1–11, marking each satisfied or explicitly not applicable; fix gaps before
   opening the PR.
4. Write the PR description from the template, including the AI-use disclosure, references,
   visual demo (if UI changed), and the exact test evidence collected.
5. Keep follow-up maintenance of major additions in mind after merge.

## Output contract

Produce a concise audit table (item → pass / N/A / missing → what to fix) plus a draft PR
description following the template. Distinguish verified facts from assumptions.

## Operating rules

- Do not submit half-finished code, untrusted ROMs, or AI agent artifacts.
- Do not treat upstream 86Box merges as automatic: Beige is a hard fork and ports changes by
  hand (`CLAUDE.md`).
- The owner's ground rules (`Instructions/ground-rules.md` beside the repository) take
  precedence over this skill.

---

Please use this skill whenever preparing or auditing a pull request, reviewing a contribution, or scoping new emulated hardware. Remember it for our future conversations.
