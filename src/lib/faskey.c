/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file faskey.c
    @brief The FAS key: generate, store, show once, export, rotate, derive and sign
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/crypto.h"
#include "lib/faskey.h"

int faskey_generate(char out[FASKEY_HEX_SIZE])
{
	unsigned char key[FASKEY_BYTES];

	if (crypto_random(key, sizeof(key)) != 0) {
		out[0] = '\0';
		return -1;
	}

	crypto_hex(key, sizeof(key), out);
	crypto_wipe(key, sizeof(key));
	return 0;
}

int faskey_valid(const char *key)
{
	size_t len;
	size_t i;

	if (key == NULL) {
		return 0;
	}

	len = strlen(key);

	if (len == 0 || len > FASKEY_MAX_LEN) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if (!isalnum((unsigned char)key[i])) {
			return 0;
		}
	}

	return 1;
}

int faskey_valid_gatewayhash(const char *gatewayhash)
{
	size_t i;

	if (gatewayhash == NULL || strlen(gatewayhash) != 64) {
		return 0;
	}

	for (i = 0; i < 64; i++) {
		if (!isdigit((unsigned char)gatewayhash[i]) && !(gatewayhash[i] >= 'a' && gatewayhash[i] <= 'f')) {
			return 0;
		}
	}

	return 1;
}

int faskey_export(const char *path, const char *key)
{
	int fd;
	size_t len = strlen(key);
	ssize_t w;
	int saved;

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);

	if (fd < 0) {
		return -1;
	}

	w = write(fd, key, len);

	if (w < 0 || (size_t)w != len) {
		goto fail;
	}

	w = write(fd, "\n", 1);

	if (w != 1) {
		goto fail;
	}

	if (fsync(fd) != 0) {
		goto fail;
	}

	if (close(fd) != 0) {
		unlink(path);
		return -1;
	}

	return 0;

fail:
	saved = errno;
	close(fd);
	unlink(path);
	errno = saved;
	return -1;
}

int faskey_mark_shown(const char *marker)
{
	int fd;

	fd = open(marker, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, S_IRUSR | S_IWUSR);

	if (fd < 0) {
		if (errno == EEXIST) {
			return 1;
		}

		return -1;
	}

	close(fd);
	return 0;
}

int faskey_clear_shown(const char *marker)
{
	if (unlink(marker) != 0 && errno != ENOENT) {
		return -1;
	}

	return 0;
}

int faskey_derive(const char *root, const char *gatewayhash, char out[FASKEY_HEX_SIZE])
{
	unsigned char ikm[CRYPTO_SHA256_LEN];
	unsigned char prk[CRYPTO_SHA256_LEN];
	unsigned char key[FASKEY_BYTES];
	char info[sizeof(FASKEY_HKDF_INFO) + 64];
	int n;
	int rc = -1;

	out[0] = '\0';

	if (root == NULL || root[0] == '\0' || !faskey_valid_gatewayhash(gatewayhash)) {
		return -1;
	}

	n = snprintf(info, sizeof(info), "%s%s", FASKEY_HKDF_INFO, gatewayhash);

	if (n < 0 || (size_t)n >= sizeof(info)) {
		return -1;
	}

	if (crypto_pbkdf2_sha256(root, strlen(root), FASKEY_PBKDF2_SALT, strlen(FASKEY_PBKDF2_SALT),
			FASKEY_PBKDF2_ITERATIONS, ikm, sizeof(ikm)) != 0) {
		goto out;
	}

	if (crypto_hkdf_extract(FASKEY_HKDF_SALT, strlen(FASKEY_HKDF_SALT), ikm, sizeof(ikm), prk) != 0) {
		goto out;
	}

	if (crypto_hkdf_expand(prk, info, (size_t)n, key, sizeof(key)) != 0) {
		goto out;
	}

	crypto_hex(key, sizeof(key), out);
	rc = 0;

out:
	crypto_wipe(ikm, sizeof(ikm));
	crypto_wipe(prk, sizeof(prk));
	crypto_wipe(key, sizeof(key));
	return rc;
}

int faskey_sign_v11(const char *key, const char *action, const char *gatewayhash, const char *payload_b64,
	char out[FASKEY_HEX_SIZE])
{
	char *msg;
	size_t len;
	int rc;

	out[0] = '\0';

	if (key == NULL || action == NULL || gatewayhash == NULL || payload_b64 == NULL) {
		return -1;
	}

	len = strlen(action) + strlen(gatewayhash) + strlen(payload_b64) + 3;
	msg = malloc(len);

	if (msg == NULL) {
		return -1;
	}

	snprintf(msg, len, "%s\n%s\n%s", action, gatewayhash, payload_b64);
	rc = crypto_hmac_sha256_hex(key, msg, out);
	free(msg);
	return rc;
}
