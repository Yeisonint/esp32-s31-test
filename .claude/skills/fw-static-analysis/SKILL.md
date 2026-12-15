---
name: fw-static-analysis
description: Static analysis, compiler warning hygiene, and Zephyr stack-usage checks on apps/. Use before finalizing C/C++ firmware changes or investigating stack/safety warnings.
model: sonnet
allowed-tools: Bash(cat:*)
---
Claude Code entry point only. The skill lives in @../../../.agents/skills/fw-static-analysis/SKILL.md and is injected below
(the session must start at the repo root).

!`cat .agents/skills/fw-static-analysis/SKILL.md`

If the skill text is missing above, read `.agents/skills/fw-static-analysis/SKILL.md` (repo root) and follow it exactly.
