/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_LED_CTRL_H_
#define DUALCORE_WEB_DEMO_LED_CTRL_H_

#include <stdbool.h>
#include <stdint.h>

#include "app_state.h"

/**
 * @brief Snapshot of the onboard WS2812 RGB LED configuration and readiness.
 */
struct led_ctrl_status {
	bool ready; /**< True if led-strip DT device initialized */
	enum led_mode mode; /**< Active LED operating mode */
	uint8_t r; /**< Solid mode red channel (0..255) */
	uint8_t g; /**< Solid mode green channel (0..255) */
	uint8_t b; /**< Solid mode blue channel (0..255) */
	uint8_t brightness; /**< Brightness percentage (0..100) */
};

/**
 * @brief Initialize the WS2812 LED strip device on GPIO60 (RMT).
 * @return 0 on success, negative errno if device is not ready.
 */
int led_ctrl_init(void);

/**
 * @brief Set WS2812 LED operating mode (off, solid, VU meter, or status).
 * @param mode Desired LED mode.
 */
void led_ctrl_set_mode(enum led_mode mode);

/**
 * @brief Set WS2812 solid color channels and brightness percentage.
 * @param r Red channel (0..255).
 * @param g Green channel (0..255).
 * @param b Blue channel (0..255).
 * @param brightness Global brightness percentage clamped to 0..100.
 */
void led_ctrl_set_color(uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);

/**
 * @brief Render one LED animation/telemetry frame and transmit it to the WS2812 strip.
 * @param snap Current application status snapshot (for VU dBFS and status mode).
 */
void led_ctrl_tick(const struct app_status_snapshot *snap);

/**
 * @brief Read current WS2812 configuration safely.
 * @param[out] out Destination LED status structure.
 */
void led_ctrl_get_status(struct led_ctrl_status *out);

#endif /* DUALCORE_WEB_DEMO_LED_CTRL_H_ */
