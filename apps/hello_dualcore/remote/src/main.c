/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <zephyr/kernel.h>

/**
 * @brief LP core entry point.
 * @return 0 on exit.
 */
int main(void)
{
	uint32_t count = 0;

	printf("Hello World from LP core! %s\n", CONFIG_BOARD_TARGET);

	while (1) {
		printf("[LP core] heartbeat #%u\n", count++);
		k_busy_wait(2000000);
	}

	return 0;
}
