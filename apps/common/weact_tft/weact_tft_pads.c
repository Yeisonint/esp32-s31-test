/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * Pad drive-strength fix for the WeAct 2.8" ILI9341 TFT on the
 * ESP32-S31-Function-CoreBoard-1 (wiring in hardware/weact-tft-lcd-module.md).
 *
 * With the default (strongest) pad drive, the fast SPI2 SCLK edges ring on the
 * jumper wires and the ILI9341 counts extra clock edges: its serial interface
 * locks up for 1-2 s after any long burst, so pixel data never lands and the
 * panel shows uninitialised GRAM (white/grey stripes) or stays white. The
 * XPT2046 on the same bus tolerates it. Weakening SCLK fixes the lock-up; the
 * other TFT lines are weakened too to cut crosstalk into RES.
 *
 * The Espressif pinctrl binding has no drive-strength property and the GPIO
 * driver forces the strongest drive on every gpio_pin_configure(), so the pads
 * are adjusted once all of them are configured: after SPI2 (pinctrl + CS GPIOs)
 * and the MIPI DBI driver (RES/DC GPIOs), but before the display driver sends
 * the ILI9341 init sequence and LVGL starts pushing pixels.
 *
 * Add to an app with: target_sources(app PRIVATE ../common/weact_tft/weact_tft_pads.c)
 */

#include <zephyr/init.h>
#include <zephyr/sys/util.h>
#include <hal/gpio_ll.h>

#define WEACT_TFT_PADS_INIT_PRIORITY 82

/* SPI2 pads from the overlay pinctrl and the CS/RES/DC GPIOs (GPIOn, not gpio1 index) */
#define WEACT_TFT_SCLK_GPIO 36
#define WEACT_TFT_MOSI_GPIO 35
#define WEACT_TFT_CS_GPIO   45
#define WEACT_TFT_TCS_GPIO  46
#define WEACT_TFT_RES_GPIO  47
#define WEACT_TFT_DC_GPIO   48

BUILD_ASSERT(CONFIG_SPI_INIT_PRIORITY < WEACT_TFT_PADS_INIT_PRIORITY,
	     "TFT pad fix must run after SPI2 applies its pinctrl and CS GPIOs");
#if defined(CONFIG_MIPI_DBI)
BUILD_ASSERT(CONFIG_MIPI_DBI_INIT_PRIORITY < WEACT_TFT_PADS_INIT_PRIORITY,
	     "TFT pad fix must run after MIPI DBI configures RES/DC");
#endif
#if defined(CONFIG_DISPLAY)
BUILD_ASSERT(CONFIG_DISPLAY_INIT_PRIORITY > WEACT_TFT_PADS_INIT_PRIORITY,
	     "TFT pad fix must run before the ILI9341 init sequence");
#endif

/**
 * @brief Initialize WeAct TFT pad drive strengths.
 * @return 0 on success.
 */
static int weact_tft_pads_init(void)
{
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_SCLK_GPIO, GPIO_DRIVE_CAP_0);
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_MOSI_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_CS_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_TCS_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_RES_GPIO, GPIO_DRIVE_CAP_1);
	gpio_ll_set_drive_capability(NULL, WEACT_TFT_DC_GPIO, GPIO_DRIVE_CAP_1);

	return 0;
}

SYS_INIT(weact_tft_pads_init, POST_KERNEL, WEACT_TFT_PADS_INIT_PRIORITY);
