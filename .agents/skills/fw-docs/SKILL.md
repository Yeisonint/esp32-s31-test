---
name: fw-docs
description: Generates offline ESP32-S31 Zephyr firmware documentation (Sphinx + sphinx_rtd_theme, not Doxygen) plus an optional single-file standalone HTML - workspace overview, hardware pinouts/images, applications overview, memory/artifacts summary from existing builds, API reference of documented C functions, and project README guides. Use when asked to generate or update project documentation.
tier: small
---
# Firmware documentation (`fw-docs`)

Generates an offline Read-the-Docs Sphinx HTML site (`build/docs/html/index.html`) and an optional single-file self-contained HTML (`--standalone`, `build/docs/html/esp32_s31_docs_<version>_standalone.html`).

## Run
```bash
.agents/skills/fw-docs/scripts/fw_docs.sh --fetch-deps                 # one-time cache download into ~/.cache/fw-docs/
.agents/skills/fw-docs/scripts/fw_docs.sh --standalone --clean         # full Sphinx site + standalone HTML
.agents/skills/fw-docs/scripts/fw_docs.sh --no-build --standalone      # skip firmware build if build/<app> is absent
.agents/skills/fw-docs/scripts/fw_docs.sh --app lvgl_eth_demo --serve  # filter app and serve locally on 127.0.0.1:8000
```

| Option | Meaning |
|---|---|
| `--app <name>` | Limit application/API/artifact inspection to one app under `apps/` (repeatable; default all apps) |
| `--out <dir>` | Output root (default `build/docs`: sources in `<out>/src`, site in `<out>/html`) |
| `--clean` | Delete `<out>/src`, `<out>/html`, and `<out>/.doctrees` before generating |
| `--standalone` | Also write `<out>/html/esp32_s31_docs_<version>_standalone.html` (one self-contained HTML file) |
| `--no-build` | Never build firmware; reads existing `build/<app>/<core>` ELF/bin/map artifacts if present |
| `--fresh-build` | Build each selected app (`hp` core) with `./scripts/build.sh` before extracting memory/artifact tables |
| `--version <label>` | Override version label in headers and standalone filename (default: `git describe --tags --always --dirty`) |
| `--fetch-deps` | Download pinned wheels into `~/.cache/fw-docs/wheels/` (the only option that uses the network) |
| `--open` | Print the `file://` URL of `index.html` after build |
| `--serve [port]` | Serve `<out>/html` on `127.0.0.1:<port>` (default `8000`) after build |

## Output contract
- Success:
  - `OK   docs <version>  build/docs/html/index.html  (<n> files, <m> documented functions, <t>s)`
  - With `--standalone`: `OK   docs standalone  <path>  (<bytes> bytes)`
- Failure: `FAIL <step>: <error>` + `cause:` + `log: ~/.cache/build-logs/fw-docs.log`.

## Offline operation
Normal runs never touch the network. `--fetch-deps` populates `~/.cache/fw-docs/wheels/` once; subsequent runs create/refresh `~/.cache/fw-docs/venv` via `pip install --no-index --find-links`, build with Sphinx (`myst_parser` + `sphinx_rtd_theme`), and run `offline_check.py` to strip external links/microdata and verify `0 external loads`.

## Documented functions (API Reference)
Only C/H functions in `apps/**/src/*.{c,h}` with a Doxygen comment (`/** ... */`, `/*! ... */`, `///`, `//!`) immediately above the declaration or definition are included (`@brief`, `@param`, `@return`, `@retval`, `@note`). Plain `/* */` or `//` comments are skipped.

## Token rules
Run `fw_docs.sh` only and report the `OK`/`FAIL` summary lines. On failure inspect the error lines from `~/.cache/build-logs/fw-docs.log` without pasting full logs.
