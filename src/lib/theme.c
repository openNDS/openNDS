/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file theme.c
    @brief Login option 5: a theme folder of the operator's own templates, strings and pictures
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <dirent.h>
#include <sys/stat.h>

#include "theme.h"

/* The files the assets folder may serve, by extension */
static const char *const ASSET_EXTENSIONS[] = {
	"png",
	"jpg",
	"jpeg",
	"gif",
	"webp",
	"svg",
	"ico",
	"css",
	"woff2",
	NULL
};

int theme_path_ok(const char *path)
{
	const char *part;
	const char *slash;
	size_t len;
	size_t i;

	if (path == NULL || path[0] != '/') {
		return 0;
	}

	len = strlen(path);

	if (len >= THEME_PATH_MAX) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if ((unsigned char)path[i] < 0x20 || path[i] == 0x7f) {
			return 0;
		}
	}

	// No "." or ".." part
	part = path + 1;

	while (*part != '\0') {
		slash = strchr(part, '/');

		if (slash == NULL) {
			len = strlen(part);
		} else {
			len = (size_t)(slash - part);
		}

		if (len == 1 && part[0] == '.') {
			return 0;
		}

		if (len == 2 && part[0] == '.' && part[1] == '.') {
			return 0;
		}

		if (slash == NULL) {
			break;
		}

		part = slash + 1;
	}

	return 1;
}

int theme_name_ok(const char *name)
{
	size_t len;
	size_t i;

	if (name == NULL) {
		return 0;
	}

	len = strlen(name);

	if (len == 0 || len > THEME_NAME_MAX) {
		return 0;
	}

	if (!((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= '0' && name[0] <= '9'))) {
		return 0;
	}

	for (i = 1; i < len; i++) {
		if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_' || name[i] == '-')) {
			return 0;
		}
	}

	return 1;
}

int theme_file_name_ok(const char *name)
{
	size_t len;
	size_t i;
	char c;

	if (name == NULL) {
		return 0;
	}

	len = strlen(name);

	if (len == 0 || len >= 64 || name[0] == '.') {
		return 0;
	}

	for (i = 0; i < len; i++) {
		c = name[i];

		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) {
			return 0;
		}
	}

	return 1;
}

int theme_asset_name_ok(const char *name)
{
	const char *dot;
	int i;

	if (!theme_file_name_ok(name)) {
		return 0;
	}

	dot = strrchr(name, '.');

	if (dot == NULL) {
		return 0;
	}

	for (i = 0; ASSET_EXTENSIONS[i] != NULL; i++) {
		if (strcasecmp(dot + 1, ASSET_EXTENSIONS[i]) == 0) {
			return 1;
		}
	}

	return 0;
}

/* Copy text[0 .. len) to out without the spaces at each end */
static void trim_copy(const char *text, size_t len, char *out, size_t out_size)
{
	size_t start = 0;
	size_t end = len;

	while (start < end && (text[start] == ' ' || text[start] == '\t')) {
		start++;
	}

	while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) {
		end--;
	}

	if (end - start >= out_size) {
		end = start + out_size - 1;
	}

	memcpy(out, text + start, end - start);
	out[end - start] = '\0';
}

/* One "name = value" line. Returns 0, or -1 with the reason in err. */
static int parse_setting(const char *line, struct theme_settings *settings, char *err, size_t err_size)
{
	char name[64];
	char value[64];
	const char *eq = strchr(line, '=');
	const char *hash;
	size_t value_len;

	trim_copy(line, (size_t)(eq - line), name, sizeof(name));

	// A comment after the value: "login = form   # or continue"
	hash = strstr(eq + 1, " #");

	if (hash == NULL) {
		hash = strstr(eq + 1, "\t#");
	}

	if (hash == NULL) {
		value_len = strlen(eq + 1);
	} else {
		value_len = (size_t)(hash - (eq + 1));
	}

	trim_copy(eq + 1, value_len, value, sizeof(value));

	if (strcmp(name, "login") == 0) {
		if (strcmp(value, "continue") == 0) {
			settings->login = THEME_LOGIN_CONTINUE;
			return 0;
		}

		if (strcmp(value, "form") == 0) {
			settings->login = THEME_LOGIN_FORM;
			return 0;
		}

		snprintf(err, err_size, "login must be continue or form");
		return -1;
	}

	if (strcmp(name, "before_login") == 0) {
		if (strcmp(value, "yes") == 0) {
			settings->before_login = 1;
			return 0;
		}

		if (strcmp(value, "no") == 0) {
			settings->before_login = 0;
			return 0;
		}

		snprintf(err, err_size, "before_login must be yes or no");
		return -1;
	}

	snprintf(err, err_size, "there is no setting called %s", name);
	return -1;
}

/* One field line. Returns 0, or -1 with the reason in err. */
static int parse_field(const char *line, struct theme_settings *settings, char *err, size_t err_size)
{
	struct loginfield field;
	int i;

	if (loginfields_parse_line(line, &field, err, err_size) != 0) {
		return -1;
	}

	for (i = 0; i < settings->fields.count; i++) {
		if (strcmp(settings->fields.field[i].name, field.name) == 0) {
			snprintf(err, err_size, "the name %s is already used", field.name);
			return -1;
		}
	}

	if (settings->fields.count >= LOGINFIELDS_MAX) {
		snprintf(err, err_size, "there can be %d fields at most", LOGINFIELDS_MAX);
		return -1;
	}

	settings->fields.field[settings->fields.count] = field;
	settings->fields.count++;
	return 0;
}

int theme_parse_fields(const char *text, struct theme_settings *settings, void (*warn)(const char *text))
{
	char line[512];
	char err[160];
	char message[800];
	const char *start = text;
	const char *end;
	size_t len;
	int number = 0;
	int bad = 0;
	int rc;

	memset(settings, 0, sizeof(*settings));

	if (text == NULL) {
		return 0;
	}

	while (*start != '\0') {
		end = strchr(start, '\n');

		if (end == NULL) {
			len = strlen(start);
		} else {
			len = (size_t)(end - start);
		}

		number++;
		trim_copy(start, len, line, sizeof(line));

		if (end == NULL) {
			start += len;
		} else {
			start = end + 1;
		}

		if (line[0] == '\0' || line[0] == '#') {
			continue;
		}

		err[0] = '\0';

		if (strchr(line, '|') != NULL) {
			rc = parse_field(line, settings, err, sizeof(err));
		} else if (strchr(line, '=') != NULL) {
			rc = parse_setting(line, settings, err, sizeof(err));
		} else {
			snprintf(err, sizeof(err), "it is not a setting (name = value) or a field (name|type|required|label|max length)");
			rc = -1;
		}

		if (rc != 0) {
			bad++;

			if (warn != NULL) {
				snprintf(message, sizeof(message), "fields line %d [%s] is not used: %s", number, line, err);
				warn(message);
			}
		}
	}

	return bad;
}

int theme_login_form(const struct theme_settings *settings)
{
	if (settings->login == THEME_LOGIN_FORM) {
		return 1;
	}

	if (settings->login == THEME_LOGIN_CONTINUE) {
		return 0;
	}

	if (settings->fields.count > 0) {
		return 1;
	}

	return 0;
}

/* Is the resolved path inside the resolved folder? */
static int inside(const char *real_dir, const char *real_path)
{
	size_t len = strlen(real_dir);

	if (strncmp(real_path, real_dir, len) != 0) {
		return 0;
	}

	if (real_path[len] != '/') {
		return 0;
	}

	return 1;
}

int theme_file(const char *theme_dir, const char *sub, const char *name, size_t max, char *path, size_t path_size, char *reason, size_t reason_size)
{
	char real_dir[PATH_MAX];
	char real_path[PATH_MAX];
	struct stat st;
	int len;

	if (reason_size > 0) {
		reason[0] = '\0';
	}

	if (theme_dir == NULL || !theme_path_ok(theme_dir)) {
		snprintf(reason, reason_size, "the theme folder is not set or not allowed");
		return THEME_FILE_REFUSED;
	}

	if (!theme_file_name_ok(name)) {
		snprintf(reason, reason_size, "the file name %s is not allowed", name ? name : "");
		return THEME_FILE_REFUSED;
	}

	if (sub != NULL && sub[0] != '\0') {
		len = snprintf(path, path_size, "%s/%s/%s", theme_dir, sub, name);
	} else {
		len = snprintf(path, path_size, "%s/%s", theme_dir, name);
	}

	if (len < 0 || (size_t)len >= path_size) {
		snprintf(reason, reason_size, "the path is too long");
		return THEME_FILE_REFUSED;
	}

	if (stat(path, &st) != 0) {
		return THEME_FILE_MISSING;
	}

	if (!S_ISREG(st.st_mode)) {
		snprintf(reason, reason_size, "%s is not a file", path);
		return THEME_FILE_REFUSED;
	}

	if ((size_t)st.st_size > max) {
		snprintf(reason, reason_size, "%s is bigger than %zu KB", path, max / 1024);
		return THEME_FILE_REFUSED;
	}

	// A symbolic link must not lead out of the theme folder
	if (realpath(theme_dir, real_dir) == NULL || realpath(path, real_path) == NULL) {
		snprintf(reason, reason_size, "%s cannot be resolved", path);
		return THEME_FILE_REFUSED;
	}

	if (!inside(real_dir, real_path)) {
		snprintf(reason, reason_size, "%s leads outside the theme folder", path);
		return THEME_FILE_REFUSED;
	}

	return THEME_FILE_OK;
}

/* The bytes of the regular files in a folder, not following links */
static unsigned long long folder_bytes(const char *dir_path)
{
	DIR *dir;
	struct dirent *ent;
	struct stat st;
	char path[PATH_MAX];
	unsigned long long total = 0;

	dir = opendir(dir_path);

	if (dir == NULL) {
		return 0;
	}

	while ((ent = readdir(dir)) != NULL) {
		if (ent->d_name[0] == '.') {
			continue;
		}

		snprintf(path, sizeof(path), "%s/%s", dir_path, ent->d_name);

		if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
			total += (unsigned long long)st.st_size;
		}
	}

	closedir(dir);
	return total;
}

int theme_asset(const char *theme_dir, const char *name, char *path, size_t path_size, char *reason, size_t reason_size)
{
	char assets[PATH_MAX];
	int rc;

	if (reason_size > 0) {
		reason[0] = '\0';
	}

	if (!theme_asset_name_ok(name)) {
		snprintf(reason, reason_size, "the asset name %s is not allowed", name ? name : "");
		return THEME_FILE_REFUSED;
	}

	rc = theme_file(theme_dir, "assets", name, THEME_ASSET_MAX, path, path_size, reason, reason_size);

	if (rc != THEME_FILE_OK) {
		return rc;
	}

	snprintf(assets, sizeof(assets), "%s/assets", theme_dir);

	if (folder_bytes(assets) > THEME_ASSETS_TOTAL_MAX) {
		snprintf(reason, reason_size, "the assets folder is bigger than %d KB", THEME_ASSETS_TOTAL_MAX / 1024);
		return THEME_FILE_REFUSED;
	}

	return THEME_FILE_OK;
}

char *theme_read_file(const char *path, size_t max)
{
	FILE *fp;
	char *text;
	size_t got;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return NULL;
	}

	text = malloc(max + 2);

	if (text == NULL) {
		fclose(fp);
		return NULL;
	}

	got = fread(text, 1, max + 1, fp);
	fclose(fp);

	if (got > max) {
		free(text);
		return NULL;
	}

	text[got] = '\0';
	return text;
}

static int hex_value(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}

	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}

	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}

	return -1;
}

/* Copy value[0 .. len) to out, with %XX decoded */
static void decode_value(const char *value, size_t len, char *out, size_t out_size)
{
	size_t i = 0;
	size_t used = 0;
	int high;
	int low;

	while (i < len && used + 1 < out_size) {
		if (value[i] == '%' && i + 2 < len) {
			high = hex_value(value[i + 1]);
			low = hex_value(value[i + 2]);

			if (high >= 0 && low >= 0) {
				out[used] = (char)(high * 16 + low);
				used++;
				i += 3;
				continue;
			}
		}

		out[used] = value[i];
		used++;
		i++;
	}

	out[used] = '\0';
}

void theme_custom_values(const char *custom, const struct loginfields *fields, char values[][LOGINFIELDS_LEN_MAX + 1])
{
	const char *pair;
	const char *space;
	const char *eq;
	const char *key;
	size_t key_len;
	size_t pair_len;
	int i;

	for (i = 0; i < fields->count; i++) {
		values[i][0] = '\0';
	}

	if (custom == NULL) {
		return;
	}

	pair = custom;

	while (*pair != '\0') {
		space = strchr(pair, ' ');

		if (space == NULL) {
			pair_len = strlen(pair);
		} else {
			pair_len = (size_t)(space - pair);
		}

		eq = memchr(pair, '=', pair_len);

		if (eq != NULL) {
			key_len = (size_t)(eq - pair);

			for (i = 0; i < fields->count; i++) {
				key = fields->field[i].name;

				if (strcmp(key, "email") == 0) {
					key = "emailaddress";
				}

				if (strlen(key) == key_len && strncmp(pair, key, key_len) == 0) {
					decode_value(eq + 1, pair_len - key_len - 1, values[i], LOGINFIELDS_LEN_MAX + 1);
				}
			}
		}

		if (space == NULL) {
			break;
		}

		pair = space + 1;
	}
}
