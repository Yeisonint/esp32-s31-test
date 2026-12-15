---
name: fw-static-analysis
description: Static analysis, compiler warning hygiene, and Zephyr stack-usage checks on apps/. Use before finalizing C/C++ firmware changes or investigating stack/safety warnings.
tier: medium
---
# Static Analysis & Stack Hygiene

## Compiler & Linker Checks
- Always verify zero new warnings in app sources (`apps/**/src/*.{c,h}`) during `/fw-build` (`~/.cache/build-logs/fw-build.log`).
- Never suppress warnings globally or modify vendored `zephyr/`/`modules/`/`bootloader/` code to silence warnings.

## Zephyr Runtime Stack Safety
- Enable `CONFIG_STACK_SENTINEL=y` and `CONFIG_INIT_STACKS=y` in `prj.conf` while developing.
- Watch critical thread stacks on ESP32-S31 when adding networking, SSH, LVGL, or logging:
  - `CONFIG_MAIN_STACK_SIZE`
  - `CONFIG_LOG_PROCESS_THREAD_STACK_SIZE`
  - `CONFIG_NET_MGMT_EVENT_STACK_SIZE`
  - `CONFIG_SYSTEM_WORKQUEUE_STACK_SIZE`
  - `CONFIG_SHELL_STACK_SIZE`
- When `CONFIG_KERNEL_SHELL=y` is active, inspect live stack high-water marks with `kernel stacks` instead of guessing sizes.

## Optional `cppcheck`
If `cppcheck` is installed, run it only on changed files under `apps/`:
```bash
cppcheck -q --enable=warning,performance,portability --std=c99 apps/<app>/src/*.c
```
Treat `error`-severity issues as real bugs; evaluate style/missing-include noise carefully.
