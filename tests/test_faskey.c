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

#ifndef DEFAULT_CONFIG
#define DEFAULT_CONFIG "linux_openwrt/opennds/files/etc/config/opennds"
#endif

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

static void write_text(const char *path, const char *text)
{
	FILE *fp = fopen(path, "w");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(text, fp);
	fclose(fp);
}

/* Count lines starting with prefix */
static int count_prefix(const char *text, const char *prefix)
{
	const char *p = text;
	size_t len = strlen(prefix);
	int count = 0;

	while (p != NULL && *p != '\0') {
		if (strncmp(p, prefix, len) == 0) {
			count++;
		}

		p = strchr(p, '\n');

		if (p != NULL) {
			p++;
		}
	}

	return count;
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

static int store_gives(const char *path, const char *before, const char *key, const char *after)
{
	char *text;
	int ok;

	write_text(path, before);

	if (faskey_store(path, key) != 0) {
		return 0;
	}

	text = read_all(path);
	ok = (text != NULL && strcmp(text, after) == 0);

	if (!ok) {
		printf("got:\n%s\nexpected:\n%s\n", text ? text : "(null)", after);
	}

	free(text);
	return ok;
}

int main(void)
{
	char dir_template[] = "/tmp/opennds-test-faskey-XXXXXX";
	char *dir;
	char path[512];
	char marker[512];
	char out[FASKEY_HEX_SIZE];
	char key1[FASKEY_HEX_SIZE];
	char key2[FASKEY_HEX_SIZE];
	char raw[256];
	char what[160];
	char *before;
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

	// Storing in the shipped default config keeps every comment
	snprintf(path, sizeof(path), "%s/opennds", dir);
	before = read_all(DEFAULT_CONFIG);

	if (before == NULL) {
		printf("cannot read %s\n", DEFAULT_CONFIG);
		return 2;
	}

	write_text(path, before);
	chmod(path, 0640);
	check(faskey_store(path, key1) == 0, "store into the default config");
	after = read_all(path);
	snprintf(raw, sizeof(raw), "\toption faskey '%s'", key1);
	check(after != NULL && strstr(after, raw) != NULL, "the default config has the new faskey line");
	check(count_prefix(after, "\toption faskey") == 1, "the default config has one faskey option");
	check(count_prefix(after, "#") == count_prefix(before, "#") && count_prefix(after, "\t#") == count_prefix(before, "\t#"),
		"every comment line is kept");
	check(strlen(after) == strlen(before) + strlen(raw) + 1, "only the faskey line is added");
	check(stat(path, &st) == 0 && (st.st_mode & 07777) == 0640, "the file mode is kept");
	free(after);

	check(faskey_store(path, key2) == 0, "store a second key (rotate)");
	after = read_all(path);
	snprintf(raw, sizeof(raw), "\toption faskey '%s'", key2);
	check(after != NULL && strstr(after, raw) != NULL && strstr(after, key1) == NULL, "rotate replaces the old key");
	check(count_prefix(after, "\toption faskey") == 1, "still one faskey option after rotate");
	check(strlen(after) == strlen(before) + strlen(raw) + 1, "rotate changes only the faskey line");
	free(after);
	free(before);

	// Small configs
	check(store_gives(path,
		"config opennds 'setup'\n\toption enabled '1'\n",
		"abc123",
		"config opennds 'setup'\n\toption faskey 'abc123'\n\toption enabled '1'\n"),
		"the key goes straight after the section line");
	check(store_gives(path,
		"# comment\nconfig opennds 'setup'\n\t#option faskey 'old'\n\toption faskey 'old1' # note\n\toption x 'y'\n\toption faskey \"old2\"\n",
		"new1",
		"# comment\nconfig opennds 'setup'\n\t#option faskey 'old'\n\toption faskey 'new1'\n\toption x 'y'\n"),
		"the first faskey is replaced, later ones removed, comments kept");
	check(store_gives(path,
		"config other 'a'\n\toption faskey 'notours'\nconfig opennds\n\toption gatewayname 'x'",
		"k2",
		"config other 'a'\n\toption faskey 'notours'\nconfig opennds\n\toption faskey 'k2'\n\toption gatewayname 'x'"),
		"only the opennds section is changed, and a last line without a newline is kept");
	check(store_gives(path,
		"config opennds",
		"k3",
		"config opennds\n\toption faskey 'k3'\n"),
		"a section line with no newline gets one");
	check(store_gives(path,
		"config opennds 'a'\nconfig opennds 'b'\n\toption faskey 'b'\n",
		"k4",
		"config opennds 'a'\n\toption faskey 'k4'\nconfig opennds 'b'\n\toption faskey 'b'\n"),
		"the first opennds section is used, as the daemon reads it");

	write_text(path, "config other\n\toption x 'y'\n");
	errno = 0;
	check(faskey_store(path, "k5") == -1 && errno == ENOENT, "store fails without an opennds section");
	errno = 0;
	check(faskey_store(path, "bad'key") == -1 && errno == EINVAL, "store refuses an invalid key");
	check(faskey_store("/nonexistent/opennds", "k6") == -1, "store fails for a missing file");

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

	unlink(path);
	rmdir(dir);
	return finish("faskey");
}
