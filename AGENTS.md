# esp32-s31-test — agent instructions

Single source of instructions for every coding agent. Entry points:
- Codex, Antigravity, Cursor, Copilot: read this file directly.
- Claude Code: `CLAUDE.md` imports it (`@AGENTS.md`).
- Gemini CLI: `GEMINI.md` imports it (`@./AGENTS.md`).
Do not add instructions to `CLAUDE.md` or `GEMINI.md`; add them here or in `.agents/rules/`.

## Project
ESP32-S31 Zephyr RTOS workspace for the `esp32s31_function_coreboard` (HP core `esp32s31/hpcore` + LP core `esp32s31/lpcore`): MCUboot sysbuild, LVGL dual displays (ILI9341 SPI TFT + SSD1306 I2C OLED), RGMII Ethernet, Wi-Fi, BLE, and SSH Zephyr shell.
- `apps/`: Zephyr applications (`dualcore_web_demo`, `hello_dualcore`, plus shared `common/` helpers).
- `hardware/`: board, display pinouts, wiring notes, and reference images.
- `scripts/`: workspace setup, dual-core build, and flash wrappers.
- `manifest/west.yml`: west manifest pinpointing the Zephyr module set.
- `zephyr/`, `modules/`, `bootloader/`: vendored upstream trees (do not edit in place).

## Rules
The rules are plain Markdown in `.agents/rules/` and apply to every agent, not only Claude.
Claude Code loads the `@` imports below automatically. Other agents: read the file before the matching work.
- Language (always): @.agents/rules/language.md
- Token economy (always): @.agents/rules/token-economy.md
- Workflow and git (any change, commit or test): @.agents/rules/workflow.md
- Code graphs, graphify (any codebase question or code change): @.agents/rules/graphify.md
- Agent roles and model tiers (lead, implementer, Explore): @.agents/rules/agents.md
- Using skills (always: consult `skill_use.md` before build, flash, docs or verification work): @.agents/rules/skill-usage.md
- Skills maintenance (any skill change): @.agents/rules/skills.md
- Firmware code (editing `apps/**/*.{c,h,cpp,hpp,overlay,conf,cmake}`): `.agents/rules/firmware-code.md`
  (Claude Code loads it automatically for files under `apps/`).

Key points (details in the files above):
- Write all repository files, code, comments, scripts, and docs in English; reply in the user's chat language.
- Never commit, push, tag or amend without an explicit request. No AI mentions in commits, PRs or tags.
- Conventional Commits, scope = app or module, e.g. `fix(dualcore_web_demo): ...`.
- Never commit `.venv/`, `build/`, `graphify-out/`, or secrets/credentials.
- Never edit `zephyr/`, `modules/`, or `bootloader/` directly.

## Code knowledge graph (graphify)
Application graph (`apps/`): `apps/graphify-out/graph.json` (git-ignored, local per checkout). Full rule in `.agents/rules/graphify.md`.

Query the graph before the first grep or source read when a graph exists:
`graphify query "<question>" --graph apps/graphify-out/graph.json`.
After modifying code: `graphify update apps`.

## Build, flash, docs
Procedures live in `.agents/skills/*/SKILL.md` with their scripts; catalogue and usage for agents and developers: `skill_use.md` (repo root). Claude Code runs them as slash commands. Agents without skill support read the `SKILL.md` and run its script as described there.
- `/fw-build`: wrap `./scripts/build.sh` (HP, LP, or both cores) with concise `OK`/`FAIL` reporting and build logs.
- `/fw-flash`: wrap `./scripts/flash.sh` for ESP32-S31 flashing and serial monitoring (`usbipd` aware on WSL).
- `/fw-docs`: generate offline Sphinx RTD documentation (`build/docs/html`) + optional single-file standalone HTML.
- Knowledge (load while working on the matching code): `/fw-embedded`, `/fw-zephyr`, `/fw-linker`, `/fw-cmake`, `/fw-static-analysis`.
- Script output rule: one `OK` line per unit on success; on failure `FAIL <unit> <step>: <error>` + `cause:` + `log:`. No chatter.

## Agent roles and model tiers
Full rule: `.agents/rules/agents.md`. Definitions are provider-neutral (`tier`, never a model):
- Lead = main session, `large` tier. Plans, decides, reviews quality; writes code only when `implementer` loops or its result is not the best implementation.
- `implementer` (`.agents/agents/implementer.md`), `medium` tier: writes application code from the lead's spec.
- `Explore` (`.agents/agents/explore.md`), `small` tier: reads, searches, mechanical edits.

## Claude Code stubs
Everything lives in `.agents/`. Claude Code only discovers skills, subagents and path-scoped rules under `.claude/`, so `.claude/{skills,agents,rules}` hold stubs: Claude frontmatter (with `model:` mapped from `tier`) plus an `@` reference or `cat` injection of the real file in `.agents/`. Edit the `.agents/` file; update a stub only when its frontmatter changes. `.claude/settings.json` (permissions, hooks) is Claude-only.
