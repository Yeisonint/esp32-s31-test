# Skills maintenance

- `skill_use.md` (repo root) is the catalogue of every skill: purpose, invocation, options, outputs,
  and safety limits. Keep it in sync with `.agents/skills/`.
- Any change to a skill (added, removed, renamed, changed option, default, or output) must update
  `skill_use.md` in the same change. Also update the Claude stub in `.claude/skills/<name>/SKILL.md`
  when its frontmatter (name, description, tier/model) changes.
- Skill scripts follow the output contract:
  - Success: one `OK ...` line per unit on stdout.
  - Failure: `FAIL <unit> <step>: <decisive error>`, `cause: <probable cause>`, `log: <path>`, non-zero exit.
  - Full verbose output goes to `~/.cache/build-logs/<skill>.log` (no banners or color spam on stdout).
- Test every new or modified skill script before finishing:
  - `--help` exits `0` with clear usage;
  - offline/no-hardware execution succeeds (`fw_docs.sh --no-build --standalone`, `fw_build.sh`, etc.).
- Keep all skills strictly project-generic to ESP32-S31 Zephyr (`esp32-s31-test`) in English.
