# WeAct Studio 2.8" TFT-LCD Module

- **Upstream Repository**: [WeActStudio/WeActStudio.TFT-LCD-Module](https://github.com/WeActStudio/WeActStudio.TFT-LCD-Module)

## Reference Image

![WeAct Studio 2.8-inch TFT-LCD Module](./images/weact-2.8inch-tft-lcd.png)

## Hardware Overview

Based on the upstream `Doc/` and `Hardware/` documentation (`WeAct-2.8InchLCDModule_V10.pdf`):

- **Display Size & Resolution**: 2.8-inch TFT, `240 × 320` pixels (16-bit RGB565)
- **Confirmed Bench Variant**: **ILI9341** (`ilitek,ili9341`), verified via SPI register probing on this unit (`0x0A = 0x98`, `0x0C: 0x06 -> 0x05` after `0x3A = 0x55`, `0x09 (1-dummy) = 0x80 0x53 0x00 0x00`, `0x04 = 0x00 0x00 0x00` per WeAct's `LCD_Get_Id()`, and XPT2046 `AUX(LDR) = 0x7ff8`).
- **Display Controller Variants (Module Family)**:
  - **ILI9341** (`Doc/ILI9341.pdf`) — **installed on this unit**
  - **ST7789V** (`Doc/ST7789V_SPEC_V1.0.pdf`) — alternate batch variant
- **Interface**: 4-wire SPI (`IM[2:0] = 110` on FPC `J1`), `3.3 V` logic (`VDD33` via onboard `U1` `ME6216A33XG` LDO)
- **Backlight Control**: Active-high `BL` pin driving MOSFET `Q1` (`SI2302`) with a `33 kΩ` pull-down (`R22`)
- **Touch Controller**: **XPT2046** resistive touch (`U2`, `Doc/XPT2046.pdf`)
- **Light Sensor**: Onboard **GL5516** LDR (`Doc/GL5516_LDR_SENSOR.PDF`) wired to `XPT2046` `AUX`

## Solder Bridge Configuration (`SB1`, `SB2`, `SB3` Soldered)

On the back of the `WeAct-2.8InchLCDModule_V10` PCB, solder bridges `SB1`, `SB2`, and `SB3` tie the XPT2046 touch SPI lines to the main LCD SPI bus:

| Solder Bridge | Connects | Status in This Setup |
| :---: | :--- | :--- |
| **`SB1`** | `T_SCK` ↔ `SCL` | **SOLDERED** (shared SPI clock) |
| **`SB2`** | `T_MOSI` ↔ `SDA` | **SOLDERED** (shared SPI MOSI) |
| **`SB3`** | `T_MISO` ↔ `SDO` | **SOLDERED** (shared SPI MISO) |

Because `SB1`, `SB2`, and `SB3` are soldered, both the LCD and the XPT2046 touch controller share a single SPI bus (`&spi2`) using separate chip-select lines (`CS` and `T_CS`).

## Complete Connector Pinouts (`WeAct-2.8InchLCDModule_V10`)

### `P1` — 16-Pin 2.54 mm Dual-Row Header

| `P1` Pin | Label | Function | `P1` Pin | Label | Function |
| :---: | :--- | :--- | :---: | :--- | :--- |
| 1 | `T_PENIRQ` | Touch interrupt (active low, 10 kΩ pull-up) | 2 | `GND` | Ground |
| 3 | `T_MOSI` | Touch SPI MOSI *(bridged to `SDA` via `SB2`)* | 4 | `T_MISO` | Touch SPI MISO *(bridged to `SDO` via `SB3`)* |
| 5 | `T_SCK` | Touch SPI Clock *(bridged to `SCL` via `SB1`)* | 6 | `T_CS` | Touch SPI Chip Select (active low, 10 kΩ pull-up) |
| 7 | `CS` | LCD SPI Chip Select (active low) | 8 | `FMARK` | Frame sync / tearing effect (`TE`) output |
| 9 | `DC` | LCD Data / Command select | 10 | `SCL` | LCD SPI Clock |
| 11 | `SDO` | LCD SPI MISO | 12 | `SDA` | LCD SPI MOSI |
| 13 | `BL` | Backlight enable / PWM (active high) | 14 | `RES` | LCD Reset (active low) |
| 15 | `VCC` | Power input (`3.3 V`–`5 V` via LDO `U1`) | 16 | `GND` | Ground |

### `J2` — 10-Pin 1.25 mm LCD Wafer Connector

| `J2` Pin | Label | Function |
| :---: | :--- | :--- |
| 1 | `VCC` | Power input (`3.3 V`–`5 V`) |
| 2 | `GND` | Ground |
| 3 | `BL` | Backlight control (active high) |
| 4 | `RES` | LCD Reset (active low) |
| 5 | `SDO` | LCD SPI MISO |
| 6 | `SDA` | LCD SPI MOSI |
| 7 | `DC` | LCD Data / Command select |
| 8 | `SCL` | LCD SPI Clock |
| 9 | `CS` | LCD SPI Chip Select (active low) |
| 10 | `FMARK` | Frame sync / tearing effect (`TE`) |

### `J3` — 6-Pin 1.25 mm Touch Wafer Connector

| `J3` Pin | Label | Function |
| :---: | :--- | :--- |
| 1 | `T_SCK` | Touch SPI Clock *(bridged to `SCL` via `SB1`)* |
| 2 | `T_CS` | Touch SPI Chip Select (active low) |
| 3 | `T_MOSI` | Touch SPI MOSI *(bridged to `SDA` via `SB2`)* |
| 4 | `T_MISO` | Touch SPI MISO *(bridged to `SDO` via `SB3`)* |
| 5 | `T_PENIRQ` | Touch interrupt (active low) |
| 6 | `GND` | Ground |

## Confirmed Wiring (ESP32-S31-Function-CoreBoard-1)

| Module Pin | Function | ESP32-S31 GPIO / Rail | Zephyr Devicetree Handle | CoreBoard `J2` Pin | Notes |
| :--- | :--- | :--- | :--- | :---: | :--- |
| `VCC` | Power input | `3V3` | — | 35 / 36 | `5V` (`J2-39/40`) also works if LDO headroom is needed |
| `GND` | Ground | `GND` | — | 1 / 2 / 8 / 33 / 34 / 37 / 38 | Common ground |
| `BL` | Backlight | `GPIO49` | `&gpio1 17` | 11 | Active high |
| `RES` | LCD Reset | `GPIO47` | `&gpio1 15` | 13 | Active low |
| `SDO` (+ `T_MISO`) | SPI MISO | `GPIO37` | `SPIM2_MISO_GPIO37` | 23 | Shared via `SB3` |
| `SDA` (+ `T_MOSI`) | SPI MOSI | `GPIO35` | `SPIM2_MOSI_GPIO35` | 25 | Shared via `SB2` |
| `D/C` | Data / Command | `GPIO48` | `&gpio1 16` | 14 | GPIO output |
| `SCL` (+ `T_SCK`) | SPI Clock | `GPIO36` | `SPIM2_SCLK_GPIO36` | 24 | Shared via `SB1` |
| `CS` | LCD Chip Select | `GPIO45` | `&gpio1 13` | 15 | `&spi2` CS0; **requires `&twai0 { status = "disabled"; };`** |
| `FM` (`FMARK`) | Tearing Effect | Unconnected | — | — | Optional |
| `T_CS` | Touch Chip Select | `GPIO46` | `&gpio1 14` | 16 | `&spi2` CS1 |
| `T_PENIRQ` (`TPEN`) | Touch Interrupt | `GPIO43` | `&gpio1 11` | 17 | Active low (`int-gpios` for `xptek,xpt2046`) |

## Zephyr Driver & Devicetree Notes

Verified bindings in `zephyr/dts/bindings/`:

- **SPI Bus**: `&spi2` (`cs-gpios = <&gpio1 13 GPIO_ACTIVE_LOW>, <&gpio1 14 GPIO_ACTIVE_LOW>;`)
- **Display driver (confirmed ILI9341 on this unit)**:
  - ILI9341: `compatible = "ilitek,ili9341";` (`CONFIG_DISPLAY=y`, `CONFIG_MIPI_DBI=y`, `CONFIG_ILI9341=y`)
  - *(Other batches may carry ST7789V: `compatible = "sitronix,st7789v";`)*
- **Touch driver**:
  - XPT2046: `compatible = "xptek,xpt2046";` (`CONFIG_INPUT=y`, `CONFIG_INPUT_XPT2046=y`), `int-gpios = <&gpio1 11 (GPIO_PULL_UP | GPIO_ACTIVE_LOW)>;`
- **TWAI Conflict Fix**: `&twai0` uses `GPIO44` and `GPIO45` in the default board DTS; disable `&twai0` in the overlay so `GPIO45` is free for TFT `CS`.

## Signal Integrity: SPI Clock Drive Strength

With jumper-wire wiring, the ESP32-S31 default (strongest) pad drive on `SCLK` (`GPIO36`) makes the clock edges ring. The ILI9341 counts the extra edges and its serial interface locks up for 1–2 s after any long burst, even while its `CS` is high. Short command sequences still pass, so the panel powers on but pixel data never lands: the screen shows uninitialised GRAM (white/grey stripes) or stays white. The XPT2046 on the same bus tolerates the ringing, so touch keeps working.

Bench measurements (full-screen `RAMWR`, then `RDDPM 0x0A`):

| Pad drive | Result |
| :--- | :--- |
| All TFT pads at `GPIO_DRIVE_CAP_3` or `_2` | Interface locks up (`0x0A` reads `00` for ~2 s) |
| Only `MOSI`, or only `CS`/`RES`/`DC`, at `_0` | Interface locks up |
| Only `SCLK` at `_0` | OK |
| All TFT pads at `_1` or `_0` | OK |

Fix: shared module [`apps/common/weact_tft/weact_tft_pads.c`](../apps/common/weact_tft/weact_tft_pads.c) sets `SCLK` to `GPIO_DRIVE_CAP_0` and `MOSI`/`CS`/`T_CS`/`RES`/`DC` to `GPIO_DRIVE_CAP_1` with `gpio_ll_set_drive_capability()`. The Espressif pinctrl binding has no `drive-strength` property, and the Zephyr GPIO driver resets drive strength to the maximum on every `gpio_pin_configure()`. The module therefore runs from a `SYS_INIT` hook at `POST_KERNEL` priority `82`: after SPI2 (`50`) and MIPI DBI (`80`) have configured every pad, and before the ILI9341 display init (`85`). `BUILD_ASSERT`s guard that ordering.

**Every app that drives this TFT must link it:**

```cmake
target_sources(app PRIVATE ../common/weact_tft/weact_tft_pads.c)
```
