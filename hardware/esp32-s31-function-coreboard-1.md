# ESP32-S31-Function-CoreBoard-1

Development board built around the **ESP32-S31-WROOM-3** module.

## Reference Images

### Front View (Annotated)
![ESP32-S31-Function-CoreBoard-1 Front](./images/esp32-s31-function-coreboard-1-front.png)

### Back View (Annotated)
![ESP32-S31-Function-CoreBoard-1 Back](./images/esp32-s31-function-coreboard-1-back.png)

### Block Diagram
![ESP32-S31-Function-CoreBoard-1 Block Diagram](./images/esp32-s31-function-coreboard-1-block-diagram.png)

## Key Specifications

- **SoC**: Espressif ESP32-S31
  - **HP Core**: Dual-core 32-bit RISC-V (`RV32IMAFC` + Zc/Zb), up to 320 MHz, FPU, 512 KB HP SRAM
  - **LP Core**: Low-power 32-bit RISC-V, up to 40 MHz, 32 KB LP SRAM
- **Memory (module)**: 16 MB Flash, 16 MB PSRAM
- **Wireless**: 2.4 GHz Wi-Fi 6 (802.11ax), Bluetooth 5.4 (LE & BR/EDR), IEEE 802.15.4 (Thread/Zigbee)
- **Wired & Onboard Peripherals**:
  - Two USB Type-C ports: USB-to-UART bridge (power & serial console) and native USB Serial/JTAG (power, flashing & debugging)
  - USB 2.0 Type-A host port (USB OTG High-Speed)
  - 10/100/1000 Mbps Ethernet port with PHY and transformer
  - ES8311 mono audio codec with onboard microphone and NS4150B class-D amplifier
  - Addressable RGB LED (`WS2812` via RMT) and `BOOT` button
  - 40-pin `J2` expansion header and `J5` current-measurement headers

## Zephyr Board Targets

- **HP Core**: `esp32s31_function_coreboard/esp32s31/hpcore`
- **LP Core**: `esp32s31_function_coreboard/esp32s31/lpcore`

## Complete `J2` Expansion Header Pinout (40-Pin)

From the official [ESP32-S31-Function-CoreBoard-1 User Guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-function-coreboard-1/user_guide.html):

| `J2` Pin | Label | Type | Function | Assigned in This Setup |
| :---: | :--- | :---: | :--- | :--- |
| 1 | `G` | G | Ground | Common `GND` |
| 2 | `G` | G | Ground | Common `GND` |
| 3 | `TX0` | I/O/T | `U0TXD`, `GPIO58` | USB-to-UART console TX |
| 4 | `RXD` | I/O/T | `U0RXD`, `GPIO59` | USB-to-UART console RX |
| 5 | `61` | I/O/T | `BOOT`, `GPIO61` | Onboard `BOOT` button (`sw0`) |
| 6 | `60` | I/O/T | `GPIO60` | Onboard RGB LED (`WS2812`) |
| 7 | `2` | I/O/T | `GPIO2` | Free |
| 8 | `G` | G | Ground | Common `GND` |
| 9 | `0` | I/O/T | `GPIO0` | Free |
| 10 | `3` | I/O/T | `GPIO3` | Free |
| 11 | `49` | I/O/T | `GPIO49` | **WeAct TFT `BL`** (Backlight) |
| 12 | `1` | I/O/T | `GPIO1` | Free |
| 13 | `47` | I/O/T | `GPIO47` | **WeAct TFT `RES`** (Reset) |
| 14 | `48` | I/O/T | `GPIO48` | **WeAct TFT `D/C`** (Data/Command) |
| 15 | `45` | I/O/T | `GPIO45` | **WeAct TFT `CS`** *(disable `&twai0` in DTS)* |
| 16 | `46` | I/O/T | `GPIO46` | **WeAct Touch `T_CS`** |
| 17 | `43` | I/O/T | `GPIO43` | **WeAct Touch `T_PENIRQ`** (`TPEN`) |
| 18 | `44` | I/O/T | `GPIO44` | **SSD1306 OLED `SDA`** (`&i2c1`; *disable `&twai0` in DTS*) |
| 19 | `40` | I/O/T | `GPIO40` | Free |
| 20 | `42` | I/O/T | `GPIO42` | **SSD1306 OLED `SCL`** (`&i2c1`) |
| 21 | `39` | I/O/T | `GPIO39` | Free |
| 22 | `38` | I/O/T | `GPIO38` | Free |
| 23 | `37` | I/O/T | `GPIO37` | **WeAct TFT/Touch `SDO` / `T_MISO`** (`&spi2`) |
| 24 | `36` | I/O/T | `GPIO36` | **WeAct TFT/Touch `SCL` / `T_SCK`** (`&spi2`) |
| 25 | `35` | I/O/T | `GPIO35` | **WeAct TFT/Touch `SDA` / `T_MOSI`** (`&spi2`) |
| 26 | `D0` | I/O/T | `SDIO_DATA0`, `GPIO20` | Free |
| 27 | `D1` | I/O/T | `SDIO_DATA1`, `GPIO21` | Free |
| 28 | `D2` | I/O/T | `SDIO_DATA2`, `GPIO22` | Free |
| 29 | `D3` | I/O/T | `SDIO_DATA3`, `GPIO23` | Free |
| 30 | `CLK` | I/O/T | `SDIO_CLK`, `GPIO24` | Free |
| 31 | `CMD` | I/O/T | `SDIO_CMD`, `GPIO25` | Free |
| 32 | `4` | I/O/T | `GPIO4` | Free |
| 33 | `G` | G | Ground | Common `GND` |
| 34 | `G` | G | Ground | Common `GND` |
| 35 | `3V3` | P | `3.3 V` power supply | TFT `VCC` & OLED `VCC` |
| 36 | `3V3` | P | `3.3 V` power supply | `3.3 V` rail |
| 37 | `G` | G | Ground | Common `GND` |
| 38 | `G` | G | Ground | Common `GND` |
| 39 | `5V` | P | `5 V` power supply | Available |
| 40 | `5V` | P | `5 V` power supply | Available |

> Type legend: `P` = Power, `I` = Input, `O` = Output, `T` = High-impedance, `G` = Ground.
> Note: On ESP32-S31 in Zephyr, `GPIO0–GPIO31` map to `&gpio0` (`0–31`), while `GPIO32–GPIO61` map to `&gpio1` (`GPIO - 32`, i.e., `GPIO35` = `&gpio1 3`, `GPIO49` = `&gpio1 17`).

## Onboard Zephyr Default DTS Pin Allocation

From `zephyr/boards/espressif/esp32s31_function_coreboard/esp32s31_function_coreboard_hpcore.dts` and `esp32s31_function_coreboard_hpcore-pinctrl.dtsi`:

| Peripheral / Alias | Zephyr Node | GPIO(s) | Notes |
| :--- | :--- | :--- | :--- |
| Console UART | `&uart0` | `GPIO58` (TX), `GPIO59` (RX) | Wired to USB-to-UART bridge (`115200` baud) |
| Default I2C bus | `&i2c0` | `GPIO51` (SDA), `GPIO50` (SCL) | Enabled at `400 kHz` (`I2C_BITRATE_FAST`), used by ES8311 codec |
| Audio I2S | `&i2s0` | `GPIO52` (MCLK), `GPIO53` (O_BCK), `GPIO55` (O_WS), `GPIO56` (O_SD), `GPIO54` (I_SD) | Connected to ES8311 audio codec |
| CAN / TWAI | `&twai0` | `GPIO44` (TX), `GPIO45` (RX) | **Enabled by default in Zephyr DTS**; disable `&twai0` in overlays using `GPIO44`/`GPIO45` |
| RGB LED (`led-strip`) | `&rmt` (`&led_strip`) | `GPIO60` | WS2812 (`RMT_OUT0_GPIO60`) |
| Boot button (`sw0`) | `&boot_button` | `GPIO61` (`&gpio1 29`) | Active low, internal pull-up |

## Available Buses for External Displays

Defined in `zephyr/dts/riscv/espressif/esp32s31/esp32s31_common.dtsi`:

- **SPI**: `&spi2`, `&spi3` (routable to `J2` GPIOs via `pinctrl`)
- **I2C**: `&i2c0` (`GPIO51` SDA / `GPIO50` SCL) and `&i2c1` (routable to `J2` GPIOs via `pinctrl`)

## References

- [ESP32-S31-Function-CoreBoard-1 User Guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-function-coreboard-1/user_guide.html)
- [ESP32-S31 Datasheet](https://documentation.espressif.com/esp32-s31_datasheet_en.html)
