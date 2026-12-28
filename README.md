# ESP32-S31 Zephyr Workspace

Minimal **Zephyr RTOS** `.west` workspace for the **ESP32-S31-Function-CoreBoard-1** (`esp32s31_function_coreboard`), fetching only the modules required for ESP32-S31 (`zephyr`, `hal_espressif`, `lvgl`, `mcuboot`, `mbedtls`, `tf-psa-crypto`, and `picolibc`).

> `manifest/west.yml` currently tracks Zephyr PR #127887 (`refs/pull/127887/head`) to enable the ESP32-S31 RGMII Ethernet MAC and Motorcomm YT8531 PHY until merged into Zephyr `main`.

---

## Applications & Highlights

| App | Summary | Docs |
| :--- | :--- | :--- |
| **`apps/dualcore_web_demo`** | Dual-core Zephyr **SMP** (`CPU0` + `CPU1`) + **LP core supervisor** watchdog, RGMII Gigabit Ethernet + **Wi-Fi STA** (scan/join/NVS persistence), **HTTPS/WSS** control portal with embedded offline `/docs`, ES8311 48 kHz full-duplex audio, real-time 4096-point FPU FFT spectrum + YIN voice pitch detection, PSRAM recording & WAV export, HTTPS and BLE GATT audio streaming, 4-tab LVGL v9 ILI9341 touchscreen + SSD1306 OLED UI, WS2812 RGB LED modes, and serial shell. | [apps/dualcore_web_demo/README.md](./apps/dualcore_web_demo/README.md) |
| **`apps/hello_dualcore`** | Minimal dual-core sysbuild starter (`hpcore` SMP + `lpcore` remote) with display overlay. | `apps/hello_dualcore/` |

---

## Repository Layout

```text
esp32-s31-test/
├── .agents/
│   ├── checks/         # Automated build, host, and board verification checks (run via .agents/lib/check.sh)
│   └── rules/          # Workspace agent rules (English-only repository policy)
├── manifest/
│   └── west.yml        # West manifest with minimal ESP32-S31 allowlist
├── apps/
│   ├── common/            # Shared peripheral helpers (WeAct TFT pad drive-strength fix)
│   ├── dualcore_web_demo/ # Dual-core SMP LVGL + XPT2046 touch, Wi-Fi, HTTPS/WSS, BLE audio & docs
│   └── hello_dualcore/    # Dual-core sysbuild starter (HP + LP) with display overlay
├── hardware/
│   ├── enclosure/      # 3D-printable enclosure scripts and preview
│   └── images/         # Board/display reference images and wiring docs
├── patches/
│   └── zephyr/         # Local Zephyr patches applied automatically during builds
├── scripts/
│   ├── setup.sh          # Initializes .venv, .west, modules, blobs, and Python deps
│   ├── build.sh          # Builds an app for hpcore, lpcore, or both cores
│   ├── flash.sh          # Flashes a build and opens the serial monitor
│   ├── gen_tls_cert.sh   # Generates self-signed TLS cert/key headers for HTTPS portal
│   ├── send_audio.py     # Uploads or streams PCM audio over HTTPS to the board
│   └── ble_send_audio.py # Streams 8 kHz audio over BLE GATT to the board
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

Each core prints one `OK`/`FAIL` line (plus warnings from `apps/`); full logs are in `~/.cache/build-logs/`. Add `-m` (`--mem`) for the memory usage table or `-v` (`--verbose`) to stream the whole output. `flash.sh` follows the same rule (`-v` for the `esptool` output).

`scripts/build.sh` automatically uses `.venv` and unsets `ZEPHYR_BASE` to prevent conflicts with other workspaces. Any `patches/zephyr/*.patch` files are applied to `zephyr/` for the duration of the build and cleanly reverted on exit so the vendored `zephyr/` tree stays unmodified. It accepts:
- A **folder name under `apps/`** (e.g., `dualcore_web_demo`).
- A **relative path** to a Zephyr application.
- An **absolute path** (e.g., `/home/user/projects/my_app`).

### Common Commands

```bash
# Build for BOTH cores independently (default: hpcore with --sysbuild + lpcore)
./scripts/build.sh hello_dualcore

# Build dual-core sysbuild app (MCUboot + HP core + LP core together)
./scripts/build.sh -c hp dualcore_web_demo

# Build only HP core (with MCUboot via --sysbuild)
./scripts/build.sh -c hp dualcore_web_demo

# Build only LP core standalone
./scripts/build.sh -c lp hello_dualcore

# Build HP core without MCUboot (Simple Boot)
./scripts/build.sh -c hp --no-sysbuild hello_dualcore

# Pristine (clean) build
./scripts/build.sh -p -c hp dualcore_web_demo

# Apply flash/PSRAM snippets (e.g., 16 MB flash)
./scripts/build.sh -c hp -S espressif-flash-16M dualcore_web_demo

# Build an external application by absolute path
./scripts/build.sh /absolute/path/to/my_app

# Show memory usage (SRAM, PSRAM, flash)
./scripts/build.sh -c hp -m dualcore_web_demo

# Forward extra CMake/west arguments after '--'
./scripts/build.sh -c hp dualcore_web_demo -- -DCONFIG_LOG=y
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

# HP core (sysbuild + MCUboot, builds HP + LP images)
west build -b esp32s31_function_coreboard/esp32s31/hpcore apps/dualcore_web_demo -d build/dualcore_web_demo/hpcore --sysbuild

# LP core standalone
west build -b esp32s31_function_coreboard/esp32s31/lpcore apps/hello_dualcore/remote -d build/hello_dualcore/lpcore
```

---

## Flashing and Serial Monitor (`scripts/flash.sh`)

```bash
# Flash dualcore_web_demo (hpcore sysbuild by default) and open the serial monitor
./scripts/flash.sh dualcore_web_demo -m

# Specify serial port and use watchdog-reset (useful over USB Serial/JTAG)
./scripts/flash.sh -c hp -p /dev/ttyACM0 -r dualcore_web_demo -m

# Open serial monitor only for an existing build (Ctrl+] to exit)
./scripts/flash.sh --monitor-only dualcore_web_demo
```

### Manual `west` Equivalents

```bash
source .venv/bin/activate

# Flash
west flash -d build/dualcore_web_demo/hpcore --reset-type watchdog-reset

# Open monitor (must be invoked from the build directory)
(cd build/dualcore_web_demo/hpcore && west espressif monitor)
```

---

## Gigabit Ethernet Throughput Test (`zperf` + `iperf3`)

Measure RGMII Gigabit Ethernet (`eth@20350000`, Motorcomm YT8531 PHY) TCP and UDP throughput using Zephyr's `zperf` subsystem with `iperf3` protocol compatibility (`CONFIG_NET_ZPERF_IPERF3=y`, TCP/UDP port `5201`).

### 1. Standalone `zperf` Sample (Recommended)

`CONFIG_NET_ZPERF` is currently **disabled** in `apps/dualcore_web_demo/` to fit Wi-Fi, HTTPS/WSS, BLE, LVGL, and audio DSP within internal DRAM. Use Zephyr's standalone `zperf` sample to benchmark raw RGMII Ethernet throughput:

```bash
./scripts/build.sh -c hp zephyr/samples/net/zperf -- \
  -DEXTRA_CONF_FILE=iperf3.conf \
  -DCONFIG_NET_DHCPV4=y \
  -DCONFIG_NET_IPV6=n

./scripts/flash.sh -c hp -p /dev/ttyACM0 -r zperf -m
```

### 2. Board-Side Zephyr Shell Commands

Once booted with an IPv4 address via DHCP (`dualcore_web_demo` auto-starts port `5201`, while standalone `zperf` starts listeners via shell):

```text
uart:~$ net iface
uart:~$ zperf tcp download              # start TCP iperf3 server manually (if stopped)
uart:~$ zperf udp download              # start UDP iperf3 server manually (if stopped)
uart:~$ zperf tcp upload <HOST_IP> 5201 10 1K
uart:~$ zperf udp upload <HOST_IP> 5201 10 1470 500M
```

> **Reverse mode (`-R`) note:** Zephyr's `zperf` `iperf3` server refuses `-R` reverse-mode requests by design (`CONFIG_NET_ZPERF_IPERF3`). To measure board-to-host transmit throughput, run `iperf3 -s` on the host and `zperf tcp upload <HOST_IP> 5201 10 1K` on the board shell.

### 3. Host Commands (`iperf3`)

#### Linux Host

```bash
# Install iperf3 (Debian / Ubuntu)
sudo apt update && sudo apt install -y iperf3

# Run iperf3 server on host (for 'zperf tcp/udp upload' from board)
iperf3 -s

# TCP throughput: host -> board (to board port 5201)
iperf3 -c <BOARD_IP> -t 10

# UDP throughput: host -> board (to board port 5201)
iperf3 -c <BOARD_IP> -u -b 500M -t 10
```

#### Windows Host

```powershell
# Install iperf3 via winget
winget install ar51an.iPerf3

# Run iperf3 server on host (for 'zperf tcp/udp upload' from board)
iperf3.exe -s

# TCP throughput: host -> board (to board port 5201)
iperf3.exe -c <BOARD_IP> -t 10

# UDP throughput: host -> board (to board port 5201)
iperf3.exe -c <BOARD_IP> -u -b 500M -t 10
```

> **Windows Firewall note:** When running `iperf3.exe -s` on Windows, allow inbound TCP/UDP port `5201` on your private LAN profile in Windows Defender Firewall so the ESP32-S31 can connect to the host server.

---

## Offline Documentation (`/fw-docs`)

Generate the offline Read-the-Docs HTML site and single-file standalone documentation (using Doxygen for the C/H API reference and Sphinx `myst_parser` for workspace Markdown guides):

```bash
# One-time offline wheel cache
.agents/skills/fw-docs/scripts/fw_docs.sh --fetch-deps

# Build full HTML site + standalone single-file HTML into build/docs/html/
.agents/skills/fw-docs/scripts/fw_docs.sh --standalone --clean

# Preview locally over HTTP on http://127.0.0.1:8000/
.agents/skills/fw-docs/scripts/fw_docs.sh --serve 8000
```

---

## Adding New Applications in `apps/`

1. Create a folder `apps/<my_app>/` containing `CMakeLists.txt`, `prj.conf`, and `src/main.c` (use `apps/hello_dualcore/` as a template).
2. Build directly by name:

```bash
./scripts/build.sh <my_app>
```

---

## Verification Checks

Run repeatable build, host, and board checks through `.agents/lib/check.sh`:

```bash
.agents/lib/check.sh --list                        # List all available checks
.agents/lib/check.sh build_report dualcore_web_demo # Flash/SRAM/PSRAM memory report
.agents/lib/check.sh dualcore_web_demo_board <ip>  # Serial, HTTPS API, audio loopback & BLE test
.agents/lib/check.sh smp_soak <ip>                 # Multi-core SMP soak test
.agents/lib/check.sh lp_supervisor                 # LP core watchdog supervision test
```

---

## Companion Project

- Standalone ESP-IDF v6.1.1 bilingual voice assistant (**BEN**) built for the same board: [Yeisonint/ESP-assistant](https://github.com/Yeisonint/ESP-assistant)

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
