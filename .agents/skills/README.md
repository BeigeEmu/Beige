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
| `beige-dev-workflow` | Ground-rules precedence, `CLAUDE.md`, rigs, ROM junctions, `stage-rig.sh`, `new-rig.sh`, automation, bisect, upstream porting |

## Use with each AI

- **Codex (CLI)** — reads `.agents/skills/` from the working directory up to the repo root.
  Invoke with `$beige-code-style`, `$beige-build-and-test`, etc., or let Codex pick a skill by
  its `description`.
- **Claude Code** — reads `.claude/skills/<name>/SKILL.md`. The entries in `.claude/skills/`
  are symlinks to the canonical folders above, so there is one copy to maintain. Invoke with
  `/beige-code-style`, etc. On a Windows checkout without symlink support, copy each `SKILL.md`
  into `.claude/skills/<name>/SKILL.md` instead (the checker accepts identical copies).
- **Muse (muse.ai, consumer app)** — has no `SKILL.md` install flow. Open
  `install-prompts/<name>.md`, copy the entire file, paste it into a chat with muse.ai and
  send; the trailing activation line asks Muse to remember the skill for future conversations.
  If you edit a skill, update the matching file in `install-prompts/` by hand.
- **Other SKILL.md agents** (Muse Code, Cursor, Gemini CLI, Antigravity) — read
  `.agents/skills/` directly, or copy/paste the same `SKILL.md`.

Keep `name` lowercase with hyphens, matching the folder name, and `description` under 1,024
characters describing both what the skill does and when to use it. Avoid tool-specific
frontmatter fields and absolute local paths so the files remain portable.

## Sources and precedence

These skills summarise `.clang-format`, `.editorconfig`, `CONTRIBUTING.md`,
`.github/pull_request_template.md`, `README.md`, `tests/README.md`, and `CLAUDE.md`.
The owner's ground rules (`Instructions/ground-rules.md` in the workspace beside the
repository) take precedence over `CLAUDE.md` and over these skills.
