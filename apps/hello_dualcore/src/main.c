/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/reboot.h>

#include "cpu1_probe.h"

/* Sleep while watching the console: 'r' requests a warm reboot. */
static void sleep_watching_console(const struct device *console, int ms)
{
	unsigned char c;

	for (int i = 0; i < ms; i += 10) {
		while (uart_poll_in(console, &c) == 0) {
			if (c == 'r') {
				sys_reboot(SYS_REBOOT_WARM);
			}
		}
		k_msleep(10);
	}
}

/**
 * @brief HP core entry point.
 * @return 0 on exit.
 */
int main(void)
{
	const struct device *spi_dev = DEVICE_DT_GET(DT_NODELABEL(spi2));
	const struct device *i2c_dev = DEVICE_DT_GET(DT_NODELABEL(i2c1));
	const struct device *console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
	uint32_t count = 0;

	printf("Hello World from HP core! %s\n", CONFIG_BOARD_TARGET);
	printf("  SPI2 (WeAct TFT + XPT2046): %s\n",
	       device_is_ready(spi_dev) ? "ready" : "not ready");
	printf("  I2C1 (SSD1306 128x32 OLED): %s\n",
	       device_is_ready(i2c_dev) ? "ready" : "not ready");

	(void)cpu1_probe_run(); /* The result is in its summary line. */

	while (1) {
		printf("[HP core] heartbeat #%u (CPU1 counter %u)\n", count++,
		       cpu1_probe_heartbeat());
		sleep_watching_console(console, 2000);
	}

	return 0;
}
