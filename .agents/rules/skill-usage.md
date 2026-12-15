# Using skills

- `skill_use.md` (repo root) is the entry point for every build, flash, docs, and static-analysis task.
  Consult it before starting such work instead of inventing ad-hoc commands.
- Prefer a repo skill over hand-written commands. If no skill covers the task, say so and then use
  `./scripts/build.sh` or `./scripts/flash.sh` cleanly.
- Report skill results as the scripts print them: the `OK` line, or `FAIL` / `cause:` / `log:` lines.
  Do not paste full build or Sphinx logs into replies.
- Hardware writes (flashing via `fw-flash` / `scripts/flash.sh`, resetting the board, or writing
  over serial/SSH to peripherals) must only run when the user explicitly requests them. Read-only
  builds, host checks, and documentation builds are always safe.
