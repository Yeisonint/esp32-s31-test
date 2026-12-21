/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "web_server.h"
#include "web_internal.h"
#include "app_state.h"
#include "audio_dsp.h"
#include "bt_audio.h"
#include "docs_bundle.h"
#include "led_ctrl.h"
#include "wifi_ctrl.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>

#include <zephyr/kernel.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#define JSON_BUF_SIZE    10240
#define PCM_CHUNK_BYTES  2048
#define WEB_BODY_MAX     512
#define WEB_SEND_TIMEOUT_S 5
#define WEB_TLS_TAG      1

/* Gzip-compressed portal page, generated at build time from web/index.html. */
static const uint8_t index_html_gz[] = {
#include "web/index.html.gz.inc"
};

static char index_etag[16];

/* Self-signed server certificate and key, generated at build time (scripts/gen_tls_cert.sh). */
static const uint8_t tls_cert[] = {
#include "web/tls_cert.der.inc"
};
static const uint8_t tls_key[] = {
#include "web/tls_key.der.inc"
};

static char __attribute__((section(".ext_ram.bss"))) json_buf[JSON_BUF_SIZE];
static uint8_t __attribute__((section(".ext_ram.bss"))) pcm_rx_buf[PCM_CHUNK_BYTES];

/* State of the request a route is currently serving (one client per route at a time). */
struct web_req {
	struct pcm_ingest_state pcm;
	bool started;
	uint16_t body_len;
	char body[WEB_BODY_MAX];
};

struct web_route;

typedef void (*web_handler_t)(struct http_client_ctx *client, const struct web_route *route,
			      const struct http_request_ctx *req_ctx, bool final,
			      struct http_response_ctx *rsp);

struct web_route {
	struct http_resource_detail_dynamic detail;
	enum http_method method;
	const char *path;
	web_handler_t handler;
	struct web_req *req;
};

/**
 * @brief Escape special JSON characters in source string.
 * @param dst Destination buffer pointer.
 * @param dst_len Destination buffer length.
 * @param src Source string pointer.
 * @return Number of characters written.
 */
size_t web_json_escape(char *dst, size_t dst_len, const char *src)
{
	size_t j = 0;

	if (dst_len == 0U) {
		return 0U;
	}
	for (size_t i = 0; src[i] != '\0' && (j + 6U) < dst_len; i++) {
		unsigned char c = (unsigned char)src[i];

		if (c == '\"' || c == '\\') {
			dst[j++] = '\\';
			dst[j++] = (char)c;
		} else if (c == '\n') {
			dst[j++] = '\\';
			dst[j++] = 'n';
		} else if (c == '\r') {
			continue;
		} else if (c >= 0x20U) {
			dst[j++] = (char)c;
		}
	}
	dst[j] = '\0';
	return j;
}

/**
 * @brief Compute the FNV-1a 32-bit ETag of the embedded gzip page.
 */
static void index_etag_init(void)
{
	uint32_t h = 2166136261U;

	for (size_t i = 0; i < sizeof(index_html_gz); i++) {
		h ^= index_html_gz[i];
		h *= 16777619U;
	}
	snprintf(index_etag, sizeof(index_etag), "\"%08x\"", (unsigned int)h);
}

static int hex_nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return 10 + (c - 'a');
	}
	if (c >= 'A' && c <= 'F') {
		return 10 + (c - 'A');
	}
	return -1;
}

/**
 * @brief Extract and URL-decode a key=value parameter from a query or form string.
 * @param params Amperstand-delimited key=value string.
 * @param key Parameter name to match.
 * @param out Destination buffer for decoded value.
 * @param out_len Size of destination buffer.
 * @return True if key was found, false otherwise.
 */
static bool param_get(const char *params, const char *key, char *out, size_t out_len)
{
	size_t klen;
	const char *p;

	if (params == NULL || key == NULL || out == NULL || out_len == 0U) {
		return false;
	}
	klen = strlen(key);
	p = params;

	while (*p != '\0') {
		const char *eq;
		const char *amp = strchr(p, '&');
		size_t seg_len = (amp != NULL) ? (size_t)(amp - p) : strlen(p);

		eq = memchr(p, '=', seg_len);
		if (eq != NULL && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			const char *v = eq + 1;
			size_t vlen = seg_len - klen - 1U;
			size_t i = 0U;
			size_t j = 0U;

			while (i < vlen && (j + 1U) < out_len) {
				if (v[i] == '+') {
					out[j++] = ' ';
					i++;
				} else if (v[i] == '%' && (i + 2U) < vlen) {
					int hi = hex_nibble(v[i + 1U]);
					int lo = hex_nibble(v[i + 2U]);

					if (hi >= 0 && lo >= 0) {
						out[j++] = (char)((hi << 4) | lo);
						i += 3U;
					} else {
						out[j++] = v[i++];
					}
				} else {
					out[j++] = v[i++];
				}
			}
			out[j] = '\0';
			return true;
		}
		if (amp == NULL) {
			break;
		}
		p = amp + 1;
	}
	return false;
}

static struct app_status_snapshot __attribute__((section(".ext_ram.bss"))) ws_snap;

/**
 * @brief Render the full system status (/api/status) into json_buf.
 * @return JSON length in bytes, or -ENOMEM when it does not fit.
 */
static int build_status_json(void)
{
	char esc_tft[TFT_MSG_MAX_LEN * 2U];
	char esc_song[SONG_NAME_MAX_LEN * 2U];
	char esc_bt_name[64];
	int off;
	size_t i;

	app_get_status_snapshot(&ws_snap);
	web_json_escape(esc_tft, sizeof(esc_tft), ws_snap.tft_msg);
	web_json_escape(esc_song, sizeof(esc_song), ws_snap.song_name);
	web_json_escape(esc_bt_name, sizeof(esc_bt_name), ws_snap.bt_conn_name);

	off = snprintf(
		json_buf, sizeof(json_buf),
		"{\"hp_uptime_ms\":%lld,\"lp_heartbeats\":%u,\"lp_last_seen_ms\":%lld,"
		"\"lp_uptime_s\":%u,\"lp_wdt_timeouts\":%u,\"lp_wdt_alert\":%s,"
		"\"lp_wdt_reason\":%u,"
		"\"lp_max_silent_s\":[%u,%u,%u],\"lp_last_fault\":\"%s\","
		"\"boot_btn_count\":%u,\"smp_supported\":%s,"
		"\"cpu0_load_pct\":%u,\"fps\":%u,"
		"\"sram_used_bytes\":%u,\"sram_total_bytes\":%u,"
		"\"psram_used_bytes\":%u,\"psram_total_bytes\":%u,"
		"\"tft_ready\":%s,\"oled_ready\":%s,\"touch_ready\":%s,"
		"\"link_up\":%s,\"speed\":\"%s\",\"ip\":\"%s\",\"gw\":\"%s\","
		"\"ping_ok\":%u,\"ping_fail\":%u,\"last_rtt_ms\":%lld,"
		"\"eth_rx_bytes\":%llu,\"eth_tx_bytes\":%llu,"
		"\"eth_rx_pkts\":%u,\"eth_tx_pkts\":%u,"
		"\"tft_msg\":\"%s\",\"oled_custom_mode\":%s,"
		"\"touch_pressed\":%s,\"touch_x\":%d,\"touch_y\":%d,\"touch_count\":%u,"
		"\"audio_ready\":%s,\"audio_playing\":%s,\"audio_paused\":%s,"
		"\"audio_recording\":%s,\"audio_volume\":%u,\"audio_muted\":%s,"
		"\"audio_mic_gain\":%u,\"audio_src\":%d,\"audio_out\":%d,"
		"\"rec_samples\":%u,\"rec_max_samples\":%u,"
		"\"song_samples\":%u,\"song_max_samples\":%u,\"song_pos\":%u,\"song_name\":\"%s\","
		"\"stream_buffered_ms\":%u,\"audio_rx_err\":%u,\"audio_tx_err\":%u,"
		"\"fft_peak_hz\":%u,\"pitch_hz\":%u,\"pitch_us\":%u,"
		"\"fft_db\":%d,\"fft_us\":%u,"
		"\"bt_ready\":%s,\"bt_classic_supported\":%s,\"bt_scanning\":%s,"
		"\"bt_connected\":%s,\"bt_a2dp_streaming\":%s,"
		"\"bt_rx_pkts\":%u,\"bt_rx_bytes\":%u,"
		"\"bt_conn_name\":\"%s\",\"bt_conn_mac\":\"%s\","
		"\"led_ready\":%s,\"led_mode\":%d,\"led_r\":%u,\"led_g\":%u,"
		"\"led_b\":%u,\"led_brightness\":%u,\"fft_bins\":[",
		(long long)ws_snap.hp_uptime_ms, ws_snap.lp_heartbeats, (long long)ws_snap.lp_last_seen_ms,
		ws_snap.lp_uptime_s, ws_snap.lp_wdt_timeouts, ws_snap.lp_wdt_alert ? "true" : "false",
		ws_snap.lp_wdt_reason, ws_snap.lp_max_silent_s[0], ws_snap.lp_max_silent_s[1],
		ws_snap.lp_max_silent_s[2], ws_snap.lp_last_fault,
		ws_snap.boot_btn_count, ws_snap.smp_supported ? "true" : "false",
		ws_snap.cpu0_load_pct, ws_snap.fps,
		ws_snap.sram_used_bytes, ws_snap.sram_total_bytes,
		ws_snap.psram_used_bytes, ws_snap.psram_total_bytes,
		ws_snap.tft_ready ? "true" : "false",
		ws_snap.oled_ready ? "true" : "false",
		ws_snap.touch_ready ? "true" : "false",
		ws_snap.link_up ? "true" : "false",
		ws_snap.speed_str, ws_snap.ip_str, ws_snap.gw_str,
		ws_snap.ping_ok, ws_snap.ping_fail, (long long)ws_snap.last_rtt_ms,
		(unsigned long long)ws_snap.eth_rx_bytes, (unsigned long long)ws_snap.eth_tx_bytes,
		ws_snap.eth_rx_pkts, ws_snap.eth_tx_pkts,
		esc_tft, ws_snap.oled_custom_mode ? "true" : "false",
		ws_snap.touch_pressed ? "true" : "false",
		ws_snap.touch_x, ws_snap.touch_y, ws_snap.touch_count,
		ws_snap.audio_ready ? "true" : "false",
		ws_snap.audio_playing ? "true" : "false",
		ws_snap.audio_paused ? "true" : "false",
		ws_snap.audio_recording ? "true" : "false",
		ws_snap.audio_volume, ws_snap.audio_muted ? "true" : "false",
		ws_snap.audio_mic_gain, (int)ws_snap.audio_src, (int)ws_snap.audio_out,
		ws_snap.rec_samples, ws_snap.rec_max_samples,
		ws_snap.song_samples, ws_snap.song_max_samples, ws_snap.song_pos, esc_song,
		ws_snap.stream_buffered_ms, ws_snap.audio_rx_err, ws_snap.audio_tx_err,
		ws_snap.fft_peak_hz, (unsigned int)ws_snap.pitch_hz, ws_snap.pitch_us,
		(int)ws_snap.fft_db, ws_snap.fft_us,
		ws_snap.bt_ready ? "true" : "false",
		ws_snap.bt_classic_supported ? "true" : "false",
		ws_snap.bt_scanning ? "true" : "false",
		ws_snap.bt_connected ? "true" : "false",
		ws_snap.bt_a2dp_streaming ? "true" : "false",
		ws_snap.bt_rx_pkts, ws_snap.bt_rx_bytes,
		esc_bt_name, ws_snap.bt_conn_mac,
		ws_snap.led_ready ? "true" : "false",
		(int)ws_snap.led_mode, ws_snap.led_r, ws_snap.led_g, ws_snap.led_b, ws_snap.led_brightness);

	for (i = 0U; i < FFT_NUM_BINS && off > 0 && (size_t)off < sizeof(json_buf) - 16U; i++) {
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off,
				"%s%u", (i == 0U) ? "" : ",", ws_snap.fft_bins[i]);
	}

	if (off > 0 && (size_t)off < sizeof(json_buf) - 32U) {
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off, "],\"bt_devs\":[");
	}
	for (i = 0U; i < ws_snap.bt_dev_count && off > 0 && (size_t)off < sizeof(json_buf) - 128U; i++) {
		const struct bt_dev_info *d = &ws_snap.bt_devs[i];
		char esc_dev[64];

		web_json_escape(esc_dev, sizeof(esc_dev), d->name);
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off,
				"%s{\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d,\"classic\":%s,\"type\":%u}",
				(i == 0U) ? "" : ",",
				d->mac, esc_dev, (int)d->rssi,
				d->is_classic ? "true" : "false", (unsigned int)d->addr_type);
	}

	if (off > 0 && (size_t)off < sizeof(json_buf) - 32U) {
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off, "],\"touch_history\":[");
	}
	for (i = 0U; i < ws_snap.touch_hist_len && off > 0 && (size_t)off < sizeof(json_buf) - 96U; i++) {
		const struct touch_event_rec *ev = &ws_snap.touch_hist[i];

		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off,
				"%s{\"x\":%d,\"y\":%d,\"pressed\":%s,\"uptime_ms\":%lld}",
				(i == 0U) ? "" : ",",
				ev->x, ev->y, ev->pressed ? "true" : "false",
				(long long)ev->uptime_ms);
	}

	if (off > 0 && (size_t)off < sizeof(json_buf) - 4U) {
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off, "]");
		off += (int)web_wifi_json(json_buf + off, sizeof(json_buf) - (size_t)off);
	}

	if (off > 0 && (size_t)off < sizeof(json_buf) - 2U) {
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off, "}");
		return off;
	}
	return -ENOMEM;
}

size_t web_wifi_json(char *dst, size_t cap)
{
	static const char *const states[] = {
		"off", "idle", "connecting", "connected", "failed",
	};
	static struct wifi_ctrl_status __attribute__((section(".ext_ram.bss"))) st;
	static K_MUTEX_DEFINE(st_lock); /* HTTP and WebSocket threads */
	char esc[WIFI_CTRL_SSID_LEN * 2U + 8U];
	size_t off;

	k_mutex_lock(&st_lock, K_FOREVER);
	wifi_ctrl_get_status(&st);
	web_json_escape(esc, sizeof(esc), st.ssid);
	off = (size_t)snprintf(dst, cap,
			       ",\"wifi_state\":\"%s\",\"wifi_scanning\":%s,"
			       "\"wifi_saved\":%s,\"wifi_ssid\":\"%s\",\"wifi_ip\":\"%s\","
			       "\"wifi_aps\":[",
			       states[st.state], st.scanning ? "true" : "false",
			       st.saved ? "true" : "false", esc, st.ip);
	for (size_t i = 0U; i < st.ap_count && off < cap; i++) {
		web_json_escape(esc, sizeof(esc), st.aps[i].ssid);
		off += (size_t)snprintf(dst + off, cap - off,
					"%s{\"ssid\":\"%s\",\"rssi\":%d,\"sec\":%u}",
					(i == 0U) ? "" : ",", esc, (int)st.aps[i].rssi,
					(unsigned int)st.aps[i].security);
	}
	k_mutex_unlock(&st_lock);

	if (off < cap) {
		off += (size_t)snprintf(dst + off, cap - off, "]");
	}
	return MIN(off, cap);
}

static void put_le16(uint8_t *dst, uint16_t v)
{
	dst[0] = (uint8_t)(v & 0xFFU);
	dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *dst, uint32_t v)
{
	dst[0] = (uint8_t)(v & 0xFFU);
	dst[1] = (uint8_t)((v >> 8) & 0xFFU);
	dst[2] = (uint8_t)((v >> 16) & 0xFFU);
	dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

void web_pcm_ingest(struct pcm_ingest_state *st, uint8_t *buf, size_t len)
{
	size_t pairs;

	if (len == 0U) {
		return;
	}
	if (st->has_carry) {
		int16_t s = (int16_t)((uint16_t)st->carry | ((uint16_t)buf[0] << 8));

		if (st->is_stream) {
			(void)audio_stream_push(&s, 1U);
		} else {
			(void)audio_song_append(&s, 1U);
		}
		st->has_carry = false;
		len--;
		/* keep the int16 access below aligned */
		memmove(buf, buf + 1, len);
	}

	pairs = len / 2U;
	if (pairs > 0U) {
		if (st->is_stream) {
			(void)audio_stream_push((const int16_t *)buf, pairs);
		} else {
			(void)audio_song_append((const int16_t *)buf, pairs);
		}
	}
	if ((len & 1U) != 0U) {
		st->carry = buf[len - 1U];
		st->has_carry = true;
	}
}

/**
 * @brief Ingest a received body fragment of any size and alignment.
 * @param st Carry state.
 * @param data Fragment bytes inside the HTTP client buffer.
 * @param len Fragment length.
 */
static void ingest_pcm_body(struct pcm_ingest_state *st, const uint8_t *data, size_t len)
{
	while (len > 0U) {
		size_t n = MIN(len, sizeof(pcm_rx_buf));

		/* int16 access below needs an aligned source */
		memcpy(pcm_rx_buf, data, n);
		web_pcm_ingest(st, pcm_rx_buf, n);
		data += n;
		len -= n;
	}
}

/**
 * @brief Apply an audio transport/mixer command.
 * @param params URL-encoded key=value list.
 */
/**
 * @brief POST /api/wifi/connect: form body ssid=&psk=&sec=.
 * @param body Request body; never taken from the query, which may be logged.
 * @return 0 or a negative errno from wifi_ctrl_connect().
 */
static int handle_wifi_connect(const char *body)
{
	char ssid[WIFI_CTRL_SSID_LEN + 2U] = "";
	char psk[WIFI_CTRL_PSK_LEN + 2U] = "";
	char sec[8] = "1";

	/* One byte of slack in each buffer: over-long values are rejected, not cut. */
	(void)param_get(body, "ssid", ssid, sizeof(ssid));
	(void)param_get(body, "psk", psk, sizeof(psk));
	(void)param_get(body, "sec", sec, sizeof(sec));
	int security = atoi(sec);

	if (security < 0 || security > UINT8_MAX) {
		return -EINVAL;
	}
	return wifi_ctrl_connect(ssid, psk, (uint8_t)security);
}

static void handle_audio_control(const char *params)
{
	char val[32];

	if (param_get(params, "cmd", val, sizeof(val))) {
		if (strcmp(val, "play") == 0) {
			audio_dsp_play();
		} else if (strcmp(val, "pause") == 0) {
			audio_dsp_pause_toggle();
		} else if (strcmp(val, "stop") == 0) {
			audio_dsp_stop();
		} else if (strcmp(val, "rec_start") == 0) {
			audio_dsp_set_record(true);
		} else if (strcmp(val, "rec_stop") == 0) {
			audio_dsp_set_record(false);
		}
	}
	if (param_get(params, "vol", val, sizeof(val))) {
		audio_dsp_set_volume((uint8_t)CLAMP(atoi(val), 0, 100));
	}
	if (param_get(params, "mute", val, sizeof(val))) {
		audio_dsp_set_mute(atoi(val) != 0);
	}
	if (param_get(params, "mic", val, sizeof(val))) {
		audio_dsp_set_mic_gain((uint8_t)CLAMP(atoi(val), 0, 100));
	}
	if (param_get(params, "src", val, sizeof(val))) {
		int s = atoi(val);

		if (s >= 0 && s <= (int)AUDIO_SRC_STREAM) {
			audio_dsp_set_source((enum audio_source)s);
		}
	}
	if (param_get(params, "out", val, sizeof(val))) {
		int o = atoi(val);

		if (o >= 0 && o <= (int)AUDIO_OUT_OFF) {
			audio_dsp_set_output((enum audio_output)o);
		}
	}
}

/**
 * @brief Apply a WS2812 command.
 * @param params URL-encoded key=value list.
 */
static void handle_led_control(const char *params)
{
	struct led_ctrl_status cur;
	char val[16];
	uint8_t r, g, b, br;
	bool color_dirty = false;

	led_ctrl_get_status(&cur);
	r = cur.r;
	g = cur.g;
	b = cur.b;
	br = cur.brightness;

	if (param_get(params, "r", val, sizeof(val))) {
		r = (uint8_t)CLAMP(atoi(val), 0, 255);
		color_dirty = true;
	}
	if (param_get(params, "g", val, sizeof(val))) {
		g = (uint8_t)CLAMP(atoi(val), 0, 255);
		color_dirty = true;
	}
	if (param_get(params, "b", val, sizeof(val))) {
		b = (uint8_t)CLAMP(atoi(val), 0, 255);
		color_dirty = true;
	}
	if (param_get(params, "bright", val, sizeof(val))) {
		br = (uint8_t)CLAMP(atoi(val), 0, 100);
		color_dirty = true;
	}
	if (color_dirty) {
		led_ctrl_set_color(r, g, b, br);
	}
	if (param_get(params, "mode", val, sizeof(val))) {
		int m = atoi(val);

		if (m >= 0 && m <= (int)LED_MODE_STATUS) {
			led_ctrl_set_mode((enum led_mode)m);
		}
	}
}

/**
 * @brief Apply one control command; shared by the POST routes and the WebSocket.
 * @param path Request path without query.
 * @param query Query string without '?', may be empty.
 * @param body Request body, may be empty.
 * @param[out] reply Plain-text reply.
 * @return HTTP status code.
 */
int web_command(const char *path, const char *query, const char *body, const char **reply)
{
	const char *params = (query[0] != '\0') ? query : body;

	*reply = "ok";
	if (strcmp(path, "/api/tft/text") == 0) {
		app_set_tft_message(body);
	} else if (strcmp(path, "/api/oled/text") == 0) {
		app_set_oled_text(body);
	} else if (strcmp(path, "/api/oled/reset") == 0) {
		app_reset_oled();
	} else if (strcmp(path, "/api/eth/ping") == 0) {
		if (app_trigger_ping() != 0) {
			*reply = "no gateway";
			return 409;
		}
		*reply = "ping sent";
	} else if (strcmp(path, "/api/audio/control") == 0) {
		handle_audio_control(params);
	} else if (strcmp(path, "/api/bt/scan") == 0) {
		int rc = bt_audio_start_scan();

		if (rc != 0 && rc != -EALREADY) {
			*reply = "bt not ready";
			return 409;
		}
		*reply = "scanning";
	} else if (strcmp(path, "/api/bt/connect") == 0) {
		char mac[24] = "";
		char tp[8] = "0";

		(void)param_get(params, "mac", mac, sizeof(mac));
		(void)param_get(params, "type", tp, sizeof(tp));
		if (bt_audio_connect(mac, (uint8_t)atoi(tp)) != 0) {
			*reply = "bt connect err";
			return 400;
		}
		*reply = "connecting";
	} else if (strcmp(path, "/api/bt/disconnect") == 0) {
		(void)bt_audio_disconnect();
	} else if (strcmp(path, "/api/wifi/scan") == 0) {
		if (wifi_ctrl_scan() != 0) {
			*reply = "no wifi";
			return 409;
		}
		*reply = "scanning";
	} else if (strcmp(path, "/api/wifi/connect") == 0) {
		if (handle_wifi_connect(body) != 0) {
			*reply = "wifi connect err";
			return 400;
		}
		*reply = "connecting";
	} else if (strcmp(path, "/api/wifi/forget") == 0) {
		if (wifi_ctrl_forget() != 0) {
			*reply = "no wifi";
			return 409;
		}
	} else if (strcmp(path, "/api/led/set") == 0) {
		handle_led_control(params);
	} else {
		*reply = "not found";
		return 404;
	}
	return 200;
}

/**
 * @brief Lower the HTTP server thread from its cooperative default so audio and UI can
 *        preempt it. Called at socket creation and from the callbacks that run on that thread.
 */
void web_thread_prepare(void)
{
	if (k_thread_priority_get(k_current_get()) != WEB_PRIORITY) {
		k_thread_priority_set(k_current_get(), WEB_PRIORITY);
	}
}

/**
 * @brief Fill a complete (final) response. Header storage is static: callbacks run on the
 *        single HTTP server thread and the server sends before calling back again.
 * @param rsp Response context.
 * @param status HTTP status code.
 * @param ctype Content-Type value.
 * @param extra_name Optional extra header name, or NULL.
 * @param extra_value Extra header value.
 * @param body Body bytes, or NULL.
 * @param len Body length.
 */
static void set_reply(struct http_response_ctx *rsp, int status, const char *ctype,
		      const char *extra_name, const char *extra_value,
		      const void *body, size_t len)
{
	static struct http_header hdrs[4];
	size_t n = 0U;

	hdrs[n++] = (struct http_header){ .name = "Content-Type", .value = ctype };
	hdrs[n++] = (struct http_header){ .name = "Cache-Control", .value = "no-store" };
	if (extra_name != NULL) {
		hdrs[n++] = (struct http_header){ .name = extra_name, .value = extra_value };
	}
	rsp->status = (enum http_status)status;
	rsp->headers = hdrs;
	rsp->header_count = n;
	rsp->body = body;
	rsp->body_len = len;
	rsp->final_chunk = true;
}

/**
 * @brief Fill a complete text/plain response.
 * @param rsp Response context.
 * @param status HTTP status code.
 * @param text Null-terminated body.
 */
static void reply_text(struct http_response_ctx *rsp, int status, const char *text)
{
	set_reply(rsp, status, "text/plain", NULL, NULL, text, strlen(text));
}

/**
 * @brief Return the query string of the current request ("" when absent).
 * @param client HTTP client context.
 * @return Query string without '?'.
 */
static const char *request_query(const struct http_client_ctx *client)
{
	const char *q = strchr((const char *)client->url_buffer, '?');

	return (q != NULL) ? q + 1 : "";
}

/** @brief GET /: gzip portal page with ETag revalidation. */
static void route_index(struct http_client_ctx *client, const struct web_route *route,
			const struct http_request_ctx *req_ctx, bool final,
			struct http_response_ctx *rsp)
{
	static struct http_header hdrs[4];
	bool current = false;

	ARG_UNUSED(client);
	ARG_UNUSED(route);
	ARG_UNUSED(final);

	for (size_t i = 0; i < req_ctx->header_count; i++) {
		if (strcasecmp(req_ctx->headers[i].name, "If-None-Match") == 0 &&
		    strstr(req_ctx->headers[i].value, index_etag) != NULL) {
			current = true;
		}
	}

	hdrs[0] = (struct http_header){ .name = "Content-Type",
					.value = "text/html; charset=utf-8" };
	hdrs[1] = (struct http_header){ .name = "Cache-Control", .value = "no-cache" };
	hdrs[2] = (struct http_header){ .name = "ETag", .value = index_etag };
	hdrs[3] = (struct http_header){ .name = "Content-Encoding", .value = "gzip" };
	rsp->status = current ? HTTP_304_NOT_MODIFIED : HTTP_200_OK;
	rsp->headers = hdrs;
	rsp->header_count = current ? 3U : 4U;
	rsp->body = current ? NULL : index_html_gz;
	rsp->body_len = current ? 0U : sizeof(index_html_gz);
	rsp->final_chunk = true;
}

/** @brief GET /docs: embedded gzip documentation. */
static void route_docs(struct http_client_ctx *client, const struct web_route *route,
		       const struct http_request_ctx *req_ctx, bool final,
		       struct http_response_ctx *rsp)
{
	ARG_UNUSED(client);
	ARG_UNUSED(route);
	ARG_UNUSED(req_ctx);
	ARG_UNUSED(final);

	set_reply(rsp, 200, "text/html; charset=utf-8", "Content-Encoding", "gzip",
		  embedded_docs_html_gz, embedded_docs_html_gz_len);
}

/** @brief GET /api/status: JSON snapshot. */
static void route_status(struct http_client_ctx *client, const struct web_route *route,
			 const struct http_request_ctx *req_ctx, bool final,
			 struct http_response_ctx *rsp)
{
	int len;

	ARG_UNUSED(client);
	ARG_UNUSED(route);
	ARG_UNUSED(req_ctx);
	ARG_UNUSED(final);

	len = build_status_json();
	if (len < 0) {
		reply_text(rsp, 500, "json overflow");
		return;
	}
	set_reply(rsp, 200, "application/json", NULL, NULL, json_buf, (size_t)len);
}

/** @brief GET /api/audio/recording.wav: header chunk, then the PSRAM recording. */
static void route_wav(struct http_client_ctx *client, const struct web_route *route,
		      const struct http_request_ctx *req_ctx, bool final,
		      struct http_response_ctx *rsp)
{
	static uint8_t wav_hdr[44];
	static const int16_t *pcm;
	static size_t data_bytes;
	size_t sample_count = 0U;

	ARG_UNUSED(client);
	ARG_UNUSED(req_ctx);
	ARG_UNUSED(final);

	if (route->req->started) {
		rsp->body = (const uint8_t *)pcm;
		rsp->body_len = data_bytes;
		rsp->final_chunk = true;
		return;
	}

	pcm = audio_get_recording_pcm(&sample_count);
	data_bytes = (pcm != NULL) ? sample_count * sizeof(int16_t) : 0U;

	memcpy(&wav_hdr[0], "RIFF", 4U);
	put_le32(&wav_hdr[4], 36U + (uint32_t)data_bytes);
	memcpy(&wav_hdr[8], "WAVE", 4U);
	memcpy(&wav_hdr[12], "fmt ", 4U);
	put_le32(&wav_hdr[16], 16U);
	put_le16(&wav_hdr[20], 1U);
	put_le16(&wav_hdr[22], 1U);
	put_le32(&wav_hdr[24], AUDIO_SAMPLE_RATE_HZ);
	put_le32(&wav_hdr[28], AUDIO_SAMPLE_RATE_HZ * 2U);
	put_le16(&wav_hdr[32], 2U);
	put_le16(&wav_hdr[34], 16U);
	memcpy(&wav_hdr[36], "data", 4U);
	put_le32(&wav_hdr[40], (uint32_t)data_bytes);

	set_reply(rsp, 200, "audio/wav", "Content-Disposition",
		  "attachment; filename=\"esp32s31_rec.wav\"", wav_hdr, sizeof(wav_hdr));
	route->req->started = true;
	rsp->final_chunk = (data_bytes == 0U);
}

/** @brief POST control routes: buffer the (small) body, then run web_command(). */
static void route_command(struct http_client_ctx *client, const struct web_route *route,
			  const struct http_request_ctx *req_ctx, bool final,
			  struct http_response_ctx *rsp)
{
	struct web_req *req = route->req;
	size_t n = MIN(req_ctx->data_len, sizeof(req->body) - 1U - req->body_len);
	const char *reply;
	int status;

	memcpy(&req->body[req->body_len], req_ctx->data, n);
	req->body_len += (uint16_t)n;
	if (!final) {
		return;
	}
	req->body[req->body_len] = '\0';
	status = web_command(route->path, request_query(client), req->body, &reply);
	reply_text(rsp, status, reply);
}

/** @brief POST /api/audio/song: streamed PCM upload into PSRAM. */
static void route_song(struct http_client_ctx *client, const struct web_route *route,
		       const struct http_request_ctx *req_ctx, bool final,
		       struct http_response_ctx *rsp)
{
	struct web_req *req = route->req;
	const char *query = request_query(client);
	char mode[16] = "end";

	(void)param_get(query, "mode", mode, sizeof(mode));
	if (!req->started) {
		char name[SONG_NAME_MAX_LEN] = "song.pcm";

		(void)param_get(query, "name", name, sizeof(name));
		if (strcmp(mode, "begin") == 0 ||
		    (strcmp(mode, "append") != 0 && strcmp(mode, "end") != 0)) {
			audio_song_begin(name);
		}
		req->started = true;
		req->pcm = (struct pcm_ingest_state){ .is_stream = false };
	}
	ingest_pcm_body(&req->pcm, req_ctx->data, req_ctx->data_len);
	if (!final) {
		return;
	}
	if (strcmp(mode, "end") == 0) {
		audio_dsp_set_source(AUDIO_SRC_SONG);
		audio_dsp_play();
	}
	reply_text(rsp, 200, "ok");
}

/** @brief POST /api/audio/stream: live PCM into the playback ring. */
static void route_stream(struct http_client_ctx *client, const struct web_route *route,
			 const struct http_request_ctx *req_ctx, bool final,
			 struct http_response_ctx *rsp)
{
	struct web_req *req = route->req;
	char ap[8] = "0";

	if (!req->started) {
		req->started = true;
		req->pcm = (struct pcm_ingest_state){ .is_stream = true };
	}
	ingest_pcm_body(&req->pcm, req_ctx->data, req_ctx->data_len);
	if (!final) {
		return;
	}
	if (param_get(request_query(client), "autoplay", ap, sizeof(ap)) && atoi(ap) != 0) {
		audio_dsp_set_source(AUDIO_SRC_STREAM);
		audio_dsp_play();
	}
	reply_text(rsp, 200, "ok");
}

/**
 * @brief Common dynamic-resource callback for every route.
 */
static int web_dispatch(struct http_client_ctx *client, enum http_transaction_status status,
			const struct http_request_ctx *request_ctx,
			struct http_response_ctx *response_ctx, void *user_data)
{
	const struct web_route *route = user_data;
	const struct timeval snd_to = { .tv_sec = WEB_SEND_TIMEOUT_S };
	bool final = (status == HTTP_SERVER_REQUEST_DATA_FINAL);

	if (status == HTTP_SERVER_TRANSACTION_ABORTED ||
	    status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		route->req->started = false;
		route->req->body_len = 0U;
		return 0;
	}

	web_thread_prepare();
	/* A client that stops reading must not hold the server thread forever. */
	(void)zsock_setsockopt(client->fd, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO,
			       &snd_to, sizeof(snd_to));

	if (client->method != route->method) {
		if (final) {
			reply_text(response_ctx, 404, "not found");
		}
		return 0;
	}
	route->handler(client, route, request_ctx, final, response_ctx);
	return 0;
}

/** @brief Any request on :80: redirect to the same path over HTTPS. */
static int redirect_cb(struct http_client_ctx *client, enum http_transaction_status status,
		       const struct http_request_ctx *request_ctx,
		       struct http_response_ctx *response_ctx, void *user_data)
{
	static char location[CONFIG_HTTP_SERVER_MAX_URL_LENGTH + 80];
	static struct http_header hdr = { .name = "Location", .value = location };
	const char *host = NULL;

	ARG_UNUSED(user_data);
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	web_thread_prepare();

	for (size_t i = 0; i < request_ctx->header_count; i++) {
		if (strcasecmp(request_ctx->headers[i].name, "Host") == 0) {
			host = request_ctx->headers[i].value;
		}
	}
	if (host == NULL) {
		response_ctx->status = HTTP_400_BAD_REQUEST;
	} else {
		/* drop an explicit port */
		snprintf(location, sizeof(location), "https://%.*s%s", (int)MIN(strcspn(host, ":"), 64U),
			 host, (const char *)client->url_buffer);
		response_ctx->status = HTTP_307_TEMPORARY_REDIRECT;
		response_ctx->headers = &hdr;
		response_ctx->header_count = 1U;
	}
	response_ctx->final_chunk = true;
	return 0;
}

static struct http_resource_detail_dynamic redirect_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET) | BIT(HTTP_POST),
	},
	.cb = redirect_cb,
};

/** @brief Create the HTTPS listening socket with the server-side TLS session cache enabled. */
static int https_socket_create(const struct http_service_desc *svc, int af, int proto)
{
	const int cache = ZSOCK_TLS_SESSION_CACHE_ENABLED;
	int fd = zsock_socket(af, NET_SOCK_STREAM, proto);

	ARG_UNUSED(svc);
	/* Runs on the server thread at start-up: lower it before the first handshake. */
	web_thread_prepare();
	if (fd >= 0 && zsock_setsockopt(fd, ZSOCK_SOL_TLS, ZSOCK_TLS_SESSION_CACHE, &cache,
					sizeof(cache)) < 0) {
		printk("[WRN] TLS session cache not enabled: %d\n", errno);
	}
	return fd;
}

static const struct http_service_config https_config = {
	.socket_create = https_socket_create,
};

static uint16_t https_port = 443;
static uint16_t http_port = 80;
static const sec_tag_t web_sec_tags[] = { WEB_TLS_TAG };

/* "web_http" keeps its name: the resources and the linker section refer to it. */
HTTPS_SERVICE_DEFINE(web_http, NULL, &https_port, CONFIG_HTTP_SERVER_MAX_CLIENTS, 8,
		     NULL, NULL, &https_config, web_sec_tags, sizeof(web_sec_tags));
HTTP_SERVICE_DEFINE_EMPTY(web_redirect, NULL, &http_port, 2, 4, NULL,
			  &redirect_detail.common, NULL);
HTTP_SERVER_REGISTER_HEADER_CAPTURE(web_if_none_match, "If-None-Match");
HTTP_SERVER_REGISTER_HEADER_CAPTURE(web_host, "Host");

#define WEB_ROUTE(_name, _method, _path, _handler)                                         \
	static struct web_req __attribute__((section(".ext_ram.bss"))) _name##_req;        \
	static struct web_route _name = {                                                  \
		.detail = {                                                                \
			.common = {                                                        \
				.type = HTTP_RESOURCE_TYPE_DYNAMIC,                        \
				.bitmask_of_supported_http_methods =                       \
					BIT(HTTP_GET) | BIT(HTTP_POST),                    \
			},                                                                 \
			.cb = web_dispatch,                                                \
			.user_data = &_name,                                               \
		},                                                                         \
		.method = _method,                                                         \
		.path = _path,                                                             \
		.handler = _handler,                                                       \
		.req = &_name##_req,                                                       \
	};                                                                                 \
	HTTP_RESOURCE_DEFINE(_name##_res, web_http, _path, &_name.detail)

WEB_ROUTE(r_index, HTTP_GET, "/", route_index);
WEB_ROUTE(r_docs, HTTP_GET, "/docs", route_docs);
WEB_ROUTE(r_docs_slash, HTTP_GET, "/docs/", route_docs);
WEB_ROUTE(r_status, HTTP_GET, "/api/status", route_status);
WEB_ROUTE(r_wav, HTTP_GET, "/api/audio/recording.wav", route_wav);
WEB_ROUTE(r_tft, HTTP_POST, "/api/tft/text", route_command);
WEB_ROUTE(r_oled, HTTP_POST, "/api/oled/text", route_command);
WEB_ROUTE(r_oled_rst, HTTP_POST, "/api/oled/reset", route_command);
WEB_ROUTE(r_ping, HTTP_POST, "/api/eth/ping", route_command);
WEB_ROUTE(r_audio, HTTP_POST, "/api/audio/control", route_command);
WEB_ROUTE(r_song, HTTP_POST, "/api/audio/song", route_song);
WEB_ROUTE(r_stream, HTTP_POST, "/api/audio/stream", route_stream);
WEB_ROUTE(r_bt_scan, HTTP_POST, "/api/bt/scan", route_command);
WEB_ROUTE(r_bt_conn, HTTP_POST, "/api/bt/connect", route_command);
WEB_ROUTE(r_bt_disc, HTTP_POST, "/api/bt/disconnect", route_command);
WEB_ROUTE(r_led, HTTP_POST, "/api/led/set", route_command);
WEB_ROUTE(r_wifi_scan, HTTP_POST, "/api/wifi/scan", route_command);
WEB_ROUTE(r_wifi_conn, HTTP_POST, "/api/wifi/connect", route_command);
WEB_ROUTE(r_wifi_forget, HTTP_POST, "/api/wifi/forget", route_command);

void web_server_start(void)
{
	int rc;

	index_etag_init();
	web_ws_start();
	rc = tls_credential_add(WEB_TLS_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE, tls_cert,
				sizeof(tls_cert));
	if (rc == 0) {
		rc = tls_credential_add(WEB_TLS_TAG, TLS_CREDENTIAL_PRIVATE_KEY, tls_key,
					sizeof(tls_key));
	}
	if (rc < 0) {
		printk("[ERR] TLS credential add failed: %d\n", rc);
		return;
	}
	rc = http_server_start();
	if (rc < 0) {
		printk("[ERR] HTTP server start failed: %d\n", rc);
		return;
	}
	printk("[WEB] HTTPS on port %u (/, /docs, /api/*, /ws), port %u redirects\n", https_port,
	       http_port);
}
