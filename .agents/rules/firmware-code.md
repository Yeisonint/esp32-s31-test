# Firmware code rules (`apps/`)

Applies to all C, C++, Kconfig, Devicetree overlay, and CMake files under `apps/` on ESP32-S31 Zephyr.

## Code quality and style
- Follow Zephyr / Linux kernel C conventions (tabs for indentation in C/DTS, snake_case identifiers).
- Document every public or module-level function in `apps/**/src/*.{c,h}` with a Doxygen block right above
  the declaration or definition (`/** ... */` with `@brief`, `@param`, `@return`) so `/fw-docs` (`api_extract.py`)
  indexes it cleanly. Plain `/* */` or `//` comments are ignored by the API extractor.
- Keep functions small, check all Zephyr driver/API return values (`< 0`), and propagate or log errors clearly.
- Preserve existing unrelated comments and docstrings. Never leave dead debug code behind.

## ESP32-S31 & Zephyr safety
- **Never edit vendored trees** (`zephyr/**`, `modules/**`, `bootloader/**`). Customize hardware and driver
  configuration via board overlays (`apps/<app>/boards/*.overlay`) and `prj.conf` / sysbuild configs.
- **USB Serial/JTAG console**: never enable `CONFIG_LOG_MODE_IMMEDIATE=y` with `&usb_serial`, because
  interrupt/early immediate logging can stall if no host CDC reader is attached. Use deferred logging with
  an adequately sized log buffer (`CONFIG_LOG_BUFFER_SIZE >= 4096`) and process thread stack (`>= 2048`).
- **D-cache & AXI GDMA**: ESP32-S31 enables 64-byte D-cache (`CONFIG_DCACHE_LINE_SIZE=64`) and AXI GDMA
  (`&dma_axi`, 32-byte alignment). Align DMA-transferred static buffers (e.g. `CONFIG_LV_Z_VDB_ALIGN=64`) and
  size single SPI DMA chunks within `4092` bytes when avoiding multi-descriptor splits.
- **WeAct TFT pad drive (mandatory)**: every app that drives the WeAct ILI9341 TFT on SPI2 must add
  `../common/weact_tft/weact_tft_pads.c` to `target_sources(app ...)`. At the default (strongest) pad
  drive, `SCLK` ringing locks up the ILI9341 and the panel shows white/grey stripes. Do not copy the fix
  inline; see `hardware/weact-tft-lcd-module.md` (Signal Integrity).
- **PSRAM `.bss` relocation**: when SRAM (`sram0_0_seg`) is tight with Wi-Fi + BLE + TLS/SSH + LVGL enabled,
  relocate CPU-only `.bss` archives via `CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_BSS_RELOC_LIBS_AND_OBJS`.
  Keep DMA descriptors, ISR handlers, and hardware peripheral state in internal SRAM.
- **Network callbacks (`net_mgmt`)**: register separate `net_mgmt_event_callback` structs for different
  event layers (e.g., `NET_EVENT_IF_*` vs `NET_EVENT_IPV4_*`) because `net_mgmt` matches layer+code strictly.
  Keep network event callbacks short (flag/signal only) and format strings or call blocking APIs in a worker
  or main thread.
- **Thread stacks**: size `CONFIG_MAIN_STACK_SIZE`, `CONFIG_NET_MGMT_EVENT_STACK_SIZE`,
  `CONFIG_SYSTEM_WORKQUEUE_STACK_SIZE`, and `CONFIG_SHELL_STACK_SIZE` conservatively and keep
  `CONFIG_STACK_SENTINEL=y` enabled during development.
