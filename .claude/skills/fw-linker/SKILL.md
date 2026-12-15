---
name: fw-linker
description: Linker and memory layout knowledge for ESP32-S31 Zephyr (sram0_0_seg, ext_dram_seg PSRAM, lp_ram_seg, .bss relocation, analyzing zephyr.map overflows). Read when resolving SRAM/flash overflows or section placement.
model: sonnet
allowed-tools: Bash(cat:*)
---
Claude Code entry point only. The skill lives in @../../../.agents/skills/fw-linker/SKILL.md and is injected below
(the session must start at the repo root).

!`cat .agents/skills/fw-linker/SKILL.md`

If the skill text is missing above, read `.agents/skills/fw-linker/SKILL.md` (repo root) and follow it exactly.
