/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/mbox.h>

static volatile bool hp_ping_seen;

/**
 * @brief Handle incoming mailbox notification from HP core.
 * @param dev Mailbox device pointer.
 * @param channel_id Mailbox channel ID.
 * @param user_data User data pointer.
 * @param data Mailbox message pointer.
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
 * @brief LP core entry point.
 * @return 0 on exit.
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
