/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file brand.c
    @brief Extended branding: colours, the footer text and the brand picture cache
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "brand.h"
#include "imgcheck.h"

/* The picture extensions a cached file may have */
static const char *const CACHE_EXTENSIONS[] = {
	"png",
	"jpg",
	"gif",
	"webp",
	NULL
};

/* The names of the cached pictures */
static const char *const CACHE_NAMES[] = {
	"logo",
	"banner",
	"background",
	NULL
};

/* Remembered picture checks: path, size and time, and the answer */
#define CHECK_MEMO_SIZE 8

struct check_memo {
	char path[512];
	long long size;
	long long mtime;
	long long inode;
	int rc;
	char reason[96];
};

static struct check_memo memo[CHECK_MEMO_SIZE];
static int memo_next = 0;
static pthread_mutex_t memo_mutex = PTHREAD_MUTEX_INITIALIZER;

int brand_colour_parse(const char *text, char *out, size_t out_size)
{
	size_t len;
	size_t i;

	if (text == NULL || text[0] != '#' || out_size < 8) {
		return -1;
	}

	len = strlen(text + 1);

	if (len != 3 && len != 6) {
		return -1;
	}

	for (i = 1; i <= len; i++) {
		if (!isxdigit((unsigned char)text[i])) {
			return -1;
		}
	}

	out[0] = '#';

	if (len == 3) {
		for (i = 0; i < 3; i++) {
			out[1 + i * 2] = (char)tolower((unsigned char)text[1 + i]);
			out[2 + i * 2] = (char)tolower((unsigned char)text[1 + i]);
		}
	} else {
		for (i = 0; i < 6; i++) {
			out[1 + i] = (char)tolower((unsigned char)text[1 + i]);
		}
	}

	out[7] = '\0';
	return 0;
}

/* One sRGB channel (0 to 255) as linear light (0 to 1) */
static double linear(unsigned int channel)
{
	double c = channel / 255.0;

	if (c <= 0.04045) {
		return c / 12.92;
	}

	return pow((c + 0.055) / 1.055, 2.4);
}

int brand_colour_is_light(const char *rrggbb)
{
	unsigned int r;
	unsigned int g;
	unsigned int b;
	double luminance;

	if (rrggbb == NULL || sscanf(rrggbb, "#%2x%2x%2x", &r, &g, &b) != 3) {
		return 1;
	}

	luminance = 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b);

	if (luminance > 0.179) {
		return 1;
	}

	return 0;
}

const char *brand_text_colour(const char *rrggbb)
{
	if (brand_colour_is_light(rrggbb)) {
		return "#000000";
	}

	return "#ffffff";
}

int brand_text_cut(const char *text, size_t max_chars, char *out, size_t out_size)
{
	size_t pos = 0;
	size_t chars = 0;
	size_t next;

	if (out_size == 0) {
		return 0;
	}

	out[0] = '\0';

	if (text == NULL) {
		return 0;
	}

	while (text[pos] != '\0') {
		next = pos + 1;

		while ((text[next] & 0xc0) == 0x80) {
			next++;
		}

		if (chars == max_chars || next >= out_size) {
			memcpy(out, text, pos);
			out[pos] = '\0';
			return 1;
		}

		chars++;
		pos = next;
	}

	memcpy(out, text, pos);
	out[pos] = '\0';
	return 0;
}

/* Read the first line of a small file into out: 0, or -1 */
static int read_line(const char *path, char *out, size_t out_size)
{
	FILE *f;
	size_t len;

	f = fopen(path, "r");

	if (f == NULL) {
		return -1;
	}

	if (fgets(out, (int)out_size, f) == NULL) {
		fclose(f);
		return -1;
	}

	fclose(f);
	len = strlen(out);

	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
		len--;
		out[len] = '\0';
	}

	return 0;
}

int brand_cached(const char *cache_dir, const char *name, const char *url, char *file, size_t file_size)
{
	char path[512];
	char saved[1024];
	struct stat st;
	int i;

	if (cache_dir == NULL || name == NULL || url == NULL) {
		return 0;
	}

	snprintf(path, sizeof(path), "%s/%s.url", cache_dir, name);

	if (read_line(path, saved, sizeof(saved)) != 0 || strcmp(saved, url) != 0) {
		return 0;
	}

	for (i = 0; CACHE_EXTENSIONS[i] != NULL; i++) {
		snprintf(path, sizeof(path), "%s/%s.%s", cache_dir, name, CACHE_EXTENSIONS[i]);

		if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
			snprintf(file, file_size, "%s.%s", name, CACHE_EXTENSIONS[i]);
			return 1;
		}
	}

	return 0;
}

void brand_cache_remove(const char *cache_dir, const char *name)
{
	char path[512];
	int i;

	for (i = 0; CACHE_EXTENSIONS[i] != NULL; i++) {
		snprintf(path, sizeof(path), "%s/%s.%s", cache_dir, name, CACHE_EXTENSIONS[i]);
		unlink(path);
	}

	snprintf(path, sizeof(path), "%s/%s.url", cache_dir, name);
	unlink(path);
}

long long brand_cache_bytes(const char *cache_dir, const char *skip_name)
{
	char path[512];
	struct stat st;
	long long total = 0;
	int n;
	int i;

	for (n = 0; CACHE_NAMES[n] != NULL; n++) {
		if (skip_name != NULL && strcmp(skip_name, CACHE_NAMES[n]) == 0) {
			continue;
		}

		for (i = 0; CACHE_EXTENSIONS[i] != NULL; i++) {
			snprintf(path, sizeof(path), "%s/%s.%s", cache_dir, CACHE_NAMES[n], CACHE_EXTENSIONS[i]);

			if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
				total += (long long)st.st_size;
			}
		}
	}

	return total;
}

int brand_picture_check(const char *path, char *reason, size_t reason_size, int *fresh)
{
	struct imgcheck_result result;
	struct stat st;
	struct check_memo *entry;
	int rc;
	int i;

	*fresh = 0;

	if (stat(path, &st) != 0) {
		snprintf(reason, reason_size, "the file is not there");
		*fresh = 1;
		return -1;
	}

	pthread_mutex_lock(&memo_mutex);

	for (i = 0; i < CHECK_MEMO_SIZE; i++) {
		entry = &memo[i];

		if (strcmp(entry->path, path) == 0 && entry->size == (long long)st.st_size && entry->mtime == (long long)st.st_mtime && entry->inode == (long long)st.st_ino) {
			rc = entry->rc;
			snprintf(reason, reason_size, "%s", entry->reason);
			pthread_mutex_unlock(&memo_mutex);
			return rc;
		}
	}

	pthread_mutex_unlock(&memo_mutex);

	rc = imgcheck_file(path, &result);
	*fresh = 1;
	snprintf(reason, reason_size, "%s", result.reason);

	pthread_mutex_lock(&memo_mutex);

	entry = NULL;

	for (i = 0; i < CHECK_MEMO_SIZE; i++) {
		if (strcmp(memo[i].path, path) == 0) {
			entry = &memo[i];
			break;
		}
	}

	if (entry == NULL) {
		entry = &memo[memo_next];
		memo_next = (memo_next + 1) % CHECK_MEMO_SIZE;
	}

	snprintf(entry->path, sizeof(entry->path), "%s", path);
	entry->size = (long long)st.st_size;
	entry->mtime = (long long)st.st_mtime;
	entry->inode = (long long)st.st_ino;
	entry->rc = rc;
	snprintf(entry->reason, sizeof(entry->reason), "%s", result.reason);

	pthread_mutex_unlock(&memo_mutex);
	return rc;
}
