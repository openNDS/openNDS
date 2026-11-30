/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto.h
    @brief openNDS crypto interface
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    One backend is compiled in, chosen at build time with CRYPTO_BACKEND:
    crypto_mbedtls.c (the default opennds package) or crypto_openssl.c (the
    opennds-openssl package). Only the backend files include mbedtls or
    OpenSSL headers, so the rest of openNDS is the same for both.

    The backend provides SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256,
    AES-256-CBC on whole blocks, X25519 and AES-256-GCM decryption. crypto.c
    builds the rest on those: random bytes (getrandom), HKDF (RFC 5869),
    AES-256-CBC with PKCS#7 padding, X25519 key pairs and hex output. Both backends are checked against the same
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

/** @brief Length of an AES-256 key in bytes */
#define CRYPTO_AES256_KEY_LEN 32

/** @brief Length of an AES block and of a CBC initialisation vector in bytes */
#define CRYPTO_AES_BLOCK_LEN 16

/** @brief AES-256-CBC encryption of whole blocks, with no padding.
 *
 * len must be a multiple of CRYPTO_AES_BLOCK_LEN. out holds len bytes.
 * Returns 0 or -1.
 */
int crypto_aes256_cbc_blocks(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char iv[CRYPTO_AES_BLOCK_LEN],
	const unsigned char *in, size_t len, unsigned char *out);

/** @brief Length of an X25519 secret key, public key or shared secret in bytes */
#define CRYPTO_X25519_LEN 32

/** @brief Length of an AES-GCM tag in bytes (the full tag is always used) */
#define CRYPTO_GCM_TAG_LEN 16

/** @brief X25519 (RFC 7748): multiply the point u by the scalar k.
 *
 * All values are raw bytes in the RFC 7748 byte order (little endian).
 * The scalar is clamped as RFC 7748 says. With u = 9 (the base point) the
 * result is the public key for the secret key k.
 * Returns 0 or -1.
 */
int crypto_x25519(const unsigned char k[CRYPTO_X25519_LEN], const unsigned char u[CRYPTO_X25519_LEN],
	unsigned char out[CRYPTO_X25519_LEN]);

/** @brief AES-256-GCM decryption, checking the 16-byte tag.
 *
 * out holds len bytes. Returns 0 only when the tag is right; otherwise -1
 * and out is wiped.
 */
int crypto_aes256_gcm_decrypt(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char *iv, size_t iv_len,
	const void *aad, size_t aad_len, const unsigned char *in, size_t len,
	const unsigned char tag[CRYPTO_GCM_TAG_LEN], unsigned char *out);

/* ---- crypto.c, the same for both backends ---- */

/** @brief Make an X25519 key pair: a random secret key and its public key.
 *
 * Returns 0 or -1.
 */
int crypto_x25519_keypair(unsigned char secret[CRYPTO_X25519_LEN], unsigned char pub[CRYPTO_X25519_LEN]);

/** @brief X25519 shared secret of our secret key and the peer's public key.
 *
 * Fails (-1) when the result is all zeros, which a bad peer key gives
 * (RFC 7748 section 6.1).
 */
int crypto_x25519_shared(const unsigned char secret[CRYPTO_X25519_LEN], const unsigned char peer[CRYPTO_X25519_LEN],
	unsigned char shared[CRYPTO_X25519_LEN]);

/** @brief Read hex (either case) into bytes.
 *
 * hex must be exactly 2 * len characters. Returns 0 or -1.
 */
int crypto_unhex(const char *hex, unsigned char *out, size_t len);

/** @brief AES-256-CBC encryption with PKCS#7 padding, as PHP openssl_encrypt() does.
 *
 * out_size must be at least in_len + CRYPTO_AES_BLOCK_LEN. The length of the
 * result goes in *out_len. Returns 0 or -1.
 */
int crypto_aes256_cbc_encrypt(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char iv[CRYPTO_AES_BLOCK_LEN],
	const void *in, size_t in_len, unsigned char *out, size_t out_size, size_t *out_len);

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
