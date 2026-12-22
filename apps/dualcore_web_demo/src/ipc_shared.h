/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_IPC_SHARED_H_
#define DUALCORE_WEB_DEMO_IPC_SHARED_H_

#include <stdint.h>
#include <zephyr/devicetree.h>

/*
 * State shared by the HP cores and the LP core, in LP SRAM outside the LP image
 * (which HP reloads and zeroes at boot), so it survives a system reset. In LP
 * SRAM it sits past the retained memory node (0x78f8 + 0x200) and well below the
 * IPC and mailbox area (0x7df8). The LP devicetree has no node for it.
 */
#define LP_STATE_ADDR (DT_REG_ADDR(DT_NODELABEL(sramlp)) + 0x7b00)

#define LP_STATE_MAGIC   0x3353504CU
#define LP_PERIOD_US     1000000U
/* Must cover the longest legitimate stall (flash erase, TLS handshake bursts). */
#define LP_WDT_TIMEOUT_S 15U
/* MWDT0 timeout: the reset follows this long after the LP core stops feeding it */
#define LP_HP_WDT_S      5U
/* MWDT0 timeout from early kernel init until main() arms the supervised one */
#define LP_EARLY_WDT_S   30U
/* Time a source has to report for the first time after main() starts */
#define LP_BOOT_TIMEOUT_S 60U
#define LP_NAME_LEN      12
#define LP_HP_CPUS       2
#define LP_LOG_LEN       4
#define LP_FAULT_LEN     96

/** Liveness sources monitored by the LP core; bit n of a mask is source n. */
enum lp_source {
	LP_SRC_MAIN,  /**< HP main loop */
	LP_SRC_CPU0,  /**< Thread pinned to HP CPU0 */
	LP_SRC_CPU1,  /**< Thread pinned to HP CPU1 (SMP only) */
	LP_SRC_COUNT
};

/** What the HP cores were doing, as last sampled by HP. */
struct lp_context {
	char thread[LP_HP_CPUS][LP_NAME_LEN]; /**< Thread running on each HP CPU */
	char main_state[LP_NAME_LEN];         /**< Scheduler state of the main thread */
};

/** One hang detected by the LP core. */
struct lp_event {
	uint32_t reason;       /**< Mask of the stalled sources */
	uint32_t boot_mask;    /**< Those of them that never reported in that boot */
	uint32_t boot_s;       /**< Seconds since main() started */
	struct lp_context ctx; /**< HP context at detection time */
};

/**
 * @brief Shared supervisor state. Every field has a single writer, except that HP
 * initializes the whole block when the magic word is missing (power-on).
 */
struct lp_state {
	uint32_t magic;               /**< LP_STATE_MAGIC once HP initialized the block */
	/* Written by HP */
	uint32_t expected;            /**< Mask of the sources this image reports */
	uint32_t beat[LP_SRC_COUNT];  /**< Liveness counters, 0 until first report */
	uint32_t hang_boot;           /**< Test request: hang the next boot */
	struct lp_context now;        /**< Live HP context */
	/* Written by LP (HP clears the per-boot fields at boot) */
	uint32_t ticks;               /**< LP wakeups since power-on */
	uint32_t last[LP_SRC_COUNT];  /**< Counter values seen on the previous wakeup */
	uint32_t silent_s[LP_SRC_COUNT]; /**< Seconds without progress per source */
	uint32_t max_silent_s[LP_SRC_COUNT]; /**< Worst silence of this boot */
	uint32_t up_s[LP_SRC_COUNT];  /**< Seconds after main() of the first report */
	uint32_t boot_s;              /**< Seconds monitored in this boot */
	uint32_t resets;              /**< HP resets forced by LP since power-on */
	struct lp_event log[LP_LOG_LEN]; /**< Last events, entry (resets - 1) % LP_LOG_LEN */
};

#define LP_STATE ((volatile struct lp_state *)LP_STATE_ADDR)

#endif /* DUALCORE_WEB_DEMO_IPC_SHARED_H_ */
