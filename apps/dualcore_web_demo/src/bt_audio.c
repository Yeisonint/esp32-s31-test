/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "bt_audio.h"
#include "audio_dsp.h"

#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/addr.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(bt_audio, LOG_LEVEL_INF);

#define BT_SCAN_TIMEOUT_MS 8000U
#define BT_BLE_AUDIO_RATE  8000U
#define BT_UPSAMPLE_FACTOR 6U
#define BT_UPSAMPLE_CHUNK  32U

/* Custom BLE Audio Sink GATT Service & Characteristics */
#define BT_UUID_AUDIO_SVC_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcdef0)
#define BT_UUID_AUDIO_RX_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcdef1)
#define BT_UUID_AUDIO_STAT_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcdef2)

static struct bt_uuid_128 bt_audio_svc_uuid = BT_UUID_INIT_128(BT_UUID_AUDIO_SVC_VAL);
static struct bt_uuid_128 bt_audio_rx_uuid = BT_UUID_INIT_128(BT_UUID_AUDIO_RX_VAL);
static struct bt_uuid_128 bt_audio_stat_uuid = BT_UUID_INIT_128(BT_UUID_AUDIO_STAT_VAL);

static K_MUTEX_DEFINE(bt_lock);

static bool g_bt_ready;
static bool g_bt_scanning;
static bool g_adv_active;
static struct bt_conn *g_conn;
static char g_conn_mac[18];
static char g_conn_name[32];
static size_t g_dev_count;
static struct bt_dev_info g_devs[BT_SCAN_MAX_DEVS];
static uint32_t g_ble_rx_pkts;
static uint32_t g_ble_rx_bytes;
static int16_t g_prev_sample;
static int64_t g_last_ble_rx_ms = -10000;

struct ble_audio_stats {
	uint32_t rate_hz;
	uint32_t rx_pkts;
	uint32_t rx_bytes;
};

static const struct bt_data ble_ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME,
		sizeof(CONFIG_BT_DEVICE_NAME) - 1U),
};

static const struct bt_data ble_sd[] = {
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_AUDIO_SVC_VAL),
};

static void start_advertising_internal(void)
{
	int err;

	if (!g_bt_ready || g_bt_scanning || g_conn != NULL || g_adv_active) {
		return;
	}
	err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, ble_ad, ARRAY_SIZE(ble_ad),
			      ble_sd, ARRAY_SIZE(ble_sd));
	if (err == 0 || err == -EALREADY) {
		g_adv_active = true;
		if (err == 0) {
			LOG_INF("BLE advertising as \"%s\" (GATT audio sink active)",
				CONFIG_BT_DEVICE_NAME);
		}
	} else {
		LOG_WRN("bt_le_adv_start failed: %d", err);
	}
}

static void stop_advertising_internal(void)
{
	if (!g_adv_active) {
		return;
	}
	(void)bt_le_adv_stop();
	g_adv_active = false;
}

static void adv_restart_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	k_mutex_lock(&bt_lock, K_FOREVER);
	start_advertising_internal();
	k_mutex_unlock(&bt_lock);
}

static K_WORK_DEFINE(adv_restart_work, adv_restart_work_handler);

static ssize_t ble_audio_rx_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			       const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
	const uint8_t *raw = (const uint8_t *)buf;
	int16_t up_buf[BT_UPSAMPLE_CHUNK * BT_UPSAMPLE_FACTOR];
	size_t n_in = len / 2U;
	size_t pos = 0U;
	int64_t now_ms;
	uint32_t pkts;

	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(offset);
	ARG_UNUSED(flags);

	if (buf == NULL || n_in == 0U) {
		return len;
	}

	now_ms = k_uptime_get();
	if ((now_ms - g_last_ble_rx_ms) > 1500) {
		struct audio_dsp_status ast;

		audio_dsp_get_status(&ast);
		if (ast.src != AUDIO_SRC_STREAM) {
			audio_dsp_set_source(AUDIO_SRC_STREAM);
		}
		if (ast.out == AUDIO_OUT_OFF) {
			audio_dsp_set_output(AUDIO_OUT_SPEAKER);
		}
		if (!ast.playing || ast.paused) {
			audio_dsp_play();
		}
		g_prev_sample = 0;
	}
	g_last_ble_rx_ms = now_ms;

	/* Upsample 8 kHz mono int16 LE PCM to 48 kHz (6x) via linear interpolation. */
	while (pos < n_in) {
		size_t chunk = MIN(n_in - pos, BT_UPSAMPLE_CHUNK);
		size_t out_idx = 0U;

		for (size_t i = 0U; i < chunk; i++) {
			size_t b = (pos + i) * 2U;
			int16_t s = (int16_t)((uint16_t)raw[b] | ((uint16_t)raw[b + 1U] << 8));
			int32_t prev = g_prev_sample;
			int32_t diff = (int32_t)s - prev;

			for (size_t k = 1U; k <= BT_UPSAMPLE_FACTOR; k++) {
				up_buf[out_idx++] = (int16_t)(prev + (diff * (int32_t)k) /
							      (int32_t)BT_UPSAMPLE_FACTOR);
			}
			g_prev_sample = s;
		}
		(void)audio_stream_push(up_buf, out_idx);
		pos += chunk;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	g_ble_rx_pkts++;
	g_ble_rx_bytes += (uint32_t)len;
	pkts = g_ble_rx_pkts;
	k_mutex_unlock(&bt_lock);

	if (pkts == 1U || (pkts % 50U) == 0U) {
		LOG_INF("BLE GATT audio RX: %u pkts (%u bytes)", pkts, g_ble_rx_bytes);
		app_mark_ui_dirty();
	}

	return len;
}

static ssize_t ble_audio_stat_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
				 void *buf, uint16_t len, uint16_t offset)
{
	struct ble_audio_stats st;

	k_mutex_lock(&bt_lock, K_FOREVER);
	st.rate_hz = BT_BLE_AUDIO_RATE;
	st.rx_pkts = g_ble_rx_pkts;
	st.rx_bytes = g_ble_rx_bytes;
	k_mutex_unlock(&bt_lock);

	return bt_gatt_attr_read(conn, attr, buf, len, offset, &st, sizeof(st));
}

BT_GATT_SERVICE_DEFINE(bt_audio_svc,
	BT_GATT_PRIMARY_SERVICE(&bt_audio_svc_uuid),
	BT_GATT_CHARACTERISTIC(&bt_audio_rx_uuid.uuid,
			       BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
			       BT_GATT_PERM_WRITE, NULL, ble_audio_rx_cb, NULL),
	BT_GATT_CHARACTERISTIC(&bt_audio_stat_uuid.uuid,
			       BT_GATT_CHRC_READ,
			       BT_GATT_PERM_READ, ble_audio_stat_cb, NULL, NULL),
);

struct adv_name_ctx {
	char name[32];
	bool found;
};

static bool adv_parse_name_cb(struct bt_data *data, void *user_data)
{
	struct adv_name_ctx *ctx = user_data;
	size_t len;

	if (data->type != BT_DATA_NAME_COMPLETE && data->type != BT_DATA_NAME_SHORTENED) {
		return true;
	}
	if (ctx->found && data->type == BT_DATA_NAME_SHORTENED) {
		return true;
	}
	len = MIN(data->data_len, sizeof(ctx->name) - 1U);
	memcpy(ctx->name, data->data, len);
	ctx->name[len] = '\0';
	ctx->found = true;
	return data->type != BT_DATA_NAME_COMPLETE;
}

static void scan_timeout_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);
	(void)bt_audio_stop_scan();
}

static K_WORK_DELAYABLE_DEFINE(scan_timeout_work, scan_timeout_work_handler);

static void ble_scan_cb(const bt_addr_le_t *addr, int8_t rssi,
			uint8_t adv_type, struct net_buf_simple *buf)
{
	char mac[18];
	struct adv_name_ctx name_ctx = { 0 };
	size_t idx;
	int8_t worst_rssi;
	size_t worst_idx;
	bool changed = false;

	ARG_UNUSED(adv_type);

	bt_addr_to_str(&addr->a, mac, sizeof(mac));
	if (buf != NULL && buf->len > 0U) {
		bt_data_parse(buf, adv_parse_name_cb, &name_ctx);
	}

	k_mutex_lock(&bt_lock, K_FOREVER);

	for (idx = 0U; idx < g_dev_count; idx++) {
		if (strcmp(g_devs[idx].mac, mac) == 0) {
			g_devs[idx].rssi = rssi;
			g_devs[idx].addr_type = addr->type;
			if (name_ctx.found &&
			    (g_devs[idx].name[0] == '\0' || strlen(name_ctx.name) > strlen(g_devs[idx].name))) {
				snprintf(g_devs[idx].name, sizeof(g_devs[idx].name), "%s", name_ctx.name);
				changed = true;
			}
			k_mutex_unlock(&bt_lock);
			if (changed) {
				app_mark_ui_dirty();
			}
			return;
		}
	}

	if (g_dev_count < BT_SCAN_MAX_DEVS) {
		idx = g_dev_count++;
	} else {
		/* Replace the weakest-RSSI entry once the scan list is full. */
		worst_idx = 0U;
		worst_rssi = g_devs[0].rssi;
		for (idx = 1U; idx < g_dev_count; idx++) {
			if (g_devs[idx].rssi < worst_rssi) {
				worst_rssi = g_devs[idx].rssi;
				worst_idx = idx;
			}
		}
		if (rssi <= worst_rssi) {
			k_mutex_unlock(&bt_lock);
			return;
		}
		idx = worst_idx;
	}

	memset(&g_devs[idx], 0, sizeof(g_devs[idx]));
	snprintf(g_devs[idx].mac, sizeof(g_devs[idx].mac), "%s", mac);
	g_devs[idx].rssi = rssi;
	g_devs[idx].is_classic = false;
	g_devs[idx].addr_type = addr->type;
	if (name_ctx.found) {
		snprintf(g_devs[idx].name, sizeof(g_devs[idx].name), "%s", name_ctx.name);
	}

	k_mutex_unlock(&bt_lock);
	app_mark_ui_dirty();
}

static void on_bt_connected(struct bt_conn *conn, uint8_t err)
{
	const bt_addr_le_t *dst;
	char mac[18] = "";
	size_t i;

	if (err != 0U) {
		LOG_WRN("BLE connect failed (HCI err %u)", err);
		k_mutex_lock(&bt_lock, K_FOREVER);
		if (g_conn == conn) {
			bt_conn_unref(g_conn);
			g_conn = NULL;
			g_conn_mac[0] = '\0';
			g_conn_name[0] = '\0';
		}
		k_mutex_unlock(&bt_lock);
		app_mark_ui_dirty();
		return;
	}

	dst = bt_conn_get_dst(conn);
	if (dst != NULL) {
		bt_addr_to_str(&dst->a, mac, sizeof(mac));
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	g_adv_active = false;
	if (g_conn != conn) {
		if (g_conn != NULL) {
			bt_conn_unref(g_conn);
		}
		g_conn = bt_conn_ref(conn);
	}
	g_prev_sample = 0;
	snprintf(g_conn_mac, sizeof(g_conn_mac), "%s", mac);
	g_conn_name[0] = '\0';
	for (i = 0U; i < g_dev_count; i++) {
		if (strcmp(g_devs[i].mac, mac) == 0 && g_devs[i].name[0] != '\0') {
			snprintf(g_conn_name, sizeof(g_conn_name), "%s", g_devs[i].name);
			break;
		}
	}
	k_mutex_unlock(&bt_lock);

	LOG_INF("BLE connected: %s (%s)", g_conn_mac, g_conn_name[0] ? g_conn_name : "peer");
	app_mark_ui_dirty();
}

static void on_bt_disconnected(struct bt_conn *conn, uint8_t reason)
{
	LOG_INF("BLE disconnected (reason 0x%02x)", reason);
	k_mutex_lock(&bt_lock, K_FOREVER);
	if (g_conn == conn) {
		bt_conn_unref(g_conn);
		g_conn = NULL;
		g_conn_mac[0] = '\0';
		g_conn_name[0] = '\0';
	}
	k_mutex_unlock(&bt_lock);
	k_work_submit(&adv_restart_work);
	app_mark_ui_dirty();
}

BT_CONN_CB_DEFINE(bt_conn_callbacks) = {
	.connected = on_bt_connected,
	.disconnected = on_bt_disconnected,
};

int bt_audio_init(void)
{
	int err = bt_enable(NULL);

	if (err != 0) {
		LOG_ERR("bt_enable failed: %d", err);
		return err;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	g_bt_ready = true;
	start_advertising_internal();
	k_mutex_unlock(&bt_lock);
	LOG_INF("BLE host ready (GATT audio sink active; Classic/A2DP unsupported)");
	app_mark_ui_dirty();
	return 0;
}

int bt_audio_start_scan(void)
{
	int err;

	k_mutex_lock(&bt_lock, K_FOREVER);
	if (!g_bt_ready) {
		k_mutex_unlock(&bt_lock);
		return -ENODEV;
	}
	if (g_bt_scanning) {
		k_mutex_unlock(&bt_lock);
		return -EALREADY;
	}
	stop_advertising_internal();
	g_dev_count = 0U;
	memset(g_devs, 0, sizeof(g_devs));
	k_mutex_unlock(&bt_lock);

	err = bt_le_scan_start(BT_LE_SCAN_ACTIVE, ble_scan_cb);
	if (err != 0) {
		LOG_WRN("bt_le_scan_start failed: %d", err);
		k_work_submit(&adv_restart_work);
		return err;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	g_bt_scanning = true;
	k_mutex_unlock(&bt_lock);

	k_work_reschedule(&scan_timeout_work, K_MSEC(BT_SCAN_TIMEOUT_MS));
	app_mark_ui_dirty();
	return 0;
}

int bt_audio_stop_scan(void)
{
	int err = 0;

	k_work_cancel_delayable(&scan_timeout_work);

	k_mutex_lock(&bt_lock, K_FOREVER);
	if (!g_bt_scanning) {
		k_mutex_unlock(&bt_lock);
		return 0;
	}
	g_bt_scanning = false;
	k_mutex_unlock(&bt_lock);

	err = bt_le_scan_stop();
	if (err != 0 && err != -EALREADY) {
		LOG_WRN("bt_le_scan_stop failed: %d", err);
	}
	k_work_submit(&adv_restart_work);
	app_mark_ui_dirty();
	return 0;
}

int bt_audio_connect(const char *mac, uint8_t addr_type)
{
	bt_addr_le_t peer = { 0 };
	struct bt_conn *new_conn = NULL;
	int err;

	if (mac == NULL || mac[0] == '\0') {
		return -EINVAL;
	}
	if (!g_bt_ready) {
		return -ENODEV;
	}

	err = bt_addr_from_str(mac, &peer.a);
	if (err != 0) {
		return err;
	}
	peer.type = (addr_type <= BT_ADDR_LE_RANDOM_ID) ? addr_type : BT_ADDR_LE_PUBLIC;

	(void)bt_audio_stop_scan();
	(void)bt_audio_disconnect();

	err = bt_conn_le_create(&peer, BT_CONN_LE_CREATE_CONN,
				BT_LE_CONN_PARAM_DEFAULT, &new_conn);
	if (err != 0) {
		LOG_WRN("bt_conn_le_create(%s) failed: %d", mac, err);
		return err;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	if (g_conn != NULL) {
		bt_conn_unref(g_conn);
	}
	g_conn = new_conn;
	strncpy(g_conn_mac, mac, sizeof(g_conn_mac) - 1U);
	g_conn_mac[sizeof(g_conn_mac) - 1U] = '\0';
	k_mutex_unlock(&bt_lock);
	app_mark_ui_dirty();
	return 0;
}

int bt_audio_disconnect(void)
{
	struct bt_conn *conn;
	int err;

	k_mutex_lock(&bt_lock, K_FOREVER);
	conn = (g_conn != NULL) ? bt_conn_ref(g_conn) : NULL;
	k_mutex_unlock(&bt_lock);

	if (conn == NULL) {
		return -ENOTCONN;
	}

	err = bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
	bt_conn_unref(conn);
	app_mark_ui_dirty();
	return err;
}

bool bt_audio_a2dp_supported(void)
{
	return false;
}

int bt_audio_push_pcm(const int16_t *pcm, size_t frames, uint8_t volume)
{
	ARG_UNUSED(pcm);
	ARG_UNUSED(frames);
	ARG_UNUSED(volume);
	return -ENOTSUP;
}

void bt_audio_get_status(struct app_status_snapshot *out)
{
	if (out == NULL) {
		return;
	}

	k_mutex_lock(&bt_lock, K_FOREVER);
	out->bt_ready = g_bt_ready;
	out->bt_classic_supported = false;
	out->bt_scanning = g_bt_scanning;
	out->bt_connected = (g_conn != NULL);
	out->bt_a2dp_streaming = false;
	out->bt_rx_pkts = g_ble_rx_pkts;
	out->bt_rx_bytes = g_ble_rx_bytes;
	snprintf(out->bt_conn_mac, sizeof(out->bt_conn_mac), "%s", g_conn_mac);
	snprintf(out->bt_conn_name, sizeof(out->bt_conn_name), "%s", g_conn_name);
	out->bt_dev_count = g_dev_count;
	memcpy(out->bt_devs, g_devs, g_dev_count * sizeof(g_devs[0]));
	k_mutex_unlock(&bt_lock);
}
