/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 *
 * LP core supervisor. It runs once per LP timer period and halts in between. It
 * feeds the HP watchdog (MWDT0) armed by HP, and stops when an HP liveness
 * counter has not moved for LP_WDT_TIMEOUT_S (LP_BOOT_TIMEOUT_S before its first
 * report), so the watchdog resets the chip. Each such hang is logged.
 * Any reset (reboot, esptool download mode) disarms MWDT0, which tells the LP
 * core that HP is restarting rather than hung.
 */

#include <zephyr/kernel.h>

#include <hal/mwdt_ll.h>
#include <ulp_lp_core_lp_timer_shared.h>
#include <ulp_lp_core_memory_shared.h>
#include <ulp_lp_core_utils.h>

#include "../../src/ipc_shared.h"

/**
 * @brief Feed the HP watchdog.
 */
static void feed_hp_wdt(void)
{
	mwdt_ll_write_protect_disable(&TIMERG0);
	mwdt_ll_feed(&TIMERG0);
	mwdt_ll_write_protect_enable(&TIMERG0);
}

/**
 * @brief Store a hang in the event log, with the HP context of this moment.
 *
 * @param reason Mask of the stalled sources.
 */
static void log_event(uint32_t reason)
{
	volatile struct lp_state *st = LP_STATE;
	volatile struct lp_event *ev = &st->log[st->resets % LP_LOG_LEN];
	const volatile char *src = (const volatile char *)&st->now;
	volatile char *dst = (volatile char *)&ev->ctx;

	ev->reason = reason;
	ev->boot_mask = 0U;
	for (int i = 0; i < LP_SRC_COUNT; i++) {
		if ((reason & BIT(i)) != 0U && st->beat[i] == 0U) {
			ev->boot_mask |= BIT(i);
		}
	}
	ev->boot_s = st->boot_s;
	for (size_t i = 0; i < sizeof(struct lp_context); i++) {
		dst[i] = src[i];
	}
	st->resets++;
}

/**
 * @brief One supervision step: update the silence times and feed or starve the watchdog.
 */
static void supervise(void)
{
	volatile struct lp_state *st = LP_STATE;
	uint32_t stalled = 0U;

	if (st->magic != LP_STATE_MAGIC) {
		return;
	}
	st->ticks++;

	/*
	 * expected == 0 after a stall: let the watchdog expire. A disarmed
	 * watchdog means HP has not armed it yet or was reset.
	 */
	if (st->expected == 0U || !mwdt_ll_check_if_enabled(&TIMERG0)) {
		return;
	}
	st->boot_s++;

	for (int i = 0; i < LP_SRC_COUNT; i++) {
		uint32_t beat = st->beat[i];

		if ((st->expected & BIT(i)) == 0U) {
			continue;
		}
		if (beat != st->last[i]) {
			st->last[i] = beat;
			st->silent_s[i] = 0U;
			if (st->up_s[i] == 0U) {
				st->up_s[i] = st->boot_s;
			}
			continue;
		}
		st->silent_s[i]++;
		if (beat != 0U && st->silent_s[i] > st->max_silent_s[i]) {
			st->max_silent_s[i] = st->silent_s[i];
		}
		if (st->silent_s[i] >= (beat != 0U ? LP_WDT_TIMEOUT_S : LP_BOOT_TIMEOUT_S)) {
			stalled |= BIT(i);
		}
	}

	if (stalled != 0U) {
		log_event(stalled);
		st->expected = 0U;
		return;
	}

	feed_hp_wdt();
}

/**
 * @brief LP core entry point, run again after every LP timer wakeup.
 * @return 0 (not reached).
 */
int main(void)
{
	ulp_lp_core_memory_shared_cfg_t *cfg = ulp_lp_core_memory_shared_cfg_get();

	supervise();

	if (cfg->sleep_duration_ticks != 0U) {
		ulp_lp_core_lp_timer_set_wakeup_ticks(cfg->sleep_duration_ticks);
	}
	ulp_lp_core_halt();

	return 0;
}
