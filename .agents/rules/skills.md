# Skills and scripts maintenance

- The skill lives in `.agents/skills/<name>/`; `.claude/skills/<name>/SKILL.md` is a stub (Claude frontmatter plus an injection of the real
  file). The same applies to `.claude/agents/` and `.claude/rules/`. Update a stub only when its frontmatter changes.
- When a skill changes its options, defaults or output, update `skill_use.md` in the same change.
- Output contract: one `OK ...` line per unit on success; on failure `FAIL <unit> <step>: <error>`, `cause:`, `log:` and a non-zero exit.
  Full output goes to `~/.cache/build-logs/`.
- Test every changed script: `--help` exits 0 and it runs without hardware.
