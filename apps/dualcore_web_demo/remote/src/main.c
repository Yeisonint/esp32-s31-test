/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/mbox.h>

#include "../../src/ipc_shared.h"

static volatile bool hp_ping_seen;
static volatile uint32_t hp_last_seq;

/**
 * @brief Handle incoming mailbox keepalive notification from HP core.
 * @param dev Mailbox device pointer.
 * @param channel_id Mailbox channel ID.
 * @param user_data User data pointer.
 * @param data Mailbox message payload containing struct hp_alive_msg.
 */
static void lp_rx_callback(const struct device *dev,
			   mbox_channel_id_t channel_id,
			   void *user_data,
			   struct mbox_msg *data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(channel_id);
	ARG_UNUSED(user_data);

	if (data != NULL && data->data != NULL && data->size >= sizeof(struct hp_alive_msg)) {
		const struct hp_alive_msg *alive = (const struct hp_alive_msg *)data->data;

		if (alive->magic == LP_IPC_MAGIC) {
			hp_last_seq = alive->hp_seq;
		}
	}
	hp_ping_seen = true;
}

/**
 * @brief LP core supervisor entry point (1 Hz heartbeat and HP watchdog).
 * @return 0 on exit.
 */
int main(void)
{
	const struct mbox_dt_spec tx_channel = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), tx);
	const struct mbox_dt_spec rx_channel = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), rx);
	uint32_t heartbeats = 0U;
	uint32_t wdt_timeouts = 0U;
	uint32_t silent_ticks = 0U;
	bool hp_seen_once = false;
	bool alert_latched = false;

	if (mbox_register_callback_dt(&rx_channel, lp_rx_callback, NULL) == 0) {
		(void)mbox_set_enabled_dt(&rx_channel, true);
	}

	while (1) {
		for (int i = 0; i < 20; i++) {
			if (hp_ping_seen) {
				hp_ping_seen = false;
				hp_seen_once = true;
				silent_ticks = 0U;
				alert_latched = false;
			}
			k_busy_wait(50000);
		}

		heartbeats++;
		if (hp_seen_once) {
			silent_ticks++;
			if (silent_ticks >= LP_WDT_TIMEOUT_TICKS && !alert_latched) {
				wdt_timeouts++;
				alert_latched = true;
			}
		}

		struct lp_supervisor_msg msg = {
			.magic = LP_IPC_MAGIC,
			.lp_heartbeats = heartbeats,
			.lp_uptime_s = heartbeats,
			.hp_wdt_timeouts = wdt_timeouts,
			.hp_last_seq = hp_last_seq,
			.hp_wdt_alert = alert_latched ? 1U : 0U,
			.reserved = {0U, 0U, 0U},
		};
		struct mbox_msg mbox_out = {
			.data = &msg,
			.size = sizeof(msg),
		};

		(void)mbox_send_dt(&tx_channel, &mbox_out);
	}

	return 0;
}
