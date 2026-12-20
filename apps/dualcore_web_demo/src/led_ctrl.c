/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "led_ctrl.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(led_ctrl, LOG_LEVEL_INF);

#define LED_STRIP_NODE DT_ALIAS(led_strip)

static const struct device *const led_dev = DEVICE_DT_GET_OR_NULL(LED_STRIP_NODE);
static K_MUTEX_DEFINE(led_lock);

static bool g_led_ready;
/* Boot default: LED off, with the TFT "GRN" preset (0x00E676) preselected. */
static enum led_mode g_mode = LED_MODE_OFF;
static uint8_t g_r = 0U;
static uint8_t g_g = 230U;
static uint8_t g_b = 118U;
static uint8_t g_brightness = 25U;
static struct led_rgb g_last_px = { .r = 255U, .g = 255U, .b = 255U };
static bool g_have_last;

static uint8_t scale_ch(uint8_t val, uint8_t pct)
{
	return (uint8_t)(((uint32_t)val * (uint32_t)pct) / 100U);
}

static void push_rgb(uint8_t r, uint8_t g, uint8_t b, uint8_t pct)
{
	struct led_rgb px = {
		.r = scale_ch(r, pct),
		.g = scale_ch(g, pct),
		.b = scale_ch(b, pct),
	};
	int err;

	if (!g_led_ready || led_dev == NULL) {
		return;
	}
	if (g_have_last && px.r == g_last_px.r && px.g == g_last_px.g && px.b == g_last_px.b) {
		return;
	}

	err = led_strip_update_rgb(led_dev, &px, 1U);
	if (err == 0) {
		g_last_px = px;
		g_have_last = true;
	}
}

int led_ctrl_init(void)
{
	if (led_dev == NULL || !device_is_ready(led_dev)) {
		LOG_WRN("WS2812 led_strip device not ready");
		g_led_ready = false;
		return -ENODEV;
	}

	g_led_ready = true;
	g_have_last = false;
	push_rgb(0U, 0U, 0U, 0U);
	LOG_INF("WS2812 LED strip ready");
	return 0;
}

void led_ctrl_set_mode(enum led_mode mode)
{
	k_mutex_lock(&led_lock, K_FOREVER);
	if (mode <= LED_MODE_STATUS) {
		g_mode = mode;
	}
	g_have_last = false;
	k_mutex_unlock(&led_lock);
	app_mark_ui_dirty();
}

void led_ctrl_set_color(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness)
{
	k_mutex_lock(&led_lock, K_FOREVER);
	g_r = r;
	g_g = g;
	g_b = b;
	g_brightness = MIN(brightness, 100U);
	g_have_last = false;
	k_mutex_unlock(&led_lock);
	app_mark_ui_dirty();
}

void led_ctrl_tick(const struct app_status_snapshot *snap)
{
	enum led_mode mode;
	uint8_t r, g, b, pct;
	int64_t now_ms;

	if (!g_led_ready || snap == NULL) {
		return;
	}

	k_mutex_lock(&led_lock, K_FOREVER);
	mode = g_mode;
	r = g_r;
	g = g_g;
	b = g_b;
	pct = g_brightness;
	k_mutex_unlock(&led_lock);

	switch (mode) {
	case LED_MODE_OFF:
		push_rgb(0U, 0U, 0U, 0U);
		break;

	case LED_MODE_SOLID:
		push_rgb(r, g, b, pct);
		break;

	case LED_MODE_VU: {
		/* Map fft_db (-60.0 .. 0.0 dBFS in tenths) to 0..255 VU intensity. */
		int32_t db = CLAMP((int32_t)snap->fft_db, -600, 0);
		int32_t norm = ((db + 600) * 255) / 600;
		uint8_t vr, vg, vb;

		if (norm < 128) {
			/* Blue/green low level */
			vr = 0U;
			vg = (uint8_t)(norm * 2);
			vb = (uint8_t)(255 - norm * 2);
		} else {
			/* Yellow to red peak */
			vr = (uint8_t)((norm - 128) * 2);
			vg = (uint8_t)(255 - (norm - 128) * 2);
			vb = 0U;
		}
		push_rgb(vr, vg, vb, (uint8_t)(((uint32_t)pct * (uint32_t)MAX(norm, 12)) / 255U));
		break;
	}

	case LED_MODE_STATUS:
	default:
		now_ms = k_uptime_get();
		if (snap->audio_recording) {
			/* Blink red while recording mic audio. */
			bool on = ((now_ms / 250) % 2) == 0;
			push_rgb(on ? 255U : 24U, 16U, 16U, pct);
		} else if (snap->bt_connected) {
			/* Solid blue/cyan when a BLE peer is connected. */
			push_rgb(0U, 160U, 255U, pct);
		} else if (snap->link_up && snap->ip_str[0] != '\0' && snap->ip_str[0] != '0') {
			/* Steady emerald green when Ethernet has an IPv4 lease. */
			push_rgb(0U, 230U, 118U, pct);
		} else {
			/* Breathing amber while waiting for Ethernet / DHCP. */
			int32_t phase = (int32_t)((now_ms / 40) % 50);
			int32_t breath = (phase < 25) ? phase : (50 - phase);
			push_rgb(255U, 140U, 0U, (uint8_t)((pct * (uint32_t)(breath + 5)) / 30U));
		}
		break;
	}
}

void led_ctrl_get_status(struct led_ctrl_status *out)
{
	if (out == NULL) {
		return;
	}

	k_mutex_lock(&led_lock, K_FOREVER);
	out->ready = g_led_ready;
	out->mode = g_mode;
	out->r = g_r;
	out->g = g_g;
	out->b = g_b;
	out->brightness = g_brightness;
	k_mutex_unlock(&led_lock);
}
