/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_LP_LINK_H_
#define DUALCORE_WEB_DEMO_LP_LINK_H_

#include <stdbool.h>
#include <stdint.h>

#include "ipc_shared.h"

/** HP view of the LP supervisor. */
struct lp_link_status {
	uint32_t ticks;       /**< LP wakeups since power-on */
	int64_t last_seen_ms; /**< HP uptime of the last LP wakeup seen, -1 if none */
	uint32_t resets;      /**< HP resets forced by LP since power-on */
	uint32_t reason;      /**< Source mask of the last forced reset */
	uint32_t max_silent_s[LP_SRC_COUNT]; /**< Worst silence of this boot */
	uint32_t up_s[LP_SRC_COUNT];         /**< Seconds from main() to first report */
	char last_fault[LP_FAULT_LEN];  /**< Last hang as text, empty if none */
	bool alert;           /**< A source is currently late */
};

/**
 * @brief Start the liveness reports and arm the watchdog. Call first in main().
 * Takes up to one LP period.
 */
void lp_link_init(void);

/**
 * @brief Report main loop liveness to the LP core. Call on every iteration.
 */
void lp_link_beat(void);

/**
 * @brief Read the supervisor status.
 *
 * @param out Filled with the current status.
 */
void lp_link_get_status(struct lp_link_status *out);

#endif /* DUALCORE_WEB_DEMO_LP_LINK_H_ */
