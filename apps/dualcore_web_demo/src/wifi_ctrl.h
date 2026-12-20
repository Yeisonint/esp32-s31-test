/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_WIFI_CTRL_H_
#define DUALCORE_WEB_DEMO_WIFI_CTRL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_CTRL_SCAN_MAX 20
#define WIFI_CTRL_SSID_LEN 32
#define WIFI_CTRL_PSK_LEN  64

enum wifi_ctrl_state {
	WIFI_CTRL_OFF, /**< No Wi-Fi interface */
	WIFI_CTRL_IDLE,
	WIFI_CTRL_CONNECTING,
	WIFI_CTRL_CONNECTED,
	WIFI_CTRL_FAILED, /**< Attempt failed or link lost; saved network is retried */
};

/** One scan result. */
struct wifi_ctrl_ap {
	char ssid[WIFI_CTRL_SSID_LEN + 1]; /**< Always valid UTF-8 */
	int8_t rssi;
	uint8_t security; /**< enum wifi_security_type */
};

struct wifi_ctrl_status {
	enum wifi_ctrl_state state;
	bool scanning;
	bool saved; /**< Credentials are stored in flash */
	char ssid[WIFI_CTRL_SSID_LEN + 1]; /**< Network of the current attempt or link */
	char ip[16]; /**< Empty until DHCP binds */
	size_t ap_count;
	struct wifi_ctrl_ap aps[WIFI_CTRL_SCAN_MAX]; /**< Strongest first */
};

/**
 * @brief Load stored credentials and connect to that network, if any.
 */
void wifi_ctrl_init(void);

/**
 * @brief Start an asynchronous scan.
 * @return 0 if queued, -ENODEV without a Wi-Fi interface.
 */
int wifi_ctrl_scan(void);

/**
 * @brief Join a network; its credentials are stored once the connection succeeds.
 * @param ssid Network name, 1 to 32 bytes.
 * @param psk Passphrase of 8 to 64 characters, or empty for an open network.
 * @param security enum wifi_security_type from the scan result.
 * @return 0 if queued, -EINVAL on bad lengths, -ENODEV without a Wi-Fi interface.
 */
int wifi_ctrl_connect(const char *ssid, const char *psk, uint8_t security);

/**
 * @brief Disconnect and erase the stored credentials.
 * @return 0 if queued, -ENODEV without a Wi-Fi interface.
 */
int wifi_ctrl_forget(void);

/**
 * @brief Copy the current Wi-Fi state.
 * @param[out] out Destination.
 */
void wifi_ctrl_get_status(struct wifi_ctrl_status *out);

#endif /* DUALCORE_WEB_DEMO_WIFI_CTRL_H_ */
