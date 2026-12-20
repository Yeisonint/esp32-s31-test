# Hello Dual-Core (`hello_dualcore`)

Dual-core Zephyr sysbuild example for **ESP32-S31-Function-CoreBoard-1** that builds and flashes both cores together:
- **HP Core** (`esp32s31_function_coreboard/esp32s31/hpcore`): Main application, initializes `&spi2` (WeAct TFT + XPT2046 touch) and `&i2c1` (SSD1306 128×32 OLED), and automatically loads/boots the LP core image via `CONFIG_SOC_FAMILY_ESPRESSIF_ULP_ENABLED=y`.
- **LP Core** (`esp32s31_function_coreboard/esp32s31/lpcore`): Remote ULP application under `remote/` that prints periodic heartbeats over `lp_uart`.
- **MCUboot**: Built automatically via `--sysbuild`.

---

## SMP on the two HP cores

`CONFIG_SMP=y` runs one Zephyr kernel on both HP cores, through
[`patches/zephyr/0007-soc-esp32s31-smp.patch`](../../patches/zephyr/0007-soc-esp32s31-smp.patch).
At boot [`src/smp_probe.c`](./src/smp_probe.c) runs a pinned busy loop on each CPU, a cross-CPU semaphore
ping-pong and FPU threads that migrate, then prints one `SMP PROBE OK|FAIL` line.

Sending `r` on the console reboots the board (warm). `.agents/lib/check.sh hello_smp` does that 50 times
and checks the probe line each time. `.agents/lib/check.sh smp_build` builds this app and the upstream
kernel SMP, IPI and FPU sharing tests (console overlay in [`kernel_tests/`](./kernel_tests/)).

The system timer tick runs on CPU0 only, so upstream `smp.test_smp_timer_cleanup_periodic_in_flight`
(1 ms busy expiry every 1 ms) starves CPU0 and never finishes.

Not supported yet: flash writes while SMP is on (CPU1 is not parked), Wi-Fi.

---

## Devicetree Conflict Resolution (`&twai0`)

In Zephyr's default board devicetree (`esp32s31_function_coreboard_hpcore.dts`), `&twai0` is enabled on `GPIO44` (`TWAI0_TX`) and `GPIO45` (`TWAI0_RX`).

Because this hardware setup uses `GPIO44` for the **SSD1306 OLED `SDA`** and `GPIO45` for the **WeAct TFT `CS`**, [`boards/esp32s31_function_coreboard_esp32s31_hpcore.overlay`](./boards/esp32s31_function_coreboard_esp32s31_hpcore.overlay) explicitly disables `&twai0`:

```dts
&twai0 {
	status = "disabled";
};
```

---

## Hardware Pin Configuration

### WeAct Studio 2.8" TFT-LCD + XPT2046 Touch (`SB1`, `SB2`, `SB3` Soldered → `&spi2`)

| Module Signal | ESP32-S31 GPIO | Devicetree Handle | CoreBoard `J2` Pin | Function |
| :--- | :--- | :--- | :---: | :--- |
| `VCC` | `3V3` | — | 35 / 36 | Power supply |
| `GND` | `GND` | — | 1 / 2 / 8 / 33–34 / 37–38 | Ground |
| `SDA` (+ `T_MOSI` via `SB2`) | `GPIO35` | `SPIM2_MOSI_GPIO35` | 25 | Shared SPI2 MOSI |
| `SCL` (+ `T_SCK` via `SB1`) | `GPIO36` | `SPIM2_SCLK_GPIO36` | 24 | Shared SPI2 SCK |
| `SDO` (+ `T_MISO` via `SB3`) | `GPIO37` | `SPIM2_MISO_GPIO37` | 23 | Shared SPI2 MISO |
| `CS` | `GPIO45` | `&gpio1 13` (`&spi2` CS0) | 15 | TFT Chip Select |
| `T_CS` | `GPIO46` | `&gpio1 14` (`&spi2` CS1) | 16 | Touch Chip Select |
| `T_PENIRQ` (`TPEN`) | `GPIO43` | `&gpio1 11` (`touch-penirq-gpios`) | 17 | Touch Interrupt (active low) |
| `D/C` | `GPIO48` | `&gpio1 16` (`tft-dc-gpios`) | 14 | Data / Command |
| `RES` | `GPIO47` | `&gpio1 15` (`tft-res-gpios`) | 13 | TFT Reset (active low) |
| `BL` | `GPIO49` | `&gpio1 17` (`tft-bl-gpios`) | 11 | Backlight enable (active high) |
| `FM` (`FMARK`) | Unconnected | — | — | Optional tearing effect |

### SSD1306 128×32 I2C OLED (`&i2c1`)

| Module Signal | ESP32-S31 GPIO | Devicetree Handle | CoreBoard `J2` Pin | Function |
| :--- | :--- | :--- | :---: | :--- |
| `VCC` | `3V3` | — | 35 / 36 | Power supply |
| `GND` | `GND` | — | 1 / 2 / 8 / 33–34 / 37–38 | Ground |
| `SDA` | `GPIO44` | `I2C1_SDA_GPIO44` | 18 | Dedicated I2C1 Data |
| `SCL` | `GPIO42` | `I2C1_SCL_GPIO42` | 20 | Dedicated I2C1 Clock |

---

## Build, Flash, and Monitor

Run with `-c hp` because sysbuild compiles `mcuboot`, `hello_dualcore` (HP core), and `hello_dualcore_lpcore` (LP core) together from the HP core target:

```bash
# Build MCUboot + HP core + LP core
./scripts/build.sh -c hp hello_dualcore

# Flash all images and open the HP core console (USB-Serial/JTAG)
./scripts/flash.sh hello_dualcore -m
```

### Generated Artifacts

- `build/hello_dualcore/hpcore/mcuboot/zephyr/zephyr.bin`
- `build/hello_dualcore/hpcore/hello_dualcore/zephyr/zephyr.bin`
- `build/hello_dualcore/hpcore/hello_dualcore_lpcore/zephyr/zephyr.bin`
