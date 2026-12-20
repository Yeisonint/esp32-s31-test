/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_WEB_SERVER_H_
#define DUALCORE_WEB_DEMO_WEB_SERVER_H_

/**
 * @brief Start the HTTP web server.
 */
void web_server_start(void);

/**
 * @brief Ask the WebSocket thread to push new touch records without waiting.
 */
void web_server_notify_touch(void);

#endif /* DUALCORE_WEB_DEMO_WEB_SERVER_H_ */
