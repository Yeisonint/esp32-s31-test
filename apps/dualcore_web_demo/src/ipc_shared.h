/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_IPC_SHARED_H_
#define DUALCORE_WEB_DEMO_IPC_SHARED_H_

#include <stdint.h>

#define LP_IPC_MAGIC            0x3153504CU
#define LP_WDT_TIMEOUT_TICKS    5U

/**
 * @brief Supervisor heartbeat and watchdog message sent from LP core to HP core.
 */
struct lp_supervisor_msg {
	uint32_t magic; /**< Protocol magic word (LP_IPC_MAGIC) */
	uint32_t lp_heartbeats; /**< Total 1 Hz LP supervisor heartbeats */
	uint32_t lp_uptime_s; /**< LP core uptime in seconds */
	uint32_t hp_wdt_timeouts; /**< Count of HP watchdog timeout events */
	uint32_t hp_last_seq; /**< Last keepalive sequence echoed from HP core */
	uint8_t hp_wdt_alert; /**< Non-zero while HP core keepalive is timed out */
	uint8_t reserved[3]; /**< Padding for 4-byte alignment */
};

/**
 * @brief Keepalive message sent periodically from HP core to LP supervisor.
 */
struct hp_alive_msg {
	uint32_t magic; /**< Protocol magic word (LP_IPC_MAGIC) */
	uint32_t hp_seq; /**< Monotonic HP core keepalive sequence counter */
};

#endif /* DUALCORE_WEB_DEMO_IPC_SHARED_H_ */
