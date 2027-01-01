# Beige agent skills

Portable [Agent Skills](https://agentskills.io/) for development and coding conventions in
this repository. One canonical set lives in `.agents/skills/<name>/SKILL.md` (YAML frontmatter
with `name` and `description`, then Markdown instructions, English). No scripts, credentials or
tool-specific frontmatter keys are required to use a skill.

| Skill | What it covers |
| --- | --- |
| `beige-code-style` | `.clang-format`, `.editorconfig`, banner/copyright headers, `pclog` logging, Qt 6 only, SMP-safe state, `beige.cfg` |
| `beige-build-and-test` | CMake/Ninja static/dynamic builds, `AUTOMATION`, `FFMPEG_ROOT`, separate `build-tests`, GTest/CTest suites |
| `beige-contribution-checklist` | `CONTRIBUTING.md`, PR template, AI disclosure, hardware scope, ROMs, config migration, UI demo, references |

## Use with each AI

- **Codex (CLI)**, **Muse Code**, **Cursor**, **Gemini CLI**, **Antigravity** — read
  `.agents/skills/` directly. In Codex CLI, invoke a skill with `$beige-code-style`,
  `$beige-build-and-test`, etc., or let Codex pick one by its `description`.
- **Claude Code** — reads `.claude/skills/<name>/SKILL.md`. Copy the folders you want into
  `.claude/skills/` (for example, `cp -r .agents/skills/beige-code-style .claude/skills/`)
  and invoke them with `/beige-code-style`, etc. Real copies are used instead of symlinks so
  the skills also work on Windows checkouts with `core.symlinks=false`, where symlinks are
  checked out as plain text files.
- **Muse (muse.ai, consumer app)** — has no `SKILL.md` install flow. Paste the contents of
  `SKILL.md` into a chat with muse.ai and ask it to follow the skill.

Keep `name` lowercase with hyphens, matching the folder name, and `description` under 1,024
characters describing both what the skill does and when to use it. Avoid tool-specific
frontmatter fields and absolute local paths so the files remain portable.

## Sources

These skills summarise `.clang-format`, `.editorconfig`, `CONTRIBUTING.md`,
`.github/pull_request_template.md`, `README.md`, `tests/README.md`, and `CLAUDE.md`.
