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
#include <libgen.h>
#include <sys/stat.h>

#include "lib/crypto.h"
#include "lib/faskey.h"

/* The opennds config is small (about 40 kB with its comments) */
#define FASKEY_MAX_CONFIG (1024 * 1024)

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

static const char *skip_blanks(const char *p, const char *end)
{
	while (p < end && (*p == ' ' || *p == '\t')) {
		p++;
	}

	return p;
}

/* Match word at p, followed by a blank (or the end of the line if at_end_ok).
 * Returns the position after the word, or NULL.
 */
static const char *match_word(const char *p, const char *end, const char *word, int at_end_ok)
{
	size_t len = strlen(word);

	if ((size_t)(end - p) < len || memcmp(p, word, len) != 0) {
		return NULL;
	}

	p += len;

	if (p == end) {
		if (at_end_ok) {
			return p;
		}

		return NULL;
	}

	if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
		return p;
	}

	if (at_end_ok && *p == '#') {
		return p;
	}

	return NULL;
}

/* Match a UCI name that may be in single or double quotes */
static const char *match_name(const char *p, const char *end, const char *name)
{
	size_t len = strlen(name);
	char quote = 0;

	if (p < end && (*p == '\'' || *p == '"')) {
		quote = *p;
		p++;
	}

	if ((size_t)(end - p) < len || memcmp(p, name, len) != 0) {
		return NULL;
	}

	p += len;

	if (quote != 0) {
		if (p == end || *p != quote) {
			return NULL;
		}

		p++;
	}

	if (p == end || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '#') {
		return p;
	}

	return NULL;
}

/* Is the line a section line? Sets *is_opennds if its type is opennds. */
static int is_section_line(const char *line, const char *end, int *is_opennds)
{
	const char *p = skip_blanks(line, end);

	p = match_word(p, end, "config", 0);

	if (p == NULL) {
		return 0;
	}

	p = skip_blanks(p, end);
	*is_opennds = (match_name(p, end, "opennds") != NULL);
	return 1;
}

/* Is the line "option faskey ..." (not a comment)? */
static int is_faskey_line(const char *line, const char *end)
{
	const char *p = skip_blanks(line, end);

	p = match_word(p, end, "option", 0);

	if (p == NULL) {
		return 0;
	}

	p = skip_blanks(p, end);
	return match_name(p, end, "faskey") != NULL;
}

static int read_file(const char *path, char **buf, size_t *len, mode_t *mode)
{
	struct stat st;
	FILE *fp;
	size_t got;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	if (fstat(fileno(fp), &st) != 0) {
		fclose(fp);
		return -1;
	}

	if (st.st_size > FASKEY_MAX_CONFIG) {
		fclose(fp);
		errno = EFBIG;
		return -1;
	}

	*mode = st.st_mode & 07777;
	*buf = malloc((size_t)st.st_size + 1);

	if (*buf == NULL) {
		fclose(fp);
		return -1;
	}

	got = fread(*buf, 1, (size_t)st.st_size, fp);
	fclose(fp);
	(*buf)[got] = '\0';
	*len = got;
	return 0;
}

/* Write len bytes to a new file next to path, then rename it over path */
static int replace_file(const char *path, const char *data, size_t len, mode_t mode)
{
	char tmp[512];
	char dir[512];
	int fd;
	int n;
	size_t done = 0;
	ssize_t w;
	int saved;

	n = snprintf(tmp, sizeof(tmp), "%s.faskey-XXXXXX", path);

	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}

	fd = mkstemp(tmp);

	if (fd < 0) {
		return -1;
	}

	if (fchmod(fd, mode) != 0) {
		goto fail;
	}

	while (done < len) {
		w = write(fd, data + done, len - done);

		if (w < 0) {
			if (errno == EINTR) {
				continue;
			}

			goto fail;
		}

		done += (size_t)w;
	}

	if (fsync(fd) != 0) {
		goto fail;
	}

	if (close(fd) != 0) {
		fd = -1;
		goto fail;
	}

	fd = -1;

	if (rename(tmp, path) != 0) {
		goto fail;
	}

	// Make the rename itself durable
	snprintf(dir, sizeof(dir), "%s", path);
	fd = open(dirname(dir), O_RDONLY | O_DIRECTORY);

	if (fd >= 0) {
		fsync(fd);
		close(fd);
	}

	return 0;

fail:
	saved = errno;

	if (fd >= 0) {
		close(fd);
	}

	unlink(tmp);
	errno = saved;
	return -1;
}

static void append(char *out, size_t *used, const char *data, size_t len)
{
	memcpy(out + *used, data, len);
	*used += len;
}

int faskey_store(const char *path, const char *key)
{
	char *in = NULL;
	char *out = NULL;
	char option[FASKEY_MAX_LEN + 32];
	size_t in_len;
	size_t used = 0;
	size_t option_len;
	mode_t mode;
	const char *line;
	const char *next;
	const char *end;
	const char *insert_at = NULL;
	int in_opennds = 0;
	int is_opennds = 0;
	int stored = 0;
	int rc;

	if (!faskey_valid(key)) {
		errno = EINVAL;
		return -1;
	}

	option_len = (size_t)snprintf(option, sizeof(option), "\toption faskey '%s'\n", key);

	if (read_file(path, &in, &in_len, &mode) != 0) {
		return -1;
	}

	// Room for the file, one added line and a newline for a last line without one
	out = malloc(in_len + option_len + 2);

	if (out == NULL) {
		free(in);
		return -1;
	}

	end = in + in_len;

	for (line = in; line < end; line = next) {
		next = memchr(line, '\n', (size_t)(end - line));

		if (next == NULL) {
			next = end;
		} else {
			next++;
		}

		if (is_section_line(line, next, &is_opennds)) {
			// Only the first opennds section is changed: cfg_get_option reads that one
			in_opennds = 0;

			if (is_opennds && insert_at == NULL) {
				in_opennds = 1;
			}

			append(out, &used, line, (size_t)(next - line));

			if (is_opennds && insert_at == NULL) {
				// The key goes straight after the first opennds section line if it has none
				if (next == end && line[next - line - 1] != '\n') {
					append(out, &used, "\n", 1);
				}

				insert_at = out + used;
			}

			continue;
		}

		if (in_opennds && is_faskey_line(line, next)) {
			if (!stored) {
				append(out, &used, option, option_len);
				stored = 1;
			}

			// Later faskey lines in the section are dropped: uci would use the last one
			continue;
		}

		append(out, &used, line, (size_t)(next - line));
	}

	if (!stored) {
		if (insert_at == NULL) {
			free(in);
			free(out);
			errno = ENOENT;
			return -1;
		}

		memmove((char *)insert_at + option_len, insert_at, (size_t)((out + used) - insert_at));
		memcpy((char *)insert_at, option, option_len);
		used += option_len;
	}

	rc = replace_file(path, out, used, mode);
	crypto_wipe(in, in_len);
	crypto_wipe(out, used);
	crypto_wipe(option, sizeof(option));
	free(in);
	free(out);
	return rc;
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
