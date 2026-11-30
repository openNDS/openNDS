/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file crypto_mbedtls.c
    @brief openNDS crypto backend: mbedtls (the default opennds package)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <string.h>

#include <mbedtls/aes.h>
#include <mbedtls/bignum.h>
#include <mbedtls/ecp.h>
#include <mbedtls/gcm.h>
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

/* Random numbers for the blinding in mbedtls_ecp_mul */
static int ecp_random(void *ctx, unsigned char *buf, size_t len)
{
	(void)ctx;

	if (crypto_random(buf, len) != 0) {
		return MBEDTLS_ERR_ECP_RANDOM_FAILED;
	}

	return 0;
}

int crypto_x25519(const unsigned char k[CRYPTO_X25519_LEN], const unsigned char u[CRYPTO_X25519_LEN],
	unsigned char out[CRYPTO_X25519_LEN])
{
	mbedtls_ecp_group grp;
	mbedtls_mpi scalar;
	mbedtls_ecp_point point;
	mbedtls_ecp_point result;
	unsigned char clamped[CRYPTO_X25519_LEN];
	size_t written = 0;
	int ret;

	/* RFC 7748 section 5: clear the low 3 bits and the top bit, set bit 254 */
	memcpy(clamped, k, sizeof(clamped));
	clamped[0] &= 248;
	clamped[31] &= 127;
	clamped[31] |= 64;

	mbedtls_ecp_group_init(&grp);
	mbedtls_mpi_init(&scalar);
	mbedtls_ecp_point_init(&point);
	mbedtls_ecp_point_init(&result);

	ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519);

	if (ret == 0) {
		/* Curve25519 values are little endian, as in RFC 7748 */
		ret = mbedtls_mpi_read_binary_le(&scalar, clamped, sizeof(clamped));
	}

	if (ret == 0) {
		/* This also clears the top bit of u, as RFC 7748 says */
		ret = mbedtls_ecp_point_read_binary(&grp, &point, u, CRYPTO_X25519_LEN);
	}

	if (ret == 0) {
		ret = mbedtls_ecp_mul(&grp, &result, &scalar, &point, ecp_random, NULL);
	}

	if (ret == 0) {
		ret = mbedtls_ecp_point_write_binary(&grp, &result, MBEDTLS_ECP_PF_UNCOMPRESSED, &written, out, CRYPTO_X25519_LEN);
	}

	mbedtls_ecp_point_free(&result);
	mbedtls_ecp_point_free(&point);
	mbedtls_mpi_free(&scalar);
	mbedtls_ecp_group_free(&grp);
	crypto_wipe(clamped, sizeof(clamped));

	if (ret != 0 || written != CRYPTO_X25519_LEN) {
		return -1;
	}

	return 0;
}

int crypto_aes256_gcm_decrypt(const unsigned char key[CRYPTO_AES256_KEY_LEN], const unsigned char *iv, size_t iv_len,
	const void *aad, size_t aad_len, const unsigned char *in, size_t len,
	const unsigned char tag[CRYPTO_GCM_TAG_LEN], unsigned char *out)
{
	mbedtls_gcm_context ctx;
	int ret;

	mbedtls_gcm_init(&ctx);
	ret = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256);

	if (ret == 0) {
		ret = mbedtls_gcm_auth_decrypt(&ctx, len, iv, iv_len, aad, aad_len, tag, CRYPTO_GCM_TAG_LEN, in, out);
	}

	mbedtls_gcm_free(&ctx);

	if (ret != 0) {
		crypto_wipe(out, len);
		return -1;
	}

	return 0;
}
