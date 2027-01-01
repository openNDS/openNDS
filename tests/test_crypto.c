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

static void test_aes(void)
{
	/* The PHP FAS examples use the first 32 characters of faskey as the key */
	const char *faskey = "c775e7b757ede630cd0aa1113bd102661ab38829ca52a6422ab782862f268646";
	const unsigned char *iv = (const unsigned char *)"0123456789abcdef";
	unsigned char nist_key[32];
	unsigned char nist_iv[16];
	unsigned char nist_in[16];
	unsigned char enc[64];
	char enc_hex[129];
	size_t enc_len;

	/* NIST SP 800-38A F.2.5, first block */
	unhex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", nist_key, sizeof(nist_key));
	unhex("000102030405060708090a0b0c0d0e0f", nist_iv, sizeof(nist_iv));
	unhex("6bc1bee22e409f96e93d7e117393172a", nist_in, sizeof(nist_in));
	check(crypto_aes256_cbc_blocks(nist_key, nist_iv, nist_in, 16, enc) == 0, "aes cbc blocks run");
	crypto_hex(enc, 16, enc_hex);
	check(strcmp(enc_hex, "f58c4c04d6e5f1ba779eabfb5f7bfbd6") == 0, "aes cbc matches NIST SP 800-38A");
	check(crypto_aes256_cbc_blocks(nist_key, nist_iv, nist_in, 15, enc) != 0, "aes cbc blocks refuse a part block");

	/* Expected values from PHP openssl_encrypt(..., "aes-256-cbc", $faskey, OPENSSL_RAW_DATA, $iv) */
	check(crypto_aes256_cbc_encrypt((const unsigned char *)faskey, iv, "", 0, enc, sizeof(enc), &enc_len) == 0, "aes of nothing runs");
	crypto_hex(enc, enc_len, enc_hex);
	check(strcmp(enc_hex, "e2280c6ea0400f19c4561799a6f2a280") == 0, "aes of nothing is one block of padding, as PHP");

	check(crypto_aes256_cbc_encrypt((const unsigned char *)faskey, iv, "hid=abc, clientip=192.168.1.2, ", 31, enc, sizeof(enc), &enc_len) == 0, "aes runs");
	crypto_hex(enc, enc_len, enc_hex);
	check(strcmp(enc_hex, "15d8a76deb185fc7eb60824de96901ccfab5e64310f7a33f2df77c123a99479d") == 0, "aes matches PHP");

	check(crypto_aes256_cbc_encrypt((const unsigned char *)faskey, iv, "0123456789abcdef", 16, enc, sizeof(enc), &enc_len) == 0, "aes of a whole block runs");
	crypto_hex(enc, enc_len, enc_hex);
	check(strcmp(enc_hex, "3d29d558dbbf751a034d5dcdf4b11f78b0e7a8b330aeda8945c14a26441023ba") == 0, "a whole block gets a block of padding, as PHP");

	check(crypto_aes256_cbc_encrypt((const unsigned char *)faskey, iv, "0123456789abcdef", 16, enc, 31, &enc_len) != 0, "aes refuses a short output buffer");
}

static void test_x25519(void)
{
	unsigned char k[32];
	unsigned char u[32];
	unsigned char out[32];
	unsigned char alice_sk[32];
	unsigned char alice_pk[32];
	unsigned char bob_sk[32];
	unsigned char bob_pk[32];
	unsigned char shared_a[32];
	unsigned char shared_b[32];
	unsigned char zero[32];
	char hex[65];

	/* RFC 7748 section 5.2, first test vector */
	unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", k, sizeof(k));
	unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u, sizeof(u));
	check(crypto_x25519(k, u, out) == 0, "x25519 runs");
	crypto_hex(out, sizeof(out), hex);
	check(strcmp(hex, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552") == 0, "x25519 matches RFC 7748 5.2");

	/* RFC 7748 section 6.1: both public keys and the shared secret */
	unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_sk, sizeof(alice_sk));
	unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_sk, sizeof(bob_sk));
	memset(u, 0, sizeof(u));
	u[0] = 9;
	check(crypto_x25519(alice_sk, u, alice_pk) == 0, "x25519 public key runs");
	crypto_hex(alice_pk, sizeof(alice_pk), hex);
	check(strcmp(hex, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a") == 0, "x25519 public key matches RFC 7748 6.1");
	check(crypto_x25519(bob_sk, u, bob_pk) == 0, "x25519 second public key runs");
	crypto_hex(bob_pk, sizeof(bob_pk), hex);
	check(strcmp(hex, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f") == 0, "x25519 second public key matches RFC 7748 6.1");
	check(crypto_x25519_shared(alice_sk, bob_pk, shared_a) == 0, "x25519 shared runs");
	check(crypto_x25519_shared(bob_sk, alice_pk, shared_b) == 0, "x25519 shared runs the other way");
	crypto_hex(shared_a, sizeof(shared_a), hex);
	check(strcmp(hex, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742") == 0, "x25519 shared matches RFC 7748 6.1");
	check(memcmp(shared_a, shared_b, sizeof(shared_a)) == 0, "both sides get the same shared secret");

	/* A peer key of zero gives an all-zero secret, which is refused */
	memset(zero, 0, sizeof(zero));
	check(crypto_x25519_shared(alice_sk, zero, shared_a) != 0, "x25519 shared refuses an all-zero result");

	/* A new key pair works with the other side */
	check(crypto_x25519_keypair(alice_sk, alice_pk) == 0, "x25519 key pair runs");
	check(crypto_x25519_shared(alice_sk, bob_pk, shared_a) == 0, "new key pair: shared runs");
	check(crypto_x25519_shared(bob_sk, alice_pk, shared_b) == 0, "new key pair: shared runs the other way");
	check(memcmp(shared_a, shared_b, sizeof(shared_a)) == 0, "new key pair: same shared secret");
	crypto_wipe(alice_sk, sizeof(alice_sk));
}

static void test_gcm(void)
{
	unsigned char key[32];
	unsigned char iv[12];
	unsigned char ct[64];
	unsigned char tag[16];
	unsigned char out[64];
	unsigned char zero[64];
	const char *aad = "opennds/12 enrol\n"
		"5af5f12dc371bda3caf08a19b6356e97d6d3eca36a074bb36bab1a86d16d8490\n"
		"0123456789abcdef0123456789abcdef";

	/* Made with PHP openssl_encrypt(..., "aes-256-gcm", ...) as in design note 7.4 */
	check(crypto_unhex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key, sizeof(key)) == 0, "gcm key hex");
	check(crypto_unhex("a0a1a2a3a4a5a6a7a8a9aaab", iv, sizeof(iv)) == 0, "gcm iv hex");
	check(crypto_unhex("847d1f4b70f835de5350e2b0331ef7b844946872ab8f7b5bac3f43e44f9d4067"
		"eb4f23cb961b35053cf860ab3f49b09f747d202906e22a1c27383238c114b785", ct, sizeof(ct)) == 0, "gcm ciphertext hex");
	check(crypto_unhex("9ff571743c82f0092a080760e1983557", tag, sizeof(tag)) == 0, "gcm tag hex");
	check(crypto_aes256_gcm_decrypt(key, iv, sizeof(iv), aad, strlen(aad), ct, sizeof(ct), tag, out) == 0, "gcm decrypt runs");
	check(memcmp(out, "becf537a15ec4d7f481b989701eb065f99d499f8cddc633f3ffad20bff9fed25", 64) == 0, "gcm decrypt matches PHP");

	memset(zero, 0, sizeof(zero));
	tag[15] ^= 1;
	check(crypto_aes256_gcm_decrypt(key, iv, sizeof(iv), aad, strlen(aad), ct, sizeof(ct), tag, out) != 0, "gcm refuses a changed tag");
	check(memcmp(out, zero, sizeof(out)) == 0, "gcm wipes the output on a bad tag");
	tag[15] ^= 1;
	ct[0] ^= 1;
	check(crypto_aes256_gcm_decrypt(key, iv, sizeof(iv), aad, strlen(aad), ct, sizeof(ct), tag, out) != 0, "gcm refuses a changed ciphertext");
	ct[0] ^= 1;
	check(crypto_aes256_gcm_decrypt(key, iv, sizeof(iv), aad, strlen(aad) - 1, ct, sizeof(ct), tag, out) != 0, "gcm refuses changed extra data");
}

static void test_unhex(void)
{
	unsigned char b[2];

	check(crypto_unhex("0aFf", b, 2) == 0 && b[0] == 0x0a && b[1] == 0xff, "unhex reads both cases");
	check(crypto_unhex("0a", b, 2) != 0, "unhex refuses a short string");
	check(crypto_unhex("0g00", b, 2) != 0, "unhex refuses a non-hex character");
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
	test_aes();
	test_x25519();
	test_gcm();
	test_unhex();
	test_random();

	return finish("crypto");
}
