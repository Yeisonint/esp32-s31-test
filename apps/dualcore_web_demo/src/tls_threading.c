/*
 * mbedTLS / TF-PSA-Crypto lock functions for the SMP build (MBEDTLS_THREADING_ALT).
 *
 * See tls_threading/tls_threading_config.h. mbedtls_threading_set_alt() must run before any
 * other mbedTLS call; the Zephyr mbedTLS heap and PSA are set up later, at POST_KERNEL.
 */

#include <errno.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <mbedtls/threading.h>

/**
 * @brief Initialize a platform mutex.
 * @param mutex Mutex to initialize.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_mutex_init(mbedtls_platform_mutex_t *mutex)
{
	return k_mutex_init(mutex);
}

/**
 * @brief Release a platform mutex (Zephyr mutexes need no cleanup).
 * @param mutex Mutex to release.
 */
static void tls_mutex_destroy(mbedtls_platform_mutex_t *mutex)
{
	ARG_UNUSED(mutex);
}

/**
 * @brief Lock a platform mutex, waiting as long as needed.
 * @param mutex Mutex to lock.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_mutex_lock(mbedtls_platform_mutex_t *mutex)
{
	return k_mutex_lock(mutex, K_FOREVER);
}

/**
 * @brief Unlock a platform mutex.
 * @param mutex Mutex to unlock.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_mutex_unlock(mbedtls_platform_mutex_t *mutex)
{
	return k_mutex_unlock(mutex);
}

/**
 * @brief Initialize a platform condition variable.
 * @param cond Condition variable to initialize.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_cond_init(mbedtls_platform_condition_variable_t *cond)
{
	return k_condvar_init(cond);
}

/**
 * @brief Release a platform condition variable (no cleanup needed).
 * @param cond Condition variable to release.
 */
static void tls_cond_destroy(mbedtls_platform_condition_variable_t *cond)
{
	ARG_UNUSED(cond);
}

/**
 * @brief Wake one waiter of a condition variable.
 * @param cond Condition variable.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_cond_signal(mbedtls_platform_condition_variable_t *cond)
{
	return k_condvar_signal(cond);
}

/**
 * @brief Wake all waiters of a condition variable.
 * @param cond Condition variable.
 * @return 0 on success.
 */
static int tls_cond_broadcast(mbedtls_platform_condition_variable_t *cond)
{
	/* k_condvar_broadcast() returns the number of woken threads. */
	return (k_condvar_broadcast(cond) < 0) ? -EINVAL : 0;
}

/**
 * @brief Wait on a condition variable, releasing the mutex meanwhile.
 * @param cond  Condition variable.
 * @param mutex Mutex held by the caller.
 * @return 0 on success, negative errno otherwise.
 */
static int tls_cond_wait(mbedtls_platform_condition_variable_t *cond,
			 mbedtls_platform_mutex_t *mutex)
{
	return k_condvar_wait(cond, mutex, K_FOREVER);
}

/**
 * @brief Register the lock functions before the mbedTLS heap and PSA are set up.
 * @return 0.
 */
static int tls_threading_init(void)
{
	mbedtls_threading_set_alt(tls_mutex_init, tls_mutex_destroy, tls_mutex_lock,
				  tls_mutex_unlock, tls_cond_init, tls_cond_destroy,
				  tls_cond_signal, tls_cond_broadcast, tls_cond_wait);
	return 0;
}

SYS_INIT(tls_threading_init, PRE_KERNEL_1, 0);
