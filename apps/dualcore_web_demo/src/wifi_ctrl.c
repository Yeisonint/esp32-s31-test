/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Wi-Fi station control. Requests run on a private work queue: its stack is in internal
 * SRAM, which flash writes (settings) require, while web threads may have PSRAM stacks.
 */

#include "wifi_ctrl.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#define WIFI_STACK_SIZE 3072
#define WIFI_PRIORITY   8
#define SWITCH_DELAY_MS 500
#define RETRY_DELAY_MS  15000
#define CRED_KEY        "wifi/cred"

struct wifi_cred {
	uint8_t security;
	char ssid[WIFI_CTRL_SSID_LEN + 1];
	char psk[WIFI_CTRL_PSK_LEN + 1];
};

/* Internal SRAM on purpose: written to flash and handed to the driver. */
static struct wifi_cred saved_cred; /* empty SSID: nothing stored */
static struct wifi_cred target;     /* network being joined or in use */

static struct net_if *wifi_iface;
static enum wifi_ctrl_state state;
static bool switching; /* between networks: connection events are stale */
static bool left;      /* old network left, connect on the next run */
static uint32_t request_seq; /* bumped by every connect or forget request */
static bool scanning;
static size_t ap_count;
static size_t scan_count;
static struct wifi_ctrl_ap __attribute__((section(".ext_ram.bss"))) aps[WIFI_CTRL_SCAN_MAX];
static struct wifi_ctrl_ap __attribute__((section(".ext_ram.bss"))) scan_aps[WIFI_CTRL_SCAN_MAX];

static K_MUTEX_DEFINE(lock);
static K_THREAD_STACK_DEFINE(wifi_stack, WIFI_STACK_SIZE);
static struct k_work_q wifi_q;
static struct k_work_delayable connect_work;
static struct k_work scan_work;
static struct k_work store_work;
static struct k_work forget_work;
static struct net_mgmt_event_callback wifi_cb;

/**
 * @brief Copy an SSID, replacing bytes that are not UTF-8 (the web socket rejects them).
 * @param dst Destination of WIFI_CTRL_SSID_LEN + 1 bytes.
 * @param src Raw SSID.
 * @param len SSID length.
 */
static void ssid_copy(char *dst, const uint8_t *src, size_t len)
{
	size_t i = 0U;

	len = MIN(len, (size_t)WIFI_CTRL_SSID_LEN);
	while (i < len) {
		uint8_t c = src[i];
		size_t n = (c < 0x80U) ? 1U : (c >= 0xC2U && c <= 0xDFU) ? 2U :
			   (c >= 0xE0U && c <= 0xEFU) ? 3U : (c >= 0xF0U && c <= 0xF4U) ? 4U : 0U;
		bool ok = (n != 0U) && (i + n <= len);

		/* Reject overlong forms, surrogates and code points above U+10FFFF. */
		if (ok && n > 2U) {
			uint8_t lo = (c == 0xE0U) ? 0xA0U : (c == 0xF0U) ? 0x90U : 0x80U;
			uint8_t hi = (c == 0xEDU) ? 0x9FU : (c == 0xF4U) ? 0x8FU : 0xBFU;

			ok = src[i + 1U] >= lo && src[i + 1U] <= hi;
		}

		for (size_t k = 1U; ok && k < n; k++) {
			ok = (src[i + k] & 0xC0U) == 0x80U;
		}
		if (ok) {
			memcpy(&dst[i], &src[i], n);
			i += n;
		} else {
			dst[i++] = '?';
		}
	}
	dst[len] = '\0';
}

/**
 * @brief Record one scan result: one entry per SSID, strongest signal wins.
 * @param res Driver scan result.
 */
static void scan_add(const struct wifi_scan_result *res)
{
	struct wifi_ctrl_ap ap = { .rssi = res->rssi, .security = (uint8_t)res->security };
	size_t slot;
	size_t weakest = 0U;

	ssid_copy(ap.ssid, res->ssid, res->ssid_length);
	if (ap.ssid[0] == '\0') {
		return; /* hidden network */
	}
	for (slot = 0U; slot < scan_count; slot++) {
		if (strcmp(scan_aps[slot].ssid, ap.ssid) == 0) {
			if (ap.rssi > scan_aps[slot].rssi) {
				scan_aps[slot] = ap;
			}
			return;
		}
		if (scan_aps[slot].rssi < scan_aps[weakest].rssi) {
			weakest = slot;
		}
	}
	if (scan_count < WIFI_CTRL_SCAN_MAX) {
		scan_aps[scan_count++] = ap;
	} else if (ap.rssi > scan_aps[weakest].rssi) {
		scan_aps[weakest] = ap;
	}
}

/** @brief Sort the finished scan by signal and make it visible. */
static void scan_publish(void)
{
	for (size_t i = 1U; i < scan_count; i++) {
		struct wifi_ctrl_ap ap = scan_aps[i];
		size_t j = i;

		for (; j > 0U && scan_aps[j - 1U].rssi < ap.rssi; j--) {
			scan_aps[j] = scan_aps[j - 1U];
		}
		scan_aps[j] = ap;
	}
	memcpy(aps, scan_aps, scan_count * sizeof(aps[0]));
	ap_count = scan_count;
	scanning = false;
}

/** @brief Mark the link as failed and retry the stored network later. Lock held. */
static void link_failed(void)
{
	state = WIFI_CTRL_FAILED;
	if (saved_cred.ssid[0] != '\0') {
		(void)k_work_reschedule_for_queue(&wifi_q, &connect_work, K_MSEC(RETRY_DELAY_MS));
	}
}

static void wifi_event(struct net_mgmt_event_callback *cb, uint64_t event, struct net_if *iface)
{
	const struct wifi_status *st = cb->info;

	if (iface != wifi_iface) {
		return;
	}
	k_mutex_lock(&lock, K_FOREVER);
	if (event == NET_EVENT_WIFI_SCAN_RESULT) {
		scan_add(cb->info);
	} else if (event == NET_EVENT_WIFI_SCAN_DONE) {
		scan_publish();
	} else if (switching) {
		/* stale result of the previous network */
	} else if (event == NET_EVENT_WIFI_CONNECT_RESULT) {
		if (st->status == 0 && state != WIFI_CTRL_IDLE) {
			state = WIFI_CTRL_CONNECTED;
			(void)k_work_submit_to_queue(&wifi_q, &store_work);
			printk("[WIFI] connected to \"%s\"\n", target.ssid);
		} else if (state == WIFI_CTRL_CONNECTING) {
			printk("[WIFI] connect to \"%s\" failed: %d\n", target.ssid, st->status);
			link_failed();
		}
	} else if (event == NET_EVENT_WIFI_DISCONNECT_RESULT && state == WIFI_CTRL_CONNECTED) {
		printk("[WIFI] disconnected\n");
		link_failed();
	}
	k_mutex_unlock(&lock);
}

static void connect_handler(struct k_work *work)
{
	static struct wifi_cred cred; /* only this queue touches it */
	struct wifi_connect_req_params params = { 0 };
	uint32_t seq;
	bool leave;
	int rc;

	ARG_UNUSED(work);
	k_mutex_lock(&lock, K_FOREVER);
	if (state == WIFI_CTRL_IDLE) {
		k_mutex_unlock(&lock); /* forgotten while this run was pending */
		return;
	}
	if (state == WIFI_CTRL_FAILED) {
		target = saved_cred; /* retry: go back to the stored network */
	}
	leave = !left;
	left = leave;
	switching = leave;
	seq = request_seq;
	state = WIFI_CTRL_CONNECTING;
	cred = target;
	k_mutex_unlock(&lock);

	if (leave) {
		/* Disconnecting is asynchronous: connect on the next run. */
		(void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, wifi_iface, NULL, 0);
		(void)k_work_reschedule_for_queue(&wifi_q, &connect_work,
						  K_MSEC(SWITCH_DELAY_MS));
		return;
	}

	params.ssid = (const uint8_t *)cred.ssid;
	params.ssid_length = (uint8_t)strlen(cred.ssid);
	params.psk = (const uint8_t *)cred.psk;
	params.psk_length = (uint8_t)strlen(cred.psk);
	params.security = (enum wifi_security_type)cred.security;
	params.channel = WIFI_CHANNEL_ANY;
	params.band = WIFI_FREQ_BAND_2_4_GHZ;
	params.mfp = WIFI_MFP_OPTIONAL;
	params.timeout = SYS_FOREVER_MS;

	rc = net_mgmt(NET_REQUEST_WIFI_CONNECT, wifi_iface, &params, sizeof(params));
	if (rc != 0) {
		printk("[WIFI] connect request failed: %d\n", rc);
		k_mutex_lock(&lock, K_FOREVER);
		if (seq == request_seq) {
			link_failed();
		}
		k_mutex_unlock(&lock);
	}
}

static void scan_handler(struct k_work *work)
{
	int rc;

	ARG_UNUSED(work);
	rc = net_mgmt(NET_REQUEST_WIFI_SCAN, wifi_iface, NULL, 0);
	if (rc != 0 && rc != -EINPROGRESS) {
		printk("[WIFI] scan request failed: %d\n", rc);
		k_mutex_lock(&lock, K_FOREVER);
		scanning = false;
		k_mutex_unlock(&lock);
	}
}

/** @brief Store the credentials of the connection that just succeeded. */
static void store_handler(struct k_work *work)
{
	static struct wifi_cred cred;
	bool changed;
	int rc;

	ARG_UNUSED(work);
	k_mutex_lock(&lock, K_FOREVER);
	changed = (state == WIFI_CTRL_CONNECTED) &&
		  memcmp(&saved_cred, &target, sizeof(target)) != 0;
	cred = target;
	k_mutex_unlock(&lock);
	if (!changed) {
		return;
	}
	rc = settings_save_one(CRED_KEY, &cred, sizeof(cred));
	if (rc != 0) {
		printk("[WIFI] saving credentials failed: %d\n", rc);
		return;
	}
	k_mutex_lock(&lock, K_FOREVER);
	saved_cred = cred;
	k_mutex_unlock(&lock);
}

static void forget_handler(struct k_work *work)
{
	int rc;

	ARG_UNUSED(work);
	rc = settings_delete(CRED_KEY);
	if (rc != 0) {
		printk("[WIFI] erasing credentials failed: %d\n", rc);
	}
	/* A store that was already running may have filled it again. */
	k_mutex_lock(&lock, K_FOREVER);
	memset(&saved_cred, 0, sizeof(saved_cred));
	k_mutex_unlock(&lock);
	(void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, wifi_iface, NULL, 0);
}

static int cred_load(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	if (strcmp(key, "cred") != 0 || len != sizeof(saved_cred)) {
		return -ENOENT;
	}
	if (read_cb(cb_arg, &saved_cred, sizeof(saved_cred)) != (ssize_t)sizeof(saved_cred)) {
		memset(&saved_cred, 0, sizeof(saved_cred));
		return -EIO;
	}
	saved_cred.ssid[WIFI_CTRL_SSID_LEN] = '\0';
	saved_cred.psk[WIFI_CTRL_PSK_LEN] = '\0';
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(wifi_cred, "wifi", NULL, cred_load, NULL, NULL);

void wifi_ctrl_init(void)
{
	static const struct k_work_queue_config q_cfg = { .name = "wifi_ctrl" };

	int rc;

	wifi_iface = net_if_get_first_wifi();
	if (wifi_iface == NULL) {
		printk("[ERR] No Wi-Fi interface found\n");
		return;
	}

	rc = settings_subsys_init();
	if (rc == 0) {
		rc = settings_load_subtree("wifi");
	}
	if (rc != 0) {
		printk("[ERR] Wi-Fi settings load failed: %d\n", rc);
	}

	k_work_queue_start(&wifi_q, wifi_stack, K_THREAD_STACK_SIZEOF(wifi_stack),
			   WIFI_PRIORITY, &q_cfg);
	k_work_init_delayable(&connect_work, connect_handler);
	k_work_init(&scan_work, scan_handler);
	k_work_init(&store_work, store_handler);
	k_work_init(&forget_work, forget_handler);

	net_mgmt_init_event_callback(&wifi_cb, wifi_event,
				     NET_EVENT_WIFI_SCAN_RESULT | NET_EVENT_WIFI_SCAN_DONE |
				     NET_EVENT_WIFI_CONNECT_RESULT |
				     NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&wifi_cb);

	k_mutex_lock(&lock, K_FOREVER);
	state = WIFI_CTRL_IDLE;
	if (saved_cred.ssid[0] != '\0') {
		target = saved_cred;
		state = WIFI_CTRL_CONNECTING;
		(void)k_work_reschedule_for_queue(&wifi_q, &connect_work, K_SECONDS(1));
	}
	k_mutex_unlock(&lock);
}

int wifi_ctrl_scan(void)
{
	bool start;

	if (wifi_iface == NULL) {
		return -ENODEV;
	}
	k_mutex_lock(&lock, K_FOREVER);
	start = !scanning;
	scanning = true;
	if (start) {
		scan_count = 0U;
		(void)k_work_submit_to_queue(&wifi_q, &scan_work);
	}
	k_mutex_unlock(&lock);
	return 0;
}

int wifi_ctrl_connect(const char *ssid, const char *psk, uint8_t security)
{
	size_t ssid_len = strlen(ssid);
	size_t psk_len = strlen(psk);

	if (wifi_iface == NULL) {
		return -ENODEV;
	}
	if (ssid_len == 0U || ssid_len > WIFI_CTRL_SSID_LEN || psk_len > WIFI_CTRL_PSK_LEN ||
	    (psk_len > 0U && psk_len < 8U) || security > WIFI_SECURITY_TYPE_MAX) {
		return -EINVAL;
	}
	if (psk_len == 0U && security != WIFI_SECURITY_TYPE_OWE) {
		security = WIFI_SECURITY_TYPE_NONE;
	} else if (psk_len > 0U && security == WIFI_SECURITY_TYPE_NONE) {
		security = WIFI_SECURITY_TYPE_PSK;
	}

	k_mutex_lock(&lock, K_FOREVER);
	/* Clear padding and old bytes: the struct is compared and stored as a whole. */
	memset(&target, 0, sizeof(target));
	target.security = security;
	memcpy(target.ssid, ssid, ssid_len);
	memcpy(target.psk, psk, psk_len);
	state = WIFI_CTRL_CONNECTING;
	switching = true;
	left = false;
	request_seq++;
	(void)k_work_reschedule_for_queue(&wifi_q, &connect_work, K_NO_WAIT);
	k_mutex_unlock(&lock);
	return 0;
}

int wifi_ctrl_forget(void)
{
	if (wifi_iface == NULL) {
		return -ENODEV;
	}
	k_mutex_lock(&lock, K_FOREVER);
	(void)k_work_cancel_delayable(&connect_work);
	memset(&saved_cred, 0, sizeof(saved_cred));
	memset(&target, 0, sizeof(target));
	state = WIFI_CTRL_IDLE;
	switching = false;
	left = false;
	request_seq++;
	(void)k_work_submit_to_queue(&wifi_q, &forget_work);
	k_mutex_unlock(&lock);
	return 0;
}

void wifi_ctrl_get_status(struct wifi_ctrl_status *out)
{
	const struct net_in_addr *addr = NULL;

	memset(out, 0, sizeof(*out));
	if (wifi_iface == NULL) {
		return;
	}
	k_mutex_lock(&lock, K_FOREVER);
	out->state = state;
	out->scanning = scanning;
	out->saved = saved_cred.ssid[0] != '\0';
	memcpy(out->ssid, target.ssid, sizeof(out->ssid));
	out->ap_count = ap_count;
	memcpy(out->aps, aps, ap_count * sizeof(aps[0]));
	k_mutex_unlock(&lock);

	if (out->state == WIFI_CTRL_CONNECTED) {
		addr = net_if_ipv4_get_global_addr(wifi_iface, NET_ADDR_PREFERRED);
	}
	if (addr != NULL) {
		(void)net_addr_ntop(NET_AF_INET, addr, out->ip, sizeof(out->ip));
	}
}
