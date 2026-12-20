# esp32-s31-test — agent instructions

Single source of instructions for every coding agent; `CLAUDE.md` and `GEMINI.md` only import it. Edit rules here or in `.agents/rules/`.

## Project
ESP32-S31 Zephyr RTOS workspace for the `esp32s31_function_coreboard` (HP core `esp32s31/hpcore` + LP core `esp32s31/lpcore`): MCUboot sysbuild, LVGL dual displays (ILI9341 SPI TFT + SSD1306 I2C OLED), RGMII Ethernet, Wi-Fi, BLE, and SSH Zephyr shell.
- `apps/`: Zephyr applications (`dualcore_web_demo`, `hello_dualcore`, plus shared `common/` helpers).
- `hardware/`: board, display pinouts, wiring notes, enclosure and reference images.
- `scripts/`: workspace setup, build and flash wrappers. `manifest/west.yml`: pinned Zephyr module set.
- `zephyr/`, `modules/`, `bootloader/`: vendored upstream trees.

## Always
- **Language**: everything stored in the repository is in English; chat replies in the user's language, concise, result first.
- **Vendored trees**: never edit them; use overlays, `prj.conf` and `patches/`. Read `zephyr/` only with targeted searches.
- **Never read**: `.venv/`, `graphify-out/`, `apps/**/generated/`, `*.bin`. The list is repeated in `.aiexclude`, `.geminiignore`,
  `.graphifyignore` and `.claude/settings.json`; keep them in sync. Generated output never goes in `src/`.
- **Build output** (`build/`, `*.map`, `*.elf`): may be analyzed, but never dumped raw. Use `.agents/checks/build_report.sh <app>`
  (memory, largest symbols and libraries); extend that script if something is missing. The indexer ignore files still exclude it.
- **Edits**: search first, read only the needed ranges, smallest change that meets the request, targeted replacements.
- **Board access** (test board, standing permission): connect to it, reset it, and read its flash, memory and registers
  (`esptool` read commands, serial or SSH reads) whenever needed, without asking.
- **Hardware writes** (flashing or erasing, eFuse or register writes, serial or SSH writes to peripherals) only when the
  user explicitly asks. Never burn eFuses without confirmation.
- **Git**: never commit, push, tag or amend without an explicit request. Conventional Commits, scope = app or area, e.g.
  `fix(dualcore_web_demo): ...`, imperative, max 72 characters, no AI mentions or trailers. Never commit secrets, builds or graphs.
- **Branch**: work and commit directly on `main`; create or switch to another branch only when the user asks for it.
- Agent roles, models and quota: @.agents/rules/agents.md
- When to warn the user to open a new conversation: @.agents/rules/context-budget.md

## Read when it applies
- `.agents/rules/firmware-code.md`: before editing `apps/**` code, overlays, Kconfig or CMake (Claude Code loads it by path).
- `.agents/rules/graphify.md`: cross-file questions about `apps/`, and after changing code there.
- `.agents/rules/skills.md`: before adding or changing a skill or check script.

## Build, flash, verify
- Use the repo skills (`.agents/skills/<name>/SKILL.md`) instead of hand-written commands: `fw-build`, `fw-flash`, `fw-docs`. Knowledge for the
  matching code: `fw-embedded`, `fw-zephyr`, `fw-linker`, `fw-cmake`, `fw-static-analysis`. Human guide: `skill_use.md`.
- Repeated verification is a script in `.agents/checks/` (`.agents/lib/check.sh --list`). If none fits, write it before testing, then run
  `.agents/lib/check.sh <name> [args]`, e.g. `check.sh dualcore_web_demo <board-ip>`. Checks never write to hardware.
- Read the `OK`/`FAIL` summary; open a log only for the failing lines. Do not repeat a passing command.
- Before finishing a firmware change, and always before flashing: clean build, no new warnings, no SRAM overflow. For shared LP/HP code
  verify both cores. Update the app README or `hardware/` guide when behavior, pinout or build steps change.
