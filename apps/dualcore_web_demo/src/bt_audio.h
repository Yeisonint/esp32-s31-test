/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_BT_AUDIO_H_
#define DUALCORE_WEB_DEMO_BT_AUDIO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_state.h"

/**
 * @brief Initialize Bluetooth Low Energy host and connection callbacks.
 * @return 0 on success, negative errno on failure.
 */
int bt_audio_init(void);

/**
 * @brief Start an active BLE discovery scan (stops automatically after 8 seconds).
 * @return 0 on success, -EALREADY if already scanning, or negative errno.
 */
int bt_audio_start_scan(void);

/**
 * @brief Stop any active BLE discovery scan.
 * @return 0 on success or negative errno.
 */
int bt_audio_stop_scan(void);

/**
 * @brief Initiate a BLE ACL connection to a discovered or explicit MAC address.
 * @param mac Colon-separated BD address string (XX:XX:XX:XX:XX:XX).
 * @param addr_type BLE address type (BT_ADDR_LE_PUBLIC or BT_ADDR_LE_RANDOM).
 * @return 0 on success, negative errno on failure or invalid address.
 */
int bt_audio_connect(const char *mac, uint8_t addr_type);

/**
 * @brief Disconnect the currently active BLE connection, if any.
 * @return 0 on success, -ENOTCONN if not connected, or negative errno.
 */
int bt_audio_disconnect(void);

/**
 * @brief Report whether BR/EDR Classic and A2DP audio streaming are supported.
 * @return Always false on this ESP32-S31 Zephyr port (BLE only).
 */
bool bt_audio_a2dp_supported(void);

/**
 * @brief Attempt to enqueue mono PCM frames for A2DP streaming.
 * @param pcm Pointer to mono 16-bit PCM samples.
 * @param frames Number of PCM frames.
 * @param volume Playback volume percentage (0..100).
 * @return -ENOTSUP because Classic/A2DP is unsupported on this port.
 */
int bt_audio_push_pcm(const int16_t *pcm, size_t frames, uint8_t volume);

/**
 * @brief Copy current Bluetooth readiness, connection, and scan list into snapshot.
 * @param[out] out Destination status snapshot structure.
 */
void bt_audio_get_status(struct app_status_snapshot *out);

#endif /* DUALCORE_WEB_DEMO_BT_AUDIO_H_ */
