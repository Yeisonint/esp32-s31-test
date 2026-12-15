# LVGL Dual-Display + Ethernet Demo (`lvgl_eth_demo`)

Demonstrates simultaneous **LVGL** rendering on both displays plus **1000 Mbps RGMII Ethernet** connectivity verification (DHCPv4 + ICMPv4 Echo Request to the router gateway) on **ESP32-S31-Function-CoreBoard-1**:

- **WeAct Studio 2.8" TFT (`240×320`, ILI9341)** on `&spi2` (`zephyr,display` primary LVGL display): renders `"Hello World!"` and a live Ethernet status card (link speed, IPv4, gateway, router ping RTT).
- **SSD1306 OLED (`128×32`, I2C `0x3c`)** on `&i2c1` (secondary LVGL display via `lv_display_create(128, 32)`): renders `"Hello World!"`, assigned IPv4, and router ping status.
- **Ethernet (`&eth` + Motorcomm `YT8531` PHY)** via Zephyr PR #127887: acquires an IPv4 lease via DHCPv4 and pings the router gateway every 5 seconds.
- **Console**: routed over `&usb_serial` (`USB-DBG` Type-C port).

---

## Hardware Configuration & DTS Fix

- `&twai0` is disabled in [`boards/esp32s31_function_coreboard_esp32s31_hpcore.overlay`](./boards/esp32s31_function_coreboard_esp32s31_hpcore.overlay) so `GPIO44` (`I2C1_SDA`) and `GPIO45` (`SPI2` TFT `CS`) are free.
- `SB1`, `SB2`, and `SB3` are soldered on the WeAct module so the LCD and XPT2046 share `&spi2` (`GPIO35` MOSI, `GPIO36` SCK, `GPIO37` MISO) with `CS=GPIO45` and `T_CS=GPIO46` (held inactive).
- The TFT pads run at reduced drive strength (`SCLK` at `GPIO_DRIVE_CAP_0`, `MOSI`/`CS`/`RES`/`DC` at `GPIO_DRIVE_CAP_1`). At full drive, `SCLK` ringing on the jumper wires locks up the ILI9341 interface, and the panel shows white/grey stripes. See [`hardware/weact-tft-lcd-module.md`](../../hardware/weact-tft-lcd-module.md#signal-integrity-spi-clock-drive-strength).
- The TFT shows an `Uptime` counter that ticks every second, so a frozen panel is easy to spot.
- Confirmed TFT controller variant: **ILI9341** (`"ilitek,ili9341"`, using `PANEL_PIXEL_FORMAT_RGB_565X` for 4-wire 8-bit SPI byte order).

---

## Build, Flash, and Monitor

```bash
# Build (hpcore with MCUboot via --sysbuild)
./scripts/build.sh -c hp lvgl_eth_demo

# Flash over USB-DBG (-r applies watchdog-reset on the final domain) and open monitor
./scripts/flash.sh -p /dev/ttyACM0 -r lvgl_eth_demo -m
```
