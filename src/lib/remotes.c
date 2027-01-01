/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file remotes.c
    @brief Remote images and files for themespecs and status page scripts
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "remotes.h"

int remotes_parse(const char *entry, char *file, size_t file_size, char *url, size_t url_size)
{
	const char *equals;
	const char *underscore = NULL;
	const char *p;
	size_t name_len;
	size_t ext_len;

	if (entry == NULL) {
		return -1;
	}

	equals = strchr(entry, '=');

	if (equals == NULL || equals == entry) {
		return -1;
	}

	// The name is letters, digits and '-', with the last '_' before the extension
	for (p = entry; p < equals; p++) {
		if (*p == '_') {
			underscore = p;
			continue;
		}

		if (!isalnum((unsigned char)*p) && *p != '-') {
			return -1;
		}
	}

	if (underscore == NULL || underscore == entry || underscore + 1 == equals) {
		return -1;
	}

	// Only the last '_' may be in the name
	for (p = entry; p < underscore; p++) {
		if (*p == '_') {
			return -1;
		}
	}

	for (p = underscore + 1; p < equals; p++) {
		if (!isalnum((unsigned char)*p)) {
			return -1;
		}
	}

	name_len = (size_t)(underscore - entry);
	ext_len = (size_t)(equals - underscore - 1);

	if (name_len + 1 + ext_len + 1 > file_size) {
		return -1;
	}

	if (equals[1] == '\0' || strlen(equals + 1) + 1 > url_size) {
		return -1;
	}

	memcpy(file, entry, name_len);
	file[name_len] = '.';
	memcpy(file + name_len + 1, underscore + 1, ext_len);
	file[name_len + 1 + ext_len] = '\0';
	snprintf(url, url_size, "%s", equals + 1);
	return 0;
}

int remotes_scheme(const char *url)
{
	if (url == NULL) {
		return REMOTES_UNSUPPORTED;
	}

	if (strncmp(url, "http://", 7) == 0 && url[7] != '\0') {
		return REMOTES_HTTP;
	}

	if (strncmp(url, "https://", 8) == 0 && url[8] != '\0') {
		return REMOTES_HTTP;
	}

	if (strncmp(url, "file:///", 8) == 0 && url[8] != '\0') {
		return REMOTES_LOCAL;
	}

	return REMOTES_UNSUPPORTED;
}
