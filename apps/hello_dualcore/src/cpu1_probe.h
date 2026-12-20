/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef CPU1_PROBE_H_
#define CPU1_PROBE_H_

#include <stdint.h>

/**
 * @brief Start HP CPU1 bare-metal and check interrupts, flash and PSRAM access.
 *
 * Prints one "CPU1 PROBE OK|FAIL" summary line.
 *
 * @return 0 if every check passed, negative errno otherwise.
 */
int cpu1_probe_run(void);

/**
 * @brief Read the free-running counter that CPU1 increments after the probe.
 *
 * @return Current counter value.
 */
uint32_t cpu1_probe_heartbeat(void);

#endif /* CPU1_PROBE_H_ */
