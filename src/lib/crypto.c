/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto.c
    @brief openNDS crypto functions that are the same for both backends
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    HKDF is built on the backend's HMAC-SHA256, as apmond does, so it does
    not depend on optional mbedtls build switches.
*/

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/types.h>

#include "crypto.h"

/* The longest HKDF info this code accepts */
#define HKDF_INFO_MAX 256

int crypto_random(void *buf, size_t len)
{
	unsigned char *p = buf;
	ssize_t n;

	while (len > 0) {
		/* Blocks only until the kernel random pool is seeded at boot */
		n = getrandom(p, len, 0);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}

			return -1;
		}

		p += n;
		len -= (size_t)n;
	}

	return 0;
}

int crypto_hkdf_extract(const void *salt, size_t salt_len, const void *ikm, size_t ikm_len, unsigned char prk[CRYPTO_SHA256_LEN])
{
	return crypto_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

int crypto_hkdf_expand(const unsigned char prk[CRYPTO_SHA256_LEN], const void *info, size_t info_len, unsigned char *out, size_t out_len)
{
	unsigned char block[CRYPTO_SHA256_LEN];
	unsigned char input[CRYPTO_SHA256_LEN + HKDF_INFO_MAX + 1];
	unsigned char counter = 1;
	size_t prev_len = 0;
	size_t done = 0;
	size_t take;
	size_t n;
	int rc = 0;

	if (info_len > HKDF_INFO_MAX) {
		return -1;
	}

	if (out_len > 255 * CRYPTO_SHA256_LEN) {
		return -1;
	}

	while (done < out_len) {
		/* T(i) = HMAC(PRK, T(i-1) | info | i) */
		n = 0;
		memcpy(input, block, prev_len);
		n += prev_len;
		memcpy(input + n, info, info_len);
		n += info_len;
		input[n] = counter;
		n += 1;

		if (crypto_hmac_sha256(prk, CRYPTO_SHA256_LEN, input, n, block) != 0) {
			rc = -1;
			break;
		}

		take = out_len - done;

		if (take > CRYPTO_SHA256_LEN) {
			take = CRYPTO_SHA256_LEN;
		}

		memcpy(out + done, block, take);
		done += take;
		prev_len = CRYPTO_SHA256_LEN;
		counter++;
	}

	crypto_wipe(block, sizeof(block));
	crypto_wipe(input, sizeof(input));

	return rc;
}

int crypto_aes256_cbc_encrypt(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char iv[CRYPTO_AES_BLOCK_LEN],
	const void *in, size_t in_len, unsigned char *out, size_t out_size, size_t *out_len)
{
	unsigned char *padded;
	size_t pad;
	size_t total;
	size_t i;
	int rc;

	*out_len = 0;

	/* PKCS#7: always 1 to 16 bytes of padding, each holding the count */
	pad = CRYPTO_AES_BLOCK_LEN - (in_len % CRYPTO_AES_BLOCK_LEN);
	total = in_len + pad;

	if (total < in_len || out_size < total) {
		return -1;
	}

	padded = malloc(total);

	if (padded == NULL) {
		return -1;
	}

	if (in_len > 0) {
		memcpy(padded, in, in_len);
	}

	for (i = in_len; i < total; i++) {
		padded[i] = (unsigned char)pad;
	}

	rc = crypto_aes256_cbc_blocks(key, iv, padded, total, out);
	crypto_wipe(padded, total);
	free(padded);

	if (rc != 0) {
		return -1;
	}

	*out_len = total;

	return 0;
}

int crypto_x25519_keypair(unsigned char secret[CRYPTO_X25519_LEN], unsigned char pub[CRYPTO_X25519_LEN])
{
	unsigned char base[CRYPTO_X25519_LEN];

	memset(base, 0, sizeof(base));
	base[0] = 9;

	if (crypto_random(secret, CRYPTO_X25519_LEN) != 0) {
		return -1;
	}

	if (crypto_x25519(secret, base, pub) != 0) {
		crypto_wipe(secret, CRYPTO_X25519_LEN);
		return -1;
	}

	return 0;
}

int crypto_x25519_shared(const unsigned char secret[CRYPTO_X25519_LEN], const unsigned char peer[CRYPTO_X25519_LEN],
	unsigned char shared[CRYPTO_X25519_LEN])
{
	unsigned char any = 0;
	size_t i;

	if (crypto_x25519(secret, peer, shared) != 0) {
		crypto_wipe(shared, CRYPTO_X25519_LEN);
		return -1;
	}

	for (i = 0; i < CRYPTO_X25519_LEN; i++) {
		any |= shared[i];
	}

	if (any == 0) {
		return -1;
	}

	return 0;
}

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}

	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}

	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}

	return -1;
}

int crypto_unhex(const char *hex, unsigned char *out, size_t len)
{
	size_t i;
	int high;
	int low;

	if (hex == NULL || strlen(hex) != 2 * len) {
		return -1;
	}

	for (i = 0; i < len; i++) {
		high = hex_digit(hex[2 * i]);
		low = hex_digit(hex[2 * i + 1]);

		if (high < 0 || low < 0) {
			return -1;
		}

		out[i] = (unsigned char)(high * 16 + low);
	}

	return 0;
}

void crypto_hex(const unsigned char *in, size_t len, char *out)
{
	const char digits[] = "0123456789abcdef";
	size_t i;

	for (i = 0; i < len; i++) {
		out[2 * i] = digits[in[i] >> 4];
		out[2 * i + 1] = digits[in[i] & 0x0f];
	}

	out[2 * len] = '\0';
}

int crypto_sha256_hex(const char *str, char out[CRYPTO_SHA256_HEX_SIZE])
{
	unsigned char digest[CRYPTO_SHA256_LEN];

	out[0] = '\0';

	if (crypto_sha256(str, strlen(str), digest) != 0) {
		return -1;
	}

	crypto_hex(digest, sizeof(digest), out);

	return 0;
}

int crypto_hmac_sha256_hex(const char *key, const char *data, char out[CRYPTO_SHA256_HEX_SIZE])
{
	unsigned char mac[CRYPTO_SHA256_LEN];

	out[0] = '\0';

	if (crypto_hmac_sha256(key, strlen(key), data, strlen(data), mac) != 0) {
		return -1;
	}

	crypto_hex(mac, sizeof(mac), out);
	crypto_wipe(mac, sizeof(mac));

	return 0;
}

void crypto_wipe(void *buf, size_t len)
{
	volatile unsigned char *p = buf;
	size_t i;

	for (i = 0; i < len; i++) {
		p[i] = 0;
	}
}
