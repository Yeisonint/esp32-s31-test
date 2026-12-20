/*
 * Platform lock types for MBEDTLS_THREADING_ALT (included by mbedtls/threading.h).
 */
#ifndef THREADING_ALT_H_
#define THREADING_ALT_H_

#include <zephyr/kernel.h>

/** Mutex of the mbedTLS threading layer. */
typedef struct k_mutex mbedtls_platform_mutex_t;

/** Condition variable of the mbedTLS threading layer. */
typedef struct k_condvar mbedtls_platform_condition_variable_t;

#endif /* THREADING_ALT_H_ */
