# Skill guide and catalogue (esp32-s31-test)

For developers and for agents. Developers: read sections 1-5 and run the scripts directly. Agents: this is the catalogue; the per-skill reference starts at "Skill reference". Rule: `.agents/rules/skills.md` (update this file whenever a skill changes).

## 1. What is a skill

A skill is a folder `.agents/skills/<name>/` with a `SKILL.md` (instructions) and, for runnable tools, a script in `scripts/`.
- In Claude Code a skill is a slash command (`/fw-build`); the stub in `.claude/skills/<name>/` loads the real file.
- Anywhere else (terminal, CI, other agents) run the script directly; the path is given for each skill below.
- Knowledge skills (`fw-embedded`, `fw-zephyr`, `fw-linker`, `fw-cmake`, `fw-static-analysis`) have no script: they are concise engineering notes to read before editing matching files.

## 2. Prerequisites and one-time setup

| Need | Used by | Notes |
|---|---|---|
| `.venv` (`west`, `pyserial`, `esptool`) | fw-build, fw-flash | `./scripts/setup.sh` initializes `.venv` and west modules |
| Zephyr SDK toolchain (`ZEPHYR_SDK_INSTALL_DIR`) | fw-build | Installed under `~/zephyr-sdk-linux` (auto-discovered by `west`) |
| `usbipd.exe` (WSL) + `/dev/ttyACM0` | fw-flash | `usbipd.exe attach --wsl --busid <busid>`; re-attach after `-r` watchdog reset |
| `python3`, `pip`, `~/.cache/fw-docs/` | fw-docs | `./.agents/skills/fw-docs/scripts/fw_docs.sh --fetch-deps` (one-time) |
| `graphify` | code exploration | `graphify extract apps --code-only --force && graphify cluster-only apps --no-label --no-viz` |
| `cppcheck` (optional) | fw-static-analysis | Static checks on `apps/**/src/*.c` |

## 3. Quick index

| Skill | Purpose | Tier | Writes hardware? |
|---|---|---|---|
| fw-build | Build an app in `apps/` for HP, LP, or both cores via `scripts/build.sh` | small | no |
| fw-flash | Flash a built ESP32-S31 image via `scripts/flash.sh` and monitor UART | small | flash on request |
| fw-docs | Offline Sphinx site + App/File API Reference + Type Glossary + standalone/embedded HTML (`build/docs/html`) | small | no |
| fw-embedded | Knowledge: ESP32-S31 RISC-V HP/LP cores, D-cache, AXI GDMA, PSRAM, GPIOs, USB-Serial/JTAG | medium | no |
| fw-zephyr | Knowledge: Zephyr DTS overlays, Kconfig, Sysbuild, LVGL v9, net_mgmt, built-in shells | medium | no |
| fw-linker | Knowledge: ESP32-S31 memory regions, `.map` analysis, PSRAM `.bss` relocation | medium | no |
| fw-cmake | Knowledge: Zephyr CMakeLists, `west build`, `sysbuild.cmake`, snippets | medium | no |
| fw-static-analysis | Knowledge: compiler warnings, Zephyr stack sentinels/usage, `cppcheck` | medium | no |

Script paths (relative to repo root): `.agents/skills/<skill>/scripts/` with `fw_build.sh`, `fw_flash.sh`, `fw_docs.sh`. Every script supports `--help`.

## 4. Script output contract

- Success: one `OK ...` line per target unit.
- Failure:
  - `FAIL <unit> <step>: <decisive error>`
  - `cause: <probable cause>`
  - `log: <path>`
- Full logs are stored under `~/.cache/build-logs/` so agent context is never flooded by build chatter.

## 5. Skill reference

### fw-build
```bash
.agents/skills/fw-build/scripts/fw_build.sh --app dualcore_web_demo --core hp
.agents/skills/fw-build/scripts/fw_build.sh --app hello_dualcore --core both --pristine
```
Options: `-a|--app <name|path>`, `-c|--core <hp|lp|both>`, `-p|--pristine`, `-d|--build-dir <dir>`, `-S|--snippet <name>`, `--no-sysbuild`, `--sysbuild`, `-h|--help`. Log: `~/.cache/build-logs/fw-build.log`.

### fw-flash
```bash
.agents/skills/fw-flash/scripts/fw_flash.sh --app dualcore_web_demo --core hp --port /dev/ttyACM0 --reset
```
Only run hardware writes when explicitly requested by the user. Options: `-a|--app <name|path>`, `-c|--core <hp|lp>`, `-p|--port <dev>`, `-r|--reset`, `-m|--monitor`, `--monitor-only`, `-d|--build-dir <dir>`, `-h|--help`. Log: `~/.cache/build-logs/fw-flash.log`.

### fw-docs
```bash
.agents/skills/fw-docs/scripts/fw_docs.sh --fetch-deps               # one-time wheelhouse download
.agents/skills/fw-docs/scripts/fw_docs.sh --standalone --clean       # full site + single-file HTML
.agents/skills/fw-docs/scripts/fw_docs.sh --no-build --standalone    # skip ELF/MAP inspection if unbuilt
.agents/skills/fw-docs/scripts/fw_docs.sh --serve 8000               # localhost preview after build
```
Output: `build/docs/html/index.html` and `build/docs/html/esp32_s31_docs_<version>_standalone.html` (5 pages: Project Guide, Hardware Reference, Applications & Memory, App/File API Reference with clickable source viewer, and Type Glossary with bidirectional links; unified dark navy/cyan Web Console theme and `/` return link). Log: `~/.cache/build-logs/fw-docs.log`.
