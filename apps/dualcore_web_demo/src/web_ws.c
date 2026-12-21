/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * WebSocket /ws: the board pushes JSON objects that the page merges into its state.
 *
 * Every message carries the "fast" fields. Groups "state", "slow" (1 Hz telemetry) and
 * "bt_devs" are added only when they changed, touch records as "touch_ev" as soon as they
 * happen. A new (or previously throttled) client gets every group plus "touch_history".
 *
 * Client text messages: "/api/...?query\nbody" (same commands as the POST routes, except
 * audio song/stream), "ping" (answered with {"pong":1}) and "a<count>" (messages received
 * so far). Binary messages are live microphone PCM (48 kHz mono int16) for the stream
 * ring. The count bounds unread data to WS_WINDOW messages, and a client that sends
 * nothing for WS_IDLE_MS is dropped.
 */

#include "web_server.h"
#include "web_internal.h"
#include "app_state.h"
#include "audio_dsp.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/websocket.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#define WS_MAX_CLIENTS   4
#define WS_RX_BUF_SIZE   2048
#define WS_MIC_MAX_SAMPLES (AUDIO_SAMPLE_RATE_HZ / 5U) /* 200 ms of latency at most */
#define WS_MSG_SIZE      10240
#define WS_GROUP_SIZE    3072
#define WS_STACK_SIZE    6144
#define WS_POLL_MS       10
#define WS_PUSH_MS       66   /* about 15 Hz */
#define WS_MIN_GAP_MS    20   /* between event-driven pushes */
#define WS_SLOW_MS       1000
#define WS_SEND_MS       20
#define WS_WINDOW        30U  /* messages the client has not acknowledged yet */
#define WS_IDLE_MS       8000

BUILD_ASSERT(CONFIG_WEBSOCKET_MAX_CONTEXTS > WS_MAX_CLIENTS,
	     "a spare context lets the upgrade callback reject extra clients");

struct ws_client {
	atomic_t active; /* set by the HTTP server thread, cleared by the ws thread */
	int fd;
	uint8_t buf_idx;
	bool need_full;
	uint32_t sent;
	uint32_t acked;
	int64_t last_rx_ms;
	size_t msg_len;
	struct pcm_ingest_state mic;
	char msg[WS_RX_BUF_SIZE] __aligned(4);
};

/* Bounded JSON writer */
struct jbuf {
	char *p;
	size_t cap;
	size_t len;
};

struct ws_group {
	size_t len;
	bool changed;
	char text[WS_GROUP_SIZE];
};

#define PSRAM __attribute__((section(".ext_ram.bss")))

/* One spare receive buffer: the server registers the socket before asking us. */
static uint8_t PSRAM ws_rx_buf[WS_MAX_CLIENTS + 1][WS_RX_BUF_SIZE];
static struct ws_client PSRAM clients[WS_MAX_CLIENTS];
static struct app_status_snapshot PSRAM snap;
static struct ws_group PSRAM grp_state, grp_slow, grp_bt, grp_wifi;
static char PSRAM scratch[WS_GROUP_SIZE];
static char PSRAM delta_msg[WS_MSG_SIZE];
static char PSRAM full_msg[WS_MSG_SIZE];

static K_SEM_DEFINE(ws_wake, 0, 1);
static K_SEM_DEFINE(ws_start_sem, 0, 1);
static atomic_t touch_flag;

static int ws_upgrade_cb(int ws_sock, struct http_request_ctx *request_ctx, void *user_data);

static struct http_resource_detail_websocket ws_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_WEBSOCKET,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
	.cb = ws_upgrade_cb,
	.data_buffer = ws_rx_buf[0],
	.data_buffer_len = WS_RX_BUF_SIZE,
};

HTTP_RESOURCE_DEFINE(web_ws_res, web_http, "/ws", &ws_detail);

/**
 * @brief Accept an upgraded connection (runs on the HTTP server thread).
 * @param ws_sock WebSocket descriptor.
 * @param request_ctx Unused.
 * @param user_data Unused.
 * @return 0 if taken over, -ENOSPC when all client slots are busy.
 */
static int ws_upgrade_cb(int ws_sock, struct http_request_ctx *request_ctx, void *user_data)
{
	uint8_t used_buf = (uint8_t)((ws_detail.data_buffer - &ws_rx_buf[0][0]) /
				     WS_RX_BUF_SIZE);
	struct ws_client *slot = NULL;

	ARG_UNUSED(request_ctx);
	ARG_UNUSED(user_data);
	web_thread_prepare();

	for (size_t i = 0; i < WS_MAX_CLIENTS; i++) {
		if (atomic_get(&clients[i].active) == 0) {
			slot = &clients[i];
			break;
		}
	}
	if (slot == NULL) {
		return -ENOSPC;
	}

	slot->fd = ws_sock;
	slot->buf_idx = used_buf;
	slot->need_full = true;
	slot->sent = 0U;
	slot->acked = 0U;
	slot->msg_len = 0U;
	slot->mic = (struct pcm_ingest_state){ .is_stream = true };
	slot->last_rx_ms = k_uptime_get();
	atomic_set(&slot->active, 1);

	/* Point the resource at a receive buffer no active client owns. */
	for (uint8_t b = 0U; b <= WS_MAX_CLIENTS; b++) {
		bool busy = false;

		for (size_t i = 0; i < WS_MAX_CLIENTS; i++) {
			if (atomic_get(&clients[i].active) != 0 && clients[i].buf_idx == b) {
				busy = true;
			}
		}
		if (!busy) {
			ws_detail.data_buffer = ws_rx_buf[b];
			break;
		}
	}

	k_sem_give(&ws_wake);
	return 0;
}

/**
 * @brief Close a client and free its slot.
 * @param c Client.
 */
static void ws_drop(struct ws_client *c)
{
	(void)websocket_unregister(c->fd);
	atomic_set(&c->active, 0);
}

/**
 * @brief Send one text message; drop the client if it cannot take it in time.
 * @param c Client.
 * @param msg Message.
 * @param len Length in bytes.
 */
static void ws_send(struct ws_client *c, const char *msg, size_t len)
{
	if (websocket_send_msg(c->fd, (const uint8_t *)msg, len, WEBSOCKET_OPCODE_DATA_TEXT,
			       false, true, WS_SEND_MS) < 0) {
		ws_drop(c);
		return;
	}
	c->sent++;
}

/**
 * @brief Execute one client text message.
 * @param c Client that sent it.
 * @return True when board state may have changed.
 */
static bool ws_handle_message(struct ws_client *c)
{
	char *body;
	char *query;
	const char *reply;

	if (c->msg[0] == 'a') {
		c->acked = (uint32_t)strtoul(&c->msg[1], NULL, 10);
		return false;
	}
	if (strcmp(c->msg, "ping") == 0) {
		ws_send(c, "{\"pong\":1}", 10U);
		return false;
	}
	if (strncmp(c->msg, "/api/", 5) != 0) {
		return false;
	}

	body = strchr(c->msg, '\n');
	if (body != NULL) {
		*body++ = '\0';
	}
	query = strchr(c->msg, '?');
	if (query != NULL) {
		*query++ = '\0';
	}
	(void)web_command(c->msg, (query != NULL) ? query : "", (body != NULL) ? body : "",
			  &reply);
	return true;
}

/**
 * @brief Drain the pending data of one client without blocking.
 * @param c Client.
 * @return True when a command was executed.
 */
static bool ws_receive(struct ws_client *c)
{
	bool changed = false;

	for (int n = 0; n < 16 && atomic_get(&c->active) != 0; n++) {
		uint32_t type = 0U;
		uint64_t remaining = 0U;
		int len = websocket_recv_msg(c->fd, (uint8_t *)&c->msg[c->msg_len],
					     sizeof(c->msg) - 1U - c->msg_len,
					     &type, &remaining, 0);

		if (len == -EAGAIN) {
			break;
		}
		if (len < 0 || (type & WEBSOCKET_FLAG_CLOSE) != 0U) {
			ws_drop(c);
			break;
		}
		c->last_rx_ms = k_uptime_get();
		if ((type & WEBSOCKET_FLAG_PING) != 0U) {
			(void)websocket_send_msg(c->fd, (const uint8_t *)&c->msg[c->msg_len],
						 (size_t)len, WEBSOCKET_OPCODE_PONG,
						 false, true, WS_SEND_MS);
			continue;
		}
		if ((type & WEBSOCKET_FLAG_BINARY) != 0U) {
			web_pcm_ingest(&c->mic, (uint8_t *)c->msg, (size_t)len);
			audio_stream_limit(WS_MIC_MAX_SAMPLES);
			continue;
		}
		c->msg_len += (size_t)len;
		if (remaining > 0U) {
			if (c->msg_len >= sizeof(c->msg) - 1U) {
				ws_drop(c); /* message too long */
				break;
			}
			continue;
		}
		c->msg[c->msg_len] = '\0';
		c->msg_len = 0U;
		changed |= ws_handle_message(c);
	}
	return changed;
}

/**
 * @brief Append formatted text; on overflow the buffer is marked full.
 * @param j Writer.
 * @param fmt printf format.
 */
static __printf_like(2, 3) void jadd(struct jbuf *j, const char *fmt, ...)
{
	va_list ap;
	int n;

	if (j->len >= j->cap) {
		return;
	}
	va_start(ap, fmt);
	n = vsnprintf(j->p + j->len, j->cap - j->len, fmt, ap);
	va_end(ap);
	j->len = (n < 0) ? j->cap : MIN(j->len + (size_t)n, j->cap);
}

#define JBOOL(v) ((v) ? "true" : "false")

static void build_state(struct jbuf *j)
{
	char tft[TFT_MSG_MAX_LEN * 2U];
	char song[SONG_NAME_MAX_LEN * 2U];
	char bt_name[64];

	web_json_escape(tft, sizeof(tft), snap.tft_msg);
	web_json_escape(song, sizeof(song), snap.song_name);
	web_json_escape(bt_name, sizeof(bt_name), snap.bt_conn_name);

	jadd(j, ",\"link_up\":%s,\"speed\":\"%s\",\"ip\":\"%s\",\"gw\":\"%s\","
		"\"lp_wdt_alert\":%s,\"smp_supported\":%s,\"tft_msg\":\"%s\","
		"\"oled_custom_mode\":%s,\"touch_pressed\":%s,\"touch_x\":%d,\"touch_y\":%d,"
		"\"touch_count\":%u,\"boot_btn_count\":%u",
	     JBOOL(snap.link_up), snap.speed_str, snap.ip_str, snap.gw_str,
	     JBOOL(snap.lp_wdt_alert), JBOOL(snap.smp_supported), tft,
	     JBOOL(snap.oled_custom_mode), JBOOL(snap.touch_pressed), snap.touch_x,
	     snap.touch_y, snap.touch_count, snap.boot_btn_count);
	jadd(j, ",\"audio_ready\":%s,\"audio_playing\":%s,\"audio_paused\":%s,"
		"\"audio_recording\":%s,\"audio_volume\":%u,\"audio_muted\":%s,"
		"\"audio_mic_gain\":%u,\"audio_src\":%d,\"audio_out\":%d,\"rec_samples\":%u,"
		"\"rec_max_samples\":%u,\"song_samples\":%u,\"song_name\":\"%s\","
		"\"audio_rx_err\":%u,\"audio_tx_err\":%u",
	     JBOOL(snap.audio_ready), JBOOL(snap.audio_playing), JBOOL(snap.audio_paused),
	     JBOOL(snap.audio_recording), snap.audio_volume, JBOOL(snap.audio_muted),
	     snap.audio_mic_gain, (int)snap.audio_src, (int)snap.audio_out, snap.rec_samples,
	     snap.rec_max_samples, snap.song_samples, song, snap.audio_rx_err,
	     snap.audio_tx_err);
	jadd(j, ",\"bt_ready\":%s,\"bt_scanning\":%s,\"bt_connected\":%s,"
		"\"bt_conn_name\":\"%s\",\"bt_conn_mac\":\"%s\",\"led_ready\":%s,"
		"\"led_mode\":%d,\"led_r\":%u,\"led_g\":%u,\"led_b\":%u,"
		"\"led_brightness\":%u",
	     JBOOL(snap.bt_ready), JBOOL(snap.bt_scanning), JBOOL(snap.bt_connected),
	     bt_name, snap.bt_conn_mac, JBOOL(snap.led_ready), (int)snap.led_mode,
	     snap.led_r, snap.led_g, snap.led_b, snap.led_brightness);
}

static void build_slow(struct jbuf *j)
{
	jadd(j, ",\"cpu0_load_pct\":%u,\"fps\":%u,\"sram_used_bytes\":%u,"
		"\"sram_total_bytes\":%u,\"psram_used_bytes\":%u,\"psram_total_bytes\":%u,"
		"\"lp_heartbeats\":%u,\"lp_wdt_timeouts\":%u,\"lp_wdt_reason\":%u,\"lp_last_fault\":\"%s\",\"ping_ok\":%u,\"ping_fail\":%u,\"last_rtt_ms\":%lld,"
		"\"fft_us\":%u,\"pitch_us\":%u",
	     snap.cpu0_load_pct, snap.fps, snap.sram_used_bytes, snap.sram_total_bytes,
	     snap.psram_used_bytes, snap.psram_total_bytes, snap.lp_heartbeats,
	     snap.lp_wdt_timeouts, snap.lp_wdt_reason,
	     snap.lp_last_fault, snap.ping_ok,
	     snap.ping_fail, (long long)snap.last_rtt_ms, snap.fft_us, snap.pitch_us);
}

static void build_bt_devs(struct jbuf *j)
{
	jadd(j, ",\"bt_devs\":[");
	for (size_t i = 0; i < snap.bt_dev_count; i++) {
		const struct bt_dev_info *d = &snap.bt_devs[i];
		char name[64];

		web_json_escape(name, sizeof(name), d->name);
		jadd(j, "%s{\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d,\"type\":%u}",
		     (i == 0U) ? "" : ",", d->mac, name, (int)d->rssi,
		     (unsigned int)d->addr_type);
	}
	jadd(j, "]");
}

static void build_wifi(struct jbuf *j)
{
	j->len = MIN(j->len + web_wifi_json(j->p + j->len, j->cap - j->len), j->cap);
}

/**
 * @brief Render a group and record whether it differs from the last rendering.
 * @param g Group cache.
 * @param build Renderer.
 */
static void group_update(struct ws_group *g, void (*build)(struct jbuf *j))
{
	struct jbuf j = { .p = scratch, .cap = sizeof(scratch) };

	build(&j);
	g->changed = false;
	if (j.len >= j.cap) {
		return; /* keep the previous valid text */
	}
	g->changed = (j.len != g->len) || memcmp(g->text, scratch, j.len) != 0;
	if (g->changed) {
		memcpy(g->text, scratch, j.len + 1U);
		g->len = j.len;
	}
}

/**
 * @brief Append touch records, newest @p count of the snapshot history.
 * @param j Writer.
 * @param key JSON key.
 * @param count Number of records.
 */
static void add_touch(struct jbuf *j, const char *key, size_t count)
{
	size_t first = snap.touch_hist_len - count;

	jadd(j, ",\"%s\":[", key);
	for (size_t i = first; i < snap.touch_hist_len; i++) {
		const struct touch_event_rec *ev = &snap.touch_hist[i];

		jadd(j, "%s{\"x\":%d,\"y\":%d,\"pressed\":%s,\"uptime_ms\":%lld}",
		     (i == first) ? "" : ",", ev->x, ev->y, JBOOL(ev->pressed),
		     (long long)ev->uptime_ms);
	}
	jadd(j, "]");
}

/**
 * @brief Render the message for one kind of client.
 * @param j Writer.
 * @param full True for every group and the whole touch history.
 * @param touch_new Touch records added since the previous push.
 */
static void build_message(struct jbuf *j, bool full, size_t touch_new)
{
	jadd(j, "{\"hp_uptime_ms\":%lld,\"fft_peak_hz\":%u,\"pitch_hz\":%u,\"fft_db\":%d,"
		"\"fft_bins\":[",
	     (long long)snap.hp_uptime_ms, snap.fft_peak_hz, (unsigned int)snap.pitch_hz,
	     (int)snap.fft_db);
	for (size_t i = 0; i < FFT_NUM_BINS; i++) {
		jadd(j, "%s%u", (i == 0U) ? "" : ",", snap.fft_bins[i]);
	}
	jadd(j, "]%s%s%s%s",
	     (full || grp_state.changed) ? grp_state.text : "",
	     (full || grp_slow.changed) ? grp_slow.text : "",
	     (full || grp_bt.changed) ? grp_bt.text : "",
	     (full || grp_wifi.changed) ? grp_wifi.text : "");
	if (full) {
		add_touch(j, "touch_history", snap.touch_hist_len);
	} else if (touch_new > 0U) {
		add_touch(j, "touch_ev", touch_new);
	}
	jadd(j, "}");
}

/**
 * @brief Take a snapshot and push it to every client that can receive.
 * @param now Current uptime in milliseconds.
 */
static void ws_push(int64_t now)
{
	static int64_t next_slow_ms;
	static uint32_t touch_seq;
	struct jbuf delta = { .p = delta_msg, .cap = sizeof(delta_msg) };
	struct jbuf full = { .p = full_msg, .cap = sizeof(full_msg) };
	size_t touch_new;

	app_get_status_snapshot(&snap);
	group_update(&grp_state, build_state);
	group_update(&grp_bt, build_bt_devs);
	group_update(&grp_wifi, build_wifi);
	if (now >= next_slow_ms) {
		next_slow_ms = now + WS_SLOW_MS;
		group_update(&grp_slow, build_slow);
	} else {
		grp_slow.changed = false;
	}
	touch_new = MIN((size_t)(snap.touch_hist_seq - touch_seq), snap.touch_hist_len);
	touch_seq = snap.touch_hist_seq;

	build_message(&delta, false, touch_new);

	for (size_t i = 0; i < WS_MAX_CLIENTS; i++) {
		struct ws_client *c = &clients[i];

		if (atomic_get(&c->active) == 0) {
			continue;
		}
		if (c->sent - c->acked >= WS_WINDOW) {
			c->need_full = true; /* slow reader: resynchronize later */
			continue;
		}
		if (c->need_full) {
			if (full.len == 0U) {
				build_message(&full, true, 0U);
			}
			if (full.len < full.cap) {
				c->need_full = false;
				ws_send(c, full_msg, full.len);
			}
		} else if (delta.len < delta.cap) {
			ws_send(c, delta_msg, delta.len);
		}
	}
}

/**
 * @brief WebSocket thread: receive commands and push state.
 */
static void ws_thread(void *p1, void *p2, void *p3)
{
	int64_t last_push = 0;
	bool force = false;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	k_sem_take(&ws_start_sem, K_FOREVER);

	while (1) {
		int64_t now;
		bool any = false;

		(void)k_sem_take(&ws_wake, K_MSEC(WS_POLL_MS));
		now = k_uptime_get();

		for (size_t i = 0; i < WS_MAX_CLIENTS; i++) {
			struct ws_client *c = &clients[i];

			if (atomic_get(&c->active) == 0) {
				continue;
			}
			force |= ws_receive(c);
			if (atomic_get(&c->active) != 0 && now - c->last_rx_ms > WS_IDLE_MS) {
				ws_drop(c);
			}
			any |= (atomic_get(&c->active) != 0);
		}
		force |= atomic_clear(&touch_flag) != 0;

		if (any && (now - last_push >= WS_PUSH_MS ||
			    (force && now - last_push >= WS_MIN_GAP_MS))) {
			last_push = now;
			force = false;
			ws_push(now);
		}
	}
}

K_THREAD_DEFINE(dualcore_ws_tid, WS_STACK_SIZE, ws_thread, NULL, NULL, NULL,
		WEB_PRIORITY, 0, 0);

void web_ws_start(void)
{
	k_sem_give(&ws_start_sem);
}

void web_server_notify_touch(void)
{
	atomic_set(&touch_flag, 1);
	k_sem_give(&ws_wake);
}
