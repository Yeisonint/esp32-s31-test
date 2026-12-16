/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>

/**
 * @brief HP core entry point.
 * @return 0 on exit.
 */
int main(void)
{
	const struct device *spi_dev = DEVICE_DT_GET(DT_NODELABEL(spi2));
	const struct device *i2c_dev = DEVICE_DT_GET(DT_NODELABEL(i2c1));
	uint32_t count = 0;

	printf("Hello World from HP core! %s\n", CONFIG_BOARD_TARGET);
	printf("  SPI2 (WeAct TFT + XPT2046): %s\n",
	       device_is_ready(spi_dev) ? "ready" : "not ready");
	printf("  I2C1 (SSD1306 128x32 OLED): %s\n",
	       device_is_ready(i2c_dev) ? "ready" : "not ready");

	while (1) {
		printf("[HP core] heartbeat #%u\n", count++);
		k_sleep(K_MSEC(2000));
	}

	return 0;
}
