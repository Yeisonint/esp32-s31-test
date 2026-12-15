---
name: fw-linker
description: Linker and memory layout knowledge for ESP32-S31 Zephyr (sram0_0_seg, ext_dram_seg PSRAM, lp_ram_seg, .bss relocation, analyzing zephyr.map overflows). Read when resolving SRAM/flash overflows or section placement.
tier: medium
---
# ESP32-S31 Linker & Memory Knowledge

## Memory Regions (`zephyr/soc/espressif/esp32s31/default.ld`)
- `sram0_0_seg`: internal HP SRAM (`~484 KB` usable for `.iram0.text`, `.dram0.data`, `.dram0.noinit`, `.dram0.bss`).
- `ext_dram_seg`: 16 MB Octal PSRAM enabled via `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y` (`EXT_DRAM_REGION`).
- `irom0_0_seg` / `drom0_0_seg` / `FLASH`: 16 MB QSPI flash (MCUboot primary slot0 starts at `0x20000`).
- `lp_ram_seg`: LP core SRAM (`~30 KB`) for `esp32s31/lpcore` images.

## Resolving Internal SRAM Overflows
When enabling Wi-Fi + BLE + MbedTLS/PSA + SSH + LVGL together, `.dram0.bss` and `CONFIG_HEAP_MEM_POOL_SIZE` can overflow `sram0_0_seg`:
1. Enable PSRAM:
   ```kconfig
   CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM=y
   CONFIG_ESP_WIFI_HEAP_SPIRAM=y
   CONFIG_ESP32_WIFI_NET_ALLOC_SPIRAM=y
   ```
2. Relocate heavy CPU-only `.bss` archives into `.ext_ram.data` (PSRAM):
   ```kconfig
   CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_BSS_RELOC_LIBS_AND_OBJS="libtfpsacrypto.a libmodules__lvgl.a libsubsys__net.a"
   ```
3. Keep SPI/GDMA-active hardware descriptors in internal SRAM.
4. Inspect `build/<app>/hpcore/<app>/zephyr/zephyr_pre0.map` or `zephyr.map` to rank the largest `.dram0.bss` / `.dram0.noinit` objects before tuning `CONFIG_NET_BUF_*` or `CONFIG_SSH_*`.
