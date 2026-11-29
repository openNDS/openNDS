/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto.h
    @brief openNDS crypto interface
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    One backend is compiled in, chosen at build time with CRYPTO_BACKEND:
    crypto_mbedtls.c (the default opennds package) or crypto_openssl.c (the
    opennds-openssl package). Only the backend files include mbedtls or
    OpenSSL headers, so the rest of openNDS is the same for both.

    The backend provides SHA-256, HMAC-SHA256 and PBKDF2-HMAC-SHA256.
    crypto.c builds the rest on those: random bytes (getrandom), HKDF
    (RFC 5869) and hex output. Both backends are checked against the same
    test vectors (make test).
*/

#ifndef _NDS_CRYPTO_H_
#define _NDS_CRYPTO_H_

#include <stddef.h>

/** @brief Length of a SHA-256 digest in bytes */
#define CRYPTO_SHA256_LEN 32

/** @brief Buffer size for a SHA-256 digest as lowercase hex, with the NUL */
#define CRYPTO_SHA256_HEX_SIZE 65

/** @brief Name and version of the compiled-in backend, eg "mbedtls 3.6.7" */
const char *crypto_backend(void);

/** @brief Initialise the crypto library. Call once before any other crypto call.
 *
 * Returns 0 on success, -1 on failure.
 */
int crypto_init(void);

/** @brief SHA-256 of a buffer. Returns 0 or -1. */
int crypto_sha256(const void *data, size_t len, unsigned char out[CRYPTO_SHA256_LEN]);

/** @brief HMAC-SHA256 of data under key. Returns 0 or -1. */
int crypto_hmac_sha256(const void *key, size_t key_len, const void *data, size_t data_len, unsigned char out[CRYPTO_SHA256_LEN]);

/** @brief PBKDF2-HMAC-SHA256 (RFC 8018). Returns 0 or -1. */
int crypto_pbkdf2_sha256(const void *password, size_t password_len, const void *salt, size_t salt_len,
	unsigned int iterations, unsigned char *out, size_t out_len);

/* ---- crypto.c, the same for both backends ---- */

/** @brief Cryptographically secure random bytes from the kernel. Returns 0 or -1. */
int crypto_random(void *buf, size_t len);

/** @brief HKDF-Extract with SHA-256 (RFC 5869). Returns 0 or -1. */
int crypto_hkdf_extract(const void *salt, size_t salt_len, const void *ikm, size_t ikm_len, unsigned char prk[CRYPTO_SHA256_LEN]);

/** @brief HKDF-Expand with SHA-256 (RFC 5869). info at most 256 bytes. Returns 0 or -1. */
int crypto_hkdf_expand(const unsigned char prk[CRYPTO_SHA256_LEN], const void *info, size_t info_len, unsigned char *out, size_t out_len);

/** @brief Write len bytes as lowercase hex. out must hold 2 * len + 1 bytes. */
void crypto_hex(const unsigned char *in, size_t len, char *out);

/** @brief SHA-256 of a string as lowercase hex, as "printf '%s' | sha256sum" prints it. Returns 0 or -1. */
int crypto_sha256_hex(const char *str, char out[CRYPTO_SHA256_HEX_SIZE]);

/** @brief HMAC-SHA256 of a string under a string key, as lowercase hex. Returns 0 or -1. */
int crypto_hmac_sha256_hex(const char *key, const char *data, char out[CRYPTO_SHA256_HEX_SIZE]);

/** @brief Overwrite a buffer with zeros in a way the compiler does not remove */
void crypto_wipe(void *buf, size_t len);

#endif /* _NDS_CRYPTO_H_ */
