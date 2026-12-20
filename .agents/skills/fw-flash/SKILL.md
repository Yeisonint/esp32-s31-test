---
name: fw-flash
description: Flash a built ESP32-S31 firmware image via scripts/flash.sh with optional USB-Serial/JTAG watchdog reset and serial monitoring. Only run when the user explicitly requests flashing.
tier: small
---
# Firmware flash (`fw-flash`)

Thin entry point for `./scripts/flash.sh`: one `OK`/`FAIL` line, full `esptool`/`west flash` output in `~/.cache/build-logs/fw-flash.log`.

**Safety rule**: Never flash hardware unless the user explicitly asked to flash in the current request.

## Run
```bash
.agents/skills/fw-flash/scripts/fw_flash.sh --app dualcore_web_demo --core hp --port /dev/ttyACM0 --reset
```

| Option | Meaning |
|---|---|
| `-a, --app <name\|path>` | Built app name under `apps/` (default `dualcore_web_demo`) |
| `-c, --core <hp\|lp>` | Core to flash (`hp` or `lp`; default `hp`) |
| `-p, --port <dev>` | Serial device (e.g. `/dev/ttyACM0`, `/dev/ttyUSB0`) |
| `-r, --reset` | Use `--reset-type watchdog-reset` (recommended on `USB-DBG`) |
| `-d, --build-dir <dir>` | Explicit build folder (overrides `build/<app>/<core>`) |
| `-m, --monitor` | Open interactive serial monitor after flashing |
| `--monitor-only` | Open serial monitor without flashing |
| `-v, --verbose` | Stream the full esptool/west output |

## WSL USB-Serial/JTAG note
When flashing via `USB-DBG` (`/dev/ttyACM0`, `usbipd` BUSID from `usbipd.exe list`) with `--reset`, USB-Serial/JTAG temporarily disconnects and re-enumerates: re-attach in WSL via `usbipd.exe attach --wsl --busid <busid>` before reading serial logs.
