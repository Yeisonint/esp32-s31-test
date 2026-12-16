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
	int32_t x; /**< Touch X coordinate */
	int32_t y; /**< Touch Y coordinate */
	bool pressed; /**< Touch pressed state */
	int64_t uptime_ms; /**< Uptime timestamp in milliseconds */
};

/**
 * @brief Snapshot of dual-core, display, touch, and Ethernet state for the web console.
 */
struct app_status_snapshot {
	int64_t hp_uptime_ms; /**< HP core uptime in milliseconds */
	uint32_t lp_heartbeats; /**< LP core heartbeat count */
	int64_t lp_last_seen_ms; /**< LP core last seen timestamp */
	bool tft_ready; /**< TFT display readiness flag */
	bool oled_ready; /**< OLED display readiness flag */
	bool touch_ready; /**< Touch controller readiness flag */
	bool link_up; /**< Ethernet link up status */
	char speed_str[16]; /**< Ethernet link speed string */
	char ip_str[NET_IPV4_ADDR_LEN]; /**< IPv4 address string */
	char gw_str[NET_IPV4_ADDR_LEN]; /**< Gateway IPv4 address string */
	uint32_t ping_ok; /**< Successful ping count */
	uint32_t ping_fail; /**< Failed ping count */
	int64_t last_rtt_ms; /**< Last ping RTT in milliseconds */
	uint64_t eth_rx_bytes; /**< Ethernet received bytes */
	uint64_t eth_tx_bytes; /**< Ethernet transmitted bytes */
	uint32_t eth_rx_pkts; /**< Ethernet received packets */
	uint32_t eth_tx_pkts; /**< Ethernet transmitted packets */
	char tft_msg[TFT_MSG_MAX_LEN]; /**< TFT custom message string */
	bool oled_custom_mode; /**< OLED custom text mode active */
	char oled_lines[OLED_MAX_LINES][OLED_LINE_MAX_LEN]; /**< OLED custom text lines */
	bool touch_pressed; /**< Current touch pressed status */
	int32_t touch_x; /**< Current touch X coordinate */
	int32_t touch_y; /**< Current touch Y coordinate */
	uint32_t touch_count; /**< Total touch press count */
	size_t touch_hist_len; /**< Touch history buffer length */
	struct touch_event_rec touch_hist[TOUCH_HISTORY_MAX]; /**< Touch event history */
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
