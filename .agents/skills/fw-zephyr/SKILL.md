---
name: fw-zephyr
description: Zephyr RTOS architecture knowledge for esp32-s31-test (DTS overlays, Kconfig, Sysbuild, LVGL v9, net_mgmt layers, built-in shell subsystems, thread stacks). Read before changing Zephyr OS, networking, display, or shell code.
tier: medium
---
# Zephyr RTOS Knowledge

## Workspace & Build Layout
- West workspace manifest: `manifest/west.yml` (tracks Zephyr PR #127887 for ESP32-S31 RGMII Ethernet + Motorcomm YT8531 PHY).
- Never edit files inside `zephyr/`, `modules/`, or `bootloader/`; override behavior via `apps/<app>/prj.conf`, `apps/<app>/boards/*.overlay`, and `sysbuild.cmake` / `Kconfig.sysbuild`.

## Networking (`net_mgmt`, DHCPv4, SSH, Wi-Fi, BLE)
- `net_mgmt` strictly compares layer + code masks: register separate `struct net_mgmt_event_callback` instances for `NET_EVENT_IF_UP | NET_EVENT_IF_DOWN` vs `NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD`.
- When Wi-Fi is also enabled, do NOT pick the Ethernet interface with `net_if_get_first_by_type(&NET_L2_GET_NAME(ETHERNET))` (Wi-Fi also uses Ethernet L2); use `net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)))`.
- SSH server (`CONFIG_SSH_SERVER=y`, `CONFIG_SHELL_BACKEND_SSH=y`) persists RSA host keys in NVS (`storage_partition` via `CONFIG_SETTINGS_NVS=y`). Keep `CONFIG_NET_CONFIG_AUTO_INIT=n` when starting `net_config_init_sshd()` explicitly after DHCPv4/interface setup.

## Built-in Zephyr Shells
- Prefer Zephyr's built-in subsystem shells over custom commands: `CONFIG_SPI_SHELL`, `CONFIG_I2C_SHELL`, `CONFIG_GPIO_SHELL`, `CONFIG_DEVICE_SHELL`, `CONFIG_NET_SHELL`, `CONFIG_NET_L2_WIFI_SHELL`, `CONFIG_BT_SHELL`.

## LVGL v9 Dual Displays
- Primary display (`chosen { zephyr,display = ...; }`) uses Zephyr's LVGL glue; secondary displays (e.g. SSD1306 128x32 OLED) call `lv_display_create()` + custom `flush_cb` converting RGB565 to `PIXEL_FORMAT_MONO01`.
- Size `CONFIG_MAIN_STACK_SIZE`, `CONFIG_NET_MGMT_EVENT_STACK_SIZE`, `CONFIG_SYSTEM_WORKQUEUE_STACK_SIZE`, and `CONFIG_LV_Z_MEM_POOL_SIZE` cleanly and avoid `printk`/IP formatting directly inside `net_mgmt` callbacks.
