/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/device.h>
#include <zephyr/drivers/display.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/mbox.h>
#include <zephyr/input/input.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_stats.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/icmp.h>
#include <zephyr/net/phy.h>
#include <zephyr/kernel/smp.h>
#include <zephyr/sys/cpu_load.h>
#include <zephyr/sys/sys_heap.h>
#ifdef CONFIG_NET_ZPERF
#include <zephyr/net/zperf.h>
#endif
#include <lvgl.h>

#include "app_state.h"
#include "audio_dsp.h"
#include "bt_audio.h"
#include "ipc_shared.h"
#include "led_ctrl.h"
#include "tft_ui.h"
#include "web_server.h"
#include "wifi_ctrl.h"

extern struct k_heap _system_heap;
extern char _end[];
extern char user_sram_org[];
extern char user_sram_end[];
extern char _ext_ram_start[];
extern char _ext_ram_end[];

/* LVGL only redraws what a UI refresh changes, so this period caps the TFT frame rate. */
#define UI_REFRESH_MS    50
#define OLED_WIDTH       128
#define OLED_HEIGHT      32
#define ZEPHYR_USER_NODE DT_PATH(zephyr_user)

static const struct gpio_dt_spec tft_bl = GPIO_DT_SPEC_GET(ZEPHYR_USER_NODE, tft_bl_gpios);
static const struct device *tft_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static const struct device *oled_dev = DEVICE_DT_GET(DT_NODELABEL(ssd1306));
static const struct device *phy_dev = DEVICE_DT_GET(DT_NODELABEL(phy));
static const struct device *touch_dev = DEVICE_DT_GET(DT_NODELABEL(xpt2046));

static const struct mbox_dt_spec mbox_tx = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), tx);
static const struct mbox_dt_spec mbox_rx = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), rx);

static struct display_capabilities tft_cap;
static struct display_capabilities oled_cap;

static uint8_t __attribute__((section(".ext_ram.bss"))) oled_lv_buf[OLED_WIDTH * OLED_HEIGHT * 2];
static uint8_t __attribute__((section(".ext_ram.bss"))) oled_fb[OLED_WIDTH * (OLED_HEIGHT / 8)];

static K_MUTEX_DEFINE(state_lock);

static struct net_icmp_ctx icmp_ctx;
static struct net_mgmt_event_callback if_mgmt_cb;
static struct net_mgmt_event_callback ipv4_mgmt_cb;
static struct net_if *eth_iface;
static struct net_in_addr gw_in_addr;

static bool tft_ok;
static bool oled_ok;
static bool touch_ok;

static volatile bool net_state_dirty = true;
static volatile bool net_refresh_needed = true;
static volatile bool ui_text_dirty = true;
static volatile bool touch_ui_dirty;
static volatile bool ping_requested;

static bool has_ipv4;
static bool link_up;
static char speed_str[16] = "-";
static char ip_str[NET_IPV4_ADDR_LEN] = "pending";
static char gw_str[NET_IPV4_ADDR_LEN] = "pending";
static uint32_t ping_ok_count;
static uint32_t ping_fail_count;
static int64_t ping_last_rtt_ms = -1;
static int64_t ping_sent_ms;
static bool ping_in_flight;
static uint16_t ping_seq;

static uint32_t lp_heartbeat_count;
static int64_t lp_last_seen_ms = -1;
static uint32_t lp_uptime_s;
static uint32_t lp_wdt_timeouts;
static bool lp_wdt_alert;
static uint32_t hp_keepalive_seq;

static uint32_t boot_btn_count;
static uint16_t cpu0_load_pct;
static uint16_t lvgl_fps;
static uint32_t lvgl_frame_cnt;
static uint32_t sram_used_bytes;
static uint32_t sram_total_bytes;
static uint32_t psram_used_bytes;
static uint32_t psram_total_bytes;

static char tft_custom_msg[TFT_MSG_MAX_LEN] = "Web Console Ready (/docs)";
static bool oled_custom_mode;
static char oled_custom_lines[OLED_MAX_LINES][OLED_LINE_MAX_LEN];

static bool touch_pressed_cur;
static int32_t touch_x_cur;
static int32_t touch_y_cur;
static int32_t touch_x_pending;
static int32_t touch_y_pending;
static uint32_t touch_total_count;
static struct touch_event_rec __attribute__((section(".ext_ram.bss"))) touch_hist[TOUCH_HISTORY_MAX];
static size_t touch_hist_count;
static size_t touch_hist_head;
static uint32_t touch_hist_seq;
static int32_t touch_last_rec_x;
static int32_t touch_last_rec_y;
static int64_t touch_last_rec_ms;
static bool touch_cand_valid;
static int32_t touch_cand_x;
static int32_t touch_cand_y;

/* XPT2046 sample filter (see touch_filter_sample()). */
#define TOUCH_CONFIRM_PX   20
#define TOUCH_JUMP_PX      48
#define TOUCH_MOVE_MIN_PX  3
#define TOUCH_MOVE_MIN_MS  40

/**
 * @brief Convert PHY link speed enum to display string.
 * @param speed Link speed enum.
 * @return String description of link speed.
 */
static const char *phy_speed_to_str(enum phy_link_speed speed)
{
	if (PHY_LINK_IS_SPEED_1000M(speed)) {
		return "1000M";
	}
	if (PHY_LINK_IS_SPEED_100M(speed)) {
		return "100M";
	}
	return "10M";
}

/* TFT partial draw buffer: 8 RGB565 lines in internal SRAM (single SPI DMA descriptor). */
static uint8_t tft_draw_buf[TFT_WIDTH * 8U * 2U] __aligned(64);
BUILD_ASSERT(sizeof(tft_draw_buf) <= 4092U, "TFT draw buffer must fit one SPI DMA descriptor");

/**
 * @brief Write a flushed LVGL region to the ILI9341.
 *
 * @param disp LVGL display pointer.
 * @param area Dirty rectangle being flushed.
 * @param px_map Pixel buffer formatted as RGB565_SWAPPED (RGB565X).
 */
static void tft_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	uint16_t w = (uint16_t)lv_area_get_width(area);
	uint16_t h = (uint16_t)lv_area_get_height(area);
	uint32_t pitch_px = ROUND_UP(w * 2U, LV_DRAW_BUF_STRIDE_ALIGN) / 2U;

	struct display_buffer_descriptor desc = {
		.buf_size = (uint32_t)(w * 2U * h),
		.width = w,
		.height = h,
		.pitch = (uint16_t)pitch_px,
		.frame_incomplete = !lv_display_flush_is_last(disp),
	};

	if (tft_ok) {
		(void)display_write(tft_dev, (uint16_t)area->x1, (uint16_t)area->y1, &desc, px_map);
	}
	if (!desc.frame_incomplete) {
		lvgl_frame_cnt++;
	}
	lv_display_flush_ready(disp);
}

/**
 * @brief Convert LVGL RGB565 frame into SSD1306 MONO01 pages and flush over I2C1.
 *
 * @param disp LVGL secondary OLED display handle.
 * @param area Dirty rectangle (unused in full-render mode).
 * @param px_map 128x32 RGB565 pixel buffer.
 */
static void oled_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	ARG_UNUSED(area);

	const struct device *dev = (const struct device *)lv_display_get_user_data(disp);
	const uint16_t *rgb565 = (const uint16_t *)px_map;
	bool mono01 = (oled_cap.current_pixel_format == PIXEL_FORMAT_MONO01);
	struct display_buffer_descriptor desc = {
		.buf_size = sizeof(oled_fb),
		.width = OLED_WIDTH,
		.height = OLED_HEIGHT,
		.pitch = OLED_WIDTH,
	};

	memset(oled_fb, mono01 ? 0x00 : 0xFF, sizeof(oled_fb));

	for (int y = 0; y < OLED_HEIGHT; y++) {
		int page = y / 8;
		uint8_t bit = BIT(y & 7);

		for (int x = 0; x < OLED_WIDTH; x++) {
			uint16_t p = rgb565[y * OLED_WIDTH + x];
			uint8_t r = (uint8_t)(((p >> 11) & 0x1F) * 8);
			uint8_t g = (uint8_t)(((p >> 5) & 0x3F) * 4);
			uint8_t b = (uint8_t)((p & 0x1F) * 8);
			bool lit = ((int)r + (int)g + (int)b) > 128;

			if (lit) {
				if (mono01) {
					oled_fb[page * OLED_WIDTH + x] |= bit;
				} else {
					oled_fb[page * OLED_WIDTH + x] &= (uint8_t)~bit;
				}
			}
		}
	}

	(void)display_write(dev, 0, 0, &desc, oled_fb);
	lv_display_flush_ready(disp);
}

/**
 * @brief Mailbox RX callback receiving 1 Hz heartbeat signals from the LP core.
 *
 * @param dev Mailbox controller device.
 * @param channel_id RX mailbox channel index.
 * @param user_data Unused context pointer.
 * @param data Optional message payload.
 */
static void lp_mbox_cb(const struct device *dev,
		       mbox_channel_id_t channel_id,
		       void *user_data,
		       struct mbox_msg *data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(channel_id);
	ARG_UNUSED(user_data);

	if (data != NULL && data->data != NULL &&
	    data->size >= sizeof(struct lp_supervisor_msg)) {
		const struct lp_supervisor_msg *msg =
			(const struct lp_supervisor_msg *)data->data;

		if (msg->magic == LP_IPC_MAGIC) {
			lp_heartbeat_count = msg->lp_heartbeats;
			lp_uptime_s = msg->lp_uptime_s;
			lp_wdt_timeouts = msg->hp_wdt_timeouts;
			lp_wdt_alert = (msg->hp_wdt_alert != 0U);
			lp_last_seen_ms = k_uptime_get();
			net_state_dirty = true;
			return;
		}
	}

	lp_heartbeat_count++;
	lp_last_seen_ms = k_uptime_get();
	net_state_dirty = true;
}

/**
 * @brief Append a touch record to the history ring (caller holds state_lock).
 *
 * @param x Touch X coordinate.
 * @param y Touch Y coordinate.
 * @param pressed True while the panel is touched.
 */
static void touch_hist_push(int32_t x, int32_t y, bool pressed)
{
	int64_t now = k_uptime_get();

	touch_hist[touch_hist_head] = (struct touch_event_rec){
		.x = x,
		.y = y,
		.pressed = pressed,
		.uptime_ms = now,
	};
	touch_hist_head = (touch_hist_head + 1U) % TOUCH_HISTORY_MAX;
	if (touch_hist_count < TOUCH_HISTORY_MAX) {
		touch_hist_count++;
	}
	touch_hist_seq++;
	touch_last_rec_x = x;
	touch_last_rec_y = y;
	touch_last_rec_ms = now;
}

/**
 * @brief Manhattan distance between two touch points.
 *
 * @param ax First point X.
 * @param ay First point Y.
 * @param bx Second point X.
 * @param by Second point Y.
 * @return |ax - bx| + |ay - by| in pixels.
 */
static int32_t touch_dist(int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
	return abs(ax - bx) + abs(ay - by);
}

/**
 * @brief Filter one XPT2046 sample and publish it when it is trustworthy.
 *
 * The driver reports X, Y and BTN_TOUCH=1 for every sample while the pen is down and
 * BTN_TOUCH=0 once on release. Samples taken while the pen lands or lifts have low
 * pressure and land far from the real point, so:
 * - a press is accepted only after two consecutive samples agree (TOUCH_CONFIRM_PX);
 * - while pressed, a single sample that jumps more than TOUCH_JUMP_PX is dropped unless
 *   the next sample confirms the new position.
 * History records are appended on press, on release, and on moves of at least
 * TOUCH_MOVE_MIN_PX spaced TOUCH_MOVE_MIN_MS apart. Caller holds state_lock.
 *
 * @param x Sample X coordinate.
 * @param y Sample Y coordinate.
 * @return True when the published touch state changed.
 */
static bool touch_filter_sample(int32_t x, int32_t y)
{
	bool confirmed = touch_cand_valid &&
			 touch_dist(x, y, touch_cand_x, touch_cand_y) <= TOUCH_CONFIRM_PX;

	if (!touch_pressed_cur) {
		if (!confirmed) {
			touch_cand_valid = true;
			touch_cand_x = x;
			touch_cand_y = y;
			return false;
		}
		touch_cand_valid = false;
		touch_pressed_cur = true;
		touch_x_cur = x;
		touch_y_cur = y;
		touch_total_count++;
		touch_hist_push(x, y, true);
		return true;
	}

	if (touch_dist(x, y, touch_x_cur, touch_y_cur) > TOUCH_JUMP_PX && !confirmed) {
		touch_cand_valid = true;
		touch_cand_x = x;
		touch_cand_y = y;
		return false;
	}
	touch_cand_valid = false;
	touch_x_cur = x;
	touch_y_cur = y;
	if (touch_dist(x, y, touch_last_rec_x, touch_last_rec_y) >= TOUCH_MOVE_MIN_PX &&
	    k_uptime_get() - touch_last_rec_ms >= TOUCH_MOVE_MIN_MS) {
		touch_hist_push(x, y, true);
	}
	return true;
}

/**
 * @brief Zephyr input subsystem callback recording XPT2046 touch coordinates and presses.
 *
 * @param evt Input event delivered by the xptek,xpt2046 driver.
 * @param user_data Unused user context pointer.
 */
static void touch_input_cb(struct input_event *evt, void *user_data)
{
	bool publish = false;
	int32_t x;
	int32_t y;
	bool down;

	ARG_UNUSED(user_data);

	if (evt->type == INPUT_EV_ABS) {
		if (evt->code == INPUT_ABS_X) {
			touch_x_pending = CLAMP(evt->value, 0, (int32_t)TFT_WIDTH - 1);
		} else if (evt->code == INPUT_ABS_Y) {
			touch_y_pending = CLAMP(evt->value, 0, (int32_t)TFT_HEIGHT - 1);
		}
		return;
	}
	if (evt->type != INPUT_EV_KEY || evt->code != INPUT_BTN_TOUCH) {
		return;
	}

	k_mutex_lock(&state_lock, K_FOREVER);
	if (evt->value != 0) {
		publish = touch_filter_sample(touch_x_pending, touch_y_pending);
	} else {
		/* Release: drop any unconfirmed sample, keep the last accepted point. */
		touch_cand_valid = false;
		if (touch_pressed_cur) {
			touch_pressed_cur = false;
			touch_hist_push(touch_x_cur, touch_y_cur, false);
			publish = true;
		}
	}
	x = touch_x_cur;
	y = touch_y_cur;
	down = touch_pressed_cur;
	k_mutex_unlock(&state_lock);

	if (publish) {
		tft_ui_set_touch_sample(x, y, down);
		touch_ui_dirty = true;
		web_server_notify_touch();
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(xpt2046)), touch_input_cb, NULL);

/**
 * @brief Zephyr input callback tracking HP GPIO61 BOOT button presses.
 * @param evt Input key event from gpio_keys driver.
 * @param user_data Unused context pointer.
 */
static void boot_key_cb(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);

	if (evt->type == INPUT_EV_KEY && evt->code == INPUT_KEY_0 && evt->value != 0) {
		k_mutex_lock(&state_lock, K_FOREVER);
		boot_btn_count++;
		k_mutex_unlock(&state_lock);
		ui_text_dirty = true;
		printk("[BTN] BOOT (GPIO61) pressed #%u\n", boot_btn_count);
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_PARENT(DT_ALIAS(sw0))), boot_key_cb, NULL);

/**
 * @brief ICMPv4 echo reply handler tracking gateway ping success and RTT.
 * @param ctx ICMP context pointer.
 * @param pkt Network packet pointer.
 * @param ip_hdr IP header pointer.
 * @param icmp_hdr ICMP header pointer.
 * @param user_data User context pointer.
 * @return Network verdict status.
 */
static enum net_verdict icmp_reply_cb(struct net_icmp_ctx *ctx,
				      struct net_pkt *pkt,
				      struct net_icmp_ip_hdr *ip_hdr,
				      struct net_icmp_hdr *icmp_hdr,
				      void *user_data)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(pkt);
	ARG_UNUSED(ip_hdr);
	ARG_UNUSED(icmp_hdr);
	ARG_UNUSED(user_data);

	if (ping_in_flight) {
		ping_last_rtt_ms = k_uptime_get() - ping_sent_ms;
		ping_in_flight = false;
		ping_ok_count++;
		net_state_dirty = true;
	}

	return NET_OK;
}

/**
 * @brief Network event handler for interface up and down events.
 * @param cb Network management callback structure.
 * @param mgmt_event Network event type.
 * @param iface Network interface pointer.
 */
static void net_event_handler(struct net_mgmt_event_callback *cb,
			      uint64_t mgmt_event,
			      struct net_if *iface)
{
	ARG_UNUSED(cb);

	/* link_up and the address shown on the displays are Ethernet's. */
	if (iface != eth_iface) {
		return;
	}
	if (mgmt_event == NET_EVENT_IF_UP) {
		link_up = true;
	} else if (mgmt_event == NET_EVENT_IF_DOWN) {
		link_up = false;
	}

	net_refresh_needed = true;
	net_state_dirty = true;
}

/**
 * @brief Refresh IPv4 address and gateway state from network interface.
 * @param iface Network interface pointer.
 */
static void refresh_ipv4_state(struct net_if *iface)
{
	if (iface == NULL) {
		return;
	}

	struct net_if_config *cfg = net_if_get_config(iface);

	if (cfg == NULL || cfg->ip.ipv4 == NULL) {
		return;
	}

	char next_ip[NET_IPV4_ADDR_LEN] = "pending";
	char next_gw[NET_IPV4_ADDR_LEN] = "pending";
	struct net_in_addr next_gw_addr = {0};
	bool found_ipv4 = false;

	for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; i++) {
		if (!cfg->ip.ipv4->unicast[i].ipv4.is_used) {
			continue;
		}
		if (net_addr_ntop(NET_AF_INET,
				  &cfg->ip.ipv4->unicast[i].ipv4.address.in_addr,
				  next_ip, sizeof(next_ip)) != NULL) {
			found_ipv4 = true;
		}
		next_gw_addr = cfg->ip.ipv4->gw;
		if (next_gw_addr.s_addr != 0) {
			if (net_addr_ntop(NET_AF_INET, &next_gw_addr,
					  next_gw, sizeof(next_gw)) == NULL) {
				strncpy(next_gw, "pending", sizeof(next_gw));
				next_gw[sizeof(next_gw) - 1] = '\0';
			}
		}
		break;
	}

	bool changed = (strcmp(ip_str, next_ip) != 0) ||
		       (strcmp(gw_str, next_gw) != 0) ||
		       (has_ipv4 != found_ipv4);

	if (changed) {
		k_mutex_lock(&state_lock, K_FOREVER);
		strncpy(ip_str, next_ip, sizeof(ip_str));
		ip_str[sizeof(ip_str) - 1] = '\0';
		strncpy(gw_str, next_gw, sizeof(gw_str));
		gw_str[sizeof(gw_str) - 1] = '\0';
		gw_in_addr = next_gw_addr;
		has_ipv4 = found_ipv4;
		k_mutex_unlock(&state_lock);

		net_state_dirty = true;
		printk("[NET] IPv4=%s GW=%s (https://%s/)\n", ip_str, gw_str, ip_str);
	}
}

static struct app_status_snapshot __attribute__((section(".ext_ram.bss"))) ui_snap;

/**
 * @brief Refresh 1 Hz CPU load (mean of the online cores), LVGL FPS, and SRAM/PSRAM memory telemetry.
 */
static void refresh_telemetry(void)
{
	int load = 0;
	struct sys_memory_stats hs = { 0 };

	for (unsigned int cpu = 0U; cpu < arch_num_cpus(); cpu++) {
		int cpu_load = cpu_load_get_cpu(cpu, true);

		load += (cpu_load > 0) ? cpu_load : 0;
	}
	load /= (int)arch_num_cpus();

	(void)sys_heap_runtime_stats_get(&_system_heap.heap, &hs);
	k_mutex_lock(&state_lock, K_FOREVER);
	cpu0_load_pct = (uint16_t)load;
	lvgl_fps = (uint16_t)lvgl_frame_cnt;
	lvgl_frame_cnt = 0U;
	sram_used_bytes = (uint32_t)((uintptr_t)_end - (uintptr_t)user_sram_org);
	sram_total_bytes = (uint32_t)((uintptr_t)user_sram_end - (uintptr_t)user_sram_org);
	psram_used_bytes = (uint32_t)((uintptr_t)_ext_ram_end - (uintptr_t)_ext_ram_start) +
			   (uint32_t)hs.allocated_bytes;
	psram_total_bytes = CONFIG_SOC_FAMILY_ESPRESSIF_SPIRAM_SIZE;
	k_mutex_unlock(&state_lock);
}

void app_get_status_snapshot(struct app_status_snapshot *out)
{
	struct net_stats_eth eth_stats = {0};
	struct net_stats all_stats = {0};
	struct audio_dsp_status aud = {0};
	struct led_ctrl_status led = {0};

	if (eth_iface != NULL) {
		(void)net_mgmt(NET_REQUEST_STATS_GET_ETHERNET, eth_iface,
			       &eth_stats, sizeof(eth_stats));
		(void)net_mgmt(NET_REQUEST_STATS_GET_ALL, eth_iface,
			       &all_stats, sizeof(all_stats));
	}

	k_mutex_lock(&state_lock, K_FOREVER);
	memset(out, 0, sizeof(*out));
	out->hp_uptime_ms = k_uptime_get();
	out->lp_heartbeats = lp_heartbeat_count;
	out->lp_last_seen_ms = lp_last_seen_ms;
	out->lp_uptime_s = lp_uptime_s;
	out->lp_wdt_timeouts = lp_wdt_timeouts;
	out->lp_wdt_alert = lp_wdt_alert;
	out->boot_btn_count = boot_btn_count;
	out->smp_supported = IS_ENABLED(CONFIG_SMP);
	out->cpu0_load_pct = cpu0_load_pct;
	out->fps = lvgl_fps;
	out->sram_used_bytes = sram_used_bytes;
	out->sram_total_bytes = sram_total_bytes;
	out->psram_used_bytes = psram_used_bytes;
	out->psram_total_bytes = psram_total_bytes;
	out->tft_ready = tft_ok;
	out->oled_ready = oled_ok;
	out->touch_ready = touch_ok;
	out->link_up = link_up;
	snprintf(out->speed_str, sizeof(out->speed_str), "%s", speed_str);
	snprintf(out->ip_str, sizeof(out->ip_str), "%s", ip_str);
	snprintf(out->gw_str, sizeof(out->gw_str), "%s", gw_str);
	out->ping_ok = ping_ok_count;
	out->ping_fail = ping_fail_count;
	out->last_rtt_ms = ping_last_rtt_ms;
	out->eth_rx_bytes = (eth_stats.bytes.received > 0U) ?
		eth_stats.bytes.received : all_stats.bytes.received;
	out->eth_tx_bytes = (eth_stats.bytes.sent > 0U) ?
		eth_stats.bytes.sent : all_stats.bytes.sent;
	out->eth_rx_pkts = (eth_stats.pkts.rx > 0U) ?
		eth_stats.pkts.rx : all_stats.ipv4.recv;
	out->eth_tx_pkts = (eth_stats.pkts.tx > 0U) ?
		eth_stats.pkts.tx : all_stats.ipv4.sent;
	snprintf(out->tft_msg, sizeof(out->tft_msg), "%s", tft_custom_msg);
	out->oled_custom_mode = oled_custom_mode;
	memcpy(out->oled_lines, oled_custom_lines, sizeof(out->oled_lines));
	out->touch_pressed = touch_pressed_cur;
	out->touch_x = touch_x_cur;
	out->touch_y = touch_y_cur;
	out->touch_count = touch_total_count;
	out->touch_hist_len = touch_hist_count;
	out->touch_hist_seq = touch_hist_seq;

	size_t oldest = (touch_hist_count == TOUCH_HISTORY_MAX) ? touch_hist_head : 0U;

	for (size_t i = 0; i < touch_hist_count; i++) {
		out->touch_hist[i] = touch_hist[(oldest + i) % TOUCH_HISTORY_MAX];
	}
	k_mutex_unlock(&state_lock);

	audio_dsp_get_status(&aud);
	out->audio_ready = aud.ready;
	out->audio_playing = aud.playing;
	out->audio_paused = aud.paused;
	out->audio_recording = aud.recording;
	out->audio_volume = aud.volume;
	out->audio_muted = aud.muted;
	out->audio_mic_gain = aud.mic_gain;
	out->audio_src = aud.src;
	out->audio_out = aud.out;
	out->rec_samples = aud.rec_samples;
	out->rec_max_samples = AUDIO_REC_MAX_SAMPLES;
	out->song_samples = aud.song_samples;
	out->song_max_samples = AUDIO_SONG_MAX_SAMPLES;
	out->song_pos = aud.song_pos;
	snprintf(out->song_name, sizeof(out->song_name), "%s", aud.song_name);
	out->stream_buffered_ms = aud.stream_buffered_ms;
	out->audio_rx_err = aud.rx_err;
	out->audio_tx_err = aud.tx_err;
	memcpy(out->fft_bins, aud.fft_bins, sizeof(out->fft_bins));
	out->fft_peak_hz = aud.fft_peak_hz;
	out->fft_db = aud.fft_db;
	out->fft_us = aud.fft_us;
	out->pitch_hz = aud.pitch_hz;
	out->pitch_us = aud.pitch_us;

	bt_audio_get_status(out);

	led_ctrl_get_status(&led);
	out->led_ready = led.ready;
	out->led_mode = led.mode;
	out->led_r = led.r;
	out->led_g = led.g;
	out->led_b = led.b;
	out->led_brightness = led.brightness;
}

void app_mark_ui_dirty(void)
{
	ui_text_dirty = true;
}

void app_set_tft_message(const char *text)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	size_t j = 0;

	for (size_t i = 0; text && text[i] != '\0' && j < (TFT_MSG_MAX_LEN - 1U); i++) {
		if (text[i] != '\r') {
			tft_custom_msg[j++] = text[i];
		}
	}
	tft_custom_msg[j] = '\0';
	k_mutex_unlock(&state_lock);
	ui_text_dirty = true;
}

void app_set_oled_text(const char *text)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	memset(oled_custom_lines, 0, sizeof(oled_custom_lines));
	oled_custom_mode = true;

	size_t line = 0;
	size_t col = 0;

	for (size_t i = 0; text && text[i] != '\0' && line < OLED_MAX_LINES; i++) {
		char c = text[i];

		if (c == '\r') {
			continue;
		}
		if (c == '\n') {
			line++;
			col = 0;
			continue;
		}
		if (col < (OLED_LINE_MAX_LEN - 1U)) {
			oled_custom_lines[line][col++] = c;
		}
	}
	k_mutex_unlock(&state_lock);
	ui_text_dirty = true;
}

void app_reset_oled(void)
{
	k_mutex_lock(&state_lock, K_FOREVER);
	oled_custom_mode = false;
	memset(oled_custom_lines, 0, sizeof(oled_custom_lines));
	k_mutex_unlock(&state_lock);
	ui_text_dirty = true;
}

int app_trigger_ping(void)
{
	if (!has_ipv4 || gw_in_addr.s_addr == 0) {
		return -ENETUNREACH;
	}
	ping_requested = true;
	return 0;
}

#ifdef CONFIG_NET_ZPERF
/**
 * @brief Reports zperf iperf3 server session lifecycle and throughput results.
 *
 * @param status    Zperf session state event.
 * @param result    Measured byte count and duration (valid on ZPERF_SESSION_FINISHED).
 * @param user_data Transport label string passed at listener registration.
 */
static void zperf_server_cb(enum zperf_status status,
			    struct zperf_results *result,
			    void *user_data)
{
	const char *proto = (user_data != NULL) ? (const char *)user_data : "IPERF3";

	if (status == ZPERF_SESSION_STARTED) {
		printk("[ZPERF] %s session started\n", proto);
	} else if (status == ZPERF_SESSION_FINISHED && result != NULL) {
		uint64_t kbps = (result->time_in_us > 0U) ?
			((result->total_len * 8000ULL) / result->time_in_us) : 0ULL;

		printk("[ZPERF] %s done: %llu bytes in %llu ms (%llu kbps)\n",
		       proto,
		       (unsigned long long)result->total_len,
		       (unsigned long long)(result->time_in_us / 1000ULL),
		       (unsigned long long)kbps);
	} else if (status == ZPERF_SESSION_ERROR) {
		printk("[ZPERF] %s session error\n", proto);
	}
}

/**
 * @brief Starts zperf iperf3-compatible TCP and UDP servers on port 5201.
 */
static void start_zperf_servers(void)
{
	struct zperf_download_params zparam = {
		.port = 5201,
	};
	int tcp_rc = zperf_tcp_download(&zparam, zperf_server_cb, "TCP");
	int udp_rc = zperf_udp_download(&zparam, zperf_server_cb, "UDP");

	printk("[ZPERF] iperf3 server listening on TCP/UDP port 5201 (tcp=%d udp=%d)\n",
	       tcp_rc, udp_rc);
}
#endif

#ifdef CONFIG_SMP
/* Preemptible threads that must stay on CPU0: the Wi-Fi blob task and the thread that calls
 * the Wi-Fi driver. The blob masks its interrupt with esprv_int_disable(), which acts on the
 * calling CPU, and its interrupt is allocated on CPU0. The BLE low-priority work queue and
 * the esp_timer thread are kept there as a precaution. "http_server_tid" (TLS) is pinned
 * because with it on CPU1 the BLE controller blob calls abort() within 1-4 min of BLE audio
 * streaming plus HTTPS load (bisected, root cause not found; see the SMP follow-up plan).
 */
static const char *const cpu0_thread_names[] = { "wifi", "wifi_ctrl", "BT LW WQ", "esp_timer", "http_server_tid" };

/** Pinning pass state for pin_cpu0_thread(). */
struct pin_pass {
	int failed;  /**< Threads that could not be pinned (runnable) */
	bool report; /**< Print each failure */
};

/**
 * @brief Tell whether a thread must stay on CPU0.
 * @param tid Thread to check.
 * @return true for cooperative threads and the threads in cpu0_thread_names.
 */
static bool needs_cpu0(k_tid_t tid)
{
	/* Zephyr subsystems and the BLE controller run cooperative threads that may rely
	 * on not running in parallel with each other.
	 */
	if (k_thread_priority_get(tid) < 0) {
		return true;
	}

	const char *name = k_thread_name_get(tid);

	if (name == NULL) {
		return false;
	}
	for (size_t i = 0; i < ARRAY_SIZE(cpu0_thread_names); i++) {
		if (strcmp(name, cpu0_thread_names[i]) == 0) {
			return true;
		}
	}
	return false;
}

/**
 * @brief Pin a thread to CPU0 if needs_cpu0() says so.
 * @param thread    Thread visited by k_thread_foreach_unlocked().
 * @param user_data struct pin_pass of this pass.
 */
static void pin_cpu0_thread(const struct k_thread *thread, void *user_data)
{
	struct pin_pass *pass = user_data;
	k_tid_t tid = (k_tid_t)thread;

	if ((tid == k_current_get()) || !needs_cpu0(tid) || (thread->base.cpu_mask == BIT(0))) {
		return;
	}

	/* Fails with -EINVAL while the thread is ready; the caller retries. */
	int rc = k_thread_cpu_pin(tid, 0);

	if (rc < 0) {
		pass->failed++;
		if (pass->report) {
			const char *name = k_thread_name_get(tid);

			printk("[SMP] cannot pin thread %s: %d\n",
			       (name != NULL) ? name : "?", rc);
		}
	}
}

/**
 * @brief Start CPU1 once all drivers have allocated their interrupts on CPU0.
 */
static void start_second_core(void)
{
	/* A ready thread cannot be pinned: sleep so that lower priority threads block. */
	for (int attempt = 0; attempt < 20; attempt++) {
		struct pin_pass pass = { .failed = 0, .report = (attempt == 19) };

		k_thread_foreach_unlocked(pin_cpu0_thread, &pass);
		if (pass.failed == 0) {
			break;
		}
		k_msleep(10);
	}
	k_smp_cpu_start(1, NULL, NULL);
	printk("[SMP] %u CPUs online\n", arch_num_cpus());
}
#endif /* CONFIG_SMP */

/**
 * @brief HP core entry point.
 * @return 0 on exit.
 */
int main(void)
{
	(void)gpio_pin_configure_dt(&tft_bl, GPIO_OUTPUT_ACTIVE);
	k_sleep(K_MSEC(1500));

	tft_ok = device_is_ready(tft_dev);
	oled_ok = device_is_ready(oled_dev);
	touch_ok = device_is_ready(touch_dev);

	if (tft_ok) {
		display_get_capabilities(tft_dev, &tft_cap);
		display_blanking_off(tft_dev);
	} else {
		printk("[ERR] ILI9341 display device not ready\n");
	}

	if (oled_ok) {
		display_get_capabilities(oled_dev, &oled_cap);
		display_blanking_off(oled_dev);
	} else {
		printk("[ERR] SSD1306 OLED device not ready\n");
	}

	lv_display_t *tft_disp = tft_ok ? lv_display_get_default() : NULL;
	lv_display_t *oled_disp = NULL;

	if (tft_disp != NULL) {
		lv_display_set_flush_cb(tft_disp, tft_flush_cb);
		lv_display_set_buffers(tft_disp, tft_draw_buf, NULL, sizeof(tft_draw_buf),
				       LV_DISPLAY_RENDER_MODE_PARTIAL);
	}

	if (oled_ok) {
		oled_disp = lv_display_create(OLED_WIDTH, OLED_HEIGHT);
		if (oled_disp != NULL) {
			lv_display_set_user_data(oled_disp, (void *)oled_dev);
			lv_display_set_color_format(oled_disp, LV_COLOR_FORMAT_RGB565);
			lv_display_set_buffers(oled_disp, oled_lv_buf, NULL, sizeof(oled_lv_buf),
					       LV_DISPLAY_RENDER_MODE_FULL);
			lv_display_set_flush_cb(oled_disp, oled_flush_cb);
		}
	}

	tft_ui_init(tft_disp, oled_disp);
	(void)led_ctrl_init();
	(void)audio_dsp_init();
	(void)bt_audio_init();

	/* Setup dual-core mailbox IPC with LP core */
	if (mbox_register_callback_dt(&mbox_rx, lp_mbox_cb, NULL) == 0) {
		(void)mbox_set_enabled_dt(&mbox_rx, true);
	}

	eth_iface = net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));

	net_mgmt_init_event_callback(&if_mgmt_cb, net_event_handler,
				     NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);
	net_mgmt_add_event_callback(&if_mgmt_cb);

	net_mgmt_init_event_callback(&ipv4_mgmt_cb, net_event_handler,
				     NET_EVENT_IPV4_DHCP_BOUND | NET_EVENT_IPV4_ADDR_ADD);
	net_mgmt_add_event_callback(&ipv4_mgmt_cb);

	if (net_icmp_init_ctx(&icmp_ctx, NET_AF_INET, NET_ICMPV4_ECHO_REPLY, 0,
			      icmp_reply_cb) < 0) {
		printk("[ERR] net_icmp_init_ctx failed\n");
	}

	if (eth_iface != NULL) {
		link_up = net_if_is_carrier_ok(eth_iface);
		net_dhcpv4_start(eth_iface);
		refresh_ipv4_state(eth_iface);
	} else {
		printk("[ERR] No Ethernet interface found\n");
	}

	wifi_ctrl_init();
	web_server_start();
#ifdef CONFIG_NET_ZPERF
	start_zperf_servers();
#endif
#ifdef CONFIG_SMP
	start_second_core();
#endif

	struct phy_link_state link_state = {0};
	bool prev_link_up = false;
	enum phy_link_speed prev_speed = 0;
	int64_t next_phy_ms = 0;
	int64_t next_ping_ms = k_uptime_get() + 1000;
	int64_t next_refresh_ms = k_uptime_get() + 500;
	int64_t next_mbox_ms = k_uptime_get() + 1000;
	int64_t next_telem_ms = k_uptime_get() + 1000;
	int64_t next_ui_ms = k_uptime_get() + UI_REFRESH_MS;
	int64_t next_led_ms = k_uptime_get() + 80;

	while (1) {
		int64_t now = k_uptime_get();

		if (now >= next_phy_ms) {
			next_phy_ms = now + 1000;
			if (device_is_ready(phy_dev)) {
				phy_get_link_state(phy_dev, &link_state);
			}

			if (link_state.is_up != prev_link_up || link_state.speed != prev_speed) {
				prev_link_up = link_state.is_up;
				prev_speed = link_state.speed;
				k_mutex_lock(&state_lock, K_FOREVER);
				link_up = link_state.is_up;
				snprintf(speed_str, sizeof(speed_str), "%s",
					 link_state.is_up ? phy_speed_to_str(link_state.speed) : "-");
				k_mutex_unlock(&state_lock);
				net_state_dirty = true;
			}
		}

		if (net_refresh_needed || (!has_ipv4 && now >= next_refresh_ms)) {
			net_refresh_needed = false;
			next_refresh_ms = now + 500;
			refresh_ipv4_state(eth_iface);
		}

		if (now >= next_mbox_ms) {
			struct hp_alive_msg alive = {
				.magic = LP_IPC_MAGIC,
				.hp_seq = ++hp_keepalive_seq,
			};
			struct mbox_msg mmsg = {
				.data = &alive,
				.size = sizeof(alive),
			};

			(void)mbox_send_dt(&mbox_tx, &mmsg);
			next_mbox_ms = now + 1000;
		}

		if (now >= next_telem_ms) {
			refresh_telemetry();
			net_state_dirty = true;
			next_telem_ms = now + 1000;
		}

		if (ping_in_flight && (now - ping_sent_ms) > 2000) {
			ping_in_flight = false;
			ping_fail_count++;
			net_state_dirty = true;
		}

		if (has_ipv4 && gw_in_addr.s_addr != 0 && !ping_in_flight &&
		    (ping_requested || now >= next_ping_ms)) {
			ping_requested = false;
			struct net_sockaddr_in dst = {
				.sin_family = NET_AF_INET,
				.sin_addr = gw_in_addr,
			};
			struct net_icmp_ping_params params = {
				.identifier = 0x3154,
				.sequence = ++ping_seq,
				.data_size = 16,
			};

			ping_sent_ms = now;
			ping_in_flight = true;
			if (net_icmp_send_echo_request(&icmp_ctx, eth_iface,
						       (struct net_sockaddr *)&dst,
						       &params, NULL) < 0) {
				ping_in_flight = false;
				ping_fail_count++;
				net_state_dirty = true;
			}
			next_ping_ms = now + 5000;
		}

		if (net_state_dirty || ui_text_dirty || touch_ui_dirty || now >= next_ui_ms) {
			net_state_dirty = false;
			ui_text_dirty = false;
			touch_ui_dirty = false;
			next_ui_ms = now + UI_REFRESH_MS;
			app_get_status_snapshot(&ui_snap);
			tft_ui_refresh(&ui_snap);
		} else if (now >= next_led_ms) {
			app_get_status_snapshot(&ui_snap);
		}

		if (now >= next_led_ms) {
			next_led_ms = now + 80;
			led_ctrl_tick(&ui_snap);
		}

		lv_timer_handler();
		k_sleep(K_MSEC(20));
	}

	return 0;
}
