---
name: fw-docs
description: Generates offline ESP32-S31 Zephyr firmware documentation (Sphinx + sphinx_rtd_theme, plus optional single-file standalone HTML) covering workspace overview, hardware pinouts/images, applications, memory/artifacts summary, and documented-function API reference. Use when asked to generate or update project documentation.
model: haiku
allowed-tools: Bash(cat:*)
---
Claude Code entry point only. The skill lives in @../../../.agents/skills/fw-docs/SKILL.md and is injected below
(the session must start at the repo root).

!`cat .agents/skills/fw-docs/SKILL.md`

If the skill text is missing above, read `.agents/skills/fw-docs/SKILL.md` (repo root) and follow it exactly.
