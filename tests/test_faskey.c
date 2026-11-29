/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_faskey.c
    @brief Host tests for src/lib/faskey.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/crypto.h"
#include "lib/faskey.h"
#include "test_common.h"
#include "vectors/faskey_vectors.h"

static char *read_all(const char *path)
{
	FILE *fp;
	long size;
	char *buf;
	size_t got;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return NULL;
	}

	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	buf = calloc(1, (size_t)size + 1);

	if (buf == NULL) {
		fclose(fp);
		return NULL;
	}

	got = fread(buf, 1, (size_t)size, fp);
	buf[got] = '\0';
	fclose(fp);
	return buf;
}

static int is_lower_hex(const char *s, size_t len)
{
	size_t i;

	if (strlen(s) != len) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if (!isdigit((unsigned char)s[i]) && !(s[i] >= 'a' && s[i] <= 'f')) {
			return 0;
		}
	}

	return 1;
}

int main(void)
{
	char dir_template[] = "/tmp/opennds-test-faskey-XXXXXX";
	char *dir;
	char marker[512];
	char out[FASKEY_HEX_SIZE];
	char key1[FASKEY_HEX_SIZE];
	char key2[FASKEY_HEX_SIZE];
	char raw[256];
	char what[160];
	char *after;
	struct stat st;
	int i;
	int ok;

	if (crypto_init() != 0) {
		printf("crypto_init failed\n");
		return 1;
	}

	dir = mkdtemp(dir_template);

	if (dir == NULL) {
		perror("mkdtemp");
		return 2;
	}

	// FAS request signatures: PHP, the v11 shell and Python agree on these
	for (i = 0; sign_vectors[i].key != NULL; i++) {
		ok = faskey_sign_v11(sign_vectors[i].key, sign_vectors[i].action, sign_vectors[i].gatewayhash,
			sign_vectors[i].payload, out) == 0;
		snprintf(what, sizeof(what), "FAS signature %d matches PHP hash_hmac (action %s)", i, sign_vectors[i].action);
		check(ok && strcmp(out, sign_vectors[i].mac) == 0, what);
	}

	// rhid = sha256(hid + faskey)
	for (i = 0; rhid_vectors[i].hid != NULL; i++) {
		snprintf(raw, sizeof(raw), "%s%s", rhid_vectors[i].hid, rhid_vectors[i].key);
		ok = crypto_sha256_hex(raw, out) == 0;
		snprintf(what, sizeof(what), "rhid %d matches PHP and the v11 shell", i);
		check(ok && strcmp(out, rhid_vectors[i].rhid) == 0, what);
	}

	// Derived per-gateway keys
	for (i = 0; derive_vectors[i].root != NULL; i++) {
		ok = faskey_derive(derive_vectors[i].root, derive_vectors[i].gatewayhash, out) == 0;
		snprintf(what, sizeof(what), "derived key %d matches Python PBKDF2 + HKDF", i);
		check(ok && strcmp(out, derive_vectors[i].key) == 0, what);
	}

	check(faskey_derive("", derive_vectors[0].gatewayhash, out) == -1, "derive refuses an empty root key");
	check(faskey_derive("abc", "ABCDEF", out) == -1, "derive refuses a bad gateway hash");
	check(faskey_derive("abc", "A5F3A50C3CBEC40AF4A1E1F5EAE18CFEC15A356A1DAA0643138181C32334A25D", out) == -1,
		"derive refuses an uppercase gateway hash");

	// Generation and validation
	check(faskey_generate(key1) == 0 && is_lower_hex(key1, 64), "generate gives 64 lowercase hex characters");
	check(faskey_generate(key2) == 0 && strcmp(key1, key2) != 0, "two generated keys differ");
	check(faskey_valid(key1), "a generated key is valid");
	check(faskey_valid("1234567890"), "a short alphanumeric key is valid");
	check(!faskey_valid(""), "an empty key is not valid");
	check(!faskey_valid("abc'def") && !faskey_valid("abc def") && !faskey_valid("abc\ndef"), "quotes, spaces and newlines are not valid");
	memset(raw, 'a', FASKEY_MAX_LEN + 1);
	raw[FASKEY_MAX_LEN + 1] = '\0';
	check(!faskey_valid(raw), "an over-long key is not valid");

	// Export
	snprintf(raw, sizeof(raw), "%s/exported", dir);
	check(faskey_export(raw, key1) == 0, "export to a new file");
	check(stat(raw, &st) == 0 && (st.st_mode & 07777) == 0600, "the exported file is mode 0600");
	after = read_all(raw);
	snprintf(what, sizeof(what), "%s\n", key1);
	check(after != NULL && strcmp(after, what) == 0, "the exported file holds the key and a newline");
	free(after);
	check(faskey_export(raw, key2) == -1 && errno == EEXIST, "export does not overwrite a file");
	unlink(raw);

	// Show once
	snprintf(marker, sizeof(marker), "%s/faskey.shown", dir);
	check(faskey_mark_shown(marker) == 0, "the first show is allowed");
	check(faskey_mark_shown(marker) == 1, "the second show is refused");
	check(faskey_clear_shown(marker) == 0, "rotate clears the marker");
	check(faskey_clear_shown(marker) == 0, "clearing a missing marker is fine");
	check(faskey_mark_shown(marker) == 0, "a new key can be shown once");
	unlink(marker);

	rmdir(dir);
	return finish("faskey");
}
