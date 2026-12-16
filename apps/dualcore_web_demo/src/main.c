/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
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
#include <zephyr/net/zperf.h>
#include <lvgl.h>

#include "app_state.h"
#include "web_server.h"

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

/* PSRAM-backed RGB565X shadow framebuffer mirrored to /api/screen.rgb565 */
static uint8_t __attribute__((section(".ext_ram.bss"))) tft_shadow_fb[TFT_SHADOW_FB_BYTES];

/* LVGL widgets */
static lv_obj_t *tft_link_lbl;
static lv_obj_t *tft_ip_lbl;
static lv_obj_t *tft_lp_lbl;
static lv_obj_t *tft_ping_lbl;
static lv_obj_t *tft_msg_lbl;
static lv_obj_t *tft_touch_lbl;
static lv_obj_t *tft_touch_dot;
static lv_obj_t *oled_line_lbls[OLED_MAX_LINES];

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

static char tft_custom_msg[TFT_MSG_MAX_LEN] = "Web Console Ready (/docs)";
static bool oled_custom_mode;
static char oled_custom_lines[OLED_MAX_LINES][OLED_LINE_MAX_LEN];

static bool touch_pressed_cur;
static int32_t touch_x_cur;
static int32_t touch_y_cur;
static int32_t touch_x_pending;
static int32_t touch_y_pending;
static uint32_t touch_total_count;
static struct touch_event_rec touch_hist[TOUCH_HISTORY_MAX];
static size_t touch_hist_count;
static size_t touch_hist_head;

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

/**
 * @brief Copy flushed LVGL regions into the PSRAM shadow framebuffer and write to ILI9341.
 *
 * @param disp LVGL display pointer.
 * @param area Dirty rectangle being flushed.
 * @param px_map Pixel buffer formatted as RGB565_SWAPPED (RGB565X).
 */
static void tft_mirror_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	uint16_t w = (uint16_t)lv_area_get_width(area);
	uint16_t h = (uint16_t)lv_area_get_height(area);
	uint32_t pitch_px = ROUND_UP(w * 2U, LV_DRAW_BUF_STRIDE_ALIGN) / 2U;

	if (area->x1 >= 0 && area->y1 >= 0 &&
	    (uint32_t)(area->x1 + w) <= TFT_WIDTH &&
	    (uint32_t)(area->y1 + h) <= TFT_HEIGHT) {
		for (uint16_t row = 0; row < h; row++) {
			size_t dst_off = (((size_t)area->y1 + row) * TFT_WIDTH + (size_t)area->x1) * 2U;
			const uint8_t *src_row = px_map + ((size_t)row * pitch_px * 2U);

			memcpy(&tft_shadow_fb[dst_off], src_row, (size_t)w * 2U);
		}
	}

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
	ARG_UNUSED(data);

	lp_heartbeat_count++;
	lp_last_seen_ms = k_uptime_get();
	net_state_dirty = true;
}

/**
 * @brief Zephyr input subsystem callback recording XPT2046 touch coordinates and presses.
 *
 * @param evt Input event delivered by the xptek,xpt2046 driver.
 * @param user_data Unused user context pointer.
 */
static void touch_input_cb(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);

	if (evt->type == INPUT_EV_ABS) {
		if (evt->code == INPUT_ABS_X) {
			touch_x_pending = CLAMP(evt->value, 0, (int32_t)TFT_WIDTH - 1);
		} else if (evt->code == INPUT_ABS_Y) {
			touch_y_pending = CLAMP(evt->value, 0, (int32_t)TFT_HEIGHT - 1);
		}
	} else if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH) {
		bool down = (evt->value != 0);

		k_mutex_lock(&state_lock, K_FOREVER);
		touch_pressed_cur = down;
		touch_x_cur = touch_x_pending;
		touch_y_cur = touch_y_pending;
		if (down) {
			touch_total_count++;
		}
		touch_hist[touch_hist_head] = (struct touch_event_rec){
			.x = touch_x_cur,
			.y = touch_y_cur,
			.pressed = down,
			.uptime_ms = k_uptime_get(),
		};
		touch_hist_head = (touch_hist_head + 1U) % TOUCH_HISTORY_MAX;
		if (touch_hist_count < TOUCH_HISTORY_MAX) {
			touch_hist_count++;
		}
		k_mutex_unlock(&state_lock);

		touch_ui_dirty = true;
	}
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(xpt2046)), touch_input_cb, NULL);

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
	ARG_UNUSED(iface);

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
		printk("[NET] IPv4=%s GW=%s (http://%s/)\n", ip_str, gw_str, ip_str);
	}
}

/**
 * @brief Build main LVGL TFT graphical user interface.
 * @param tft_disp TFT display device pointer.
 */
static void build_tft_ui(lv_display_t *tft_disp)
{
	lv_display_set_default(tft_disp);

	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B1528), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	lv_obj_t *title = lv_label_create(scr);

	lv_label_set_text(title, "Hello World!");
	lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
	lv_obj_set_style_text_color(title, lv_color_hex(0x00E5FF), 0);
	lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 12);

	lv_obj_t *sub = lv_label_create(scr);

	lv_label_set_text(sub, "ESP32-S31 Dual-Core + Web");
	lv_obj_set_style_text_font(sub, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(sub, lv_color_hex(0xA8C0E0), 0);
	lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 46);

	lv_obj_t *card = lv_obj_create(scr);

	lv_obj_set_size(card, 220, 232);
	lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -14);
	lv_obj_set_style_bg_color(card, lv_color_hex(0x132440), 0);
	lv_obj_set_style_border_color(card, lv_color_hex(0x2B4C7E), 0);
	lv_obj_set_style_border_width(card, 2, 0);
	lv_obj_set_style_radius(card, 10, 0);
	lv_obj_set_style_pad_all(card, 10, 0);

	tft_link_lbl = lv_label_create(card);
	lv_label_set_text(tft_link_lbl, "Link: checking...");
	lv_obj_set_style_text_font(tft_link_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0xFFD166), 0);
	lv_obj_align(tft_link_lbl, LV_ALIGN_TOP_LEFT, 0, 2);

	tft_ip_lbl = lv_label_create(card);
	lv_label_set_text(tft_ip_lbl, "IP: pending");
	lv_obj_set_style_text_font(tft_ip_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_ip_lbl, lv_color_hex(0xE0ECFF), 0);
	lv_obj_align(tft_ip_lbl, LV_ALIGN_TOP_LEFT, 0, 26);

	tft_lp_lbl = lv_label_create(card);
	lv_label_set_text(tft_lp_lbl, "LP Core: 0");
	lv_obj_set_style_text_font(tft_lp_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_lp_lbl, lv_color_hex(0x7DD3FC), 0);
	lv_obj_align(tft_lp_lbl, LV_ALIGN_TOP_LEFT, 0, 50);

	tft_ping_lbl = lv_label_create(card);
	lv_label_set_text(tft_ping_lbl, "Ping: waiting DHCP");
	lv_obj_set_style_text_font(tft_ping_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
	lv_obj_align(tft_ping_lbl, LV_ALIGN_TOP_LEFT, 0, 74);

	tft_touch_lbl = lv_label_create(card);
	lv_label_set_text(tft_touch_lbl, "Touch: idle");
	lv_obj_set_style_text_font(tft_touch_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_touch_lbl, lv_color_hex(0xA8C0E0), 0);
	lv_obj_align(tft_touch_lbl, LV_ALIGN_TOP_LEFT, 0, 98);

	lv_obj_t *msg_box = lv_obj_create(card);

	lv_obj_set_size(msg_box, 196, 84);
	lv_obj_align(msg_box, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_obj_set_style_bg_color(msg_box, lv_color_hex(0x0B1528), 0);
	lv_obj_set_style_border_color(msg_box, lv_color_hex(0x3C5F96), 0);
	lv_obj_set_style_border_width(msg_box, 1, 0);
	lv_obj_set_style_radius(msg_box, 6, 0);
	lv_obj_set_style_pad_all(msg_box, 6, 0);

	tft_msg_lbl = lv_label_create(msg_box);
	lv_label_set_long_mode(tft_msg_lbl, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(tft_msg_lbl, 180);
	lv_label_set_text(tft_msg_lbl, tft_custom_msg);
	lv_obj_set_style_text_font(tft_msg_lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(tft_msg_lbl, lv_color_hex(0xFFFFFF), 0);
	lv_obj_align(tft_msg_lbl, LV_ALIGN_TOP_LEFT, 0, 0);

	/* Live touch cursor dot on top of screen */
	tft_touch_dot = lv_obj_create(scr);
	lv_obj_set_size(tft_touch_dot, 12, 12);
	lv_obj_set_style_radius(tft_touch_dot, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(tft_touch_dot, lv_color_hex(0xFF3B30), 0);
	lv_obj_set_style_border_width(tft_touch_dot, 0, 0);
	lv_obj_add_flag(tft_touch_dot, LV_OBJ_FLAG_HIDDEN);
}

/**
 * @brief Build OLED status display user interface.
 * @param oled_disp OLED display device pointer.
 */
static void build_oled_ui(lv_display_t *oled_disp)
{
	lv_display_set_default(oled_disp);

	lv_obj_t *scr = lv_screen_active();

	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	for (size_t i = 0; i < OLED_MAX_LINES; i++) {
		oled_line_lbls[i] = lv_label_create(scr);
		lv_label_set_text(oled_line_lbls[i], "");
		lv_obj_set_style_text_font(oled_line_lbls[i], &lv_font_unscii_8, 0);
		lv_obj_set_style_text_color(oled_line_lbls[i], lv_color_white(), 0);
		lv_obj_align(oled_line_lbls[i], LV_ALIGN_TOP_LEFT, 0, (int32_t)(i * 11U));
	}
	lv_label_set_text(oled_line_lbls[0], "Hello World!");
	lv_label_set_text(oled_line_lbls[1], "IP: pending");
	lv_label_set_text(oled_line_lbls[2], "ETH: waiting...");
}

/**
 * @brief Update UI labels with current network, link, and touch status.
 * @param link_state Ethernet link state pointer.
 * @param has_tft True if TFT display is active.
 * @param has_oled True if OLED display is active.
 */
static void update_ui_labels(const struct phy_link_state *link_state,
			     bool has_tft,
			     bool has_oled)
{
	char buf[64];

	k_mutex_lock(&state_lock, K_FOREVER);
	bool custom_oled = oled_custom_mode;
	char msg_copy[TFT_MSG_MAX_LEN];
	char oled_copy[OLED_MAX_LINES][OLED_LINE_MAX_LEN];

	strncpy(msg_copy, tft_custom_msg, sizeof(msg_copy));
	msg_copy[sizeof(msg_copy) - 1] = '\0';
	memcpy(oled_copy, oled_custom_lines, sizeof(oled_copy));
	bool t_pressed = touch_pressed_cur;
	int32_t t_x = touch_x_cur;
	int32_t t_y = touch_y_cur;
	uint32_t t_cnt = touch_total_count;
	k_mutex_unlock(&state_lock);

	if (has_tft) {
		if (link_state->is_up) {
			snprintf(buf, sizeof(buf), "Link: UP (%s)", phy_speed_to_str(link_state->speed));
			lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0x4ADE80), 0);
		} else {
			snprintf(buf, sizeof(buf), "Link: DOWN");
			lv_obj_set_style_text_color(tft_link_lbl, lv_color_hex(0xF87171), 0);
		}
		lv_label_set_text(tft_link_lbl, buf);

		snprintf(buf, sizeof(buf), "IP: %s", ip_str);
		lv_label_set_text(tft_ip_lbl, buf);

		snprintf(buf, sizeof(buf), "LP Core: %u hb", lp_heartbeat_count);
		lv_label_set_text(tft_lp_lbl, buf);

		if (ping_ok_count > 0) {
			snprintf(buf, sizeof(buf), "Ping: OK (%ld ms)", (long)ping_last_rtt_ms);
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0x4ADE80), 0);
			lv_label_set_text(tft_ping_lbl, buf);
		} else if (has_ipv4) {
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
			lv_label_set_text(tft_ping_lbl, "Ping: probing GW...");
		} else {
			lv_obj_set_style_text_color(tft_ping_lbl, lv_color_hex(0xFFD166), 0);
			lv_label_set_text(tft_ping_lbl, "Ping: waiting DHCP");
		}

		snprintf(buf, sizeof(buf), "Touch #%u: (%d,%d)", t_cnt, t_x, t_y);
		lv_label_set_text(tft_touch_lbl, buf);
		lv_label_set_text(tft_msg_lbl, msg_copy[0] ? msg_copy : "(cleared)");

		if (t_pressed) {
			lv_obj_set_pos(tft_touch_dot, CLAMP(t_x - 6, 0, (int32_t)TFT_WIDTH - 12),
				       CLAMP(t_y - 6, 0, (int32_t)TFT_HEIGHT - 12));
			lv_obj_remove_flag(tft_touch_dot, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(tft_touch_dot, LV_OBJ_FLAG_HIDDEN);
		}
	}

	if (has_oled) {
		if (custom_oled) {
			for (size_t i = 0; i < OLED_MAX_LINES; i++) {
				lv_label_set_text(oled_line_lbls[i], oled_copy[i]);
			}
		} else {
			lv_label_set_text(oled_line_lbls[0], "Hello World!");
			lv_label_set_text(oled_line_lbls[1], has_ipv4 ? ip_str : "IP: pending");
			if (ping_ok_count > 0) {
				snprintf(buf, sizeof(buf), "GW:%ldms LP:%u",
					 (long)ping_last_rtt_ms, lp_heartbeat_count);
				lv_label_set_text(oled_line_lbls[2], buf);
			} else {
				snprintf(buf, sizeof(buf), link_state->is_up ? "DHCP LP:%u" : "DOWN LP:%u",
					 lp_heartbeat_count);
				lv_label_set_text(oled_line_lbls[2], buf);
			}
		}
	}
}

void app_get_status_snapshot(struct app_status_snapshot *out)
{
	struct net_stats_eth eth_stats = {0};
	struct net_stats all_stats = {0};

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
	out->tft_ready = tft_ok;
	out->oled_ready = oled_ok;
	out->touch_ready = touch_ok;
	out->link_up = link_up;
	strncpy(out->speed_str, speed_str, sizeof(out->speed_str) - 1);
	strncpy(out->ip_str, ip_str, sizeof(out->ip_str) - 1);
	strncpy(out->gw_str, gw_str, sizeof(out->gw_str) - 1);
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
	strncpy(out->tft_msg, tft_custom_msg, sizeof(out->tft_msg) - 1);
	out->oled_custom_mode = oled_custom_mode;
	memcpy(out->oled_lines, oled_custom_lines, sizeof(out->oled_lines));
	out->touch_pressed = touch_pressed_cur;
	out->touch_x = touch_x_cur;
	out->touch_y = touch_y_cur;
	out->touch_count = touch_total_count;
	out->touch_hist_len = touch_hist_count;

	size_t oldest = (touch_hist_count == TOUCH_HISTORY_MAX) ? touch_hist_head : 0U;

	for (size_t i = 0; i < touch_hist_count; i++) {
		out->touch_hist[i] = touch_hist[(oldest + i) % TOUCH_HISTORY_MAX];
	}
	k_mutex_unlock(&state_lock);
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

const uint8_t *app_get_tft_shadow_fb(size_t *size_bytes)
{
	if (size_bytes != NULL) {
		*size_bytes = sizeof(tft_shadow_fb);
	}
	return tft_shadow_fb;
}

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
		lv_display_set_flush_cb(tft_disp, tft_mirror_flush_cb);
		build_tft_ui(tft_disp);
	}

	if (oled_ok) {
		oled_disp = lv_display_create(OLED_WIDTH, OLED_HEIGHT);
		if (oled_disp != NULL) {
			lv_display_set_user_data(oled_disp, (void *)oled_dev);
			lv_display_set_color_format(oled_disp, LV_COLOR_FORMAT_RGB565);
			lv_display_set_buffers(oled_disp, oled_lv_buf, NULL, sizeof(oled_lv_buf),
					       LV_DISPLAY_RENDER_MODE_FULL);
			lv_display_set_flush_cb(oled_disp, oled_flush_cb);
			build_oled_ui(oled_disp);
		}
	}

	if (tft_disp != NULL) {
		lv_display_set_default(tft_disp);
	}

	/* Setup dual-core mailbox IPC with LP core */
	if (mbox_register_callback_dt(&mbox_rx, lp_mbox_cb, NULL) == 0) {
		(void)mbox_set_enabled_dt(&mbox_rx, true);
	}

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

	eth_iface = net_if_lookup_by_dev(DEVICE_DT_GET(DT_NODELABEL(eth)));
	if (eth_iface != NULL) {
		link_up = net_if_is_carrier_ok(eth_iface);
		net_dhcpv4_start(eth_iface);
		refresh_ipv4_state(eth_iface);
	} else {
		printk("[ERR] No Ethernet interface found\n");
	}

	web_server_start();
	start_zperf_servers();

	struct phy_link_state link_state = {0};
	bool prev_link_up = false;
	enum phy_link_speed prev_speed = 0;
	int64_t next_phy_ms = 0;
	int64_t next_ping_ms = k_uptime_get() + 1000;
	int64_t next_refresh_ms = k_uptime_get() + 500;
	int64_t next_mbox_ms = k_uptime_get() + 3000;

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
			(void)mbox_send_dt(&mbox_tx, NULL);
			next_mbox_ms = now + 3000;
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

		if (net_state_dirty || ui_text_dirty || touch_ui_dirty) {
			net_state_dirty = false;
			ui_text_dirty = false;
			touch_ui_dirty = false;
			update_ui_labels(&link_state, tft_disp != NULL, oled_disp != NULL);
		}

		lv_timer_handler();
		k_sleep(K_MSEC(20));
	}

	return 0;
}
