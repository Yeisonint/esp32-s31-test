---
name: fw-cmake
description: Zephyr CMake and Sysbuild knowledge for esp32-s31-test (CMakeLists.txt, sysbuild.cmake, Kconfig.sysbuild, west build options, snippets, dual-core builds). Read when editing CMake or sysbuild files.
tier: medium
---
# Zephyr CMake & Sysbuild Knowledge

## App Build Structure
- Single-core app (`apps/<app>/CMakeLists.txt`): `find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})`, `project(<name>)`, `target_sources(app PRIVATE src/main.c)`.
- Dual-core sysbuild app (`apps/hello_dualcore/`): uses `sysbuild.cmake` (`ExternalZephyrProject_Add(...)`) and `Kconfig.sysbuild` to co-build the HP image (`esp32s31_function_coreboard/esp32s31/hpcore`) and the companion LP image (`apps/<app>/remote` for `esp32s31/lpcore`).

## Wrapper & Build Paths
- `./scripts/build.sh` always builds into `build/<app>/<core>/` with `.venv/bin` on `PATH` and `ZEPHYR_BASE` unset so west resolves the workspace manifest automatically.
- Use `/fw-build` (`.agents/skills/fw-build/scripts/fw_build.sh`) for standardized logging and concise memory usage reporting.
- Keep `CMakeLists.txt` free of hardcoded workstation paths or toolchain binaries.
