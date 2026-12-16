---
name: fw-build
description: Build ESP32-S31 Zephyr firmware applications for hpcore, lpcore, or both via scripts/build.sh with concise OK/FAIL reporting and build logs. Use when asked to compile or verify any app in apps/.
tier: small
---
# Firmware build (`fw-build`)

Wraps `./scripts/build.sh` cleanly, keeps verbose west/ninja output in `~/.cache/build-logs/fw-build.log`, and reports one concise status line per unit.

## Run
```bash
.agents/skills/fw-build/scripts/fw_build.sh --app dualcore_web_demo --core hp
.agents/skills/fw-build/scripts/fw_build.sh --app hello_dualcore --core both --pristine
```

| Option | Meaning |
|---|---|
| `-a, --app <name\|path>` | App under `apps/` or path (required unless `--help`) |
| `-c, --core <hp\|lp\|both>` | Target core (`hp`, `lp`, `both`; default `both`) |
| `-p, --pristine` | Pass `-p always` to `west build` |
| `-d, --build-dir <dir>` | Base build directory (default `build/<app>`) |
| `-S, --snippet <name>` | Pass Zephyr snippet to `scripts/build.sh` (repeatable) |
| `--no-sysbuild` / `--sysbuild` | Override sysbuild mode |

## Output
- Success: `OK   build <app> (<core>)  sram=...  flash=...` (one line per requested core)
- Failure: `FAIL <app> <core>: <error>` + `cause:` + `log: ~/.cache/build-logs/fw-build.log`
