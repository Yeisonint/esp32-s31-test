/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_WEB_INTERNAL_H_
#define DUALCORE_WEB_DEMO_WEB_INTERNAL_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Preemptible priority of the HTTP server and WebSocket threads */
#define WEB_PRIORITY 6

/** Carry state of a PCM byte stream split across receive chunks. */
struct pcm_ingest_state {
	uint8_t carry;
	bool has_carry;
	bool is_stream; /**< True: playback ring, false: song buffer */
};

/**
 * @brief Feed raw 48 kHz mono int16 PCM bytes to the song buffer or stream ring.
 * @param st Carry state.
 * @param buf PCM bytes, 2-byte aligned; may be modified.
 * @param len Number of bytes.
 */
void web_pcm_ingest(struct pcm_ingest_state *st, uint8_t *buf, size_t len);

/**
 * @brief Escape special JSON characters.
 * @param dst Destination buffer.
 * @param dst_len Destination buffer length.
 * @param src Source string.
 * @return Number of characters written.
 */
size_t web_json_escape(char *dst, size_t dst_len, const char *src);

/**
 * @brief Render the Wi-Fi state as JSON members, each preceded by a comma.
 * @param dst Destination buffer.
 * @param cap Destination size.
 * @return Length written, or @p cap when it does not fit.
 */
size_t web_wifi_json(char *dst, size_t cap);

/**
 * @brief Apply one control command; shared by the POST routes and the WebSocket.
 * @param path Request path without query.
 * @param query Query string without '?', may be empty.
 * @param body Request body, may be empty.
 * @param[out] reply Plain-text reply.
 * @return HTTP status code.
 */
int web_command(const char *path, const char *query, const char *body, const char **reply);

/**
 * @brief Set the preemptible web priority on the calling (HTTP server) thread.
 */
void web_thread_prepare(void);

/**
 * @brief Start the WebSocket push thread.
 */
void web_ws_start(void);

#endif /* DUALCORE_WEB_DEMO_WEB_INTERNAL_H_ */
