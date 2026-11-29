/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_crypto.c
    @brief Host tests for src/lib/crypto*.c, run for both backends (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>

#include "lib/crypto.h"
#include "test_common.h"
#include "vectors/crypto_vectors.h"

static unsigned char in[2048];
static unsigned char key[256];
static unsigned char out[64];
static char out_hex[129];

static void test_sha256(void)
{
	int len;
	int i;

	for (i = 0; sha256_vectors[i].in_hex != NULL; i++) {
		len = unhex(sha256_vectors[i].in_hex, in, sizeof(in));
		check(crypto_sha256(in, (size_t)len, out) == 0, "sha256 runs");
		crypto_hex(out, CRYPTO_SHA256_LEN, out_hex);
		check(strcmp(out_hex, sha256_vectors[i].out_hex) == 0, "sha256 matches the vector");
	}

	check(crypto_sha256_hex("test", out_hex) == 0, "sha256_hex runs");
	check(strcmp(out_hex, "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08") == 0, "sha256_hex(\"test\") is what sha256sum prints");
}

static void test_hmac(void)
{
	int key_len;
	int len;
	int i;

	for (i = 0; hmac_vectors[i].key_hex != NULL; i++) {
		key_len = unhex(hmac_vectors[i].key_hex, key, sizeof(key));
		len = unhex(hmac_vectors[i].data_hex, in, sizeof(in));
		check(crypto_hmac_sha256(key, (size_t)key_len, in, (size_t)len, out) == 0, "hmac runs");
		crypto_hex(out, CRYPTO_SHA256_LEN, out_hex);
		check(strcmp(out_hex, hmac_vectors[i].out_hex) == 0, "hmac matches the vector");
	}

	check(crypto_hmac_sha256_hex("Jefe", "what do ya want for nothing?", out_hex) == 0, "hmac_hex runs");
	check(strcmp(out_hex, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") == 0, "hmac_hex matches RFC 4231 case 2");
}

static void test_pbkdf2(void)
{
	unsigned char salt[128];
	int pw_len;
	int salt_len;
	int i;

	for (i = 0; pbkdf2_vectors[i].pw_hex != NULL; i++) {
		pw_len = unhex(pbkdf2_vectors[i].pw_hex, key, sizeof(key));
		salt_len = unhex(pbkdf2_vectors[i].salt_hex, salt, sizeof(salt));
		check(crypto_pbkdf2_sha256(key, (size_t)pw_len, salt, (size_t)salt_len,
			pbkdf2_vectors[i].iterations, out, pbkdf2_vectors[i].len) == 0, "pbkdf2 runs");
		crypto_hex(out, pbkdf2_vectors[i].len, out_hex);
		check(strcmp(out_hex, pbkdf2_vectors[i].out_hex) == 0, "pbkdf2 matches the vector");
	}
}

static void test_hkdf(void)
{
	unsigned char ikm[64];
	unsigned char salt[64];
	unsigned char info[64];
	unsigned char prk[CRYPTO_SHA256_LEN];
	int ikm_len;
	int salt_len;
	int info_len;

	ikm_len = unhex(hkdf_ikm_hex, ikm, sizeof(ikm));
	salt_len = unhex(hkdf_salt_hex, salt, sizeof(salt));
	info_len = unhex(hkdf_info_hex, info, sizeof(info));

	check(crypto_hkdf_extract(salt, (size_t)salt_len, ikm, (size_t)ikm_len, prk) == 0, "hkdf extract runs");
	crypto_hex(prk, sizeof(prk), out_hex);
	check(strcmp(out_hex, hkdf_prk_hex) == 0, "hkdf extract matches RFC 5869 A.1");

	check(crypto_hkdf_expand(prk, info, (size_t)info_len, out, 42) == 0, "hkdf expand runs");
	crypto_hex(out, 42, out_hex);
	check(strcmp(out_hex, hkdf_okm_hex) == 0, "hkdf expand matches RFC 5869 A.1");
}

static void test_random(void)
{
	unsigned char a[32];
	unsigned char b[32];
	unsigned char zero[32];

	memset(zero, 0, sizeof(zero));
	check(crypto_random(a, sizeof(a)) == 0, "random runs");
	check(crypto_random(b, sizeof(b)) == 0, "random runs again");
	check(memcmp(a, b, sizeof(a)) != 0, "two random buffers differ");
	check(memcmp(a, zero, sizeof(a)) != 0, "random buffer is not all zero");

	crypto_wipe(a, sizeof(a));
	check(memcmp(a, zero, sizeof(a)) == 0, "wipe clears the buffer");
}

int main(void)
{
	printf("crypto backend: %s\n", crypto_backend());
	check(crypto_init() == 0, "crypto_init");

	test_sha256();
	test_hmac();
	test_pbkdf2();
	test_hkdf();
	test_random();

	return finish("crypto");
}
