/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/mbox.h>

static volatile bool hp_ping_seen;

/**
 * @brief Handle incoming mailbox notification from the HP core.
 *
 * Sets an internal flag so the LP core loop can immediately acknowledge
 * HP-initiated IPC checks alongside its periodic heartbeat.
 *
 * @param dev Mailbox device instance.
 * @param channel_id Triggered mailbox RX channel identifier.
 * @param user_data Unused user context pointer.
 * @param data Optional mailbox payload (unused for doorbell signals).
 */
static void lp_rx_callback(const struct device *dev,
			   mbox_channel_id_t channel_id,
			   void *user_data,
			   struct mbox_msg *data)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(channel_id);
	ARG_UNUSED(user_data);
	ARG_UNUSED(data);

	hp_ping_seen = true;
}

/**
 * @brief LP core entry point for dual-core mailbox heartbeat offload.
 *
 * Configures RX/TX channels on &mbox0, sends a 1 Hz heartbeat signal to the
 * HP core, and immediately replies when the HP core rings the RX doorbell.
 *
 * @return 0 on clean exit (never returns under normal operation).
 */
int main(void)
{
	const struct mbox_dt_spec tx_channel = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), tx);
	const struct mbox_dt_spec rx_channel = MBOX_DT_SPEC_GET(DT_PATH(mbox_consumer), rx);

	if (mbox_register_callback_dt(&rx_channel, lp_rx_callback, NULL) == 0) {
		(void)mbox_set_enabled_dt(&rx_channel, true);
	}

	while (1) {
		(void)mbox_send_dt(&tx_channel, NULL);
		for (int i = 0; i < 20; i++) {
			if (hp_ping_seen) {
				hp_ping_seen = false;
				(void)mbox_send_dt(&tx_channel, NULL);
			}
			k_busy_wait(50000);
		}
	}

	return 0;
}
