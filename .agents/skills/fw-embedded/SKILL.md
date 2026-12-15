---
name: fw-embedded
description: ESP32-S31 embedded hardware and peripheral knowledge (HP/LP RISC-V cores, 64-byte D-cache, AXI GDMA, PSRAM, SPI2, I2C1, RGMII Ethernet, USB-Serial/JTAG). Read before editing hardware initialization, DMA, or driver code.
tier: medium
---
# ESP32-S31 Embedded Hardware Knowledge

## SoC & Board Target
- **SoC**: ESP32-S31NRV16 (Dual RISC-V HP cores @ 300 MHz + LP core, 16 MB QSPI Flash, 16 MB Octal PSRAM).
- **Board**: `esp32s31_function_coreboard` (`esp32s31/hpcore` and `esp32s31/lpcore`).
- **USB ports**: `USB-DBG` exposes on-chip USB-Serial/JTAG (`&usb_serial`, `/dev/ttyACM0`); `UART0` uses GPIO58/GPIO59 on the external bridge.

## Cache, DMA & Memory Safety
- **D-cache**: `CONFIG_DCACHE=y` with `CONFIG_DCACHE_LINE_SIZE=64`.
- **AXI GDMA (`&dma_axi`)**: `&spi2` supports AXI GDMA (`dmas = <&dma_axi 0>, <&dma_axi 1>;`, `dma-names = "rx", "tx";`, `dma-enabled;`) with `CONFIG_DMA=y`, `CONFIG_SPI_ESP32_INTERRUPT=y`, and `CONFIG_HEAP_MEM_POOL_SIZE`.
- **SPI DMA transfer limits**: `SPI_DMA_MAX_BUFFER_SIZE` in `spi_esp32_spim.c` is `4092` bytes. Keep `CONFIG_LV_Z_VDB_ALIGN=64` so LVGL display draw buffers align to D-cache lines and AXI DMA boundaries.
- **USB-Serial/JTAG console**: Never enable `CONFIG_LOG_MODE_IMMEDIATE=y` when console is `&usb_serial`, or logging stalls when no host CDC listener reads the port.

## Board Pin Conflicts & Assigned Buses (`hardware/README.md`)
- `&twai0` defaults to `GPIO44` (TX) and `GPIO45` (RX). Disable `&twai0` in DTS overlays whenever `GPIO44`/`GPIO45` are used by `&i2c1` (`SDA`) or `&spi2` (`CS`).
- Hardware docs and pin tables live under `hardware/` (`esp32-s31-function-coreboard-1.md`, `weact-tft-lcd-module.md`, `ssd1306-oled-128x32.md`).
