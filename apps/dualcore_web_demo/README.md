# dualcore_web_demo

Dual-core Zephyr application (`hpcore` + `lpcore` via sysbuild and MCUboot) combining ES8311 I2S full-duplex audio, real-time 512-point FPU FFT spectrum analysis, PSRAM recording & WAV export, browser-decoded PCM song playback/streaming, BLE discovery/connection, WS2812 RGB LED modes, 4-tab ILI9341 touchscreen & SSD1306 OLED UIs, RGMII Gigabit Ethernet, runtime telemetry, and embedded offline project documentation served directly from the ESP32-S31.

## Features

| Feature | What it does | Where to use it |
| :--- | :--- | :--- |
| **Network** | RGMII Ethernet with DHCPv4, link/IP/speed reporting and ICMP ping to the gateway (every 5 s and on demand) | TFT `SYS`, web `SYS` |
| **Web console** | Single-page portal with live telemetry, all controls, and offline project documentation | `http://<board-ip>/`, `/docs` |
| **REST API** | JSON status plus control of audio, LED, BLE, displays and ping | [Web Endpoints](#web-endpoints-port-80) |
| **Touchscreen UI** | LVGL v9 with tabs `SYS`, `FFT`, `AUDIO` and `BT/LED`, plus a touch cursor | ILI9341 + XPT2046 |
| **OLED summary** | IP, FFT peak and LP/CPU status, or three custom text lines | SSD1306 128x32, web `SYS` |
| **Custom messages** | Send text from the browser to the TFT or the OLED | Web `SYS` |
| **Audio capture** | 48 kHz / 16-bit full-duplex mic with high-pass filter, gain control, mute and output on/off | TFT `AUDIO`, web `AUDIO` |
| **Recording** | Up to ~21.8 s into PSRAM, normalized and noise-gated, playable and downloadable as WAV | TFT `FFT`, web `FFT`, `/api/audio/recording.wav` |
| **Song playback** | Upload a local audio file (decoded by the browser) of up to ~43.6 s and play/pause/stop it | Web `AUDIO`, `scripts/send_audio.py` |
| **Live audio stream** | Push PCM chunks over HTTP, or 8 kHz audio over a BLE GATT characteristic, to the speaker | Web `AUDIO`, `scripts/send_audio.py --mode stream`, `scripts/ble_send_audio.py` |
| **Spectrum and pitch** | 512-point FFT (32 bars), peak frequency, dBFS level and YIN pitch estimate | TFT `FFT`, web `FFT` |
| **Bluetooth LE** | Advertising as `ESP32-S31-Audio`, active scan, connect and disconnect. No Classic/A2DP | TFT `BT/LED`, web `BT/LED` |
| **RGB LED** | WS2812 modes `Off`, `Solid`, `VU` and `Status`, color presets and brightness | TFT `BT/LED`, web `BT/LED` |
| **Touch canvas** | Draw on the board screen and see the strokes in the browser (5 s fade) | Web `TOUCH` |
| **BOOT button** | Counts presses of `GPIO61` | Web `TOUCH`, serial log |
| **LP core supervisor** | 1 Hz heartbeat and watchdog that raises an alert when the HP core stops answering | TFT `SYS`, `/api/status` |
| **Telemetry** | CPU0 load, LVGL FPS, SRAM/PSRAM use, FFT time, Ethernet traffic | TFT `SYS`, web `SYS` |
| **Serial shell** | Zephyr shell with `net`, `i2c`, `spi`, `gpio` and `device` commands | USB serial console |

## On-board Verification

`.agents/lib/check.sh dualcore_web_demo_board [board-ip]` tests the flashed firmware: serial shell, web API, speaker-to-microphone loopback with a 440 Hz tone, BLE scan and BLE GATT audio from the host. It changes the LED, displays and speaker, then restores the LED and audio settings; the uploaded song and the recording are replaced. It needs `/dev/ttyACM0` and, on WSL, a Windows Python with `bleak`. The display image, touch input, LED color and browser interaction still need a manual check.

On WSL2 a few HTTP requests to the board get no response (2 of 201 in the check sequence, 0 of 198 for the same sequence from Windows on the same PC), so the check runs its web and audio tests with the Windows Python.

## Design Decisions

- The HTTP API has no authentication and does not validate `Origin`/`Host`: the board is meant for a protected local network only. Anyone who reaches it can control it and record from the microphone.
- The LP core supervisor busy-waits. It works, and the power saving of a sleep mode has not been measured.
- The build keeps speed optimization (`-O2`). `-Os` was estimated to save about 14 KiB of internal SRAM and 200 KiB of flash, with untested effect on frame rate; reconsider it if SRAM runs out.
- Build with `-c hp`: sysbuild includes the LP image (`remote/`), and a standalone `-c lp` or `-c both` build fails for this app.

## Core Allocation and Hardware Capabilities

| Core | Thread / Context | Responsibilities & Platform Notes |
| :--- | :--- | :--- |
| **HP Core 0** (`esp32s31/hpcore`) | `main` (prio 5) | LVGL v9 4-tab touchscreen UI (`ILI9341` `240x320` SPI2 + AXI GDMA + XPT2046 pointer), `SSD1306` (`128x32` I2C1) summary, Ethernet/DHCPv4/ICMP gateway ping, WS2812 LED driver (`GPIO60` RMT), `GPIO61` BOOT button input, and 1 Hz CPU0/FPS/SRAM/PSRAM telemetry |
| **HP Core 0** (`esp32s31/hpcore`) | `audio_dsp_tid` (prio 3) | 48 kHz / 16-bit full-duplex `I2S0` + `ES8311` (`I2C0` `0x18`) + `NS4150B` speaker amp (`PA_CTRL GPIO57`), PSRAM mic recording & song/stream playback, 512-point Hann-windowed FPU FFT (32 spectrum bins, peak Hz, dBFS, compute us) |
| **HP Core 0** (`esp32s31/hpcore`) | `dualcore_web_tid` (prio 6) & BLE host | TCP port `80` web portal (`/`), `/docs`, JSON telemetry (`/api/status`), WAV export, streamed PCM song/live upload, and BLE active scan + ACL link (`bt_audio.c`) |
| **HP Core 1** | Not active | **SMP unsupported in this ESP32-S31 Zephyr port**: `zephyr/soc/espressif/esp32s31/hw_init.c` hardcodes `core_nums = 1` and `soc.c` gates CPU1 reset/clock when `!CONFIG_SMP`. All HP workloads share HP Core 0. |
| **LP Core** (`esp32s31/lpcore`) | Bare-metal LP loop (`remote/src/main.c`) | Supervisor role: 1 Hz heartbeat TX (`lp_supervisor_msg` over `&mbox0`), HP keepalive watchdog (`hp_alive_msg`, 5-tick timeout counter/alert), and LP uptime tracking. Note: `GPIO61` BOOT button (`sw0`, `&gpio1 29`) cannot be routed to the LP core (`lp_gpio` is limited to 8 LP domain pins), so BOOT presses are handled on HP Core 0. |

## Feature Notes & Known Platform Limitations

- **Bluetooth (`BLE` only)**: Active BLE scan and ACL connection are supported via the touchscreen and web portal. **Classic BR/EDR and A2DP headphone audio streaming are unavailable** in the vendored ESP32-S31 Zephyr/HAL port (missing `CONFIG_ESP32_BT_CTLR_BR_EDR_CRYPTO` / `tinycrypt` EC-DH dependency in HAL and missing `libsbc` for Zephyr A2DP SBC codec, plus `hci_esp32.c` only enables dual-mode BT on `SOC_SERIES_ESP32`). Audio output is therefore restricted to the onboard `NS4150B` speaker or `Off`.
- **Browser Songs & Live Stream over Plain HTTP**: The web portal uses the browser Web Audio API (`OfflineAudioContext`) to decode local audio files (MP3/WAV/OGG/AAC) to **48 kHz mono 16-bit PCM** before uploading/streaming to the MCU — no audio codec decoder runs on the MCU. Because the device serves plain HTTP (not HTTPS), browsers block `getUserMedia()` PC microphone capture; live streaming uses decoded local audio chunks over `POST /api/audio/stream`.
- **WS2812 RGB LED (`GPIO60`, RMT `led-strip`)**: Supports `Off`, `Solid` (custom RGB color), `VU Meter` (driven by live `fft_db`), and `Status` (recording blink red, BLE cyan, Ethernet+IP green, waiting amber) with `5–100%` brightness control. Boots in `Off` with green (`0x00E676`) preselected for `Solid`.
- **SRAM & PSRAM layout**: Internal SRAM keeps only DMA- and ISR-critical memory (I2S `rx_slab`/`tx_slab`, Ethernet DMA descriptors/buffers, kernel thread stacks). All large audio/FFT/HTTP buffers, the touch history ring, CPU-only `.bss` libraries (LVGL, net, Bluetooth host/common, mbedTLS/PSA, zvfs, fs, input) and, through `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_NET_ALLOC` (local Zephyr patch `patches/zephyr/0002-*.patch`, applied by `scripts/build.sh`), the `net_buf`/`net_pkt` pools and network thread stacks live in the 16 MB PSRAM. This restores the tuned network budget (48/40 RX/TX net_bufs, 40 KiB TCP window) at ~88.5% internal SRAM (428 672 of 484 272 B). Ethernet DMA RX buffers stay at 12: they are initialized `DRAM_ATTR` data loaded by MCUboot, and 30 buffers grow the DRAM load segment past `0x2f03f250`, overwriting the running bootloader so the board hangs at boot. `CONFIG_NET_ZPERF` stays disabled.
- **Touch input**: the XPT2046 reports X/Y plus `BTN_TOUCH=1` for every sample. Samples taken while the pen lands or lifts read far from the real point, so the overlay uses `z-threshold = 500` and `reads = 8`, and `touch_input_cb` accepts a press only after two consecutive samples agree within 20 px and drops single jumps over 48 px. The touch counter counts presses (not samples); history records press, release, and moves >= 3 px spaced >= 40 ms.
- **Pitch vs FFT peak**: `pitch_hz` is a YIN fundamental estimate (mic or playback signal decimated 48 -> 12 kHz, 60-500 Hz range, refreshed about every 43 ms, `0` when unvoiced or below -50 dBFS, median of the last 3 voiced values). `fft_peak_hz` is the loudest FFT bin (sub-bin parabolic interpolation, 93.75 Hz bins) and is usually a harmonic near the first formant for vowels, so it can read several times the real pitch. Cost is reported as `pitch_us`.
- **TFT FFT plot**: 32 linear bars (375 Hz each, 0-12 kHz) with a dB axis (0 to -72 dBFS) and kHz ticks. LVGL objects come from `CONFIG_LV_Z_MEM_POOL_SIZE` (64 KiB, relocated to PSRAM with the LVGL `.bss`); at 48 KiB the axis objects exhausted the pool and `main` faulted at boot on a NULL object.
- **Render & audio timing**: PSRAM runs at 80 MHz. The ILI9341 LVGL draw buffer is an app-owned 8-line (3840 B) buffer in internal SRAM, and `tft_ui` only touches labels, styles and FFT bars whose values changed, which cut the LVGL thread from ~69% to ~23% of CPU0. I2S0 uses 8-block RX/TX slabs and driver queues, a 10 ms empty-TX deferral, and keeps the TX queue topped up to 4 blocks independently of RX, because the driver's per-block DMA restart makes RX slightly slower than TX and a 1:1 RX/TX loop underruns every few seconds.
- **Mic pipeline**: ES8311 PGA at 24 dB, then per block: concealment of the step left by the driver's RX DMA re-arm gap (index 2 of each 512-frame block, 1 ms linear-prediction ramp), a 4th-order 200 Hz Butterworth high-pass (mains hum harmonics), FFT/recording. A finished recording is peak-normalized to -1 dBFS (max +24 dB) and noise-gated (-20 dB below the 20th-percentile floor + 10 dB) on the system workqueue.

## TFT Signal Integrity

- The TFT SPI pads run at reduced drive strength through [`apps/common/weact_tft/weact_tft_pads.c`](../common/weact_tft/weact_tft_pads.c). Without it, `SCLK` ringing on jumper wires locks up the ILI9341 and the panel shows white/grey stripes. See [`hardware/weact-tft-lcd-module.md`](../../hardware/weact-tft-lcd-module.md#signal-integrity-spi-clock-drive-strength).

## Web Endpoints (Port `80`)

| Endpoint | Method | Purpose |
| :--- | :--- | :--- |
| `/` | `GET` | Single-view control portal (no tabs): cards `SYS`, `AUDIO`, `FFT`, `BT/LED` and `TOUCH` in a responsive CSS grid (3 columns >= 1200 px, 2 columns >= 760 px, 1 column on phones). Includes text inputs, WAV download, song upload/stream, LED color picker, live pitch/peak/level text (no spectrum chart) and a touch canvas that draws strokes with a 5 s fade. Served gzip-compressed with an `ETag` (`Cache-Control: no-cache`, `304` on revalidation). Page source: `web/index.html` (gzipped into the build tree by CMake); shared palette: `src/ui_theme.h` |
| `/docs` | `GET` | Gzipped offline HTML documentation generated by `fw-docs` (`docs_bundle.h`) |
| `/api/status` | `GET` | JSON snapshot of telemetry (CPU0, FPS, SRAM/PSRAM), LP supervisor, audio, 32-band FFT plus `fft_peak_hz`, `pitch_hz` and `pitch_us`, BLE scan/link, LED, Ethernet, and touch events |
| `/api/audio/recording.wav` | `GET` | Download recorded PSRAM mic buffer as a 48 kHz mono 16-bit PCM `.wav` file |
| `/api/audio/control` | `POST` | Audio transport & mixer (`cmd=play\|pause\|stop\|rec_start\|rec_stop`, `vol`, `mute`, `mic`, `src`, `out`) |
| `/api/audio/song` | `POST` | Stream 48 kHz mono int16 PCM song chunks into PSRAM (`mode=begin\|append\|end&name=...`) |
| `/api/audio/stream` | `POST` | Push live 48 kHz mono int16 PCM chunks into the playback stream ring (`autoplay=0\|1`) |
| `/api/bt/scan` | `POST` | Start an 8-second active BLE discovery scan |
| `/api/bt/connect` | `POST` | Connect via BLE ACL (`mac=...&type=...`) |
| `/api/bt/disconnect` | `POST` | Disconnect active BLE peer |
| `/api/led/set` | `POST` | Configure WS2812 mode, RGB color, and brightness (`mode`, `r`, `g`, `b`, `bright`) |
| `/api/tft/text` | `POST` | Set or clear the message shown on the TFT `SYS` tab |
| `/api/oled/text` | `POST` | Display up to 3 custom text lines on the 128x32 SSD1306 OLED |
| `/api/oled/reset` | `POST` | Restore the live IP / FFT Peak / LP+CPU summary view on the OLED |
| `/api/eth/ping` | `POST` | Trigger an immediate ICMP echo request to the DHCPv4 gateway |

### Sending audio from a PC (`scripts/send_audio.py`)

`scripts/send_audio.py` uses `ffmpeg` to turn any audio/video file, or a synthesized signal, into the
48 kHz mono s16le PCM the board plays, and sends it over the HTTP API above (song upload up to 43.69 s,
or paced live stream). Use `--dry-run` to decode only and `--save-pcm PATH` to keep the PCM.

```bash
python3 scripts/send_audio.py music.mp3 --start 30 --duration 40       # song upload to PSRAM
python3 scripts/send_audio.py movie.mkv --mode stream --gain-db 3      # paced live stream
python3 scripts/send_audio.py --synth sweep --duration 5 --host 192.168.1.100
```

## Build and Flash

```bash
# 1. Generate the embedded documentation header + Sphinx site
.agents/skills/fw-docs/scripts/fw_docs.sh --no-build --standalone --clean --embed-header apps/dualcore_web_demo/generated/docs_bundle.h

# 2. Build MCUboot + HP core + LP core via sysbuild
./scripts/build.sh -c hp dualcore_web_demo

# 3. Flash via USB-DBG (only when requested)
./scripts/flash.sh -c hp -p /dev/ttyACM0 -r dualcore_web_demo -m
```
