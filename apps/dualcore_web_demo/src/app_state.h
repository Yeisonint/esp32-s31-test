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
#define TOUCH_HISTORY_MAX    32U
#define TFT_MSG_MAX_LEN      96U
#define OLED_LINE_MAX_LEN    24U
#define OLED_MAX_LINES       3U
#define FFT_NUM_BINS         32U
#define BT_SCAN_MAX_DEVS     16U
#define SONG_NAME_MAX_LEN    48U

/**
 * @brief Active audio source routed into DSP/playback/BT pipeline.
 */
enum audio_source {
	AUDIO_SRC_MIC = 0, /**< Live onboard ES8311 microphone */
	AUDIO_SRC_REC = 1, /**< Recorded PSRAM microphone buffer */
	AUDIO_SRC_SONG = 2, /**< Uploaded PCM song buffer in PSRAM */
	AUDIO_SRC_STREAM = 3, /**< Live HTTP PCM stream ring buffer */
};

/**
 * @brief Active audio output sink selection.
 */
enum audio_output {
	AUDIO_OUT_SPEAKER = 0, /**< Onboard ES8311 + NS4150B speaker */
	AUDIO_OUT_BT = 1, /**< Connected Bluetooth A2DP headphones */
	AUDIO_OUT_BOTH = 2, /**< Both onboard speaker and Bluetooth A2DP */
	AUDIO_OUT_OFF = 3, /**< Output muted/disabled (FFT/record still run) */
};

/**
 * @brief Operating mode for the onboard WS2812 RGB LED.
 */
enum led_mode {
	LED_MODE_OFF = 0, /**< LED off */
	LED_MODE_SOLID = 1, /**< Solid user-selected RGB color */
	LED_MODE_VU = 2, /**< Real-time audio dBFS VU meter */
	LED_MODE_STATUS = 3, /**< System state indicator (REC/BT/ETH/DHCP) */
};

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
 * @brief Discovered BLE or Classic BR/EDR device record.
 */
struct bt_dev_info {
	char mac[18]; /**< Colon-separated BD address string */
	char name[32]; /**< Advertised or EIR device name */
	int8_t rssi; /**< Last observed RSSI in dBm */
	bool is_classic; /**< True for BR/EDR Classic, false for BLE */
	uint8_t addr_type; /**< BLE address type (0 for Classic) */
};

/**
 * @brief Snapshot of dual-core, display, touch, audio, FFT, BT, LED, and telemetry state.
 */
struct app_status_snapshot {
	int64_t hp_uptime_ms; /**< HP core uptime in milliseconds */
	uint32_t lp_heartbeats; /**< LP core heartbeat count */
	int64_t lp_last_seen_ms; /**< LP core last seen timestamp */
	uint32_t lp_uptime_s; /**< LP supervisor uptime in seconds */
	uint32_t lp_wdt_timeouts; /**< HP resets forced by the LP supervisor since power-on */
	uint32_t lp_wdt_reason; /**< Stalled sources of the last forced reset (enum lp_source) */
	uint32_t lp_max_silent_s[3]; /**< Worst silence of main, CPU0, CPU1 in this boot */
	char lp_last_fault[96]; /**< Last hang seen by the LP core, empty if none */
	bool lp_wdt_alert; /**< True while LP supervisor flags an HP timeout */
	uint32_t boot_btn_count; /**< HP GPIO61 BOOT button press count */
	bool smp_supported; /**< True in the SMP build (both HP cores run Zephyr, smp.conf) */
	uint16_t cpu0_load_pct; /**< HP CPU load in tenths of percent (mean of both cores under SMP) */
	uint16_t fps; /**< LVGL TFT frames per second */
	uint32_t sram_used_bytes; /**< Internal SRAM statically/dynamically used */
	uint32_t sram_total_bytes; /**< Total internal SRAM capacity */
	uint32_t psram_used_bytes; /**< External PSRAM allocated/relocated bytes */
	uint32_t psram_total_bytes; /**< Total external PSRAM size */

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
	size_t touch_hist_len; /**< Number of stored touch events */
	struct touch_event_rec touch_hist[TOUCH_HISTORY_MAX]; /**< Ring buffer of touch events */
	uint32_t touch_hist_seq; /**< Total records ever appended to the history */

	bool audio_ready; /**< True when ES8311 codec and I2S0 initialized cleanly */
	bool audio_playing; /**< True while playback is active */
	bool audio_paused; /**< True while playback is paused */
	bool audio_recording; /**< True while recording mic PCM into PSRAM */
	uint8_t audio_volume; /**< Output volume percentage (0..100) */
	bool audio_muted; /**< Output mute state */
	uint8_t audio_mic_gain; /**< Microphone gain percentage (0..100) */
	enum audio_source audio_src; /**< Active audio source */
	enum audio_output audio_out; /**< Active audio output target */
	uint32_t rec_samples; /**< Recorded mono 48 kHz samples in PSRAM */
	uint32_t rec_max_samples; /**< Maximum recording capacity in samples */
	uint32_t song_samples; /**< Uploaded song mono 48 kHz samples in PSRAM */
	uint32_t song_max_samples; /**< Maximum song buffer capacity in samples */
	uint32_t song_pos; /**< Current playback sample index */
	char song_name[SONG_NAME_MAX_LEN]; /**< Uploaded song filename */
	uint32_t stream_buffered_ms; /**< Buffered HTTP stream duration in ms */
	uint32_t audio_rx_err; /**< I2S RX error/overrun counter */
	uint32_t audio_tx_err; /**< I2S TX error/underrun counter */

	uint8_t fft_bins[FFT_NUM_BINS]; /**< Normalized 32-band FFT magnitudes (0..100) */
	uint32_t fft_peak_hz; /**< Dominant FFT bin frequency in Hz */
	int16_t fft_db; /**< RMS audio level in tenths of dBFS */
	uint32_t fft_us; /**< Last 512-point FFT computation time in microseconds */
	uint16_t pitch_hz; /**< Estimated voice fundamental (YIN) in Hz, 0 when unvoiced */
	uint32_t pitch_us; /**< Last pitch estimation time in microseconds */

	bool bt_ready; /**< True when Bluetooth controller and host initialized */
	bool bt_classic_supported; /**< True when BR/EDR Classic + A2DP Source is enabled */
	bool bt_scanning; /**< True while BLE/Classic discovery is running */
	bool bt_connected; /**< True when an ACL link is active */
	bool bt_a2dp_streaming; /**< True when A2DP SBC audio stream is active */
	uint32_t bt_rx_pkts; /**< BLE GATT audio packets received from host */
	uint32_t bt_rx_bytes; /**< BLE GATT PCM bytes received from host */
	char bt_conn_name[32]; /**< Connected device name */
	char bt_conn_mac[18]; /**< Connected device MAC address */
	size_t bt_dev_count; /**< Number of discovered devices in list */
	struct bt_dev_info bt_devs[BT_SCAN_MAX_DEVS]; /**< Discovered BLE/Classic devices */

	bool led_ready; /**< True when WS2812 RMT strip device is ready */
	enum led_mode led_mode; /**< Active WS2812 LED operating mode */
	uint8_t led_r; /**< Solid mode red channel (0..255) */
	uint8_t led_g; /**< Solid mode green channel (0..255) */
	uint8_t led_b; /**< Solid mode blue channel (0..255) */
	uint8_t led_brightness; /**< Global LED brightness percentage (0..100) */
};

/**
 * @brief Capture a thread-safe snapshot of application and telemetry state.
 * @param[out] out Destination snapshot structure populated under mutex lock.
 */
void app_get_status_snapshot(struct app_status_snapshot *out);

/**
 * @brief Update the dedicated text area on the ILI9341 TFT display.
 * @param text Null-terminated ASCII message to display (empty clears the message).
 */
void app_set_tft_message(const char *text);

/**
 * @brief Switch the SSD1306 OLED into custom text mode and display up to 3 lines.
 * @param text Newline-delimited text (up to 3 lines, 21 chars per line).
 */
void app_set_oled_text(const char *text);

/**
 * @brief Restore the SSD1306 OLED back to its default status view.
 */
void app_reset_oled(void);

/**
 * @brief Request an immediate ICMP echo request to the active IPv4 router gateway.
 * @return 0 if scheduled, negative errno if gateway is unavailable.
 */
int app_trigger_ping(void);

/**
 * @brief Mark UI state dirty so TFT and OLED refresh on the next loop tick.
 */
void app_mark_ui_dirty(void);

#endif /* DUALCORE_WEB_DEMO_APP_STATE_H_ */
