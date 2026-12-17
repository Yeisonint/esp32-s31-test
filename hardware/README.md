# Hardware Documentation

This directory documents the development board, external display modules, reference images, and confirmed wiring used in this ESP32-S31 Zephyr workspace.

## Components

| Component | Role | Reference | Details |
| :--- | :--- | :--- | :--- |
| **ESP32-S31-Function-CoreBoard-1** | Main MCU board (`ESP32-S31-WROOM-3`) | [Espressif User Guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-function-coreboard-1/user_guide.html) | [esp32-s31-function-coreboard-1.md](./esp32-s31-function-coreboard-1.md) |
| **WeAct Studio 2.8" TFT-LCD Module** | Primary color SPI TFT + XPT2046 touch (`240×320`, `SB1–SB3` soldered) | [WeActStudio.TFT-LCD-Module](https://github.com/WeActStudio/WeActStudio.TFT-LCD-Module) | [weact-tft-lcd-module.md](./weact-tft-lcd-module.md) |
| **SSD1306 OLED Display** | Secondary monochrome I2C OLED (`128×32`, `&i2c1`) | Solomon Systech SSD1306 | [ssd1306-oled-128x32.md](./ssd1306-oled-128x32.md) |

A parametric press-fit enclosure (CadQuery) lives in [`hardware/enclosure/`](./enclosure/).

Reference photos and diagrams are stored under [`hardware/images/`](./images/).

## Confirmed Bench Wiring Summary

| Peripheral | Bus / Interface | Signal | ESP32-S31 GPIO | CoreBoard `J2` Pin | Notes |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **WeAct TFT** | Power | `VCC` | `3V3` | 35 / 36 | `5V` (`J2-39/40`) also supported via onboard `ME6216A33XG` LDO |
| **WeAct TFT** | Power | `GND` | `GND` | 1 / 2 / 8 / 33 / 34 / 37 / 38 | Common ground |
| **WeAct TFT + Touch** | `&spi2` (`SB2` soldered) | `SDA` (MOSI / `T_MOSI`) | `GPIO35` | 25 | `SPIM2_MOSI_GPIO35` |
| **WeAct TFT + Touch** | `&spi2` (`SB1` soldered) | `SCL` (SCK / `T_SCK`) | `GPIO36` | 24 | `SPIM2_SCLK_GPIO36` |
| **WeAct TFT + Touch** | `&spi2` (`SB3` soldered) | `SDO` (MISO / `T_MISO`) | `GPIO37` | 23 | `SPIM2_MISO_GPIO37` |
| **WeAct TFT** | `&spi2` CS0 | `CS` | `GPIO45` | 15 | Requires `&twai0 { status = "disabled"; };` in DTS |
| **WeAct TFT** | GPIO | `D/C` | `GPIO48` | 14 | Data/Command select (`&gpio1 16`) |
| **WeAct TFT** | GPIO | `RES` | `GPIO47` | 13 | Active-low reset (`&gpio1 15`) |
| **WeAct TFT** | GPIO / PWM | `BL` | `GPIO49` | 11 | Active-high backlight via `Q1` (`&gpio1 17`) |
| **WeAct Touch** | `&spi2` CS1 | `T_CS` | `GPIO46` | 16 | XPT2046 chip select (`&gpio1 14`) |
| **WeAct Touch** | GPIO IRQ | `T_PENIRQ` (`TPEN`) | `GPIO43` | 17 | XPT2046 active-low touch interrupt (`&gpio1 11`) |
| **SSD1306 OLED** | `&i2c1` | `SDA` | `GPIO44` | 18 | `I2C1_SDA_GPIO44`; requires `&twai0 { status = "disabled"; };` in DTS |
| **SSD1306 OLED** | `&i2c1` | `SCL` | `GPIO42` | 20 | `I2C1_SCL_GPIO42` |
| **SSD1306 OLED** | Power | `VCC` / `GND` | `3V3` / `GND` | 35–38 | `3.3 V` I2C logic |
