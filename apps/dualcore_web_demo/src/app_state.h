/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_APP_STATE_H_
#define DUALCORE_WEB_DEMO_APP_STATE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/net/net_ip.h>

#define TFT_WIDTH            240U
#define TFT_HEIGHT           320U
#define TFT_SHADOW_FB_BYTES  (TFT_WIDTH * TFT_HEIGHT * 2U)
#define TOUCH_HISTORY_MAX    10U
#define TFT_MSG_MAX_LEN      96U
#define OLED_LINE_MAX_LEN    24U
#define OLED_MAX_LINES       3U

/**
 * @brief Single recorded XPT2046 touch event for web telemetry.
 */
struct touch_event_rec {
	int32_t x;
	int32_t y;
	bool pressed;
	int64_t uptime_ms;
};

/**
 * @brief Snapshot of dual-core, display, touch, and Ethernet state for the web console.
 */
struct app_status_snapshot {
	int64_t hp_uptime_ms;
	uint32_t lp_heartbeats;
	int64_t lp_last_seen_ms;
	bool tft_ready;
	bool oled_ready;
	bool touch_ready;
	bool link_up;
	char speed_str[16];
	char ip_str[NET_IPV4_ADDR_LEN];
	char gw_str[NET_IPV4_ADDR_LEN];
	uint32_t ping_ok;
	uint32_t ping_fail;
	int64_t last_rtt_ms;
	uint64_t eth_rx_bytes;
	uint64_t eth_tx_bytes;
	uint32_t eth_rx_pkts;
	uint32_t eth_tx_pkts;
	char tft_msg[TFT_MSG_MAX_LEN];
	bool oled_custom_mode;
	char oled_lines[OLED_MAX_LINES][OLED_LINE_MAX_LEN];
	bool touch_pressed;
	int32_t touch_x;
	int32_t touch_y;
	uint32_t touch_count;
	size_t touch_hist_len;
	struct touch_event_rec touch_hist[TOUCH_HISTORY_MAX];
};

/**
 * @brief Capture a thread-safe snapshot of application and network telemetry.
 *
 * @param[out] out Destination snapshot structure populated under mutex lock.
 */
void app_get_status_snapshot(struct app_status_snapshot *out);

/**
 * @brief Update the dedicated text area on the ILI9341 TFT display.
 *
 * @param text Null-terminated ASCII message to display (empty clears the message).
 */
void app_set_tft_message(const char *text);

/**
 * @brief Switch the SSD1306 OLED into custom text mode and display up to 3 lines.
 *
 * @param text Newline-delimited text (up to 3 lines, 21 chars per line).
 */
void app_set_oled_text(const char *text);

/**
 * @brief Restore the SSD1306 OLED back to its default Hello World + Ethernet view.
 */
void app_reset_oled(void);

/**
 * @brief Request an immediate ICMP echo request to the active IPv4 router gateway.
 *
 * @return 0 if scheduled or sent, negative errno if gateway is unavailable.
 */
int app_trigger_ping(void);

/**
 * @brief Access the PSRAM-backed RGB565X shadow framebuffer mirroring the ILI9341 display.
 *
 * @param[out] size_bytes Total framebuffer byte count (153600 bytes).
 * @return Pointer to the shadow framebuffer in PSRAM.
 */
const uint8_t *app_get_tft_shadow_fb(size_t *size_bytes);

#endif /* DUALCORE_WEB_DEMO_APP_STATE_H_ */
