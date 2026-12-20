/*
 * TF-PSA-Crypto user configuration of the SMP build (CONFIG_TF_PSA_CRYPTO_USER_CONFIG_FILE).
 *
 * Under SMP, TLS handshakes run on both CPUs at once. The mbedTLS heap, the PSA key slots and
 * the PSA random generator are global, so they need the library's own locks. The lock
 * functions are Zephyr kernel objects, registered by src/tls_threading.c.
 */
#ifndef TLS_THREADING_CONFIG_H_
#define TLS_THREADING_CONFIG_H_

#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_ALT

#endif /* TLS_THREADING_CONFIG_H_ */
