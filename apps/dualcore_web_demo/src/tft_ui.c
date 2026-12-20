/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "tft_ui.h"

#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include "audio_dsp.h"
#include "bt_audio.h"
#include "led_ctrl.h"
#include "ui_theme.h"

#define TFT_TAB_COUNT 4U
#define BT_UI_ROWS    3U
#define OLED_REFRESH_MS 150

/* FFT plot geometry (pixels, relative to the plot box content area) */
#define FFT_PLOT_X0    26
#define FFT_PLOT_TOP   8
#define FFT_PLOT_BOT   136
#define FFT_PLOT_H     (FFT_PLOT_BOT - FFT_PLOT_TOP)
#define FFT_BAR_PITCH  5
#define FFT_BAR_W      4
#define FFT_PLOT_W     (FFT_NUM_BINS * FFT_BAR_PITCH)
#define FFT_BOX_W      212
#define FFT_XLBL_Y     142
#define FFT_XLBL_W     24
/* Bars are invalidated in groups to stay well below LVGL's invalid-area limit */
#define FFT_BAR_GROUP  4U

static lv_display_t *g_tft_disp;
static lv_display_t *g_oled_disp;
static uint8_t g_active_tab;

static int32_t g_touch_x;
static int32_t g_touch_y;
static bool g_touch_pressed;
/* Keeps the X/Y/pressed triple consistent between the input thread and LVGL. */
static struct k_spinlock g_touch_lock;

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
static lv_obj_t *fft_bars; /* one object draws all bars */
static int32_t fft_bar_h[FFT_NUM_BINS];
static uint32_t fft_bar_col[FFT_NUM_BINS];
static lv_obj_t *fft_rec_btn_lbl;

/* Tab 2: Audio Controls */
static lv_obj_t *aud_state_lbl;
static lv_obj_t *aud_src_lbl;
static lv_obj_t *aud_vol_lbl;
static lv_obj_t *aud_mic_lbl;
static lv_obj_t *aud_mute_lbl;
static lv_obj_t *aud_out_lbl;
static lv_obj_t *aud_out_btn;
static lv_obj_t *aud_src_btns[4];

/* Tab 3: Bluetooth (BLE only) + WS2812 LED */
static lv_obj_t *led_state_lbl;
static lv_obj_t *led_mode_btns[4];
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
	k_spinlock_key_t key;

	ARG_UNUSED(indev);
	key = k_spin_lock(&g_touch_lock);
	data->point.x = CLAMP(g_touch_x, 0, (int32_t)TFT_WIDTH - 1);
	data->point.y = CLAMP(g_touch_y, 0, (int32_t)TFT_HEIGHT - 1);
	data->state = g_touch_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	k_spin_unlock(&g_touch_lock, key);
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
	lv_obj_set_style_border_color(btn, lv_color_hex(UI_COL_BORDER), 0);
	lv_obj_set_style_border_width(btn, 1, 0);
	lv_obj_set_style_radius(btn, 6, 0);
	lv_obj_set_style_pad_all(btn, 2, 0);
	if (cb != NULL) {
		lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
	}

	lbl = lv_label_create(btn);
	lv_label_set_text(lbl, txt);
	lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(lbl, lv_color_hex(UI_COL_TEXT), 0);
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
			lv_obj_set_style_bg_color(tab_btns[i], lv_color_hex(UI_COL_ACTIVE), 0);
		} else {
			lv_obj_set_hidden(tab_panels[i], true);
			lv_obj_set_style_bg_color(tab_btns[i], lv_color_hex(UI_COL_BTN), 0);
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

	sys_link_lbl = make_label(p, 0, 0, UI_COL_WARN, "Link: checking...");
	sys_ip_lbl = make_label(p, 0, 20, UI_COL_TEXT, "IP: pending");
	sys_lp_lbl = make_label(p, 0, 40, UI_COL_ACCENT, "LP hb:0 | 1 HP core");
	sys_cpu_lbl = make_label(p, 0, 60, UI_COL_MUTED, "CPU:0% FPS:0 FFT:0us");
	sys_mem_lbl = make_label(p, 0, 80, UI_COL_MUTED, "SRAM:0K PSRAM:0K");
	sys_ping_lbl = make_label(p, 0, 100, UI_COL_WARN, "Ping: waiting DHCP");
	sys_touch_lbl = make_label(p, 0, 120, UI_COL_TEXT, "Touch: idle");

	msg_box = lv_obj_create(p);
	lv_obj_set_pos(msg_box, 0, 144);
	lv_obj_set_size(msg_box, 214, 58);
	lv_obj_set_style_bg_color(msg_box, lv_color_hex(UI_COL_BG), 0);
	lv_obj_set_style_border_color(msg_box, lv_color_hex(UI_COL_BORDER), 0);
	lv_obj_set_style_border_width(msg_box, 1, 0);
	lv_obj_set_style_radius(msg_box, 6, 0);
	lv_obj_set_style_pad_all(msg_box, 5, 0);
	lv_obj_set_scrollable(msg_box, false);

	sys_msg_lbl = make_label(msg_box, 0, 0, UI_COL_TEXT, "Web Console Ready");
	lv_obj_set_width(sys_msg_lbl, 202);
	lv_label_set_long_mode(sys_msg_lbl, LV_LABEL_LONG_WRAP);

	(void)make_btn(p, 0, 208, 102, 32, UI_COL_BTN_PRI, "Ping GW", on_ping_click, NULL, NULL);
	(void)make_btn(p, 110, 208, 104, 32, UI_COL_BTN, "Reset OLED", on_oled_rst_click, NULL, NULL);
}

/**
 * @brief Create a small muted axis label of fixed width.
 * @param parent Parent object.
 * @param x Left coordinate inside the parent.
 * @param y Top coordinate inside the parent.
 * @param w Label width in pixels.
 * @param align Text alignment (LV_TEXT_ALIGN_*).
 * @param txt Label text.
 */
static void make_axis_label(lv_obj_t *parent, int32_t x, int32_t y, int32_t w,
			    lv_text_align_t align, const char *txt)
{
	lv_obj_t *lbl = lv_label_create(parent);

	lv_label_set_text(lbl, txt);
	lv_obj_set_style_text_font(lbl, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl, lv_color_hex(UI_COL_MUTED), 0);
	lv_obj_set_style_text_align(lbl, align, 0);
	lv_obj_set_width(lbl, w);
	lv_obj_set_pos(lbl, x, y);
}

/**
 * @brief Create a static 1-pixel-wide/high filled rectangle in the border color.
 * @param parent Parent object.
 * @param x Left coordinate.
 * @param y Top coordinate.
 * @param w Width in pixels.
 * @param h Height in pixels.
 */
static void make_axis_line(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *ln = lv_obj_create(parent);

	lv_obj_set_clickable(ln, false);
	lv_obj_set_scrollable(ln, false);
	lv_obj_set_pos(ln, x, y);
	lv_obj_set_size(ln, w, h);
	lv_obj_set_style_bg_color(ln, lv_color_hex(UI_COL_BORDER), 0);
	lv_obj_set_style_bg_opa(ln, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(ln, 0, 0);
	lv_obj_set_style_radius(ln, 0, 0);
	lv_obj_set_style_pad_all(ln, 0, 0);
}

/**
 * @brief Draw the static FFT axes (dB gridlines, frequency ticks and labels).
 * @param box Plot box that receives the axis objects.
 */
static void build_fft_axes(lv_obj_t *box)
{
	static const char *const y_lbl[4] = { "0dB", "-24", "-48", "-72" };
	/* Log axis: x = X0 + 160 * ln(f / 80) / ln(200) for f = 100, 500, 2k, 8k Hz */
	static const int32_t x_tick[4] = { 33, 81, 123, 165 };
	static const char *const x_lbl[4] = { "100", "500", "2k", "8k" };
	size_t i;

	for (i = 0U; i < 4U; i++) {
		int32_t y = FFT_PLOT_TOP + (int32_t)((i * FFT_PLOT_H + 1U) / 3U);

		make_axis_line(box, FFT_PLOT_X0, y, FFT_PLOT_W, 1);
		make_axis_label(box, 1, y - 6, FFT_PLOT_X0 - 4, LV_TEXT_ALIGN_RIGHT, y_lbl[i]);
	}

	for (i = 0U; i < 4U; i++) {
		int32_t x = x_tick[i];
		int32_t lx = CLAMP(x - FFT_XLBL_W / 2, 0, FFT_BOX_W - FFT_XLBL_W);

		make_axis_line(box, x, FFT_PLOT_BOT + 1, 1, 4);
		make_axis_label(box, lx, FFT_XLBL_Y, FFT_XLBL_W, LV_TEXT_ALIGN_CENTER, x_lbl[i]);
	}
}

/**
 * @brief Draw callback of the FFT bar layer.
 *
 * @param e LVGL draw event.
 */
static void on_fft_bars_draw(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_draw_rect_dsc_t dsc;
	lv_area_t obj_area;
	size_t i;

	lv_obj_get_coords(lv_event_get_target_obj(e), &obj_area);
	lv_draw_rect_dsc_init(&dsc);
	dsc.radius = 1;

	for (i = 0U; i < FFT_NUM_BINS; i++) {
		lv_area_t a;

		a.x1 = obj_area.x1 + (int32_t)(i * FFT_BAR_PITCH);
		a.x2 = a.x1 + FFT_BAR_W - 1;
		a.y2 = obj_area.y1 + FFT_PLOT_H - 1;
		a.y1 = a.y2 - fft_bar_h[i] + 1;
		dsc.bg_color = lv_color_hex(fft_bar_col[i]);
		lv_draw_rect(layer, &dsc, &a);
	}
}

/**
 * @brief Update the FFT bars, redrawing only the strips that changed.
 *
 * @param bins Magnitudes (0..100), FFT_NUM_BINS entries.
 */
static void refresh_fft_bars(const uint8_t *bins)
{
	lv_area_t obj_area;
	lv_area_t dirty = { 0 };
	bool any = false;
	size_t i;

	lv_obj_get_coords(fft_bars, &obj_area);

	for (i = 0U; i < FFT_NUM_BINS; i++) {
		int32_t mag = CLAMP((int32_t)bins[i], 0, 100);
		int32_t bh = MAX(2, (mag * FFT_PLOT_H) / 100);
		uint32_t col = (mag > 75) ? UI_COL_BAD : ((mag > 45) ? UI_COL_WARN : UI_COL_ACCENT);

		if (bh != fft_bar_h[i] || col != fft_bar_col[i]) {
			/* Same color: only the strip between old and new top (plus the
			 * rounded corner) changes. New color: the whole bar.
			 */
			int32_t tall = MAX(bh, fft_bar_h[i]);
			int32_t keep = (col == fft_bar_col[i]) ? MIN(bh, fft_bar_h[i]) - 1 : 0;
			lv_area_t a = {
				.x1 = obj_area.x1 + (int32_t)(i * FFT_BAR_PITCH),
				.x2 = obj_area.x1 + (int32_t)(i * FFT_BAR_PITCH) + FFT_BAR_W - 1,
				.y1 = obj_area.y1 + FFT_PLOT_H - tall,
				.y2 = obj_area.y1 + FFT_PLOT_H - 1 - MAX(keep, 0),
			};

			if (!any) {
				dirty = a;
				any = true;
			} else {
				dirty.x2 = a.x2;
				dirty.y1 = MIN(dirty.y1, a.y1);
				dirty.y2 = MAX(dirty.y2, a.y2);
			}
			fft_bar_h[i] = bh;
			fft_bar_col[i] = col;
		}
		if ((i % FFT_BAR_GROUP) == FFT_BAR_GROUP - 1U && any) {
			lv_obj_invalidate_area(fft_bars, &dirty);
			any = false;
		}
	}
}

static void build_fft_tab(lv_obj_t *p)
{
	lv_obj_t *box;
	size_t i;

	fft_peak_lbl = make_label(p, 0, 0, UI_COL_ACCENT, "Peak: 0 Hz  -60.0 dBFS");
	fft_info_lbl = make_label(p, 0, 18, UI_COL_MUTED, "Rec: 0.0 s  FFT: 0 us");

	box = lv_obj_create(p);
	lv_obj_set_pos(box, 0, 38);
	lv_obj_set_size(box, 214, 158);
	lv_obj_set_style_bg_color(box, lv_color_hex(UI_COL_INSET), 0);
	lv_obj_set_style_border_color(box, lv_color_hex(UI_COL_BORDER), 0);
	lv_obj_set_style_border_width(box, 1, 0);
	lv_obj_set_style_radius(box, 6, 0);
	lv_obj_set_style_pad_all(box, 0, 0);
	lv_obj_set_scrollable(box, false);

	build_fft_axes(box);

	for (i = 0U; i < FFT_NUM_BINS; i++) {
		fft_bar_h[i] = 2;
		fft_bar_col[i] = UI_COL_ACCENT;
	}
	fft_bars = lv_obj_create(box);
	lv_obj_remove_style_all(fft_bars);
	lv_obj_set_pos(fft_bars, FFT_PLOT_X0, FFT_PLOT_TOP);
	lv_obj_set_size(fft_bars, FFT_PLOT_W, FFT_PLOT_H);
	lv_obj_set_clickable(fft_bars, false);
	lv_obj_set_scrollable(fft_bars, false);
	lv_obj_add_event_cb(fft_bars, on_fft_bars_draw, LV_EVENT_DRAW_MAIN, NULL);

	(void)make_btn(p, 0, 204, 68, 36, UI_COL_BTN_DNG, "REC", on_fft_rec_click, NULL, &fft_rec_btn_lbl);
	(void)make_btn(p, 73, 204, 68, 36, UI_COL_BTN, "STOP", on_fft_stop_click, NULL, NULL);
	(void)make_btn(p, 146, 204, 68, 36, UI_COL_BTN_GO, "PLAY", on_fft_play_rec_click, NULL, NULL);
}

static void build_aud_tab(lv_obj_t *p)
{
	aud_state_lbl = make_label(p, 0, 0, UI_COL_ACCENT, "Audio: IDLE  Out: SPK");
	aud_src_lbl = make_label(p, 0, 18, UI_COL_TEXT, "Src: MIC");

	(void)make_btn(p, 0, 40, 68, 32, UI_COL_BTN_GO, "PLAY", on_aud_play_click, NULL, NULL);
	(void)make_btn(p, 73, 40, 68, 32, UI_COL_BTN_HOLD, "PAUSE", on_aud_pause_click, NULL, NULL);
	(void)make_btn(p, 146, 40, 68, 32, UI_COL_BTN, "STOP", on_aud_stop_click, NULL, NULL);

	(void)make_btn(p, 0, 78, 104, 30, UI_COL_BTN, "MUTE: OFF", on_aud_mute_click, NULL, &aud_mute_lbl);
	aud_out_btn = make_btn(p, 110, 78, 104, 30, UI_COL_BTN, "OUT: SPK", on_aud_out_click, NULL, &aud_out_lbl);

	aud_src_btns[AUDIO_SRC_MIC] = make_btn(p, 0, 114, 50, 30, UI_COL_BTN, "MIC",
					on_aud_src_click, (void *)(uintptr_t)AUDIO_SRC_MIC, NULL);
	aud_src_btns[AUDIO_SRC_REC] = make_btn(p, 54, 114, 50, 30, UI_COL_BTN, "REC",
					on_aud_src_click, (void *)(uintptr_t)AUDIO_SRC_REC, NULL);
	aud_src_btns[AUDIO_SRC_SONG] = make_btn(p, 108, 114, 52, 30, UI_COL_BTN, "SONG",
					on_aud_src_click, (void *)(uintptr_t)AUDIO_SRC_SONG, NULL);
	aud_src_btns[AUDIO_SRC_STREAM] = make_btn(p, 164, 114, 50, 30, UI_COL_BTN, "STRM",
					on_aud_src_click, (void *)(uintptr_t)AUDIO_SRC_STREAM, NULL);

	aud_vol_lbl = make_label(p, 0, 158, UI_COL_TEXT, "Vol: 70%");
	(void)make_btn(p, 110, 152, 48, 30, UI_COL_BTN, "V-", on_aud_vol_delta,
		       (void *)(intptr_t)-10, NULL);
	(void)make_btn(p, 164, 152, 50, 30, UI_COL_BTN_PRI, "V+", on_aud_vol_delta,
		       (void *)(intptr_t)10, NULL);

	aud_mic_lbl = make_label(p, 0, 198, UI_COL_TEXT, "Mic: 60%");
	(void)make_btn(p, 110, 192, 48, 30, UI_COL_BTN, "G-", on_aud_mic_delta,
		       (void *)(intptr_t)-10, NULL);
	(void)make_btn(p, 164, 192, 50, 30, UI_COL_BTN_PRI, "G+", on_aud_mic_delta,
		       (void *)(intptr_t)10, NULL);
}

static void build_bt_led_tab(lv_obj_t *p)
{
	size_t i;

	led_state_lbl = make_label(p, 0, 0, UI_COL_ACCENT, "WS2812: STATUS 25%");
	led_mode_btns[LED_MODE_OFF] = make_btn(p, 0, 20, 44, 26, UI_COL_BTN, "OFF",
					       on_led_mode_click,
					       (void *)(uintptr_t)LED_MODE_OFF, NULL);
	led_mode_btns[LED_MODE_SOLID] = make_btn(p, 48, 20, 56, 26, UI_COL_BTN, "SOLID",
						 on_led_mode_click,
						 (void *)(uintptr_t)LED_MODE_SOLID, NULL);
	led_mode_btns[LED_MODE_VU] = make_btn(p, 108, 20, 40, 26, UI_COL_BTN, "VU",
					      on_led_mode_click,
					      (void *)(uintptr_t)LED_MODE_VU, NULL);
	led_mode_btns[LED_MODE_STATUS] = make_btn(p, 152, 20, 62, 26, UI_COL_BTN, "STATUS",
						  on_led_mode_click,
						  (void *)(uintptr_t)LED_MODE_STATUS, NULL);

	(void)make_btn(p, 0, 50, 40, 24, UI_COL_BTN, "B-", on_led_bright_delta,
		       (void *)(intptr_t)-15, NULL);
	(void)make_btn(p, 44, 50, 40, 24, UI_COL_BTN_PRI, "B+", on_led_bright_delta,
		       (void *)(intptr_t)15, NULL);
	(void)make_btn(p, 90, 50, 40, 24, UI_COL_ACTIVE, "CYN", on_led_preset_click,
		       (void *)(uintptr_t)0x00E5FFU, NULL);
	(void)make_btn(p, 134, 50, 38, 24, UI_COL_BTN_GO, "GRN", on_led_preset_click,
		       (void *)(uintptr_t)0x00E676U, NULL);
	(void)make_btn(p, 176, 50, 38, 24, UI_COL_BTN_HOLD, "AMB", on_led_preset_click,
		       (void *)(uintptr_t)0xFF8C00U, NULL);

	(void)make_label(p, 0, 82, UI_COL_WARN, "BLE only (Classic/A2DP N/A)");
	bt_state_lbl = make_label(p, 0, 100, UI_COL_TEXT, "BT: Idle");

	(void)make_btn(p, 0, 120, 104, 28, UI_COL_BTN_PRI, "SCAN BLE", on_bt_scan_click, NULL, NULL);
	(void)make_btn(p, 110, 120, 104, 28, UI_COL_BTN_DNG, "DISCONN", on_bt_disc_click, NULL, NULL);

	for (i = 0U; i < BT_UI_ROWS; i++) {
		bt_dev_btns[i] = make_btn(p, 0, 154 + (int32_t)(i * 29U), 214, 26,
					  UI_COL_BTN, "--", on_bt_row_click,
					  (void *)(uintptr_t)i, &bt_dev_lbls[i]);
	}
}

static void build_tft_ui(lv_display_t *tft_disp)
{
	static const char *const tab_titles[TFT_TAB_COUNT] = { "SYS", "FFT", "AUDIO", "BT/LED" };
	static const int32_t tab_x[TFT_TAB_COUNT] = { 4, 56, 108, 174 };
	static const int32_t tab_w[TFT_TAB_COUNT] = { 48, 48, 62, 62 };
	lv_obj_t *scr;
	lv_indev_t *indev;
	size_t i;

	lv_display_set_default(tft_disp);
	scr = lv_screen_active();
	lv_obj_set_style_bg_color(scr, lv_color_hex(UI_COL_BG), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(scr, false);

	hdr_status_lbl = make_label(scr, 8, 4, UI_COL_ACCENT, "ESP32-S31 Audio+Net");

	for (i = 0U; i < TFT_TAB_COUNT; i++) {
		tab_btns[i] = make_btn(scr, tab_x[i], 24, tab_w[i], 28,
				       UI_COL_BTN, tab_titles[i], on_tab_click,
				       (void *)(uintptr_t)i, NULL);

		tab_panels[i] = lv_obj_create(scr);
		lv_obj_set_pos(tab_panels[i], 4, 56);
		lv_obj_set_size(tab_panels[i], 232, 260);
		lv_obj_set_style_bg_color(tab_panels[i], lv_color_hex(UI_COL_CARD), 0);
		lv_obj_set_style_border_color(tab_panels[i], lv_color_hex(UI_COL_BORDER), 0);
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
	lv_obj_set_style_bg_color(touch_dot, lv_color_hex(UI_COL_ACCENT), 0);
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
	k_spinlock_key_t key = k_spin_lock(&g_touch_lock);

	g_touch_x = x;
	g_touch_y = y;
	g_touch_pressed = pressed;
	k_spin_unlock(&g_touch_lock, key);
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

/**
 * @brief Set a button background to the active or neutral color, only when it changes.
 *
 * @param btn LVGL button object.
 * @param active True to use the active toggle color.
 */
static void btn_set_active(lv_obj_t *btn, bool active)
{
	lv_color_t col = lv_color_hex(active ? UI_COL_ACTIVE : UI_COL_BTN);

	if (!lv_color_eq(lv_obj_get_style_bg_color(btn, 0), col)) {
		lv_obj_set_style_bg_color(btn, col, 0);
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
				lv_obj_set_style_text_color(sys_link_lbl, lv_color_hex(UI_COL_OK), 0);
				prev_link = 1;
			}
			snprintf(buf, sizeof(buf), "Link: UP %s", s->speed_str);
		} else {
			if (prev_link != 0) {
				lv_obj_set_style_text_color(sys_link_lbl, lv_color_hex(UI_COL_BAD), 0);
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
				lv_obj_set_style_text_color(sys_ping_lbl, lv_color_hex(UI_COL_OK), 0);
				prev_ping = 1;
			}
			snprintf(buf, sizeof(buf), "GW:%lldms ok:%u err:%u",
				 (long long)s->last_rtt_ms, s->ping_ok, s->ping_fail);
		} else {
			if (prev_ping != 0) {
				lv_obj_set_style_text_color(sys_ping_lbl, lv_color_hex(UI_COL_WARN), 0);
				prev_ping = 0;
			}
			snprintf(buf, sizeof(buf), "Ping: waiting DHCP");
		}
		label_set_if_changed(sys_ping_lbl, buf);

		snprintf(buf, sizeof(buf), "Touch #%u  BOOT #%u",
			 s->touch_count, s->boot_btn_count);
		label_set_if_changed(sys_touch_lbl, buf);
		label_set_if_changed(sys_msg_lbl, s->tft_msg[0] ? s->tft_msg : "(cleared)");
	} else if (g_active_tab == 1U) {
		int16_t abs_db = (s->fft_db < 0) ? -s->fft_db : s->fft_db;

		if (s->pitch_hz != 0U) {
			snprintf(buf, sizeof(buf), "VOICE %uHz  (max %uHz)",
				 (unsigned int)s->pitch_hz, s->fft_peak_hz);
		} else {
			snprintf(buf, sizeof(buf), "No voice  Peak %uHz", s->fft_peak_hz);
		}
		lv_obj_set_style_text_color(fft_peak_lbl,
					    lv_color_hex(s->pitch_hz != 0U ? UI_COL_OK :
									      UI_COL_ACCENT),
					    0);
		label_set_if_changed(fft_peak_lbl, buf);

		snprintf(buf, sizeof(buf), "%s%d.%ddB R:%u.%us F:%uus",
			 (s->fft_db < 0) ? "-" : "", abs_db / 10, abs_db % 10,
			 s->rec_samples / AUDIO_SAMPLE_RATE_HZ,
			 ((s->rec_samples % AUDIO_SAMPLE_RATE_HZ) * 10U) / AUDIO_SAMPLE_RATE_HZ,
			 s->fft_us);
		label_set_if_changed(fft_info_lbl, buf);
		label_set_if_changed(fft_rec_btn_lbl, s->audio_recording ? "REC*" : "REC");

		refresh_fft_bars(s->fft_bins);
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
		btn_set_active(aud_out_btn, s->audio_out != AUDIO_OUT_OFF);
		for (i = 0U; i < ARRAY_SIZE(aud_src_btns); i++) {
			btn_set_active(aud_src_btns[i], (size_t)s->audio_src == i);
		}
	} else {
		snprintf(buf, sizeof(buf), "WS2812:%s  B:%u%%",
			 led_mode_name(s->led_mode), s->led_brightness);
		label_set_if_changed(led_state_lbl, buf);
		for (i = 0U; i < ARRAY_SIZE(led_mode_btns); i++) {
			btn_set_active(led_mode_btns[i], (size_t)s->led_mode == i);
		}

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
	static int64_t next_ms;
	size_t i;

	/* Each change is a full-frame I2C transfer: keep the OLED slower than the TFT. */
	if (k_uptime_get() < next_ms) {
		return;
	}
	next_ms = k_uptime_get() + OLED_REFRESH_MS;

	if (s->oled_custom_mode) {
		for (i = 0U; i < OLED_MAX_LINES; i++) {
			label_set_if_changed(oled_line_lbls[i], s->oled_lines[i]);
		}
		return;
	}

	snprintf(line, sizeof(line), "%s",
		 (s->ip_str[0] != '\0' && s->ip_str[0] != '0') ? s->ip_str : "IP: pending");
	label_set_if_changed(oled_line_lbls[0], line);

	if (s->audio_recording) {
		if (s->pitch_hz != 0U) {
			snprintf(line, sizeof(line), "REC F0:%3u", (unsigned int)s->pitch_hz);
		} else {
			snprintf(line, sizeof(line), "REC F0: --");
		}
	} else if (s->pitch_hz != 0U) {
		snprintf(line, sizeof(line), "VOICE %3u Hz", (unsigned int)s->pitch_hz);
	} else {
		snprintf(line, sizeof(line), "PEAK %5u Hz", s->fft_peak_hz);
	}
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
