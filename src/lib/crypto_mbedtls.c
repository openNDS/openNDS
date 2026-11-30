/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto_mbedtls.c
    @brief openNDS crypto backend: mbedtls (the default opennds package)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <string.h>

#include <mbedtls/aes.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <psa/crypto.h>

#include "crypto.h"

/* mbedtls_md_hmac() needs a key pointer even for an empty key */
static const unsigned char empty_key[1] = {0};

const char *crypto_backend(void)
{
	return "mbedtls " MBEDTLS_VERSION_STRING;
}

int crypto_init(void)
{
	psa_status_t status;

	/* mbedtls 3.x can route hashes and MACs through PSA, which must be initialised first */
	status = psa_crypto_init();

	if (status != PSA_SUCCESS) {
		return -1;
	}

	return 0;
}

int crypto_sha256(const void *data, size_t len, unsigned char out[CRYPTO_SHA256_LEN])
{
	int ret;

	/* The last argument 0 selects SHA-256, not SHA-224 */
	ret = mbedtls_sha256(data, len, out, 0);

	if (ret != 0) {
		return -1;
	}

	return 0;
}

int crypto_hmac_sha256(const void *key, size_t key_len, const void *data, size_t data_len, unsigned char out[CRYPTO_SHA256_LEN])
{
	const mbedtls_md_info_t *md;
	int ret;

	md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);

	if (md == NULL) {
		return -1;
	}

	if (key_len == 0) {
		key = empty_key;
	}

	ret = mbedtls_md_hmac(md, key, key_len, data, data_len, out);

	if (ret != 0) {
		return -1;
	}

	return 0;
}

int crypto_pbkdf2_sha256(const void *password, size_t password_len, const void *salt, size_t salt_len,
	unsigned int iterations, unsigned char *out, size_t out_len)
{
	int ret;

	ret = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, password, password_len, salt, salt_len,
		iterations, (uint32_t)out_len, out);

	if (ret != 0) {
		return -1;
	}

	return 0;
}

int crypto_aes256_cbc_blocks(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char iv[CRYPTO_AES_BLOCK_LEN],
	const unsigned char *in, size_t len, unsigned char *out)
{
	mbedtls_aes_context ctx;
	unsigned char chain[CRYPTO_AES_BLOCK_LEN];
	int ret;

	if (len % CRYPTO_AES_BLOCK_LEN != 0) {
		return -1;
	}

	/* mbedtls changes the IV as it goes, so it works on a copy */
	memcpy(chain, iv, sizeof(chain));
	mbedtls_aes_init(&ctx);
	ret = mbedtls_aes_setkey_enc(&ctx, key, 256);

	if (ret == 0) {
		ret = mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_ENCRYPT, len, chain, in, out);
	}

	mbedtls_aes_free(&ctx);
	crypto_wipe(chain, sizeof(chain));

	if (ret != 0) {
		return -1;
	}

	return 0;
}
