/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_TFT_UI_H_
#define DUALCORE_WEB_DEMO_TFT_UI_H_

#include <stdbool.h>
#include <stdint.h>

#include <lvgl.h>

#include "app_state.h"

/**
 * @brief Build the multi-tab ILI9341 touchscreen UI, pointer indev, and OLED UI.
 * @param tft_disp Primary LVGL display for the 240x320 ILI9341 TFT (or NULL).
 * @param oled_disp Secondary LVGL display for the 128x32 SSD1306 OLED (or NULL).
 */
void tft_ui_init(lv_display_t *tft_disp, lv_display_t *oled_disp);

/**
 * @brief Feed the latest XPT2046 touchscreen sample to the LVGL pointer input device.
 * @param x Scaled X coordinate (0..TFT_WIDTH-1).
 * @param y Scaled Y coordinate (0..TFT_HEIGHT-1).
 * @param pressed True while touch pen is down.
 */
void tft_ui_set_touch_sample(int32_t x, int32_t y, bool pressed);

/**
 * @brief Refresh visible TFT widgets and SSD1306 OLED lines from the status snapshot.
 * @param snap Current system, audio, FFT, BT, LED, and network snapshot.
 */
void tft_ui_refresh(const struct app_status_snapshot *snap);

#endif /* DUALCORE_WEB_DEMO_TFT_UI_H_ */
