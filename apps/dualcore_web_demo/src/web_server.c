/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "web_server.h"
#include "app_state.h"
#include "audio_dsp.h"
#include "bt_audio.h"
#include "docs_bundle.h"
#include "led_ctrl.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>

#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#define HTTP_PORT        80
#define WEB_STACK_SIZE   6144
#define WEB_PRIORITY     6
#define RECV_BUF_SIZE    2048
#define JSON_BUF_SIZE    8192
#define PCM_CHUNK_BYTES  4096

K_SEM_DEFINE(web_start_sem, 0, 1);

/* Gzip-compressed portal page, generated at build time from web/index.html. */
static const uint8_t index_html_gz[] = {
#include "web/index.html.gz.inc"
};

static char index_etag[16];

static char __attribute__((section(".ext_ram.bss"))) req_buf[RECV_BUF_SIZE];
static char __attribute__((section(".ext_ram.bss"))) json_buf[JSON_BUF_SIZE];
static uint8_t __attribute__((section(".ext_ram.bss"))) pcm_rx_buf[PCM_CHUNK_BYTES];

static int send_all(int sock, const void *buf, size_t len)
{
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;

	while (off < len) {
		ssize_t sent = zsock_send(sock, p + off, len - off, 0);

		if (sent <= 0) {
			return -1;
		}
		off += (size_t)sent;
	}
	return 0;
}

/**
 * @brief Escape special JSON characters in source string.
 * @param dst Destination buffer pointer.
 * @param dst_len Destination buffer length.
 * @param src Source string pointer.
 * @return Number of characters written.
 */
static size_t json_escape(char *dst, size_t dst_len, const char *src)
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
 * @brief Send HTTP response header and optional body with an explicit Cache-Control value.
 * @param sock Socket descriptor.
 * @param status HTTP status line string.
 * @param ctype Content-Type header string.
 * @param extra_hdr Optional additional headers.
 * @param cache_ctl Cache-Control value, or NULL for "no-store".
 * @param body Response body buffer.
 * @param body_len Response body length.
 */
static void send_http_response_cc(int sock, const char *status, const char *ctype,
				  const char *extra_hdr, const char *cache_ctl,
				  const void *body, size_t body_len)
{
	char hdr[320];
	int hlen = snprintf(hdr, sizeof(hdr),
			    "HTTP/1.1 %s\r\n"
			    "Content-Type: %s\r\n"
			    "Content-Length: %u\r\n"
			    "%s"
			    "Cache-Control: %s\r\n"
			    "Connection: close\r\n\r\n",
			    status, ctype, (unsigned int)body_len,
			    extra_hdr ? extra_hdr : "",
			    cache_ctl ? cache_ctl : "no-store");

	if (hlen > 0 && hlen < (int)sizeof(hdr) &&
	    send_all(sock, hdr, (size_t)hlen) == 0 && body_len > 0U && body != NULL) {
		(void)send_all(sock, body, body_len);
	}
}

/**
 * @brief Send HTTP response header and optional body over socket (Cache-Control: no-store).
 * @param sock Socket descriptor.
 * @param status HTTP status line string.
 * @param ctype Content-Type header string.
 * @param extra_hdr Optional additional headers.
 * @param body Response body buffer.
 * @param body_len Response body length.
 */
static void send_http_response(int sock, const char *status, const char *ctype,
			       const char *extra_hdr, const void *body, size_t body_len)
{
	send_http_response_cc(sock, status, ctype, extra_hdr, NULL, body, body_len);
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

/**
 * @brief Check whether the request carries an If-None-Match header matching the page ETag.
 * @param hdrs Request header block (NUL-terminated up to the header end).
 * @param hdr_len Header block length in bytes.
 * @return True when the client copy is current.
 */
static bool request_etag_matches(const char *hdrs, int hdr_len)
{
	const char *p = hdrs;
	const char *end = hdrs + hdr_len;

	while (p < end) {
		const char *eol = memchr(p, '\n', (size_t)(end - p));
		size_t len = (eol != NULL) ? (size_t)(eol - p) : (size_t)(end - p);

		if (len > 14U && strncasecmp(p, "If-None-Match:", 14) == 0) {
			size_t tag_len = strlen(index_etag);

			for (size_t i = 14U; i + tag_len <= len; i++) {
				if (memcmp(p + i, index_etag, tag_len) == 0) {
					return true;
				}
			}
			return false;
		}
		if (eol == NULL) {
			break;
		}
		p = eol + 1;
	}
	return false;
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

/**
 * @brief Handle system status JSON API request (/api/status).
 * @param sock Socket descriptor.
 */
static struct app_status_snapshot __attribute__((section(".ext_ram.bss"))) ws_snap;

static void handle_status_json(int sock)
{
	char esc_tft[TFT_MSG_MAX_LEN * 2U];
	char esc_song[SONG_NAME_MAX_LEN * 2U];
	char esc_bt_name[64];
	int off;
	size_t i;

	app_get_status_snapshot(&ws_snap);
	json_escape(esc_tft, sizeof(esc_tft), ws_snap.tft_msg);
	json_escape(esc_song, sizeof(esc_song), ws_snap.song_name);
	json_escape(esc_bt_name, sizeof(esc_bt_name), ws_snap.bt_conn_name);

	off = snprintf(
		json_buf, sizeof(json_buf),
		"{\"hp_uptime_ms\":%lld,\"lp_heartbeats\":%u,\"lp_last_seen_ms\":%lld,"
		"\"lp_uptime_s\":%u,\"lp_wdt_timeouts\":%u,\"lp_wdt_alert\":%s,"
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

		json_escape(esc_dev, sizeof(esc_dev), d->name);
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
		off += snprintf(json_buf + off, sizeof(json_buf) - (size_t)off, "]}");
		send_http_response(sock, "200 OK", "application/json", NULL, json_buf, (size_t)off);
	} else {
		send_http_response(sock, "500 Internal Server Error", "text/plain", NULL, "json overflow", 13U);
	}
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

/**
 * @brief Stream recorded PSRAM mic audio as a 48 kHz mono 16-bit WAV file.
 * @param sock Client socket descriptor.
 */
static void handle_wav_download(int sock)
{
	size_t sample_count = 0U;
	const int16_t *pcm = audio_get_recording_pcm(&sample_count);
	uint32_t data_bytes = (uint32_t)(sample_count * sizeof(int16_t));
	uint8_t wav_hdr[44];
	char http_hdr[256];
	int hlen;

	memcpy(&wav_hdr[0], "RIFF", 4U);
	put_le32(&wav_hdr[4], 36U + data_bytes);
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
	put_le32(&wav_hdr[40], data_bytes);

	hlen = snprintf(http_hdr, sizeof(http_hdr),
			"HTTP/1.1 200 OK\r\n"
			"Content-Type: audio/wav\r\n"
			"Content-Disposition: attachment; filename=\"esp32s31_rec.wav\"\r\n"
			"Content-Length: %u\r\n"
			"Cache-Control: no-store\r\n"
			"Connection: close\r\n\r\n",
			(unsigned int)(44U + data_bytes));

	if (hlen > 0 && send_all(sock, http_hdr, (size_t)hlen) == 0 &&
	    send_all(sock, wav_hdr, sizeof(wav_hdr)) == 0 && data_bytes > 0U && pcm != NULL) {
		(void)send_all(sock, pcm, data_bytes);
	}
}

struct pcm_ingest_state {
	uint8_t carry;
	bool has_carry;
	bool is_stream;
};

static void ingest_pcm_bytes(struct pcm_ingest_state *st, const uint8_t *buf, int len)
{
	int off = 0;
	int pairs;

	if (len <= 0) {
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
		off = 1;
	}

	pairs = (len - off) / 2;
	if (pairs > 0) {
		const int16_t *samples = (const int16_t *)(buf + off);

		if (st->is_stream) {
			(void)audio_stream_push(samples, (size_t)pairs);
		} else {
			(void)audio_song_append(samples, (size_t)pairs);
		}
		off += pairs * 2;
	}
	if (off < len) {
		st->carry = buf[off];
		st->has_carry = true;
	}
}

/**
 * @brief Consume streamed raw 48 kHz mono int16 PCM payload directly from socket.
 * @param sock Connected socket descriptor.
 * @param initial Initial body bytes already buffered in req_buf.
 * @param initial_len Number of initial body bytes available.
 * @param total_len Expected total Content-Length in bytes.
 * @param is_stream True for live HTTP stream ring, false for PSRAM song upload.
 */
static void ingest_pcm_body(int sock, const char *initial, int initial_len,
			    int total_len, bool is_stream)
{
	int remaining = total_len - initial_len;
	struct pcm_ingest_state st = { .is_stream = is_stream };

	if (initial_len > 0) {
		int take = MIN(initial_len, total_len);

		ingest_pcm_bytes(&st, (const uint8_t *)initial, take);
		remaining = total_len - take;
	}

	while (remaining > 0) {
		size_t want = MIN((size_t)remaining, sizeof(pcm_rx_buf));
		ssize_t n = zsock_recv(sock, pcm_rx_buf, want, 0);

		if (n <= 0) {
			break;
		}
		ingest_pcm_bytes(&st, pcm_rx_buf, (int)n);
		remaining -= (int)n;
	}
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
 * @brief Handle incoming HTTP client request and dispatch route.
 * @param client_sock Connected client socket descriptor.
 */
static void handle_client(int client_sock)
{
	int total = 0;
	int hdr_end = -1;
	int content_len = 0;
	char method[8] = { 0 };
	char path[256] = { 0 };
	char *query = "";
	const char *params;
	const char *body;
	bool is_song_or_stream = false;

	while (total < (int)sizeof(req_buf) - 1) {
		ssize_t n = zsock_recv(client_sock, req_buf + total,
				       sizeof(req_buf) - 1U - (size_t)total, 0);

		if (n <= 0) {
			break;
		}
		total += (int)n;
		req_buf[total] = '\0';

		char *sep = strstr(req_buf, "\r\n\r\n");

		if (sep != NULL) {
			hdr_end = (int)(sep - req_buf) + 4;
			const char *cl = req_buf;

			while ((cl = strchr(cl, '\n')) != NULL && cl < sep) {
				cl++;
				if (strncasecmp(cl, "Content-Length:", 15) == 0) {
					content_len = atoi(cl + 15);
					if (content_len < 0) {
						content_len = 0;
					}
					break;
				}
			}

			if (content_len > 0) {
				struct timeval body_to = { .tv_sec = 3, .tv_usec = 0 };

				(void)zsock_setsockopt(client_sock, ZSOCK_SOL_SOCKET,
						       ZSOCK_SO_RCVTIMEO, &body_to,
						       sizeof(body_to));
			}

			if (sscanf(req_buf, "%7s %255s", method, path) == 2 &&
			    (strncmp(path, "/api/audio/song", 15) == 0 ||
			     strncmp(path, "/api/audio/stream", 17) == 0)) {
				is_song_or_stream = true;
				break;
			}

			int capped_len = MIN(content_len, (int)sizeof(req_buf) - 1 - hdr_end);

			if (total >= hdr_end + capped_len) {
				content_len = capped_len;
				break;
			}
		}
	}

	if (hdr_end < 0) {
		if (total > 0) {
			send_http_response(client_sock, "400 Bad Request", "text/plain",
					   NULL, "bad request", 11U);
		}
		return;
	}

	if (sscanf(req_buf, "%7s %255s", method, path) != 2) {
		send_http_response(client_sock, "400 Bad Request", "text/plain",
				   NULL, "bad request", 11U);
		return;
	}

	char *qmark = strchr(path, '?');

	if (qmark != NULL) {
		*qmark = '\0';
		query = qmark + 1;
	}

	body = req_buf + hdr_end;
	if (!is_song_or_stream && (hdr_end + content_len) <= (int)sizeof(req_buf) - 1) {
		req_buf[hdr_end + content_len] = '\0';
	}
	params = (query[0] != '\0') ? query : body;

	if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		char etag_hdr[64];

		snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s\r\n", index_etag);
		if (request_etag_matches(req_buf, hdr_end)) {
			send_http_response_cc(client_sock, "304 Not Modified",
					      "text/html; charset=utf-8", etag_hdr,
					      "no-cache", NULL, 0U);
		} else {
			char gz_hdr[96];

			snprintf(gz_hdr, sizeof(gz_hdr), "Content-Encoding: gzip\r\n%s", etag_hdr);
			send_http_response_cc(client_sock, "200 OK", "text/html; charset=utf-8",
					      gz_hdr, "no-cache", index_html_gz,
					      sizeof(index_html_gz));
		}
	} else if (strcmp(method, "GET") == 0 &&
		   (strcmp(path, "/docs") == 0 || strcmp(path, "/docs/") == 0)) {
		send_http_response(client_sock, "200 OK", "text/html; charset=utf-8",
				   "Content-Encoding: gzip\r\n",
				   embedded_docs_html_gz, embedded_docs_html_gz_len);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
		handle_status_json(client_sock);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/audio/recording.wav") == 0) {
		handle_wav_download(client_sock);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/tft/text") == 0) {
		app_set_tft_message(body);
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/oled/text") == 0) {
		app_set_oled_text(body);
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/oled/reset") == 0) {
		app_reset_oled();
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/eth/ping") == 0) {
		int rc = app_trigger_ping();

		if (rc == 0) {
			send_http_response(client_sock, "200 OK", "text/plain", NULL, "ping sent", 9U);
		} else {
			send_http_response(client_sock, "409 Conflict", "text/plain", NULL, "no gateway", 10U);
		}
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/audio/control") == 0) {
		handle_audio_control(params);
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/audio/song") == 0) {
		char mode[16] = "end";
		char name[SONG_NAME_MAX_LEN] = "song.pcm";

		(void)param_get(query, "mode", mode, sizeof(mode));
		(void)param_get(query, "name", name, sizeof(name));
		if (strcmp(mode, "begin") == 0 || (strcmp(mode, "append") != 0 && strcmp(mode, "end") != 0)) {
			audio_song_begin(name);
		}
		if (content_len > 0) {
			ingest_pcm_body(client_sock, body, total - hdr_end, content_len, false);
		}
		if (strcmp(mode, "end") == 0) {
			audio_dsp_set_source(AUDIO_SRC_SONG);
			audio_dsp_play();
		}
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/audio/stream") == 0) {
		char ap[8] = "0";

		if (content_len > 0) {
			ingest_pcm_body(client_sock, body, total - hdr_end, content_len, true);
		}
		if (param_get(query, "autoplay", ap, sizeof(ap)) && atoi(ap) != 0) {
			audio_dsp_set_source(AUDIO_SRC_STREAM);
			audio_dsp_play();
		}
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/bt/scan") == 0) {
		int rc = bt_audio_start_scan();

		if (rc == 0 || rc == -EALREADY) {
			send_http_response(client_sock, "200 OK", "text/plain", NULL, "scanning", 8U);
		} else {
			send_http_response(client_sock, "409 Conflict", "text/plain", NULL, "bt not ready", 12U);
		}
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/bt/connect") == 0) {
		char mac[24] = "";
		char tp[8] = "0";
		int rc;

		(void)param_get(params, "mac", mac, sizeof(mac));
		(void)param_get(params, "type", tp, sizeof(tp));
		rc = bt_audio_connect(mac, (uint8_t)atoi(tp));
		if (rc == 0) {
			send_http_response(client_sock, "200 OK", "text/plain", NULL, "connecting", 10U);
		} else {
			send_http_response(client_sock, "400 Bad Request", "text/plain", NULL, "bt connect err", 14U);
		}
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/bt/disconnect") == 0) {
		(void)bt_audio_disconnect();
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/led/set") == 0) {
		handle_led_control(params);
		send_http_response(client_sock, "200 OK", "text/plain", NULL, "ok", 2U);
	} else {
		send_http_response(client_sock, "404 Not Found", "text/plain", NULL, "not found", 9U);
	}
}

/**
 * @brief Background HTTP server thread loop accepting browser requests on port 80.
 * @param p1 Thread parameter 1.
 * @param p2 Thread parameter 2.
 * @param p3 Thread parameter 3.
 */
static void web_server_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	k_sem_take(&web_start_sem, K_FOREVER);

	int listen_sock = zsock_socket(NET_AF_INET, NET_SOCK_STREAM, NET_IPPROTO_TCP);

	if (listen_sock < 0) {
		printk("[ERR] HTTP socket() failed: %d\n", errno);
		return;
	}

	int opt = 1;
	(void)zsock_setsockopt(listen_sock, ZSOCK_SOL_SOCKET, ZSOCK_SO_REUSEADDR, &opt, sizeof(opt));

	struct net_sockaddr_in addr = {
		.sin_family = NET_AF_INET,
		.sin_port = net_htons(HTTP_PORT),
	};

	if (zsock_bind(listen_sock, (struct net_sockaddr *)&addr, sizeof(addr)) < 0) {
		printk("[ERR] HTTP bind(:%d) failed: %d\n", HTTP_PORT, errno);
		(void)zsock_close(listen_sock);
		return;
	}

	if (zsock_listen(listen_sock, 8) < 0) {
		printk("[ERR] HTTP listen() failed: %d\n", errno);
		(void)zsock_close(listen_sock);
		return;
	}

	printk("[WEB] HTTP server listening on port %d (/, /docs, /api/*)\n", HTTP_PORT);

	while (1) {
		struct net_sockaddr_in client_addr;
		net_socklen_t client_len = sizeof(client_addr);
		int client_sock = zsock_accept(listen_sock, (struct net_sockaddr *)&client_addr, &client_len);

		if (client_sock < 0) {
			k_sleep(K_MSEC(50));
			continue;
		}
		struct timeval rcv_to = { .tv_sec = 0, .tv_usec = 500000 };
		struct timeval snd_to = { .tv_sec = 5, .tv_usec = 0 };

		(void)zsock_setsockopt(client_sock, ZSOCK_SOL_SOCKET, ZSOCK_SO_RCVTIMEO,
				       &rcv_to, sizeof(rcv_to));
		(void)zsock_setsockopt(client_sock, ZSOCK_SOL_SOCKET, ZSOCK_SO_SNDTIMEO,
				       &snd_to, sizeof(snd_to));
		handle_client(client_sock);
		(void)zsock_close(client_sock);
	}
}

K_THREAD_DEFINE(dualcore_web_tid, WEB_STACK_SIZE, web_server_thread,
		NULL, NULL, NULL, WEB_PRIORITY, 0, 0);

void web_server_start(void)
{
	index_etag_init();
	k_sem_give(&web_start_sem);
}
