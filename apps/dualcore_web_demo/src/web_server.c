/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "web_server.h"
#include "app_state.h"
#include "docs_bundle.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <zephyr/kernel.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/printk.h>

#define HTTP_PORT        80
#define WEB_STACK_SIZE   6144
#define WEB_PRIORITY     6
#define RECV_BUF_SIZE    1024
#define JSON_BUF_SIZE    2304

K_SEM_DEFINE(web_start_sem, 0, 1);

static char __attribute__((section(".ext_ram.bss"))) req_buf[RECV_BUF_SIZE];
static char __attribute__((section(".ext_ram.bss"))) json_buf[JSON_BUF_SIZE];

static const char INDEX_HTML[] =
	"<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	"<title>ESP32-S31 Dual-Core Console</title>"
	"<style>"
	"body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:#0b1528;color:#e2ecff;}"
	"header{display:flex;justify-content:space-between;align-items:center;padding:14px 24px;"
	"background:#132440;border-bottom:1px solid #2b4c7e;}"
	"header h1{margin:0;font-size:18px;color:#00e5ff;}"
	"nav a{color:#fff;background:#1d6fa5;padding:7px 14px;border-radius:6px;text-decoration:none;font-size:13px;margin-left:8px;}"
	"nav a.alt{background:#243b61;border:1px solid #3c5f96;}"
	".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(310px,1fr));gap:16px;padding:20px 24px;max-width:1360px;margin:auto;}"
	".card{background:#132440;border:1px solid #2b4c7e;border-radius:10px;padding:16px;}"
	".card h2{margin:0 0 12px 0;font-size:15px;color:#7dd3fc;border-bottom:1px solid #223b63;padding-bottom:6px;}"
	".kv{display:grid;grid-template-columns:135px 1fr;gap:6px 10px;font-size:13px;}"
	".kv b{color:#94b0d6;}"
	"textarea,input[type=text]{width:100%;box-sizing:border-box;background:#0a1222;color:#e2ecff;"
	"border:1px solid #35588c;border-radius:6px;padding:8px;font-family:monospace;font-size:13px;margin:6px 0 10px 0;}"
	"button{background:#0284c7;color:#fff;border:0;border-radius:6px;padding:8px 13px;font-size:13px;cursor:pointer;margin-right:6px;}"
	"button.sec{background:#334155;} button:hover{filter:brightness(1.12);}"
	"#lcdWrap{display:flex;flex-direction:column;align-items:center;gap:10px;}"
	"canvas{border:2px solid #2b4c7e;border-radius:6px;background:#000;image-rendering:pixelated;max-width:100%;}"
	".log{background:#09101f;border:1px solid #223b63;border-radius:6px;padding:8px;height:130px;overflow:auto;font:12px monospace;width:100%;box-sizing:border-box;}"
	".ok{color:#4ade80;} .bad{color:#f87171;} .warn{color:#ffd166;}"
	"</style></head><body>"
	"<header><h1>ESP32-S31 Dual-Core Test Portal</h1>"
	"<nav><a class=\"alt\" href=\"/\">Test Console</a><a href=\"/docs\">Embedded Docs (Offline)</a></nav></header>"
	"<div class=\"grid\">"
	"<div class=\"card\"><h2>System &amp; Dual-Core IPC</h2><div class=\"kv\">"
	"<b>HP Uptime</b><span id=\"hpUp\">-</span>"
	"<b>LP Heartbeats</b><span id=\"lpCnt\">-</span>"
	"<b>LP Last Seen</b><span id=\"lpAgo\">-</span>"
	"<b>Displays</b><span id=\"devs\">-</span>"
	"<b>Touch Sensor</b><span id=\"tchState\">-</span>"
	"</div></div>"
	"<div class=\"card\"><h2>RGMII Gigabit Ethernet</h2><div class=\"kv\">"
	"<b>Link</b><span id=\"ethLink\">-</span>"
	"<b>IPv4 / GW</b><span id=\"ethIp\">-</span>"
	"<b>Gateway Ping</b><span id=\"ethPing\">-</span>"
	"<b>RX / TX Bytes</b><span id=\"ethBytes\">-</span>"
	"<b>RX / TX Pkts</b><span id=\"ethPkts\">-</span>"
	"</div><div style=\"margin-top:12px;\"><button onclick=\"pingNow()\">Ping Gateway Now</button></div></div>"
	"<div class=\"card\"><h2>TFT Message Box (ILI9341)</h2>"
	"<input id=\"tftTxt\" type=\"text\" maxlength=\"90\" placeholder=\"Enter text to display on TFT...\">"
	"<button onclick=\"sendTft()\">Send to TFT</button>"
	"<button class=\"sec\" onclick=\"clearTft()\">Clear</button>"
	"<p style=\"font-size:12px;color:#94b0d6;margin:10px 0 0 0;\">Current: <code id=\"curTft\">-</code></p>"
	"<h2 style=\"margin-top:18px;\">OLED Control (SSD1306 128x32)</h2>"
	"<textarea id=\"oledTxt\" rows=\"3\" placeholder=\"Line 1&#10;Line 2&#10;Line 3\"></textarea>"
	"<button onclick=\"sendOled()\">Write OLED</button>"
	"<button class=\"sec\" onclick=\"resetOled()\">Restore Original</button>"
	"<p style=\"font-size:12px;color:#94b0d6;margin:10px 0 0 0;\">Mode: <code id=\"oledMode\">-</code></p></div>"
	"<div class=\"card\"><h2>Live TFT Mirror &amp; XPT2046 Touch</h2><div id=\"lcdWrap\">"
	"<canvas id=\"scr\" width=\"240\" height=\"320\"></canvas>"
	"<div class=\"log\" id=\"tchLog\">Waiting for touch events...</div></div></div>"
	"</div>"
	"<script>"
	"const cv=document.getElementById('scr'),ctx=cv.getContext('2d'),img=ctx.createImageData(240,320);"
	"let lastTouch={pressed:false,x:0,y:0};"
	"async function postTxt(url,body){await fetch(url,{method:'POST',headers:{'Content-Type':'text/plain'},body:body||''});await pollStatus();}"
	"function sendTft(){postTxt('/api/tft/text',document.getElementById('tftTxt').value);}"
	"function clearTft(){document.getElementById('tftTxt').value='';postTxt('/api/tft/text','');}"
	"function sendOled(){postTxt('/api/oled/text',document.getElementById('oledTxt').value);}"
	"function resetOled(){postTxt('/api/oled/reset','');}"
	"async function pingNow(){await fetch('/api/eth/ping',{method:'POST'});setTimeout(pollStatus,250);}"
	"async function pollStatus(){"
	"try{const r=await fetch('/api/status');if(!r.ok)return;const d=await r.json();"
	"document.getElementById('hpUp').textContent=(d.hp_uptime_ms/1000).toFixed(1)+' s';"
	"document.getElementById('lpCnt').textContent=d.lp_heartbeats+' pings (mbox0)';"
	"document.getElementById('lpAgo').textContent=d.lp_last_seen_ms>=0?((d.hp_uptime_ms-d.lp_last_seen_ms)+' ms ago'):'waiting';"
	"document.getElementById('devs').textContent='TFT:'+(d.tft_ready?'OK':'ERR')+' OLED:'+(d.oled_ready?'OK':'ERR');"
	"document.getElementById('tchState').textContent=(d.touch_ready?'OK':'ERR')+' | '+(d.touch_pressed?('DOWN ('+d.touch_x+','+d.touch_y+')'):'idle')+' | total='+d.touch_count;"
	"const lk=document.getElementById('ethLink');lk.textContent=d.link_up?('UP ('+d.speed+')'):'DOWN';lk.className=d.link_up?'ok':'bad';"
	"document.getElementById('ethIp').textContent=d.ip+' / '+d.gw;"
	"document.getElementById('ethPing').textContent='ok='+d.ping_ok+' fail='+d.ping_fail+' rtt='+(d.last_rtt_ms>=0?(d.last_rtt_ms+' ms'):'-');"
	"document.getElementById('ethBytes').textContent=d.eth_rx_bytes+' / '+d.eth_tx_bytes;"
	"document.getElementById('ethPkts').textContent=d.eth_rx_pkts+' / '+d.eth_tx_pkts;"
	"document.getElementById('curTft').textContent=d.tft_msg||'(empty)';"
	"document.getElementById('oledMode').textContent=d.oled_custom_mode?'custom text':'default Hello/ETH';"
	"lastTouch={pressed:d.touch_pressed,x:d.touch_x,y:d.touch_y};"
	"if(d.touch_history&&d.touch_history.length){"
	"document.getElementById('tchLog').innerHTML=d.touch_history.slice().reverse().map(e=>"
	"'['+(e.uptime_ms/1000).toFixed(2)+'s] '+(e.pressed?'DOWN':'UP  ')+' x='+e.x+' y='+e.y).join('<br>');}"
	"}catch(e){}}"
	"async function pollScreen(){"
	"try{const r=await fetch('/api/screen.rgb565');if(!r.ok)return;const buf=new Uint8Array(await r.arrayBuffer());"
	"const out=img.data;const n=Math.min(240*320,buf.length>>1);"
	"for(let i=0;i<n;i++){const p=(buf[i*2]<<8)|buf[i*2+1];const o=i*4;"
	"out[o]=((p>>11)&31)*255/31;out[o+1]=((p>>5)&63)*255/63;out[o+2]=(p&31)*255/31;out[o+3]=255;}"
	"ctx.putImageData(img,0,0);"
	"if(lastTouch.pressed){ctx.strokeStyle='#ff3b30';ctx.lineWidth=2;ctx.beginPath();"
	"ctx.arc(lastTouch.x,lastTouch.y,9,0,6.283);ctx.moveTo(lastTouch.x-13,lastTouch.y);ctx.lineTo(lastTouch.x+13,lastTouch.y);"
	"ctx.moveTo(lastTouch.x,lastTouch.y-13);ctx.lineTo(lastTouch.x,lastTouch.y+13);ctx.stroke();}"
	"}catch(e){}}"
	"pollStatus();pollScreen();setInterval(pollStatus,900);setInterval(pollScreen,1200);"
	"</script></body></html>\n";

/**
 * @brief Send all buffer bytes over TCP socket.
 * @param sock Socket descriptor.
 * @param buf Data buffer pointer.
 * @param len Number of bytes to send.
 * @return 0 on success, -1 on error.
 */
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
 * @brief Send HTTP response header and optional body over socket.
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
	char hdr[256];
	int hlen = snprintf(hdr, sizeof(hdr),
			    "HTTP/1.1 %s\r\n"
			    "Content-Type: %s\r\n"
			    "Content-Length: %u\r\n"
			    "%s"
			    "Cache-Control: no-store\r\n"
			    "Connection: close\r\n\r\n",
			    status, ctype, (unsigned int)body_len,
			    extra_hdr ? extra_hdr : "");

	if (hlen > 0 && send_all(sock, hdr, (size_t)hlen) == 0 && body_len > 0U) {
		(void)send_all(sock, body, body_len);
	}
}

/**
 * @brief Handle system status JSON API request.
 * @param sock Socket descriptor.
 */
static void handle_status_json(int sock)
{
	struct app_status_snapshot snap;
	char esc_tft[TFT_MSG_MAX_LEN * 2U];

	app_get_status_snapshot(&snap);
	json_escape(esc_tft, sizeof(esc_tft), snap.tft_msg);

	int off = snprintf(
		json_buf, sizeof(json_buf),
		"{\"hp_uptime_ms\":%lld,\"lp_heartbeats\":%u,\"lp_last_seen_ms\":%lld,"
		"\"tft_ready\":%s,\"oled_ready\":%s,\"touch_ready\":%s,"
		"\"link_up\":%s,\"speed\":\"%s\",\"ip\":\"%s\",\"gw\":\"%s\","
		"\"ping_ok\":%u,\"ping_fail\":%u,\"last_rtt_ms\":%lld,"
		"\"eth_rx_bytes\":%llu,\"eth_tx_bytes\":%llu,"
		"\"eth_rx_pkts\":%u,\"eth_tx_pkts\":%u,"
		"\"tft_msg\":\"%s\",\"oled_custom_mode\":%s,"
		"\"touch_pressed\":%s,\"touch_x\":%d,\"touch_y\":%d,\"touch_count\":%u,"
		"\"touch_history\":[",
		(long long)snap.hp_uptime_ms, snap.lp_heartbeats, (long long)snap.lp_last_seen_ms,
		snap.tft_ready ? "true" : "false",
		snap.oled_ready ? "true" : "false",
		snap.touch_ready ? "true" : "false",
		snap.link_up ? "true" : "false",
		snap.speed_str, snap.ip_str, snap.gw_str,
		snap.ping_ok, snap.ping_fail, (long long)snap.last_rtt_ms,
		(unsigned long long)snap.eth_rx_bytes, (unsigned long long)snap.eth_tx_bytes,
		snap.eth_rx_pkts, snap.eth_tx_pkts,
		esc_tft, snap.oled_custom_mode ? "true" : "false",
		snap.touch_pressed ? "true" : "false",
		snap.touch_x, snap.touch_y, snap.touch_count);

	for (size_t i = 0; i < snap.touch_hist_len && off > 0 && (size_t)off < sizeof(json_buf) - 96U; i++) {
		const struct touch_event_rec *ev = &snap.touch_hist[i];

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

/**
 * @brief Handle incoming HTTP client request and dispatch route.
 * @param client_sock Connected client socket descriptor.
 */
static void handle_client(int client_sock)
{
	int total = 0;
	int hdr_end = -1;
	int content_len = 0;

	while (total < (int)sizeof(req_buf) - 1) {
		ssize_t n = zsock_recv(client_sock, req_buf + total, sizeof(req_buf) - 1U - (size_t)total, 0);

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
					if (hdr_end + content_len > (int)sizeof(req_buf) - 1) {
						content_len = (int)sizeof(req_buf) - 1 - hdr_end;
					}
					break;
				}
			}
			if (total >= hdr_end + content_len) {
				break;
			}
		}
	}

	if (hdr_end < 0) {
		if (total > 0) {
			send_http_response(client_sock, "400 Bad Request", "text/plain", NULL, "bad request", 11U);
		}
		return;
	}

	char method[8] = {0};
	char path[64] = {0};

	if (sscanf(req_buf, "%7s %63s", method, path) != 2) {
		send_http_response(client_sock, "400 Bad Request", "text/plain", NULL, "bad request", 11U);
		return;
	}

	char *qmark = strchr(path, '?');

	if (qmark != NULL) {
		*qmark = '\0';
	}

	const char *body = req_buf + hdr_end;

	if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		send_http_response(client_sock, "200 OK", "text/html; charset=utf-8", NULL,
				   INDEX_HTML, sizeof(INDEX_HTML) - 1U);
	} else if (strcmp(method, "GET") == 0 &&
		   (strcmp(path, "/docs") == 0 || strcmp(path, "/docs/") == 0)) {
		send_http_response(client_sock, "200 OK", "text/html; charset=utf-8",
				   "Content-Encoding: gzip\r\n",
				   embedded_docs_html_gz, embedded_docs_html_gz_len);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
		handle_status_json(client_sock);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/screen.rgb565") == 0) {
		size_t fb_len = 0U;
		const uint8_t *fb = app_get_tft_shadow_fb(&fb_len);

		send_http_response(client_sock, "200 OK", "application/octet-stream", NULL, fb, fb_len);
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
		struct timeval rcv_to = { .tv_sec = 2, .tv_usec = 0 };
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
	k_sem_give(&web_start_sem);
}
