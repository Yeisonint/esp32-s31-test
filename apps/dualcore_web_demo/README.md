# dualcore_web_demo

Dual-core Zephyr application (`hpcore` + `lpcore` via sysbuild and MCUboot) combining ES8311 I2S full-duplex audio, real-time 4096-point FPU FFT spectrum analysis, PSRAM recording & WAV export, browser-decoded PCM song playback/streaming, BLE discovery/connection, WS2812 RGB LED modes, 4-tab ILI9341 touchscreen & SSD1306 OLED UIs, RGMII Gigabit Ethernet, runtime telemetry, and embedded offline project documentation served directly from the ESP32-S31.

## Features

| Feature | What it does | Where to use it |
| :--- | :--- | :--- |
| **Network** | RGMII Ethernet with DHCPv4, link/IP/speed reporting and ICMP ping to the gateway (every 5 s and on demand) | TFT `SYS`, web `SYS` |
| **Web console** | Single-page portal with live telemetry pushed over a WebSocket, all controls, and offline project documentation | `https://<board-ip>/`, `/docs` (self-signed certificate; `:80` redirects) |
| **REST API** | JSON status plus control of audio, LED, BLE, displays and ping | [Web Endpoints](#web-endpoints-port-80) |
| **WebSocket** | State pushed at about 15 Hz and control commands, for up to 4 clients | [WebSocket](#websocket-ws) |
| **Touchscreen UI** | LVGL v9 with tabs `SYS`, `FFT`, `AUDIO` and `BT/LED`, plus a touch cursor | ILI9341 + XPT2046 |
| **OLED summary** | IP, FFT peak and LP/CPU status, or three custom text lines | SSD1306 128x32, web `SYS` |
| **Custom messages** | Send text from the browser to the TFT or the OLED | Web `SYS` |
| **Audio capture** | 48 kHz / 16-bit full-duplex mic with high-pass filter, gain control, mute and output on/off | TFT `AUDIO`, web `AUDIO` |
| **Recording** | Up to ~21.8 s into PSRAM, normalized and noise-gated, playable and downloadable as WAV | TFT `FFT`, web `FFT`, `/api/audio/recording.wav` |
| **Song playback** | Upload a local audio file (decoded by the browser) of up to ~43.6 s and play/pause/stop it | Web `AUDIO`, `scripts/send_audio.py` |
| **Live audio stream** | Stream the browser's PC microphone, push PCM chunks over HTTPS, or 8 kHz audio over a BLE GATT characteristic, to the speaker | Web `AUDIO`, `scripts/send_audio.py --mode stream`, `scripts/ble_send_audio.py` |
| **Spectrum and pitch** | 4096-point FFT (32 log bars, 80 Hz-16 kHz), peak frequency, dBFS level and YIN pitch estimate | TFT `FFT`, web `FFT` |
| **Bluetooth LE** | Advertising as `ESP32-S31-Audio`, active scan, connect and disconnect. No Classic/A2DP | TFT `BT/LED`, web `BT/LED` |
| **RGB LED** | WS2812 modes `Off`, `Solid`, `VU` and `Status`, color presets and brightness | TFT `BT/LED`, web `BT/LED` |
| **Touch canvas** | Draw on the board screen and see the strokes in the browser (5 s fade) | Web `TOUCH` |
| **BOOT button** | Counts presses of `GPIO61` | Web `TOUCH`, serial log |
| **LP core supervisor** | Sleeps between 1 s wakeups and resets the board when the HP main loop, CPU0 or CPU1 stops; counts the resets | TFT `SYS`, `/api/status`, shell `lp` |
| **Telemetry** | CPU0 load, LVGL FPS, SRAM/PSRAM use, FFT time, Ethernet traffic | TFT `SYS`, web `SYS` |
| **Serial shell** | Zephyr shell with `net`, `i2c`, `spi`, `gpio` and `device` commands | USB serial console |

## On-board Verification

`.agents/lib/check.sh dualcore_web_demo_board [board-ip]` tests the flashed firmware: serial shell, web API, speaker-to-microphone loopback with a 440 Hz tone, BLE scan and BLE GATT audio from the host. It changes the LED, displays and speaker, then restores the LED and audio settings; the uploaded song and the recording are replaced. It needs `/dev/ttyACM0` and, on WSL, a Windows Python with `bleak`. The display image, touch input, LED color and browser interaction still need a manual check.

On WSL2 the check runs its web and audio tests with the Windows Python, to avoid the WSL NAT.

## Design Decisions

- The HTTP API has no authentication and does not validate `Origin`/`Host`: the board is meant for a protected local network only. Anyone who reaches it can control it and record from the microphone.
- The LP core halts between LP timer wakeups; the power saving has not been measured. A hang before `main()` is not detected. No LP-controlled LED (the on-board WS2812 is on `GPIO60`, outside the LP domain) and no LP GPIO wake-up source yet.
- The build keeps speed optimization (`-O2`). `-Os` was estimated to save about 14 KiB of internal SRAM and 200 KiB of flash, with untested effect on frame rate; reconsider it if SRAM runs out.
- Build with `-c hp`: sysbuild includes the LP image (`remote/`), and a standalone `-c lp` or `-c both` build fails for this app.

## Core Allocation and Hardware Capabilities

| Core | Thread / Context | Responsibilities & Platform Notes |
| :--- | :--- | :--- |
| **HP Core 0** (`esp32s31/hpcore`) | `main` (prio 5) | LVGL v9 4-tab touchscreen UI (`ILI9341` `240x320` SPI2 + AXI GDMA + XPT2046 pointer), `SSD1306` (`128x32` I2C1) summary, Ethernet/DHCPv4/ICMP gateway ping, WS2812 LED driver (`GPIO60` RMT), `GPIO61` BOOT button input, and 1 Hz CPU0/FPS/SRAM/PSRAM telemetry |
| **HP Core 0** (`esp32s31/hpcore`) | `audio_dsp_tid` (prio 3) | 48 kHz / 16-bit full-duplex `I2S0` + `ES8311` (`I2C0` `0x18`) + `NS4150B` speaker amp (`PA_CTRL GPIO57`), PSRAM mic recording & song/stream playback, 4096-point Hann-windowed FPU FFT (32 spectrum bins, peak Hz, dBFS, compute us) |
| **HP Core 0** (`esp32s31/hpcore`) | HTTPS server and `dualcore_ws_tid` (both prio 6) & BLE host | TCP port `443` (`80` redirects): web portal (`/`), `/docs`, `/api/*`, WAV export, streamed PCM song/live upload (`web_server.c`), WebSocket push (`web_ws.c`), and BLE active scan + ACL link (`bt_audio.c`) |
| **HP Core 1** | Default build: not active. SMP build: preemptible threads | Upstream Zephyr runs the S31 single core, so the default build keeps CPU1 in reset and all HP workloads share HP Core 0. The SMP build (see "SMP build") starts CPU1 with `patches/zephyr/0007`: preemptible threads (`main`, `audio_dsp_tid`, HTTPS, WebSocket) run on either core; cooperative, `wifi` and `wifi_ctrl` threads stay on HP Core 0. The UI shows `SMP` or `1xHP`, JSON `smp_supported`. |
| **LP Core** (`esp32s31/lpcore`) | Bare-metal, run on each LP timer wakeup (`remote/src/main.c`) | Supervisor, see "LP supervisor". `GPIO61` BOOT (`sw0`, `&gpio1 29`) cannot be routed to the LP core (`lp_gpio` has 8 LP domain pins), so BOOT presses are handled on HP. |

## Feature Notes & Known Platform Limitations

- **Bluetooth (`BLE` only)**: Active BLE scan and ACL connection are supported via the touchscreen and web portal. **Classic BR/EDR and A2DP headphone audio streaming are unavailable** in the vendored ESP32-S31 Zephyr/HAL port (missing `CONFIG_ESP32_BT_CTLR_BR_EDR_CRYPTO` / `tinycrypt` EC-DH dependency in HAL and missing `libsbc` for Zephyr A2DP SBC codec, plus `hci_esp32.c` only enables dual-mode BT on `SOC_SERIES_ESP32`). Audio output is therefore restricted to the onboard `NS4150B` speaker or `Off`.
- **HTTPS**: TLS 1.2, ECDHE-ECDSA P-256 with AES-128-GCM and server-side session cache. `scripts/gen_tls_cert.sh` creates a self-signed certificate inside the build tree (needs `openssl`); it is never committed and a pristine build creates a new one, so the browser warns again. Up to 5 TLS connections; the mbedTLS heap (192 KiB) is in PSRAM. A full handshake takes about 0.55 s (resumed: 31 ms). `CONFIG_PRIORITY_CEILING=4` keeps mutex priority inheritance from raising the HTTP server above the audio thread during a handshake; check with `.agents/lib/check.sh dualcore_web_demo_tls_audio <board-ip>`.
- **Browser songs, live stream and PC microphone**: the portal decodes local audio files (MP3/WAV/OGG/AAC) to **48 kHz mono 16-bit PCM** with the Web Audio API before uploading, so no codec decoder runs on the MCU. Local files get a 10 s selection (slider or drag on the waveform) and only that part is uploaded or streamed. `PC mic` records up to 10 s with `getUserMedia` + AudioWorklet and plays it on the board after the PC microphone is closed, so there is no acoustic feedback. For the same reason the board microphone is never monitored on the on-board speaker (source `MIC` is only audible on the Bluetooth output).
- **WS2812 RGB LED (`GPIO60`, RMT `led-strip`)**: Supports `Off`, `Solid` (custom RGB color), `VU Meter` (driven by live `fft_db`), and `Status` (recording blink red, BLE cyan, Ethernet+IP green, waiting amber) with `5–100%` brightness control. Boots in `Off` with green (`0x00E676`) preselected for `Solid`.
- **SRAM & PSRAM layout**: Internal SRAM keeps only DMA- and ISR-critical memory (I2S `rx_slab`/`tx_slab`, Ethernet DMA descriptors/buffers, kernel thread stacks). All large audio/FFT/HTTP/WebSocket buffers, the touch history ring, CPU-only `.bss` libraries (LVGL, net, HTTP server, WebSocket, Bluetooth host/common, mbedTLS/PSA, zvfs, fs, input, and the Wi-Fi blobs `libnet80211`/`libpp`, about 16 KB) and, through `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_NET_ALLOC` (local Zephyr patch `patches/zephyr/0002-*.patch`, applied by `scripts/build.sh`), the `net_buf`/`net_pkt` pools and network thread stacks live in the 16 MB PSRAM. This restores the tuned network budget (48/40 RX/TX net_bufs, 40 KiB TCP window) at ~92.5% internal SRAM with Wi-Fi station control (447 872 of 484 272 B, built with `CONFIG_SIZE_OPTIMIZATIONS`; system heap set to 96 KB with `CONFIG_HEAP_MEM_POOL_IGNORE_MIN` (see "SMP build"), 8 GDMA descriptors per channel, 6 Ethernet TX buffers; `.agents/checks/build_report.sh dualcore_web_demo` lists the consumers; the Zephyr HTTP server with WebSocket support costs about 22 KB over the previous hand-written server, TLS about 7 KB more). Ethernet DMA RX buffers are 4 (12 before Wi-Fi): they are initialized `DRAM_ATTR` data loaded by MCUboot, and 30 buffers grow the DRAM load segment into the running bootloader so the board hangs at boot. The exact boundary is unknown (images ending slightly above MCUboot's `dram_seg` start, `0x2f03f250`, do boot); `sections-dram-limit.ld` fails the link above `0x2f040600`, the highest load end verified on the board. `CONFIG_NET_ZPERF` stays disabled. Measured over Gigabit Ethernet (`dualcore_web_demo_throughput` and `_latency` checks): HTTPS upload ~250-310 kB/s, download ~175-190 kB/s, 15 FPS, CPU0 ~60%; `-O2` with 8 RX buffers costs 21 KB more and measured no better. `patches/zephyr/0004-*.patch` zeroes the FPU context of new RISC-V threads: without it the Wi-Fi thread, whose object comes from the uncleared PSRAM heap, faults with an illegal instruction at boot. The `WIFI` web card scans, joins and forgets networks (`src/wifi_ctrl.c`). Credentials are stored in NVS (`storage_partition`), **unencrypted**, only after a successful connection and are rejoined at boot (retried every 15 s). WPA3-only networks cannot be joined (`CONFIG_ESP32_WIFI_ENABLE_WPA3_SAE` is off); WPA2/WPA3 mixed ones join as WPA2. Flash writes run on a private work queue with its stack in internal SRAM. The web portal has no authentication: anyone who can reach it can change or erase the Wi-Fi network. Forget, join from the web page and rejoin after a reboot were verified on the SMP build on 2026-12-22.
- **Touch input**: the upstream XPT2046 driver reads only on a `T_PENIRQ` edge; `patches/zephyr/0003-*.patch` (applied by `scripts/build.sh`) keeps sampling every 15 ms while the pen is down. The driver reports X/Y plus `BTN_TOUCH=1` for every sample. Samples taken while the pen lands or lifts read far from the real point, so the overlay uses `z-threshold = 500` and `reads = 8`, and `touch_input_cb` accepts a press only after two consecutive samples agree within 20 px and drops single jumps over 48 px. The touch counter counts presses (not samples); history records press, release, and moves >= 3 px spaced >= 40 ms.
- **Pitch vs FFT peak**: `pitch_hz` is a YIN fundamental estimate (mic or playback signal decimated 48 -> 12 kHz, 60-500 Hz range, refreshed about every 43 ms, `0` unless a voice is detected: YIN voiced, above -50 dBFS and at least 3 spectral harmonics, so pure tones do not count; held about 0.5 s. When set, web, TFT and OLED show it as the main value with a voice indicator, median of the last 3 voiced values). `fft_peak_hz` is the loudest FFT bin (11.7 Hz bins over an 85 ms window; power averaged over about 150 ms, sub-bin parabolic interpolation; `0` unless a tone stands about 15 dB above the mean bin power) and is usually a harmonic near the first formant for vowels, so it can read several times the real pitch. Cost is reported as `pitch_us`.
- **TFT frame rate**: LVGL only redraws what changed, so the UI refresh period (`UI_REFRESH_MS`, 50 ms) caps the reported fps; the OLED refreshes every 150 ms. The SPI clock is 8 MHz (a full 240x320 frame takes about 154 ms), so large redraws limit the rate: the FFT bars are one custom-drawn object that only invalidates the strips that changed.
- **TFT FFT plot**: 32 log-spaced bars (80 Hz-16 kHz) with a dB axis (0 to -72 dBFS) and frequency ticks. LVGL objects come from `CONFIG_LV_Z_MEM_POOL_SIZE` (64 KiB, relocated to PSRAM with the LVGL `.bss`); at 48 KiB the axis objects exhausted the pool and `main` faulted at boot on a NULL object.
- **SPI flush CPU cost**: the stock ESP32 SPI driver polls for the end of each DMA transfer inside its interrupt handler, about 3.4 ms per LVGL chunk at 8 MHz. `patches/zephyr/0006-*.patch` (`CONFIG_SPI_ESP32_WAIT_IRQ`) sleeps until the transfer-done interrupt instead. Measured with `.agents/checks/cpu_threads.sh` (FFT tab): the UI thread `main` went from 52-54 % to 23-25 % of CPU0, at 15-16 FPS and +128 B of SRAM.
- **Render & audio timing**: PSRAM runs at 80 MHz. The ILI9341 LVGL draw buffer is an app-owned 8-line (3840 B) buffer in internal SRAM, and `tft_ui` only touches labels, styles and FFT bars whose values changed, which cut the LVGL thread from ~69% to ~23% of CPU0. I2S0 receives into a three-block DMA ring that never stops (`patches/zephyr/0005-*.patch`), uses 8-block driver queues, a 10 ms empty-TX deferral, and keeps the TX queue topped up to 4 blocks independently of RX, because the driver's per-block DMA restart makes RX slightly slower than TX and a 1:1 RX/TX loop underruns every few seconds.
- **FFT calibration**: `.agents/lib/check.sh dualcore_web_demo_fft <ip> [board|pc]` plays known tones and compares the peak (writes to the speaker). While a recording, song or stream plays, the FFT shows that digital signal; otherwise it shows the microphone.
- **Known audio limits**: in a silent room the microphone picks up about -49 dBFS of noise at 120-230 Hz, shown as the strongest component. CPU0 reads about 80 % while the status is polled (not compared with earlier firmware).
- **Mic pipeline**: ES8311 PGA at 24 dB, then per block: a 4th-order 80 Hz Butterworth high-pass (low enough to keep a male fundamental), FFT/recording. A finished recording is peak-normalized to -1 dBFS (max +24 dB) and noise-gated (-20 dB below the 20th-percentile floor + 10 dB) on the system workqueue.

## TFT Signal Integrity

- The TFT SPI pads run at reduced drive strength through [`apps/common/weact_tft/weact_tft_pads.c`](../common/weact_tft/weact_tft_pads.c). Without it, `SCLK` ringing on jumper wires locks up the ILI9341 and the panel shows white/grey stripes. See [`hardware/weact-tft-lcd-module.md`](../../hardware/weact-tft-lcd-module.md#signal-integrity-spi-clock-drive-strength).

## Web Endpoints (Port `80`)

| Endpoint | Method | Purpose |
| :--- | :--- | :--- |
| `/` | `GET` | Single-view control portal (no tabs): cards `SYS`, `AUDIO`, `FFT`, `BT/LED` and `TOUCH` in a responsive CSS grid (3 columns >= 1200 px, 2 columns >= 760 px, 1 column on phones). Includes text inputs, WAV download, song upload/stream, LED color picker, a live 32-band spectrum with dB/Hz axes, peak marker and pitch/peak/level text and a touch canvas that draws strokes with a 5 s fade. Served gzip-compressed with an `ETag` (`Cache-Control: no-cache`, `304` on revalidation). Page source: `web/index.html` (gzipped into the build tree by CMake); shared palette: `src/ui_theme.h` |
| `/docs` | `GET` | Gzipped offline HTML documentation generated by `fw-docs` (`docs_bundle.h`) |
| `/api/status` | `GET` | JSON snapshot of telemetry (CPU0, FPS, SRAM/PSRAM), LP supervisor, audio, 32-band FFT plus `fft_peak_hz`, `pitch_hz` and `pitch_us`, BLE scan/link, LED, Ethernet, and touch events |
| `/ws` | `GET` (upgrade) | WebSocket: state push and control commands, see [WebSocket](#websocket-ws) |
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
| `/api/wifi/scan` | `POST` | Start a Wi-Fi scan (`wifi_aps` in `/api/status`, strongest first) |
| `/api/wifi/connect` | `POST` | Join a network; form body `ssid=...&psk=...&sec=...` (`sec` from the scan, empty `psk` for open) |
| `/api/wifi/forget` | `POST` | Disconnect and erase the stored credentials |
| `/api/eth/ping` | `POST` | Trigger an immediate ICMP echo request to the DHCPv4 gateway |

The server is Zephyr's `HTTP_SERVER` over TLS (HTTP/1.1, keep-alive, one thread, 8 connections). Dynamic responses are chunked. A route serves one unfinished request at a time: a second client that posts to the same route while a body is still arriving gets `409 Conflict`. An unknown path or a wrong method returns `404`.

### WebSocket `/ws`

Messages are JSON text objects that use the `/api/status` key names; the client merges them into its state.

| Content | When it is sent |
| :--- | :--- |
| `hp_uptime_ms`, `fft_bins`, `fft_db`, `fft_peak_hz`, `pitch_hz` | Every message (about every 66 ms) |
| Link, audio, LED, BLE, message and touch position fields | When any of them changes |
| `cpu0_load_pct`, `fps`, memory, LP heartbeat, ping, `fft_us`, `pitch_us` | When changed, at most once per second |
| `bt_devs` | When the scan list changes |
| `touch_ev` (new touch records) | As soon as the touch happens (at least 20 ms between pushes) |

The first message after connecting carries every group plus `touch_history`. The Ethernet traffic counters, `bt_devs[].classic` and a few other fields the page does not show are only in `/api/status`.

Client text messages:

- A control command: the path and query of a `POST` route, then optionally a newline and the body, e.g. `/api/led/set?mode=1&b=255` or `/api/tft/text\nhello`. All `POST` routes except `audio/song` and `audio/stream` are accepted. No reply; the effect shows in the next push.
- `ping`, answered with `{"pong":1}`.
- `a<count>`: number of messages received so far. The board stops pushing when 30 messages are unacknowledged (and resynchronizes with a full message later), and closes a client that sends nothing for 8 s. A send that does not complete in 20 ms also closes it.

The page acknowledges every fifth message and reconnects 1 s after a drop, or after 4 s without messages. A fifth simultaneous client is refused.

### Latency and frame rate

`.agents/lib/check.sh dualcore_web_demo_latency <board-ip>` reports `GET /api/status` time, push rate, WebSocket ping round trip, LVGL fps and CPU0 without changing anything on the board. Add `--write` to also time command-to-push round trips through the TFT message (restored afterwards).

### Sending audio from a PC (`scripts/send_audio.py`)

`scripts/send_audio.py` uses `ffmpeg` to turn any audio/video file, or a synthesized signal, into the
48 kHz mono s16le PCM the board plays, and sends it over the HTTP API above (song upload up to 43.69 s,
or paced live stream). Use `--dry-run` to decode only and `--save-pcm PATH` to keep the PCM.

```bash
python3 scripts/send_audio.py music.mp3 --start 30 --duration 40       # song upload to PSRAM
python3 scripts/send_audio.py movie.mkv --mode stream --gain-db 3      # paced live stream
python3 scripts/send_audio.py --synth sweep --duration 5 --host 192.168.1.100
```

## LP supervisor

The LP core monitors both HP cores through `struct lp_state` in LP SRAM (`src/ipc_shared.h`, no
mailbox). In the kernel init (`PRE_KERNEL_2`, once the clock driver has reset TIMG0) HP arms the TIMG0 watchdog with a 30 s timeout, so a hang or fatal
error before `main()` resets the board (not logged). The main loop and one thread per HP CPU (main loop
priority) each advance a counter. At the
start of `main()` HP re-arms the TIMG0 watchdog (MWDT0, 5 s); the LP core wakes every second and feeds it.
It stops feeding, so the chip resets, when a counter has not moved for 15 s, or has not reported at all
60 s after `main()` (boot hang). Any other reset (flashing, esptool download mode) disarms MWDT0, so the
LP core does not interrupt it. The LP watchdog (RWDT) is not used: it stayed armed in download mode.

Information the LP core keeps:

- Per source: beats, current and worst silence of this boot, seconds from `main()` to the first report.
- The last 4 hangs: stalled sources, boot or run time, seconds since `main()`, the thread on each CPU and
  the state of the main thread. HP samples this context every 500 ms (timer, plus each CPU sampling the
  other).
- Shell: `lp status` prints all of it; `lp hang <main|cpu0|cpu1|boot|early>` provokes a hang (test only).
- `/api/status`: `lp_heartbeats`, `lp_wdt_timeouts`, `lp_wdt_reason` (bit 0 main loop, 1 CPU0, 2 CPU1),
  `lp_wdt_alert`, `lp_max_silent_s` (main, CPU0, CPU1), `lp_last_fault` (also shown in the web page).
- Counts and log survive watchdog resets; power-on clears them (esptool `watchdog-reset` can too).

Limits: a hang in the ROM, in MCUboot or in the SoC code and drivers before `PRE_KERNEL_2` (PSRAM and
clock init included) is not detected. A CPU0 stuck with interrupts off also stops the system
tick, so all three sources stall (`main+cpu0+cpu1` means CPU0) and the thread names can be up to one
sample old.

Verify with `.agents/lib/check.sh lp_supervisor` (USB serial). On 2026-12-20 the SMP build recovered and
logged main, CPU0, CPU1 and boot hangs, with no reset in 40 s of download mode. The single-core build
compiles with this monitor but was last tested on the board before the log was added. `smp_flash` x100
and 120 s of HTTPS load passed with no forced reset, also before the log was added.
On 2026-12-22 the SMP build at `57e9122` passed the whole check: main, CPU0 and CPU1 hangs reset after
20-26 s, the boot hang after 89 s, the hang before `main()` came back after 61 s, no reset in 40 s of
download mode.

- Rerun on the SMP build at `57e9122`, 2026-12-22: Wi-Fi credentials saved from the web page (after
  forgetting the network) survived a reboot; `smp_soak` 2 min passed (312 HTTPS requests and 1883
  WebSocket messages without errors, BLE audio connected and playing, no resets, 80.9 % load). Too short
  to judge PSRAM growth.
- Open: Ethernet upload read 136-237 kB/s on 2026-12-20 against the ~250-310 kB/s above (no A/B
  comparison).

## Build and Flash

```bash
# 1. Generate the embedded documentation header + Sphinx site
.agents/skills/fw-docs/scripts/fw_docs.sh --no-build --standalone --clean --embed-header apps/dualcore_web_demo/generated/docs_bundle.h

# 2. Build MCUboot + HP core + LP core via sysbuild
./scripts/build.sh -c hp dualcore_web_demo

# 3. Flash via USB-DBG (only when requested)
./scripts/flash.sh -c hp -p /dev/ttyACM0 -r dualcore_web_demo -m
```

### SMP build (both HP cores, experimental)

```bash
./scripts/build.sh -c hp -d build/dualcore_web_demo_smp dualcore_web_demo -- \
  -DEXTRA_CONF_FILE=smp.conf -DEXTRA_DTC_OVERLAY_FILE=smp.overlay
```

`.agents/lib/check.sh dualcore_smp_build` builds this and the default variant. Design
(`patches/zephyr/0007-soc-esp32s31-smp.patch`):

- CPU1 has `zephyr,deferred-start`: `main()` starts it after all drivers are set up, so their
  interrupts stay on CPU0. Cooperative threads (network, BLE, system work queue) are pinned to
  CPU0 first; preemptible threads run on either core. If one cannot be pinned, CPU1 stays off.
- Flash operations park the other core in IRAM (`soc_mp_pause_others()`).
- Upstream Zephyr disables Bluetooth and the Espressif Wi-Fi driver under SMP; `0007` and
  `patches/zephyr/0010` allow them on the S31 with `CONFIG_SCHED_CPU_MASK`, relying on the
  pinning above. The Wi-Fi blob task (`wifi`), `wifi_ctrl` and the driver
  event thread are also pinned to CPU0: the blob
  masks its interrupt with `esprv_int_disable()`, which acts on the calling CPU only.
- mbedTLS / TF-PSA-Crypto are built with `MBEDTLS_THREADING_C` (`tls_threading/`,
  `src/tls_threading.c`, Zephyr mutexes). Zephyr has no option for it, and without it the
  mbedTLS heap, the PSA key slots and the PSA random generator are unlocked: parallel TLS
  handshakes on both cores corrupted the heap (load fault in AES-GCM, or `mbedtls_exit()`
  hanging the board).
- System heap (96 KB, internal SRAM). It holds only BLE controller and Wi-Fi driver blocks, so
  nothing in it can move to PSRAM (a system heap there does not work: the BLE blob panics at boot).
  Measured with `heap_usage` (60 s load): 61 KB after boot (about 40 KB BLE controller, the rest
  Wi-Fi driver and coexistence task), 77-79 KB peak under HTTPS load, the growth being Wi-Fi
  dynamic TX buffers; 18 KB stay free. With the former 80 KB heap the peak left 384 B after 82 min,
  and before the Wi-Fi RX buffers were cut to 6 + 3 static, `k_malloc()` failed in the BLE port
  (`hci_driver_vhci_tx`, `assert(buf)`, `abort()`). Dynamic Wi-Fi buffers are capped at 16 TX +
  16 RX (default 32 + 32) so a traffic burst cannot drain the heap.
  `NET_SOCKETS_TLS_MAX_CONTEXTS=8` (was 6, below the 8 HTTP clients) removes
  `Failed to allocate TLS context`. `smp_soak` 10 min passed with the HTTPS server on CPU1.
- The reported CPU load is the mean of both cores (the UI and JSON name `cpu0` is unchanged).
- The I2S driver keeps its GDMA and timer callbacks out of thread paths with `irq_lock()`,
  which under SMP masks only the local CPU. `patches/zephyr/0008` takes the same (global)
  lock in the callbacks; without it TX blocks were freed or relinked while the audio thread
  on CPU1 queued one.
- `smp.overlay` makes I2C0 (ES8311) and I2C1 (OLED) share one interrupt line. The I2C ISR
  woke its waiter on every call, so OLED interrupts ended codec transfers early; a failed
  ES8311 write leaves the microphone muted until the next `audio_codec_start()` (`fft_db`
  stuck at -90 dBFS). `patches/zephyr/0009` ignores calls without an event of the controller.

Audio DSP cost (2026-12-23, silent 440 Hz song, output off, idle / HTTP + WebSocket load):
the FFT buffers are in PSRAM, so a busy second core slows `audio_dsp_tid` through memory contention.
A real-input FFT (2048 complex points) plus `-O2` for `audio_dsp.c` took it from 18.4 / 26.6 % of a
core to 11.1 / 16.9 % (`fft_us` median 5.8 / 7.2 ms to 2.6 / 3.7 ms), with identical spectrum bars.
Measure with `.agents/lib/check.sh dualcore_web_demo_fft_load <board-ip>` (replaces the board song).

Internal SRAM (linker `sram0_0_seg`): 481 792 of 484 272 B with Wi-Fi on the SMP build (2 480 B free);
the default build uses about 453 KB. On the board 2026-12-20: `dualcore_web_demo_fft` 13/14 at
`vol=85` (the miss was one reading taken by room noise), `audio_rx_err`/`audio_tx_err` 0.
With Wi-Fi: `smp_wifi` 10/10 reboot cycles (stored network, HTTPS on both interfaces, 566/0
requests), `smp_flash` x100 under Wi-Fi load, `dualcore_web_demo_tls_audio` on both IPs OK.
`dualcore_web_demo_latency`: Wi-Fi GET 375/599 ms, Ethernet 246/268 ms (median/p90),
16 FPS, CPU 41-44 % (mean of both cores). `cpu_threads` does not support SMP yet.
