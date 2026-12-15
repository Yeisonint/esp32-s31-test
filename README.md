# ESP32-S31 Zephyr Workspace

Minimal **Zephyr RTOS** `.west` workspace for the **ESP32-S31-Function-CoreBoard-1** (`esp32s31_function_coreboard`), fetching only the modules required for ESP32-S31 (`zephyr`, `hal_espressif`, `lvgl`, `mcuboot`, `mbedtls`, `tf-psa-crypto`, and `picolibc`).

> `manifest/west.yml` currently tracks Zephyr PR #127887 (`refs/pull/127887/head`) to enable the ESP32-S31 RGMII Ethernet MAC and Motorcomm YT8531 PHY until merged into Zephyr `main`.

---

## Repository Layout

```text
esp32-s31-test/
├── .agents/
│   └── rules/          # Workspace agent rules (English-only repository policy)
├── manifest/
│   └── west.yml        # West manifest with minimal ESP32-S31 allowlist
├── apps/
│   ├── hello_world/    # Single-core sample compatible with hpcore and lpcore
│   ├── hello_dualcore/ # Dual-core sysbuild sample (HP + LP) with display overlay
│   ├── lvgl_eth_demo/  # LVGL on both displays (ILI9341 + SSD1306) + RGMII Ethernet ping
│   └── tft_raw_test/   # Raw SPI/GPIO WeAct TFT diagnostics (IDs, touch, pads, fills)
├── hardware/           # Board/display docs, full pinouts, and reference images
├── scripts/
│   ├── setup.sh        # Initializes .venv, .west, modules, blobs, and Python deps
│   ├── build.sh        # Builds an app for hpcore, lpcore, or both cores
│   └── flash.sh        # Flashes a build and opens the serial monitor
├── .west/              # Local west configuration (gitignored)
├── .venv/              # Local Python virtual environment (gitignored)
├── zephyr/             # Zephyr tree (main branch, managed by west)
├── modules/            # Minimal modules (hal_espressif + blobs, crypto, picolibc)
├── bootloader/         # MCUboot (managed by west)
└── build/              # Build outputs (gitignored)
```

> The manifest lives in `manifest/west.yml` rather than the repository root so `zephyr_module.py` does not mistake the workspace root for a Zephyr module containing `zephyr/`.

---

## Prerequisites

- **OS**: Linux (or WSL2).
- **System tools**: `git`, `python3`, `python3-venv`, `cmake`, `ninja`, `dtc`.
- **Zephyr SDK** installed and registered with CMake (`~/.cmake/packages/Zephyr-sdk`), including the RISC-V toolchain (`riscv64-zephyr-elf`).

---

## Setup From Scratch (Fresh Clone)

### Quick Setup (Recommended)

```bash
./scripts/setup.sh
```

If you already have another Zephyr workspace on your machine and want to reuse it as a local clone cache:

```bash
./scripts/setup.sh --cache /path/to/zephyr_workspace
```

### Manual Step-by-Step Setup

```bash
# 1. Create local virtual environment and install west
python3 -m venv .venv
source .venv/bin/activate
pip install "west>=0.14.0"

# 2. Initialize .west from the local manifest and fetch minimal modules
west init -l manifest
west update --narrow

# 3. Fetch Espressif binary blobs (includes esp32s31 libraries)
west blobs fetch hal_espressif

# 4. Install minimal Python dependencies (Zephyr base, hal_espressif, MCUboot)
pip install \
  -r zephyr/scripts/requirements-base.txt \
  -r modules/hal/espressif/zephyr/requirements.txt \
  -r bootloader/mcuboot/zephyr/requirements.txt
```

---

## Building with `scripts/build.sh`

`scripts/build.sh` automatically uses `.venv` and unsets `ZEPHYR_BASE` to prevent conflicts with other workspaces. It accepts:
- A **folder name under `apps/`** (e.g., `hello_world`).
- A **relative path** to a Zephyr application.
- An **absolute path** (e.g., `/home/user/projects/my_app`).

### Common Commands

```bash
# Build for BOTH cores independently (default: hpcore with --sysbuild + lpcore)
./scripts/build.sh hello_world

# Build dual-core sysbuild app (MCUboot + HP core + LP core together)
./scripts/build.sh -c hp hello_dualcore

# Build only HP core (with MCUboot via --sysbuild)
./scripts/build.sh -c hp hello_world

# Build only LP core
./scripts/build.sh -c lp hello_world

# Build HP core without MCUboot (Simple Boot)
./scripts/build.sh -c hp --no-sysbuild hello_world

# Pristine (clean) build
./scripts/build.sh -p hello_world

# Apply flash/PSRAM snippets (e.g., 16 MB flash)
./scripts/build.sh -c hp -S espressif-flash-16M hello_world

# Build an external application by absolute path
./scripts/build.sh /absolute/path/to/my_app

# Forward extra CMake/west arguments after '--'
./scripts/build.sh -c hp hello_world -- -DCONFIG_LOG=y
```

### Build Outputs

By default, artifacts are placed under `build/<app_name>/<core>/`:

- **HP core (`--sysbuild`, default)**:
  - Application: `build/<app>/hpcore/<app>/zephyr/zephyr.bin` (and `zephyr.elf`)
  - MCUboot bootloader: `build/<app>/hpcore/mcuboot/zephyr/zephyr.bin`
- **HP core (`--no-sysbuild`)**:
  - Application (Simple Boot): `build/<app>/hpcore/zephyr/zephyr.bin`
- **LP core**:
  - Application: `build/<app>/lpcore/zephyr/zephyr.bin`

### Manual `west build` Equivalents

```bash
source .venv/bin/activate

# HP core (sysbuild + MCUboot)
west build -b esp32s31_function_coreboard/esp32s31/hpcore apps/hello_world -d build/hello_world/hpcore --sysbuild

# LP core
west build -b esp32s31_function_coreboard/esp32s31/lpcore apps/hello_world -d build/hello_world/lpcore
```

---

## Flashing and Serial Monitor (`scripts/flash.sh`)

```bash
# Flash hello_world (hpcore by default) and open the serial monitor
./scripts/flash.sh hello_world -m

# Specify serial port and use watchdog-reset (useful over USB Serial/JTAG)
./scripts/flash.sh -c hp -p /dev/ttyACM0 -r hello_world -m

# Open serial monitor only for an existing build (Ctrl+] to exit)
./scripts/flash.sh --monitor-only hello_world
```

### Manual `west` Equivalents

```bash
source .venv/bin/activate

# Flash
west flash -d build/hello_world/hpcore --reset-type watchdog-reset

# Open monitor (must be invoked from the build directory)
(cd build/hello_world/hpcore && west espressif monitor)
```

---

## Adding New Applications in `apps/`

1. Create a folder `apps/<my_app>/` containing `CMakeLists.txt`, `prj.conf`, and `src/main.c` (use `apps/hello_world/` as a template).
2. Build directly by name:

```bash
./scripts/build.sh <my_app>
```

---

## Hardware

Full hardware documentation, pin allocations, and Zephyr devicetree notes live in [`hardware/`](./hardware/README.md):

| Component | Details | Link |
| :--- | :--- | :--- |
| **Board** | **ESP32-S31-Function-CoreBoard-1** (`ESP32-S31-WROOM-3`, 16 MB Flash, 16 MB PSRAM) | [hardware/esp32-s31-function-coreboard-1.md](./hardware/esp32-s31-function-coreboard-1.md) |
| **TFT Display** | **WeAct Studio 2.8" TFT-LCD Module** (240×320 SPI, confirmed **ILI9341**, XPT2046 touch with `SB1–SB3` soldered on `&spi2`) | [hardware/weact-tft-lcd-module.md](./hardware/weact-tft-lcd-module.md) ([Upstream Repo](https://github.com/WeActStudio/WeActStudio.TFT-LCD-Module)) |
| **OLED Display** | **SSD1306 128×32 I2C OLED** (monochrome 128×32, I2C `0x3C` on `&i2c1`) | [hardware/ssd1306-oled-128x32.md](./hardware/ssd1306-oled-128x32.md) |

### Quick Board Reference (`esp32s31_function_coreboard`)

- **Zephyr board targets**:
  - HP core (main dual-core RISC-V): `esp32s31_function_coreboard/esp32s31/hpcore`
  - LP core (low-power RISC-V): `esp32s31_function_coreboard/esp32s31/lpcore`
- **USB Type-C ports**:
  - USB-to-UART bridge: power and serial console (`GPIO58` TX / `GPIO59` RX).
  - Native USB Serial/JTAG: power, flashing, and debugging. If the chip remains in download mode after `west flash`, pass `-r` (`--reset-type watchdog-reset`) to `scripts/flash.sh`.
- **Onboard peripherals**: `I2C0` (`GPIO51` SDA / `GPIO50` SCL), addressable RGB LED (`GPIO60`), and `BOOT` button (`GPIO61`).
