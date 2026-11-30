/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto_openssl.c
    @brief openNDS crypto backend: OpenSSL (the opennds-openssl package)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "crypto.h"

/* HMAC() needs a key pointer even for an empty key */
static const unsigned char empty_key[1] = {0};

const char *crypto_backend(void)
{
	static char name[64];

	snprintf(name, sizeof(name), "OpenSSL %s", OpenSSL_version(OPENSSL_VERSION_STRING));

	return name;
}

int crypto_init(void)
{
	if (OPENSSL_init_crypto(0, NULL) != 1) {
		return -1;
	}

	return 0;
}

int crypto_sha256(const void *data, size_t len, unsigned char out[CRYPTO_SHA256_LEN])
{
	unsigned int out_len = 0;

	if (EVP_Digest(data, len, out, &out_len, EVP_sha256(), NULL) != 1) {
		return -1;
	}

	if (out_len != CRYPTO_SHA256_LEN) {
		return -1;
	}

	return 0;
}

int crypto_hmac_sha256(const void *key, size_t key_len, const void *data, size_t data_len, unsigned char out[CRYPTO_SHA256_LEN])
{
	unsigned int out_len = 0;

	if (key_len > INT_MAX) {
		return -1;
	}

	if (key_len == 0) {
		key = empty_key;
	}

	if (HMAC(EVP_sha256(), key, (int)key_len, data, data_len, out, &out_len) == NULL) {
		return -1;
	}

	if (out_len != CRYPTO_SHA256_LEN) {
		return -1;
	}

	return 0;
}

int crypto_pbkdf2_sha256(const void *password, size_t password_len, const void *salt, size_t salt_len,
	unsigned int iterations, unsigned char *out, size_t out_len)
{
	if (password_len > INT_MAX || salt_len > INT_MAX || out_len > INT_MAX || iterations > INT_MAX) {
		return -1;
	}

	if (PKCS5_PBKDF2_HMAC(password, (int)password_len, salt, (int)salt_len, (int)iterations,
			EVP_sha256(), (int)out_len, out) != 1) {
		return -1;
	}

	return 0;
}

int crypto_aes256_cbc_blocks(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char iv[CRYPTO_AES_BLOCK_LEN],
	const unsigned char *in, size_t len, unsigned char *out)
{
	EVP_CIPHER_CTX *ctx;
	int written = 0;
	int last = 0;
	int ok;

	if (len % CRYPTO_AES_BLOCK_LEN != 0 || len > INT_MAX) {
		return -1;
	}

	ctx = EVP_CIPHER_CTX_new();

	if (ctx == NULL) {
		return -1;
	}

	ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), NULL, key, iv);

	if (ok == 1) {
		/* crypto.c pads, so OpenSSL must not pad again */
		ok = EVP_CIPHER_CTX_set_padding(ctx, 0);
	}

	if (ok == 1) {
		ok = EVP_EncryptUpdate(ctx, out, &written, in, (int)len);
	}

	if (ok == 1) {
		ok = EVP_EncryptFinal_ex(ctx, out + written, &last);
	}

	EVP_CIPHER_CTX_free(ctx);

	if (ok != 1 || (size_t)(written + last) != len) {
		return -1;
	}

	return 0;
}

int crypto_x25519(const unsigned char k[CRYPTO_X25519_LEN], const unsigned char u[CRYPTO_X25519_LEN],
	unsigned char out[CRYPTO_X25519_LEN])
{
	EVP_PKEY *own;
	EVP_PKEY *peer;
	EVP_PKEY_CTX *ctx = NULL;
	size_t out_len = CRYPTO_X25519_LEN;
	int ok = 0;

	/* OpenSSL clamps the scalar and masks the top bit of u itself */
	own = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, k, CRYPTO_X25519_LEN);
	peer = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, u, CRYPTO_X25519_LEN);

	if (own != NULL && peer != NULL) {
		ctx = EVP_PKEY_CTX_new(own, NULL);
	}

	if (ctx != NULL) {
		ok = EVP_PKEY_derive_init(ctx);
	}

	if (ok == 1) {
		ok = EVP_PKEY_derive_set_peer(ctx, peer);
	}

	if (ok == 1) {
		ok = EVP_PKEY_derive(ctx, out, &out_len);
	}

	EVP_PKEY_CTX_free(ctx);
	EVP_PKEY_free(peer);
	EVP_PKEY_free(own);

	if (ok != 1 || out_len != CRYPTO_X25519_LEN) {
		return -1;
	}

	return 0;
}

int crypto_aes256_gcm_decrypt(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char *iv, size_t iv_len,
	const void *aad, size_t aad_len, const unsigned char *in, size_t len,
	const unsigned char tag[CRYPTO_GCM_TAG_LEN], unsigned char *out)
{
	EVP_CIPHER_CTX *ctx;
	unsigned char tag_copy[CRYPTO_GCM_TAG_LEN];
	int written = 0;
	int last = 0;
	int ok;

	if (len > INT_MAX || aad_len > INT_MAX || iv_len > INT_MAX) {
		return -1;
	}

	ctx = EVP_CIPHER_CTX_new();

	if (ctx == NULL) {
		return -1;
	}

	/* EVP_CTRL_GCM_SET_TAG takes a non-const pointer */
	memcpy(tag_copy, tag, sizeof(tag_copy));

	ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL);

	if (ok == 1) {
		ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, (int)iv_len, NULL);
	}

	if (ok == 1) {
		ok = EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv);
	}

	if (ok == 1 && aad_len > 0) {
		ok = EVP_DecryptUpdate(ctx, NULL, &written, aad, (int)aad_len);
	}

	if (ok == 1) {
		written = 0;
		ok = EVP_DecryptUpdate(ctx, out, &written, in, (int)len);
	}

	if (ok == 1) {
		ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, CRYPTO_GCM_TAG_LEN, tag_copy);
	}

	if (ok == 1) {
		/* This is where a wrong tag is found */
		ok = EVP_DecryptFinal_ex(ctx, out + written, &last);
	}

	EVP_CIPHER_CTX_free(ctx);

	if (ok != 1 || (size_t)(written + last) != len) {
		crypto_wipe(out, len);
		return -1;
	}

	return 0;
}
