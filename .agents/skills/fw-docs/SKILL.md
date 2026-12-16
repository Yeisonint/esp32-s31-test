---
name: fw-docs
description: Generates offline ESP32-S31 Zephyr firmware documentation (Sphinx + sphinx_rtd_theme + Doxygen XML API extraction) plus an optional single-file standalone HTML and gzipped C header for on-device web serving. Use when asked to generate or update project documentation.
tier: small
---
# Firmware documentation (`fw-docs`)

Generates an offline Read-the-Docs Sphinx HTML site (`build/docs/html/index.html`) without duplicating repository Markdown guides, plus an optional single-file self-contained HTML (`--standalone`) and gzipped C embed header (`--embed-header`).

## Run
```bash
.agents/skills/fw-docs/scripts/fw_docs.sh --fetch-deps                 # one-time cache download into ~/.cache/fw-docs/
.agents/skills/fw-docs/scripts/fw_docs.sh --standalone --clean         # full Sphinx site + standalone HTML
.agents/skills/fw-docs/scripts/fw_docs.sh --no-build --standalone --embed-header apps/dualcore_web_demo/src/docs_bundle.h
.agents/skills/fw-docs/scripts/fw_docs.sh --app dualcore_web_demo --serve  # filter app and serve locally on 127.0.0.1:8000
```

| Option | Meaning |
|---|---|
| `--app <name>` | Limit application/API/artifact inspection to one app under `apps/` (repeatable; default all apps) |
| `--out <dir>` | Output root (default `build/docs`: sources in `<out>/src`, site in `<out>/html`) |
| `--clean` | Delete `<out>/src`, `<out>/html`, `<out>/.doctrees`, and `<out>/doxygen` before generating |
| `--standalone` | Also write `<out>/html/esp32_s31_docs_<version>_standalone.html` (one self-contained HTML file) |
| `--embed-header <path>` | Write a gzipped compact standalone HTML as a C byte-array header (`embedded_docs_html_gz[]`) |
| `--no-build` | Never build firmware; reads existing `build/<app>/<core>` ELF/bin/map artifacts if present |
| `--fresh-build` | Build each selected app (`hp` core) with `./scripts/build.sh` before extracting memory/artifact tables |
| `--version <label>` | Override version label in headers and standalone filename (default: `git describe --tags --always --dirty`) |
| `--fetch-deps` | Download pinned wheels into `~/.cache/fw-docs/wheels/` (the only option that uses the network) |
| `--open` | Print the `file://` URL of `index.html` after build |
| `--serve [port]` | Serve `<out>/html` on `127.0.0.1:<port>` (default `8000`) after build |

## Page Structure (Zero Redundancy)
1. **Project Guide** (`readme`): directly renders root `README.md` (workspace setup, build/flash commands, `zperf`/`iperf3` guide).
2. **Hardware Reference** (`hardware`): directly renders `hardware/README.md` + board/display Markdown sheets with copied images.
3. **Applications & Memory** (`apps`): app matrix, memory/artifact tables from `build/<app>/`, and each app's `README.md` rendered once.
4. **API Reference (Doxygen)** (`api`): Doxygen XML (`doxygen`) extraction of documented `/** ... */` / `///` C/H functions in `apps/`.

## Output contract
- Success:
  - `OK   docs <version>  build/docs/html/index.html  (<n> html files, <m> documented functions, <t>s)`
  - With `--standalone`: `OK   docs standalone  <path>  (<bytes> bytes)`
  - With `--embed-header`: `OK   docs embed  <path>  (<bytes> bytes gz)`
- Failure: `FAIL <step>: <error>` + `cause:` + `log: ~/.cache/build-logs/fw-docs.log`.
