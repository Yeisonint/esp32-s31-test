/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_WEB_SERVER_H_
#define DUALCORE_WEB_DEMO_WEB_SERVER_H_

/**
 * @brief Start the HTTP web portal thread serving the test console and embedded docs.
 *
 * Listens on TCP port 80 across all active IPv4 interfaces once called from main().
 */
void web_server_start(void);

#endif /* DUALCORE_WEB_DEMO_WEB_SERVER_H_ */
