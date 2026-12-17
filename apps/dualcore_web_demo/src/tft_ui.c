/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tft_ui.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/sys/util.h>

#include "audio_dsp.h"
#include "bt_audio.h"
#include "led_ctrl.h"

#define TFT_TAB_COUNT 4U
#define BT_UI_ROWS    3U

static lv_display_t *g_tft_disp;
static lv_display_t *g_oled_disp;
static uint8_t g_active_tab;

static int32_t g_touch_x;
static int32_t g_touch_y;
static bool g_touch_pressed;

static lv_obj_t *tab_btns[TFT_TAB_COUNT];
static lv_obj_t *tab_panels[TFT_TAB_COUNT];
static lv_obj_t *hdr_status_lbl;
static lv_obj_t *touch_dot;

/* Tab 0: System + Network + Telemetry */
static lv_obj_t *sys_link_lbl;
static lv_obj_t *sys_ip_lbl;
static lv_obj_t *sys_lp_lbl;
static lv_obj_t *sys_cpu_lbl;
static lv_obj_t *sys_mem_lbl;
static lv_obj_t *sys_ping_lbl;
static lv_obj_t *sys_touch_lbl;
static lv_obj_t *sys_msg_lbl;

/* Tab 1: FFT Spectrum + Recorder */
static lv_obj_t *fft_peak_lbl;
static lv_obj_t *fft_info_lbl;
static lv_obj_t *fft_bars[FFT_NUM_BINS];
static lv_obj_t *fft_rec_btn_lbl;

/* Tab 2: Audio Controls */
static lv_obj_t *aud_state_lbl;
static lv_obj_t *aud_src_lbl;
static lv_obj_t *aud_vol_lbl;
static lv_obj_t *aud_mic_lbl;
static lv_obj_t *aud_mute_lbl;
static lv_obj_t *aud_out_lbl;

/* Tab 3: Bluetooth (BLE only) + WS2812 LED */
static lv_obj_t *led_state_lbl;
static lv_obj_t *bt_state_lbl;
static lv_obj_t *bt_dev_btns[BT_UI_ROWS];
static lv_obj_t *bt_dev_lbls[BT_UI_ROWS];
static char g_bt_row_mac[BT_UI_ROWS][18];
static uint8_t g_bt_row_type[BT_UI_ROWS];

/* Secondary SSD1306 OLED */
static lv_obj_t *oled_line_lbls[OLED_MAX_LINES];

static const char *src_short_name(enum audio_source src)
{
	switch (src) {
	case AUDIO_SRC_MIC:
		return "MIC";
	case AUDIO_SRC_REC:
		return "REC";
	case AUDIO_SRC_SONG:
		return "SONG";
	case AUDIO_SRC_STREAM:
		return "STRM";
	default:
		return "UNK";
	}
}

static const char *led_mode_name(enum led_mode mode)
{
	switch (mode) {
	case LED_MODE_OFF:
		return "OFF";
	case LED_MODE_SOLID:
		return "SOLID";
	case LED_MODE_VU:
		return "VU";
	case LED_MODE_STATUS:
		return "STATUS";
	default:
		return "UNK";
	}
}

static void pointer_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	ARG_UNUSED(indev);
	data->point.x = CLAMP(g_touch_x, 0, (int32_t)TFT_WIDTH - 1);
	data->point.y = CLAMP(g_touch_y, 0, (int32_t)TFT_HEIGHT - 1);
	data->state = g_touch_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static lv_obj_t *make_btn(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
			  uint32_t bg_hex, const char *txt, lv_event_cb_t cb,
			  void *user_data, lv_obj_t **out_lbl)
{
	lv_obj_t *btn = lv_button_create(parent);
	lv_obj_t *lbl;

	lv_obj_set_pos(btn, x, y);
	lv_obj_set_size(btn, w, h);
	lv_obj_set_style_bg_color(btn, lv_color_hex(bg_hex), 0);
	lv_obj_set_style_border_color(btn, lv_color_hex(0x2B4C7E), 0);
	lv_obj_set_style_border_width(btn, 1, 0);
	lv_obj_set_style_radius(btn, 6, 0);
	lv_obj_set_style_pad_all(btn, 2, 0);
	if (cb != NULL) {
		lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
	}

	lbl = lv_label_create(btn);
	lv_label_set_text(lbl, txt);
	lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
	lv_obj_center(lbl);
	if (out_lbl != NULL) {
		*out_lbl = lbl;
	}
	return btn;
}

static lv_obj_t *make_label(lv_obj_t *parent, int32_t x, int32_t y,
			    uint32_t color_hex, const char *txt)
{
	lv_obj_t *lbl = lv_label_create(parent);

	lv_label_set_text(lbl, txt);
	lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(lbl, lv_color_hex(color_hex), 0);
	lv_obj_set_pos(lbl, x, y);
	return lbl;
}

static void select_tab(uint8_t idx)
{
	uint8_t i;

	if (idx >= TFT_TAB_COUNT) {
		return;
	}
	g_active_tab = idx;
	for (i = 0U; i < TFT_TAB_COUNT; i++) {
		if (i == idx) {
			lv_obj_set_hidden(tab_panels[i], false);
			lv_obj_set_style_bg_color(tab_btns[i], lv_color_hex(0x00A8C8), 0);
		} else {
			lv_obj_set_hidden(tab_panels[i], true);
			lv_obj_set_style_bg_color(tab_btns[i], lv_color_hex(0x1B3156), 0);
		}
	}
	app_mark_ui_dirty();
}

static void on_tab_click(lv_event_t *e)
{
	uintptr_t idx = (uintptr_t)lv_event_get_user_data(e);

	select_tab((uint8_t)idx);
}

/* Tab 0 handlers */
static void on_ping_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	(void)app_trigger_ping();
}

static void on_oled_rst_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	app_reset_oled();
}

/* Tab 1 (FFT / Recorder) handlers */
static void on_fft_rec_click(lv_event_t *e)
{
	struct audio_dsp_status st;

	ARG_UNUSED(e);
	audio_dsp_get_status(&st);
	audio_dsp_set_record(!st.recording);
}

static void on_fft_stop_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	audio_dsp_stop();
}

static void on_fft_play_rec_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	audio_dsp_set_source(AUDIO_SRC_REC);
	audio_dsp_play();
}

/* Tab 2 (Audio) handlers */
static void on_aud_play_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	audio_dsp_play();
}

static void on_aud_pause_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	audio_dsp_pause_toggle();
}

static void on_aud_stop_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	audio_dsp_stop();
}

static void on_aud_mute_click(lv_event_t *e)
{
	struct audio_dsp_status st;

	ARG_UNUSED(e);
	audio_dsp_get_status(&st);
	audio_dsp_set_mute(!st.muted);
}

static void on_aud_out_click(lv_event_t *e)
{
	struct audio_dsp_status st;

	ARG_UNUSED(e);
	audio_dsp_get_status(&st);
	audio_dsp_set_output((st.out == AUDIO_OUT_SPEAKER) ? AUDIO_OUT_OFF : AUDIO_OUT_SPEAKER);
}

static void on_aud_src_click(lv_event_t *e)
{
	enum audio_source src = (enum audio_source)(uintptr_t)lv_event_get_user_data(e);

	audio_dsp_set_source(src);
}

static void on_aud_vol_delta(lv_event_t *e)
{
	int delta = (int)(intptr_t)lv_event_get_user_data(e);
	struct audio_dsp_status st;
	int val;

	audio_dsp_get_status(&st);
	val = CLAMP((int)st.volume + delta, 0, 100);
	audio_dsp_set_volume((uint8_t)val);
}

static void on_aud_mic_delta(lv_event_t *e)
{
	int delta = (int)(intptr_t)lv_event_get_user_data(e);
	struct audio_dsp_status st;
	int val;

	audio_dsp_get_status(&st);
	val = CLAMP((int)st.mic_gain + delta, 0, 100);
	audio_dsp_set_mic_gain((uint8_t)val);
}

/* Tab 3 (LED + BLE) handlers */
static void on_led_mode_click(lv_event_t *e)
{
	enum led_mode mode = (enum led_mode)(uintptr_t)lv_event_get_user_data(e);

	led_ctrl_set_mode(mode);
}

static void on_led_bright_delta(lv_event_t *e)
{
	int delta = (int)(intptr_t)lv_event_get_user_data(e);
	struct led_ctrl_status st;
	int b;

	led_ctrl_get_status(&st);
	b = CLAMP((int)st.brightness + delta, 5, 100);
	led_ctrl_set_color(st.r, st.g, st.b, (uint8_t)b);
}

static void on_led_preset_click(lv_event_t *e)
{
	uint32_t rgb = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
	struct led_ctrl_status st;

	led_ctrl_get_status(&st);
	led_ctrl_set_color((uint8_t)((rgb >> 16) & 0xFFU),
			   (uint8_t)((rgb >> 8) & 0xFFU),
			   (uint8_t)(rgb & 0xFFU), st.brightness);
	led_ctrl_set_mode(LED_MODE_SOLID);
}

static void on_bt_scan_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	(void)bt_audio_start_scan();
}

static void on_bt_disc_click(lv_event_t *e)
{
	ARG_UNUSED(e);
	(void)bt_audio_disconnect();
}

static void on_bt_row_click(lv_event_t *e)
{
	size_t row = (size_t)(uintptr_t)lv_event_get_user_data(e);

	if (row < BT_UI_ROWS && g_bt_row_mac[row][0] != '\0') {
		(void)bt_audio_connect(g_bt_row_mac[row], g_bt_row_type[row]);
	}
}

static void build_sys_tab(lv_obj_t *p)
{
	lv_obj_t *msg_box;

	sys_link_lbl = make_label(p, 0, 0, 0xFFD166, "Link: checking...");
	sys_ip_lbl = make_label(p, 0, 20, 0xE0ECFF, "IP: pending");
	sys_lp_lbl = make_label(p, 0, 40, 0x7DD3FC, "LP hb:0 | 1 HP core");
	sys_cpu_lbl = make_label(p, 0, 60, 0x94A3B8, "CPU:0% FPS:0 FFT:0us");
	sys_mem_lbl = make_label(p, 0, 80, 0x94A3B8, "SRAM:0K PSRAM:0K");
	sys_ping_lbl = make_label(p, 0, 100, 0xFFD166, "Ping: waiting DHCP");
	sys_touch_lbl = make_label(p, 0, 120, 0xA8C0E0, "Touch: idle");

	msg_box = lv_obj_create(p);
	lv_obj_set_pos(msg_box, 0, 144);
	lv_obj_set_size(msg_box, 214, 58);
	lv_obj_set_style_bg_color(msg_box, lv_color_hex(0x0B1528), 0);
	lv_obj_set_style_border_color(msg_box, lv_color_hex(0x3B82F6), 0);
	lv_obj_set_style_border_width(msg_box, 1, 0);
	lv_obj_set_style_radius(msg_box, 6, 0);
	lv_obj_set_style_pad_all(msg_box, 5, 0);
	lv_obj_set_scrollable(msg_box, false);

	sys_msg_lbl = make_label(msg_box, 0, 0, 0xFFFFFF, "Web Console Ready");
	lv_obj_set_width(sys_msg_lbl, 202);
	lv_label_set_long_mode(sys_msg_lbl, LV_LABEL_LONG_WRAP);

	(void)make_btn(p, 0, 208, 102, 32, 0x1D4ED8, "Ping GW", on_ping_click, NULL, NULL);
	(void)make_btn(p, 110, 208, 104, 32, 0x334155, "Reset OLED", on_oled_rst_click, NULL, NULL);
}

static void build_fft_tab(lv_obj_t *p)
{
	lv_obj_t *box;
	size_t i;

	fft_peak_lbl = make_label(p, 0, 0, 0x00E5FF, "Peak: 0 Hz  -60.0 dBFS");
	fft_info_lbl = make_label(p, 0, 18, 0x94A3B8, "Rec: 0.0 s  FFT: 0 us");

	box = lv_obj_create(p);
	lv_obj_set_pos(box, 0, 38);
	lv_obj_set_size(box, 214, 158);
	lv_obj_set_style_bg_color(box, lv_color_hex(0x070E1A), 0);
	lv_obj_set_style_border_color(box, lv_color_hex(0x2B4C7E), 0);
	lv_obj_set_style_border_width(box, 1, 0);
	lv_obj_set_style_radius(box, 6, 0);
	lv_obj_set_style_pad_all(box, 0, 0);
	lv_obj_set_scrollable(box, false);

	for (i = 0U; i < FFT_NUM_BINS; i++) {
		lv_obj_t *bar = lv_obj_create(box);

		lv_obj_set_pos(bar, 10 + (int32_t)(i * 6U), 146);
		lv_obj_set_size(bar, 5, 4);
		lv_obj_set_style_bg_color(bar, lv_color_hex(0x00E5FF), 0);
		lv_obj_set_style_border_width(bar, 0, 0);
		lv_obj_set_style_radius(bar, 1, 0);
		lv_obj_set_scrollable(bar, false);
		fft_bars[i] = bar;
	}

	(void)make_btn(p, 0, 204, 68, 36, 0xB91C1C, "REC", on_fft_rec_click, NULL, &fft_rec_btn_lbl);
	(void)make_btn(p, 73, 204, 68, 36, 0x334155, "STOP", on_fft_stop_click, NULL, NULL);
	(void)make_btn(p, 146, 204, 68, 36, 0x0F766E, "PLAY", on_fft_play_rec_click, NULL, NULL);
}

static void build_aud_tab(lv_obj_t *p)
{
	aud_state_lbl = make_label(p, 0, 0, 0x00E5FF, "Audio: IDLE  Out: SPK");
	aud_src_lbl = make_label(p, 0, 18, 0xA8C0E0, "Src: MIC");

	(void)make_btn(p, 0, 40, 68, 32, 0x0F766E, "PLAY", on_aud_play_click, NULL, NULL);
	(void)make_btn(p, 73, 40, 68, 32, 0xB45309, "PAUSE", on_aud_pause_click, NULL, NULL);
	(void)make_btn(p, 146, 40, 68, 32, 0x334155, "STOP", on_aud_stop_click, NULL, NULL);

	(void)make_btn(p, 0, 78, 104, 30, 0x1E3A8A, "MUTE: OFF", on_aud_mute_click, NULL, &aud_mute_lbl);
	(void)make_btn(p, 110, 78, 104, 30, 0x1B3156, "OUT: SPK", on_aud_out_click, NULL, &aud_out_lbl);

	(void)make_btn(p, 0, 114, 50, 30, 0x1B3156, "MIC", on_aud_src_click,
		       (void *)(uintptr_t)AUDIO_SRC_MIC, NULL);
	(void)make_btn(p, 54, 114, 50, 30, 0x1B3156, "REC", on_aud_src_click,
		       (void *)(uintptr_t)AUDIO_SRC_REC, NULL);
	(void)make_btn(p, 108, 114, 52, 30, 0x1B3156, "SONG", on_aud_src_click,
		       (void *)(uintptr_t)AUDIO_SRC_SONG, NULL);
	(void)make_btn(p, 164, 114, 50, 30, 0x1B3156, "STRM", on_aud_src_click,
		       (void *)(uintptr_t)AUDIO_SRC_STREAM, NULL);

	aud_vol_lbl = make_label(p, 0, 158, 0xE0ECFF, "Vol: 70%");
	(void)make_btn(p, 110, 152, 48, 30, 0x334155, "V-", on_aud_vol_delta,
		       (void *)(intptr_t)-10, NULL);
	(void)make_btn(p, 164, 152, 50, 30, 0x1D4ED8, "V+", on_aud_vol_delta,
		       (void *)(intptr_t)10, NULL);

	aud_mic_lbl = make_label(p, 0, 198, 0xE0ECFF, "Mic: 60%");
	(void)make_btn(p, 110, 192, 48, 30, 0x334155, "G-", on_aud_mic_delta,
		       (void *)(intptr_t)-10, NULL);
	(void)make_btn(p, 164, 192, 50, 30, 0x1D4ED8, "G+", on_aud_mic_delta,
		       (void *)(intptr_t)10, NULL);
}

static void build_bt_led_tab(lv_obj_t *p)
{
	size_t i;

	led_state_lbl = make_label(p, 0, 0, 0x00E5FF, "WS2812: STATUS 25%");
	(void)make_btn(p, 0, 20, 50, 26, 0x334155, "OFF", on_led_mode_click,
		       (void *)(uintptr_t)LED_MODE_OFF, NULL);
	(void)make_btn(p, 54, 20, 50, 26, 0x1B3156, "SOL", on_led_mode_click,
		       (void *)(uintptr_t)LED_MODE_SOLID, NULL);
	(void)make_btn(p, 108, 20, 50, 26, 0x1B3156, "VU", on_led_mode_click,
		       (void *)(uintptr_t)LED_MODE_VU, NULL);
	(void)make_btn(p, 162, 20, 52, 26, 0x1B3156, "STS", on_led_mode_click,
		       (void *)(uintptr_t)LED_MODE_STATUS, NULL);

	(void)make_btn(p, 0, 50, 40, 24, 0x334155, "B-", on_led_bright_delta,
		       (void *)(intptr_t)-15, NULL);
	(void)make_btn(p, 44, 50, 40, 24, 0x1D4ED8, "B+", on_led_bright_delta,
		       (void *)(intptr_t)15, NULL);
	(void)make_btn(p, 90, 50, 40, 24, 0x0096AA, "CYN", on_led_preset_click,
		       (void *)(uintptr_t)0x00E5FFU, NULL);
	(void)make_btn(p, 134, 50, 38, 24, 0x15803D, "GRN", on_led_preset_click,
		       (void *)(uintptr_t)0x00E676U, NULL);
	(void)make_btn(p, 176, 50, 38, 24, 0xB45309, "AMB", on_led_preset_click,
		       (void *)(uintptr_t)0xFF8C00U, NULL);

	(void)make_label(p, 0, 82, 0xFBBF24, "BLE only (Classic/A2DP N/A)");
	bt_state_lbl = make_label(p, 0, 100, 0xE0ECFF, "BT: Idle");

	(void)make_btn(p, 0, 120, 104, 28, 0x1D4ED8, "SCAN BLE", on_bt_scan_click, NULL, NULL);
	(void)make_btn(p, 110, 120, 104, 28, 0x7F1D1D, "DISCONN", on_bt_disc_click, NULL, NULL);

	for (i = 0U; i < BT_UI_ROWS; i++) {
		bt_dev_btns[i] = make_btn(p, 0, 154 + (int32_t)(i * 29U), 214, 26,
					  0x1B3156, "--", on_bt_row_click,
					  (void *)(uintptr_t)i, &bt_dev_lbls[i]);
	}
}

static void build_tft_ui(lv_display_t *tft_disp)
{
	static const char *const tab_titles[TFT_TAB_COUNT] = { "SYS", "FFT", "AUD", "BT" };
	lv_obj_t *scr;
	lv_indev_t *indev;
	size_t i;

	lv_display_set_default(tft_disp);
	scr = lv_screen_active();
	lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B1528), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(scr, false);

	hdr_status_lbl = make_label(scr, 8, 4, 0x00E5FF, "ESP32-S31 Audio+Net");

	for (i = 0U; i < TFT_TAB_COUNT; i++) {
		tab_btns[i] = make_btn(scr, 4 + (int32_t)(i * 59U), 24, 55, 28,
				       0x1B3156, tab_titles[i], on_tab_click,
				       (void *)(uintptr_t)i, NULL);

		tab_panels[i] = lv_obj_create(scr);
		lv_obj_set_pos(tab_panels[i], 4, 56);
		lv_obj_set_size(tab_panels[i], 232, 260);
		lv_obj_set_style_bg_color(tab_panels[i], lv_color_hex(0x132440), 0);
		lv_obj_set_style_border_color(tab_panels[i], lv_color_hex(0x2B4C7E), 0);
		lv_obj_set_style_border_width(tab_panels[i], 2, 0);
		lv_obj_set_style_radius(tab_panels[i], 8, 0);
		lv_obj_set_style_pad_all(tab_panels[i], 7, 0);
		lv_obj_set_scrollable(tab_panels[i], false);
	}

	build_sys_tab(tab_panels[0]);
	build_fft_tab(tab_panels[1]);
	build_aud_tab(tab_panels[2]);
	build_bt_led_tab(tab_panels[3]);
	select_tab(0U);

	touch_dot = lv_obj_create(lv_layer_top());
	lv_obj_set_size(touch_dot, 8, 8);
	lv_obj_set_style_radius(touch_dot, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(touch_dot, lv_color_hex(0xFF3B30), 0);
	lv_obj_set_style_border_width(touch_dot, 0, 0);
	lv_obj_set_clickable(touch_dot, false);
	lv_obj_set_hidden(touch_dot, true);

	indev = lv_indev_create();
	if (indev != NULL) {
		lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(indev, pointer_read_cb);
	}
}

static void build_oled_ui(lv_display_t *oled_disp)
{
	lv_obj_t *scr;
	size_t i;

	lv_display_set_default(oled_disp);
	scr = lv_screen_active();
	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

	for (i = 0U; i < OLED_MAX_LINES; i++) {
		oled_line_lbls[i] = lv_label_create(scr);
		lv_label_set_text(oled_line_lbls[i], "");
		lv_obj_set_style_text_font(oled_line_lbls[i], &lv_font_unscii_8, 0);
		lv_obj_set_style_text_color(oled_line_lbls[i], lv_color_white(), 0);
		lv_obj_align(oled_line_lbls[i], LV_ALIGN_TOP_LEFT, 0, (int32_t)(i * 11U));
	}

	lv_label_set_text(oled_line_lbls[0], "ESP32-S31 Audio");
	lv_label_set_text(oled_line_lbls[1], "IP: pending");
	lv_label_set_text(oled_line_lbls[2], "ETH: waiting...");
}

void tft_ui_init(lv_display_t *tft_disp, lv_display_t *oled_disp)
{
	g_tft_disp = tft_disp;
	g_oled_disp = oled_disp;

	if (tft_disp != NULL) {
		build_tft_ui(tft_disp);
	}
	if (oled_disp != NULL) {
		build_oled_ui(oled_disp);
	}
	if (tft_disp != NULL) {
		lv_display_set_default(tft_disp);
	}
}

void tft_ui_set_touch_sample(int32_t x, int32_t y, bool pressed)
{
	g_touch_x = x;
	g_touch_y = y;
	g_touch_pressed = pressed;
}

/**
 * @brief Set a label text only when it differs from the current one.
 *
 * @param lbl LVGL label object.
 * @param txt New text.
 */
static void label_set_if_changed(lv_obj_t *lbl, const char *txt)
{
	if (strcmp(lv_label_get_text(lbl), txt) != 0) {
		lv_label_set_text(lbl, txt);
	}
}

static void refresh_tft(const struct app_status_snapshot *s)
{
	char buf[96];
	size_t i;
	static int32_t prev_dot_x = -1;
	static int32_t prev_dot_y = -1;
	static bool prev_dot_shown;
	static int8_t prev_link = -1;
	static int8_t prev_ping = -1;
	static int32_t prev_bh[FFT_NUM_BINS];
	static uint32_t prev_col[FFT_NUM_BINS];

	snprintf(buf, sizeof(buf), "S31 | C:%u.%u%% %uFPS",
		 s->cpu0_load_pct / 10U, s->cpu0_load_pct % 10U, s->fps);
	label_set_if_changed(hdr_status_lbl, buf);

	if (s->touch_pressed) {
		int32_t dx = CLAMP(s->touch_x - 4, 0, (int32_t)TFT_WIDTH - 8);
		int32_t dy = CLAMP(s->touch_y - 4, 0, (int32_t)TFT_HEIGHT - 8);

		if (dx != prev_dot_x || dy != prev_dot_y) {
			lv_obj_set_pos(touch_dot, dx, dy);
			prev_dot_x = dx;
			prev_dot_y = dy;
		}
		if (!prev_dot_shown) {
			lv_obj_set_hidden(touch_dot, false);
			prev_dot_shown = true;
		}
	} else if (prev_dot_shown) {
		lv_obj_set_hidden(touch_dot, true);
		prev_dot_shown = false;
	}

	if (g_active_tab == 0U) {
		if (s->link_up) {
			if (prev_link != 1) {
				lv_obj_set_style_text_color(sys_link_lbl, lv_color_hex(0x4ADE80), 0);
				prev_link = 1;
			}
			snprintf(buf, sizeof(buf), "Link: UP %s", s->speed_str);
		} else {
			if (prev_link != 0) {
				lv_obj_set_style_text_color(sys_link_lbl, lv_color_hex(0xF87171), 0);
				prev_link = 0;
			}
			snprintf(buf, sizeof(buf), "Link: DOWN");
		}
		label_set_if_changed(sys_link_lbl, buf);

		snprintf(buf, sizeof(buf), "IP: %s", s->ip_str[0] ? s->ip_str : "pending");
		label_set_if_changed(sys_ip_lbl, buf);

		snprintf(buf, sizeof(buf), "LP:%u %s | %s", s->lp_heartbeats,
			 s->lp_wdt_alert ? "WDT!" : "OK",
			 s->smp_supported ? "SMP" : "1xHP");
		label_set_if_changed(sys_lp_lbl, buf);

		snprintf(buf, sizeof(buf), "CPU:%u.%u%% FPS:%u FFT:%uus",
			 s->cpu0_load_pct / 10U, s->cpu0_load_pct % 10U,
			 s->fps, s->fft_us);
		label_set_if_changed(sys_cpu_lbl, buf);

		snprintf(buf, sizeof(buf), "RAM:%u/%uK PS:%u/%uK",
			 s->sram_used_bytes / 1024U, s->sram_total_bytes / 1024U,
			 s->psram_used_bytes / 1024U, s->psram_total_bytes / 1024U);
		label_set_if_changed(sys_mem_lbl, buf);

		if (s->ping_ok > 0U || s->ping_fail > 0U) {
			if (prev_ping != 1) {
				lv_obj_set_style_text_color(sys_ping_lbl, lv_color_hex(0x4ADE80), 0);
				prev_ping = 1;
			}
			snprintf(buf, sizeof(buf), "GW:%lldms ok:%u err:%u",
				 (long long)s->last_rtt_ms, s->ping_ok, s->ping_fail);
		} else {
			if (prev_ping != 0) {
				lv_obj_set_style_text_color(sys_ping_lbl, lv_color_hex(0xFFD166), 0);
				prev_ping = 0;
			}
			snprintf(buf, sizeof(buf), "Ping: waiting DHCP");
		}
		label_set_if_changed(sys_ping_lbl, buf);

		snprintf(buf, sizeof(buf), "Touch:%s (%ld,%ld) B:%u",
			 s->touch_pressed ? "DN" : "UP",
			 (long)s->touch_x, (long)s->touch_y, s->boot_btn_count);
		label_set_if_changed(sys_touch_lbl, buf);
		label_set_if_changed(sys_msg_lbl, s->tft_msg[0] ? s->tft_msg : "(cleared)");
	} else if (g_active_tab == 1U) {
		int16_t abs_db = (s->fft_db < 0) ? -s->fft_db : s->fft_db;

		snprintf(buf, sizeof(buf), "Peak:%uHz %s%d.%ddB",
			 s->fft_peak_hz, (s->fft_db < 0) ? "-" : "",
			 abs_db / 10, abs_db % 10);
		label_set_if_changed(fft_peak_lbl, buf);

		snprintf(buf, sizeof(buf), "Rec:%u.%us  FFT:%uus",
			 s->rec_samples / AUDIO_SAMPLE_RATE_HZ,
			 ((s->rec_samples % AUDIO_SAMPLE_RATE_HZ) * 10U) / AUDIO_SAMPLE_RATE_HZ,
			 s->fft_us);
		label_set_if_changed(fft_info_lbl, buf);
		label_set_if_changed(fft_rec_btn_lbl, s->audio_recording ? "REC*" : "REC");

		for (i = 0U; i < FFT_NUM_BINS; i++) {
			int32_t mag = CLAMP((int32_t)s->fft_bins[i], 0, 100);
			int32_t bh = MAX(3, (mag * 138) / 100);
			uint32_t col = (mag > 75) ? 0xF87171 : ((mag > 45) ? 0xFFD166 : 0x00E5FF);

			if (bh != prev_bh[i]) {
				lv_obj_set_pos(fft_bars[i], 10 + (int32_t)(i * 6U), 148 - bh);
				lv_obj_set_height(fft_bars[i], bh);
				prev_bh[i] = bh;
			}
			if (col != prev_col[i]) {
				lv_obj_set_style_bg_color(fft_bars[i], lv_color_hex(col), 0);
				prev_col[i] = col;
			}
		}
	} else if (g_active_tab == 2U) {
		snprintf(buf, sizeof(buf), "Audio:%s%s  Err:%u/%u",
			 !s->audio_ready ? "NO_HW" :
			 (s->audio_paused ? "PAUSED" : (s->audio_playing ? "PLAY" : "STOP")),
			 s->audio_recording ? "+REC" : "",
			 s->audio_rx_err, s->audio_tx_err);
		label_set_if_changed(aud_state_lbl, buf);

		snprintf(buf, sizeof(buf), "Src:%s  Song:%s",
			 src_short_name(s->audio_src),
			 s->song_name[0] ? s->song_name : "-");
		label_set_if_changed(aud_src_lbl, buf);

		snprintf(buf, sizeof(buf), "Vol: %u%%", s->audio_volume);
		label_set_if_changed(aud_vol_lbl, buf);

		snprintf(buf, sizeof(buf), "Mic: %u%%", s->audio_mic_gain);
		label_set_if_changed(aud_mic_lbl, buf);

		label_set_if_changed(aud_mute_lbl, s->audio_muted ? "MUTE: ON" : "MUTE: OFF");
		label_set_if_changed(aud_out_lbl,
				  (s->audio_out == AUDIO_OUT_OFF) ? "OUT: OFF" : "OUT: SPK");
	} else {
		snprintf(buf, sizeof(buf), "WS2812:%s  B:%u%%",
			 led_mode_name(s->led_mode), s->led_brightness);
		label_set_if_changed(led_state_lbl, buf);

		if (s->bt_connected) {
			snprintf(buf, sizeof(buf), "BLE: %s",
				 s->bt_conn_name[0] ? s->bt_conn_name : s->bt_conn_mac);
		} else if (s->bt_scanning) {
			snprintf(buf, sizeof(buf), "BLE: Scanning (%u)...",
				 (unsigned int)s->bt_dev_count);
		} else if (s->bt_ready) {
			snprintf(buf, sizeof(buf), "BLE: Idle (%u found)",
				 (unsigned int)s->bt_dev_count);
		} else {
			snprintf(buf, sizeof(buf), "BLE: Unavailable");
		}
		label_set_if_changed(bt_state_lbl, buf);

		for (i = 0U; i < BT_UI_ROWS; i++) {
			if (i < s->bt_dev_count) {
				const char *nm = s->bt_devs[i].name[0] ?
						 s->bt_devs[i].name : s->bt_devs[i].mac;

				strncpy(g_bt_row_mac[i], s->bt_devs[i].mac, sizeof(g_bt_row_mac[i]) - 1U);
				g_bt_row_mac[i][sizeof(g_bt_row_mac[i]) - 1U] = '\0';
				g_bt_row_type[i] = s->bt_devs[i].addr_type;
				snprintf(buf, sizeof(buf), "%.18s (%d)", nm, s->bt_devs[i].rssi);
				label_set_if_changed(bt_dev_lbls[i], buf);
				lv_obj_set_hidden(bt_dev_btns[i], false);
			} else {
				g_bt_row_mac[i][0] = '\0';
				lv_obj_set_hidden(bt_dev_btns[i], true);
			}
		}
	}
}

static void refresh_oled(const struct app_status_snapshot *s)
{
	char line[OLED_LINE_MAX_LEN];
	int16_t abs_db = (s->fft_db < 0) ? -s->fft_db : s->fft_db;
	size_t i;

	if (s->oled_custom_mode) {
		for (i = 0U; i < OLED_MAX_LINES; i++) {
			label_set_if_changed(oled_line_lbls[i], s->oled_lines[i]);
		}
		return;
	}

	snprintf(line, sizeof(line), "%s",
		 (s->ip_str[0] != '\0' && s->ip_str[0] != '0') ? s->ip_str : "IP: pending");
	label_set_if_changed(oled_line_lbls[0], line);

	snprintf(line, sizeof(line), "%s%uHz -%d.%ddB",
		 s->audio_recording ? "REC " : "PK:",
		 s->fft_peak_hz, abs_db / 10, abs_db % 10);
	label_set_if_changed(oled_line_lbls[1], line);

	snprintf(line, sizeof(line), "LP:%u C:%u%% %s",
		 s->lp_heartbeats, s->cpu0_load_pct / 10U,
		 s->bt_connected ? "BT" : (s->link_up ? "UP" : "DN"));
	label_set_if_changed(oled_line_lbls[2], line);
}

void tft_ui_refresh(const struct app_status_snapshot *snap)
{
	if (snap == NULL) {
		return;
	}
	if (g_tft_disp != NULL) {
		refresh_tft(snap);
	}
	if (g_oled_disp != NULL) {
		refresh_oled(snap);
	}
}
