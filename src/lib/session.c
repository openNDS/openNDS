/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file session.c
    @brief Client data files, the pre-emptive auth queue, saved sessions, the heartbeat and the watchdog checks
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "lib/codec.h"
#include "lib/spawn.h"
#include "lib/session.h"

/* The longest line read from a client data file or a log */
#define LINE_SIZE 4096

/* How long nft may take to list the chain */

/* What the web server answers to /mhdstatus */
#define MHD_OK "<br>OK<br>"

/* Join dir and name into out. Returns 0 or -1 if it does not fit. */
static int join_path(char *out, size_t out_size, const char *dir, const char *name)
{
	int n;

	n = snprintf(out, out_size, "%s/%s", dir, name);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

static int cid_dir(const char *tmpfs, char *out, size_t out_size)
{
	return join_path(out, out_size, tmpfs, SESSION_CID_DIR);
}

static int cid_path(const char *tmpfs, const char *cid, char *out, size_t out_size)
{
	char dir[512];

	if (cid_dir(tmpfs, dir, sizeof(dir)) != 0) {
		return -1;
	}

	return join_path(out, out_size, dir, cid);
}

static int write_all(int fd, const char *buf, size_t len)
{
	ssize_t n;

	while (len > 0) {
		n = write(fd, buf, len);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}

			return -1;
		}

		buf += n;
		len -= (size_t)n;
	}

	return 0;
}

/* Is name a shell variable name? */
static int is_var_name(const char *name, size_t len)
{
	size_t i;

	if (len == 0) {
		return 0;
	}

	if (!isalpha((unsigned char)name[0]) && name[0] != '_') {
		return 0;
	}

	for (i = 1; i < len; i++) {
		if (!isalnum((unsigned char)name[i]) && name[i] != '_') {
			return 0;
		}
	}

	return 1;
}

static int is_mac(const char *mac)
{
	int i;

	if (strlen(mac) != 17) {
		return 0;
	}

	for (i = 0; i < 17; i++) {
		if (i % 3 == 2) {
			if (mac[i] != ':') {
				return 0;
			}
		} else if (!isxdigit((unsigned char)mac[i])) {
			return 0;
		}
	}

	return 1;
}

/* Copy a mac in lower case. Returns 0, or -1 if it is not a mac. */
static int copy_mac(const char *src, char *out, size_t out_size)
{
	int i;

	if (!is_mac(src) || out_size < 18) {
		return -1;
	}

	for (i = 0; i < 17; i++) {
		out[i] = (char)tolower((unsigned char)src[i]);
	}

	out[17] = '\0';
	return 0;
}

static int is_number(const char *text)
{
	size_t i;

	if (text[0] == '\0') {
		return 0;
	}

	for (i = 0; text[i] != '\0'; i++) {
		if (!isdigit((unsigned char)text[i])) {
			return 0;
		}
	}

	return 1;
}

static int is_base64(const char *text)
{
	size_t i;

	for (i = 0; text[i] != '\0'; i++) {
		if (!isalnum((unsigned char)text[i]) && text[i] != '+' && text[i] != '/' && text[i] != '=') {
			return 0;
		}
	}

	return 1;
}

static void strip_newline(char *line)
{
	size_t len = strlen(line);

	while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
		line[len - 1] = '\0';
		len--;
	}
}

/* Copy a short value. One too long for out gives "", which is never a number. */
static void copy_short(const char *value, char *out, size_t out_size)
{
	size_t len = strlen(value);

	if (len + 1 > out_size) {
		out[0] = '\0';
		return;
	}

	memcpy(out, value, len + 1);
}

/* Remove one pair of matching quotes around a value, in place */
static void strip_quotes(char *value)
{
	size_t len = strlen(value);

	if (len < 2) {
		return;
	}

	if ((value[0] == '\'' || value[0] == '"') && value[len - 1] == value[0]) {
		memmove(value, value + 1, len - 2);
		value[len - 2] = '\0';
	}
}

int session_cid_valid(const char *cid)
{
	if (cid == NULL || cid[0] == '\0') {
		return 0;
	}

	if (strchr(cid, '/') != NULL) {
		return 0;
	}

	if (strcmp(cid, ".") == 0 || strcmp(cid, "..") == 0) {
		return 0;
	}

	return 1;
}

int session_cid_remove(const char *tmpfs, const char *cid)
{
	char path[768];

	if (!session_cid_valid(cid)) {
		return -1;
	}

	if (cid_path(tmpfs, cid, path, sizeof(path)) != 0) {
		return -1;
	}

	if (unlink(path) != 0 && errno != ENOENT) {
		return -1;
	}

	return 0;
}

/* Append text to a client data file, creating the directory and the file if needed */
static int cid_append(const char *tmpfs, const char *cid, const char *text, size_t len)
{
	char dir[512];
	char path[768];
	int fd;
	int rc;

	if (!session_cid_valid(cid)) {
		return -1;
	}

	if (cid_dir(tmpfs, dir, sizeof(dir)) != 0) {
		return -1;
	}

	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		return -1;
	}

	if (join_path(path, sizeof(path), dir, cid) != 0) {
		return -1;
	}

	fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	rc = write_all(fd, text, len);

	if (close(fd) != 0) {
		rc = -1;
	}

	return rc;
}

/* name='value' and a newline, with each ' in value written as '\'' */
static int set_value(const char *tmpfs, const char *cid, const char *name, size_t name_len, const char *value, size_t value_len)
{
	char *line;
	size_t size;
	size_t used = 0;
	size_t i;
	int rc;

	if (!is_var_name(name, name_len)) {
		return -1;
	}

	// The worst case is every character a quote, written as four
	size = name_len + (value_len * 4) + 5;
	line = malloc(size);

	if (line == NULL) {
		return -1;
	}

	memcpy(line, name, name_len);
	used = name_len;
	line[used] = '=';
	used++;
	line[used] = '\'';
	used++;

	for (i = 0; i < value_len; i++) {
		if (value[i] == '\'') {
			memcpy(line + used, "'\\''", 4);
			used += 4;
		} else {
			line[used] = value[i];
			used++;
		}
	}

	line[used] = '\'';
	used++;
	line[used] = '\n';
	used++;

	rc = cid_append(tmpfs, cid, line, used);
	free(line);
	return rc;
}

int session_cid_set(const char *tmpfs, const char *cid, const char *name, const char *value)
{
	if (name == NULL || value == NULL) {
		return -1;
	}

	return set_value(tmpfs, cid, name, strlen(name), value, strlen(value));
}

static int hex_digit(char c)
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

/* Percent-decode len bytes of src into out (at least len + 1 bytes).
 * Only %HH with two hex digits is decoded. A decoded NUL byte is dropped.
 */
static size_t percent_decode(const char *src, size_t len, char *out)
{
	size_t i = 0;
	size_t used = 0;
	int high;
	int low;
	char c;

	while (i < len) {
		c = src[i];
		high = -1;
		low = -1;

		if (c == '%' && i + 2 < len) {
			high = hex_digit(src[i + 1]);
			low = hex_digit(src[i + 2]);
		}

		if (high >= 0 && low >= 0) {
			c = (char)((high << 4) | low);
			i += 3;
		} else {
			i++;
		}

		if (c != '\0') {
			out[used] = c;
			used++;
		}
	}

	out[used] = '\0';
	return used;
}

int session_cid_parse(const char *tmpfs, const char *cid, const char *list)
{
	const char *item;
	const char *next;
	const char *equals;
	size_t item_len;
	size_t value_len;
	char *value;
	int rc = 0;

	if (list == NULL) {
		return -1;
	}

	item = list;

	while (*item != '\0') {
		next = strstr(item, ", ");

		if (next != NULL) {
			item_len = (size_t)(next - item);
		} else {
			item_len = strlen(item);
		}

		equals = memchr(item, '=', item_len);

		if (equals != NULL && is_var_name(item, (size_t)(equals - item))) {
			value_len = item_len - (size_t)(equals - item) - 1;
			value = malloc(value_len + 1);

			if (value == NULL) {
				return -1;
			}

			value_len = percent_decode(equals + 1, value_len, value);

			if (set_value(tmpfs, cid, item, (size_t)(equals - item), value, value_len) != 0) {
				rc = -1;
			}

			free(value);
		}

		if (next == NULL) {
			break;
		}

		item = next + 2;
	}

	return rc;
}

int session_heartbeat_write(const char *tmpfs, time_t now)
{
	char dir[512];
	char path[768];
	char tmp[800];
	char text[32];
	int fd;
	int rc;
	int n;

	if (cid_dir(tmpfs, dir, sizeof(dir)) != 0) {
		return -1;
	}

	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		return -1;
	}

	if (join_path(path, sizeof(path), dir, SESSION_HEARTBEAT) != 0) {
		return -1;
	}

	n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);

	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		return -1;
	}

	n = snprintf(text, sizeof(text), "%lld\n", (long long)now);

	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

	if (fd < 0) {
		return -1;
	}

	rc = write_all(fd, text, (size_t)n);

	if (close(fd) != 0) {
		rc = -1;
	}

	// A reader sees the old time or the new one, never an empty file
	if (rc == 0 && rename(tmp, path) != 0) {
		rc = -1;
	}

	if (rc != 0) {
		unlink(tmp);
	}

	return rc;
}

int session_heartbeat_remove(const char *tmpfs)
{
	char path[768];

	if (cid_path(tmpfs, SESSION_HEARTBEAT, path, sizeof(path)) != 0) {
		return -1;
	}

	if (unlink(path) != 0 && errno != ENOENT) {
		return -1;
	}

	return 0;
}

long long session_heartbeat_age(const char *tmpfs, time_t now)
{
	char path[768];
	char text[32];
	FILE *fp;
	long long beat;
	char *end;

	if (cid_path(tmpfs, SESSION_HEARTBEAT, path, sizeof(path)) != 0) {
		return -1;
	}

	fp = fopen(path, "r");

	if (fp == NULL) {
		return -1;
	}

	if (fgets(text, sizeof(text), fp) == NULL) {
		text[0] = '\0';
	}

	fclose(fp);
	strip_newline(text);
	beat = strtoll(text, &end, 10);

	// An unreadable heartbeat is as old as can be
	if (text[0] == '\0' || *end != '\0') {
		beat = 0;
	}

	return (long long)now - beat;
}

/* Does the file contain text? */
static int file_contains(const char *path, const char *text)
{
	FILE *fp;
	char line[LINE_SIZE];
	int found = 0;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return 0;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (strstr(line, text) != NULL) {
			found = 1;
			break;
		}
	}

	fclose(fp);
	return found;
}

static int is_cid_file(const struct dirent *entry)
{
	if (strcmp(entry->d_name, SESSION_NDSINFO) == 0) {
		return 0;
	}

	if (strcmp(entry->d_name, SESSION_HEARTBEAT) == 0) {
		return 0;
	}

	if (strcmp(entry->d_name, SESSION_AUTHMONARGS) == 0) {
		return 0;
	}

	if (entry->d_name[0] == '.') {
		return 0;
	}

	return 1;
}

/* The last client data file, in name order, that mentions mac. Returns 0 if found, 1 if not. */
static int find_cid_file(const char *tmpfs, const char *mac, char *out, size_t out_size)
{
	struct dirent **entries;
	struct stat st;
	char dir[512];
	char path[768];
	int count;
	int i;
	int found = 1;

	if (cid_dir(tmpfs, dir, sizeof(dir)) != 0) {
		return 1;
	}

	count = scandir(dir, &entries, is_cid_file, alphasort);

	if (count < 0) {
		return 1;
	}

	for (i = 0; i < count; i++) {
		if (join_path(path, sizeof(path), dir, entries[i]->d_name) == 0) {
			if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && file_contains(path, mac)) {
				if (snprintf(out, out_size, "%s", path) < (int)out_size) {
					found = 0;
				}
			}
		}

		free(entries[i]);
	}

	free(entries);
	return found;
}

/* The whole of an open file in a malloc'd buffer, NUL terminated */
static char *read_file(int fd, size_t *len)
{
	char *buf;
	char *bigger;
	size_t size = 4096;
	size_t used = 0;
	ssize_t n;

	buf = malloc(size);

	if (buf == NULL) {
		return NULL;
	}

	while (1) {
		if (used + 1 >= size) {
			size = size * 2;
			bigger = realloc(buf, size);

			if (bigger == NULL) {
				free(buf);
				return NULL;
			}

			buf = bigger;
		}

		n = read(fd, buf + used, size - 1 - used);

		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}

			free(buf);
			return NULL;
		}

		if (n == 0) {
			break;
		}

		used += (size_t)n;
	}

	buf[used] = '\0';
	*len = used;
	return buf;
}

int session_cid_find(const char *tmpfs, const char *mac, char *cid, size_t cid_size)
{
	char path[768];
	const char *name;

	if (mac == NULL || mac[0] == '\0') {
		return 1;
	}

	if (find_cid_file(tmpfs, mac, path, sizeof(path)) != 0) {
		return 1;
	}

	name = strrchr(path, '/');

	if (name == NULL) {
		name = path;
	} else {
		name++;
	}

	if (snprintf(cid, cid_size, "%s", name) >= (int)cid_size) {
		return 1;
	}

	return 0;
}

/* Add one character to a value being read, if there is room */
static void value_add(char *out, size_t out_size, size_t *used, char c)
{
	if (*used + 1 < out_size) {
		out[*used] = c;
		*used = *used + 1;
	}
}

/* Read one shell word starting at text, as "." would: quoted parts and
 * backslash escapes are joined, and the word ends at an unquoted space
 * or newline. Returns a pointer just after the word.
 */
static const char *read_word(const char *text, char *out, size_t out_size)
{
	const char *p = text;
	size_t used = 0;

	while (*p != '\0' && *p != '\n' && *p != ' ' && *p != '\t') {
		if (*p == '\'') {
			p++;

			while (*p != '\0' && *p != '\'') {
				value_add(out, out_size, &used, *p);
				p++;
			}

			if (*p == '\'') {
				p++;
			}
		} else if (*p == '"') {
			p++;

			while (*p != '\0' && *p != '"') {
				if (*p == '\\' && p[1] != '\0' && strchr("\\\"$`", p[1]) != NULL) {
					p++;
				}

				value_add(out, out_size, &used, *p);
				p++;
			}

			if (*p == '"') {
				p++;
			}
		} else if (*p == '\\' && p[1] != '\0') {
			p++;
			value_add(out, out_size, &used, *p);
			p++;
		} else {
			value_add(out, out_size, &used, *p);
			p++;
		}
	}

	out[used] = '\0';
	return p;
}

int session_cid_get(const char *tmpfs, const char *cid, const char *name, char *out, size_t out_size)
{
	char path[768];
	char *text;
	char *value;
	const char *p;
	size_t name_len;
	size_t len = 0;
	int fd;
	int found = 1;

	if (out == NULL || out_size == 0 || name == NULL) {
		return -1;
	}

	out[0] = '\0';
	name_len = strlen(name);

	if (!session_cid_valid(cid) || !is_var_name(name, name_len)) {
		return -1;
	}

	if (cid_path(tmpfs, cid, path, sizeof(path)) != 0) {
		return -1;
	}

	fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		return 1;
	}

	text = read_file(fd, &len);
	close(fd);

	if (text == NULL) {
		return -1;
	}

	value = malloc(out_size);

	if (value == NULL) {
		free(text);
		return -1;
	}

	p = text;

	while (*p != '\0') {
		if (strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
			p = read_word(p + name_len + 1, value, out_size);
			memcpy(out, value, strlen(value) + 1);
			found = 0;
		} else {
			// Skip this assignment, which can run over several lines inside quotes
			p = read_word(p, value, out_size);
		}

		while (*p == ' ' || *p == '\t' || *p == '\n') {
			p++;
		}
	}

	free(value);
	free(text);
	return found;
}

/* The quota names BinAuth writes to a client data file, in session_quotas order */
static const char *const quota_names[] = {
	"sessiontimeout",
	"upload_rate",
	"download_rate",
	"upload_quota",
	"download_quota",
	"idletimeout",
	NULL
};

/* The first five must be in a client data file. The idle timeout is optional. */
#define QUOTAS_REQUIRED 5
#define QUOTAS_ALL 6

int session_idle_clamp(long long minutes)
{
	if (minutes <= 0) {
		return 0;
	}

	if (minutes > SESSION_IDLE_MAX_MINUTES) {
		return SESSION_IDLE_MAX_MINUTES;
	}

	return (int)minutes;
}

int session_idle_seconds(int client_minutes, int global_minutes)
{
	if (client_minutes > 0) {
		return 60 * session_idle_clamp(client_minutes);
	}

	if (global_minutes > 0) {
		return 60 * session_idle_clamp(global_minutes);
	}

	return 0;
}

static void set_quota(struct session_quotas *quotas, int index, long long value)
{
	if (index == 0) {
		quotas->sessiontimeout = value;
	} else if (index == 1) {
		quotas->upload_rate = value;
	} else if (index == 2) {
		quotas->download_rate = value;
	} else if (index == 3) {
		quotas->upload_quota = value;
	} else if (index == 4) {
		quotas->download_quota = value;
	} else if (index == 5) {
		quotas->idle_timeout = value;
	}
}

/* Read the BinAuth numbers from a client data file, as sourcing it would set them */
static void quotas_from_cid(const char *path, struct session_quotas *quotas)
{
	FILE *fp;
	char line[LINE_SIZE];
	char values[QUOTAS_ALL][64];
	char flag[64];
	size_t name_len;
	char *value;
	char *end;
	int i;

	memset(values, 0, sizeof(values));
	flag[0] = '\0';

	fp = fopen(path, "r");

	if (fp == NULL) {
		return;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		strip_newline(line);

		if (strncmp(line, "binauth_quotas=", 15) == 0) {
			value = line + 15;
			strip_quotes(value);
			copy_short(value, flag, sizeof(flag));
			continue;
		}

		for (i = 0; quota_names[i] != NULL; i++) {
			name_len = strlen(quota_names[i]);

			if (strncmp(line, quota_names[i], name_len) == 0 && line[name_len] == '=') {
				value = line + name_len + 1;
				strip_quotes(value);
				copy_short(value, values[i], sizeof(values[i]));
			}
		}
	}

	fclose(fp);

	if (strcmp(flag, "1") != 0) {
		return;
	}

	// The first five must be numbers, as the daemon has always needed
	for (i = 0; i < QUOTAS_REQUIRED; i++) {
		strtoll(values[i], &end, 10);

		if (values[i][0] == '\0' || *end != '\0') {
			return;
		}
	}

	for (i = 0; i < QUOTAS_REQUIRED; i++) {
		set_quota(quotas, i, strtoll(values[i], NULL, 10));
	}

	// The idle timeout is newer: a file without it, or without a number in it, means the global one
	strtoll(values[QUOTAS_REQUIRED], &end, 10);

	if (values[QUOTAS_REQUIRED][0] != '\0' && *end == '\0') {
		set_quota(quotas, QUOTAS_REQUIRED, strtoll(values[QUOTAS_REQUIRED], NULL, 10));
	}
}

/* The value after the last "name=" in line, up to a comma, spaces removed; 0 if it is not a number */
static long long log_field(const char *line, const char *name)
{
	char key[64];
	char value[64];
	const char *found = NULL;
	const char *at;
	size_t used = 0;

	snprintf(key, sizeof(key), "%s=", name);
	at = strstr(line, key);

	while (at != NULL) {
		found = at;
		at = strstr(at + 1, key);
	}

	if (found == NULL) {
		return 0;
	}

	found += strlen(key);

	while (*found != '\0' && *found != ',' && used + 1 < sizeof(value)) {
		if (*found != ' ') {
			value[used] = *found;
			used++;
		}

		found++;
	}

	value[used] = '\0';

	if (!is_number(value)) {
		return 0;
	}

	return strtoll(value, NULL, 10);
}

int session_quotas_by_mac(const char *tmpfs, const char *binauthlog, const char *mac, struct session_quotas *quotas)
{
	char path[768];
	char line[LINE_SIZE];
	char last[LINE_SIZE];
	FILE *fp;
	int i;

	memset(quotas, 0, sizeof(*quotas));

	if (mac == NULL || mac[0] == '\0') {
		return 0;
	}

	if (find_cid_file(tmpfs, mac, path, sizeof(path)) == 0) {
		quotas_from_cid(path, quotas);
		return 0;
	}

	fp = fopen(binauthlog, "r");

	if (fp == NULL) {
		return 0;
	}

	last[0] = '\0';

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (strstr(line, mac) != NULL && strstr(line, "shutdown_deauth") != NULL) {
			snprintf(last, sizeof(last), "%s", line);
		}
	}

	fclose(fp);
	strip_newline(last);

	if (last[0] == '\0') {
		return 0;
	}

	for (i = 0; quota_names[i] != NULL; i++) {
		set_quota(quotas, i, log_field(last, quota_names[i]));
	}

	return 0;
}

int session_last_method(const char *binauthlog, const char *mac, char *out, size_t out_size)
{
	char line[LINE_SIZE];
	char last[LINE_SIZE];
	const char *method;
	const char *end;
	size_t len;
	FILE *fp;

	out[0] = '\0';
	last[0] = '\0';

	fp = fopen(binauthlog, "r");

	if (fp == NULL) {
		return 1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		if (strstr(line, mac) != NULL) {
			snprintf(last, sizeof(last), "%s", line);
		}
	}

	fclose(fp);
	strip_newline(last);

	if (last[0] == '\0') {
		return 1;
	}

	method = strstr(last, "method=");

	if (method == NULL) {
		return 0;
	}

	method += strlen("method=");
	end = strstr(method, ", ");

	if (end != NULL) {
		len = (size_t)(end - method);
	} else {
		len = strlen(method);
	}

	if (len + 1 > out_size) {
		len = out_size - 1;
	}

	memcpy(out, method, len);
	out[len] = '\0';
	strip_quotes(out);
	return 0;
}

int session_preemptive_parse(const char *entry, const struct session_auth *defaults, struct session_auth *out)
{
	char *copy;
	char *rest;
	char *field;
	char *value;
	const char *custom = "";
	int have_mac = 0;
	int rc;

	*out = *defaults;
	out->mac[0] = '\0';
	out->custom[0] = '\0';
	out->restore = 0;

	copy = strdup(entry);

	if (copy == NULL) {
		return -1;
	}

	rest = copy;

	while ((field = strsep(&rest, ";")) != NULL) {
		value = strchr(field, '=');

		if (value == NULL) {
			continue;
		}

		*value = '\0';
		value++;
		strip_quotes(value);

		if (strcmp(field, "mac") == 0) {
			if (copy_mac(value, out->mac, sizeof(out->mac)) == 0) {
				have_mac = 1;
			}
		} else if (strcmp(field, "custom") == 0) {
			custom = value;
		} else if (is_number(value)) {
			if (strcmp(field, "sessiontimeout") == 0) {
				out->seconds = 60 * strtoll(value, NULL, 10);
			} else if (strcmp(field, "uploadrate") == 0) {
				out->upload_rate = strtoull(value, NULL, 10);
			} else if (strcmp(field, "downloadrate") == 0) {
				out->download_rate = strtoull(value, NULL, 10);
			} else if (strcmp(field, "uploadquota") == 0) {
				out->upload_quota = strtoull(value, NULL, 10);
			} else if (strcmp(field, "downloadquota") == 0) {
				out->download_quota = strtoull(value, NULL, 10);
			} else if (strcmp(field, "idletimeout") == 0) {
				out->idle_timeout = session_idle_clamp(strtoll(value, NULL, 10));
			}
		}
	}

	rc = 0;

	if (!have_mac) {
		rc = -1;
	}

	if (rc == 0 && custom[0] != '\0') {
		if (codec_b64encode((const unsigned char *)custom, strlen(custom), out->custom, sizeof(out->custom)) < 0) {
			rc = -1;
		}
	}

	free(copy);
	return rc;
}

int
session_preemptive_macs(const char *list, char macs[][18], int max)
{
	char *copy;
	char *rest;
	char *line;
	struct session_auth defaults;
	struct session_auth entry;
	int count = 0;

	if (list == NULL || list[0] == '\0') {
		return 0;
	}

	copy = strdup(list);

	if (copy == NULL) {
		return 0;
	}

	rest = copy;
	memset(&defaults, 0, sizeof(defaults));

	while ((line = strsep(&rest, "\n")) != NULL) {
		if (session_preemptive_parse(line, &defaults, &entry) != 0) {
			continue;
		}

		if (macs != NULL && count < max) {
			snprintf(macs[count], sizeof(macs[count]), "%s", entry.mac);
		}

		count++;
	}

	free(copy);
	return count;
}

/* The queue: a list in arrival order, guarded by a mutex */
struct queue_node {
	struct session_auth entry;
	struct queue_node *next;
};

static struct queue_node *queue_head = NULL;
static int queue_count = 0;
static pthread_mutex_t queue_mutex = PTHREAD_MUTEX_INITIALIZER;

int session_queue_push(const struct session_auth *entry)
{
	struct queue_node *node;
	struct queue_node *last = NULL;

	if (!is_mac(entry->mac)) {
		return -1;
	}

	pthread_mutex_lock(&queue_mutex);

	for (node = queue_head; node != NULL; node = node->next) {
		if (strcasecmp(node->entry.mac, entry->mac) == 0) {
			node->entry = *entry;
			pthread_mutex_unlock(&queue_mutex);
			return 0;
		}

		last = node;
	}

	if (queue_count >= SESSION_QUEUE_MAX) {
		pthread_mutex_unlock(&queue_mutex);
		return -1;
	}

	node = malloc(sizeof(*node));

	if (node == NULL) {
		pthread_mutex_unlock(&queue_mutex);
		return -1;
	}

	node->entry = *entry;
	node->next = NULL;

	if (last == NULL) {
		queue_head = node;
	} else {
		last->next = node;
	}

	queue_count++;
	pthread_mutex_unlock(&queue_mutex);
	return 0;
}

int session_queue_pop(struct session_auth *entry)
{
	struct queue_node *node;

	pthread_mutex_lock(&queue_mutex);
	node = queue_head;

	if (node == NULL) {
		pthread_mutex_unlock(&queue_mutex);
		return 0;
	}

	queue_head = node->next;
	queue_count--;
	pthread_mutex_unlock(&queue_mutex);

	*entry = node->entry;
	free(node);
	return 1;
}

int session_queue_length(void)
{
	int count;

	pthread_mutex_lock(&queue_mutex);
	count = queue_count;
	pthread_mutex_unlock(&queue_mutex);
	return count;
}

void session_queue_clear(void)
{
	struct session_auth entry;

	while (session_queue_pop(&entry) == 1) {
		continue;
	}
}

int session_queue_allowed(int trusted_only, int restore, int is_preemptive_mac)
{
	if (!trusted_only) {
		return 1;
	}

	if (restore) {
		return 0;
	}

	if (!is_preemptive_mac) {
		return 0;
	}

	return 1;
}

/* Saved sessions waiting for the client to become active */
struct pending_node {
	struct session_record record;
	struct pending_node *next;
};

static struct pending_node *pending_head = NULL;
static int pending_count = 0;
static pthread_mutex_t pending_mutex = PTHREAD_MUTEX_INITIALIZER;

int session_pending_keep(const struct session_record *record, time_t now, int already_authenticated)
{
	struct session_auth auth;

	if (already_authenticated) {
		return 0;
	}

	if (session_record_to_auth(record, now, &auth) != 0) {
		return 0;
	}

	return 1;
}

int session_pending_add(const struct session_record *record)
{
	struct pending_node *node;
	struct pending_node *last = NULL;
	struct session_auth auth;

	if (record == NULL || !is_mac(record->mac)) {
		return -1;
	}

	if (session_record_to_auth(record, time(NULL), &auth) != 0) {
		return -1;
	}

	pthread_mutex_lock(&pending_mutex);

	for (node = pending_head; node != NULL; node = node->next) {
		if (strcasecmp(node->record.mac, record->mac) == 0) {
			node->record = *record;
			pthread_mutex_unlock(&pending_mutex);
			return 0;
		}

		last = node;
	}

	if (pending_count >= SESSION_QUEUE_MAX) {
		pthread_mutex_unlock(&pending_mutex);
		return -1;
	}

	node = malloc(sizeof(*node));

	if (node == NULL) {
		pthread_mutex_unlock(&pending_mutex);
		return -1;
	}

	node->record = *record;
	node->next = NULL;

	if (last == NULL) {
		pending_head = node;
	} else {
		last->next = node;
	}

	pending_count++;
	pthread_mutex_unlock(&pending_mutex);
	return 0;
}

void session_pending_remove(const char *mac)
{
	struct pending_node *node;
	struct pending_node *prev = NULL;

	if (mac == NULL) {
		return;
	}

	pthread_mutex_lock(&pending_mutex);

	for (node = pending_head; node != NULL; node = node->next) {
		if (strcasecmp(node->record.mac, mac) == 0) {
			if (prev == NULL) {
				pending_head = node->next;
			} else {
				prev->next = node->next;
			}

			pending_count--;
			pthread_mutex_unlock(&pending_mutex);
			free(node);
			return;
		}

		prev = node;
	}

	pthread_mutex_unlock(&pending_mutex);
}

int session_pending_count(void)
{
	int count;

	pthread_mutex_lock(&pending_mutex);
	count = pending_count;
	pthread_mutex_unlock(&pending_mutex);
	return count;
}

void session_pending_clear(void)
{
	struct pending_node *node;
	struct pending_node *next;

	pthread_mutex_lock(&pending_mutex);
	node = pending_head;
	pending_head = NULL;
	pending_count = 0;
	pthread_mutex_unlock(&pending_mutex);

	while (node != NULL) {
		next = node->next;
		free(node);
		node = next;
	}
}

int session_pending_copy(struct session_record *out, int max)
{
	struct pending_node *node;
	int count = 0;
	int i = 0;

	pthread_mutex_lock(&pending_mutex);

	for (node = pending_head; node != NULL; node = node->next) {
		if (out != NULL && i < max) {
			out[i] = node->record;
			i++;
		}

		count++;
	}

	pthread_mutex_unlock(&pending_mutex);
	return count;
}

int session_quota_left(unsigned long long quota, unsigned long long used_bytes, unsigned long long *left)
{
	unsigned long long used_kb = used_bytes / 1024;

	*left = 0;

	if (quota == 0) {
		return 0;
	}

	if (used_kb >= quota) {
		return 1;
	}

	*left = quota - used_kb;
	return 0;
}

int session_store_write(const char *path, const struct session_record *records, int count)
{
	char tmp[800];
	FILE *fp;
	const char *custom;
	int rc = 0;
	int n;
	int i;

	n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);

	if (n < 0 || (size_t)n >= sizeof(tmp)) {
		return -1;
	}

	fp = fopen(tmp, "we");

	if (fp == NULL) {
		return -1;
	}

	if (fprintf(fp, "# openNDS saved sessions 1: mac end uprate downrate upquota_left downquota_left custom idletimeout\n") < 0) {
		rc = -1;
	}

	for (i = 0; i < count && rc == 0; i++) {
		custom = records[i].custom;

		if (custom[0] == '\0') {
			custom = "-";
		}

		if (fprintf(fp, "%s %lld %llu %llu %llu %llu %s %d\n",
				records[i].mac,
				records[i].session_end,
				records[i].upload_rate,
				records[i].download_rate,
				records[i].upload_quota,
				records[i].download_quota,
				custom,
				records[i].idle_timeout) < 0) {
			rc = -1;
		}
	}

	if (fflush(fp) != 0) {
		rc = -1;
	}

	// The log directory may be on flash or a USB stick
	if (rc == 0 && fsync(fileno(fp)) != 0) {
		rc = -1;
	}

	if (fclose(fp) != 0) {
		rc = -1;
	}

	if (rc == 0 && rename(tmp, path) != 0) {
		rc = -1;
	}

	if (rc != 0) {
		unlink(tmp);
	}

	return rc;
}

/* Read one saved session line. Returns 0, or -1 if it is not one. */
static int parse_record(char *line, struct session_record *record)
{
	char *fields[9];
	char *rest = line;
	char *field;
	int count = 0;
	int i;

	memset(record, 0, sizeof(*record));

	while ((field = strsep(&rest, " ")) != NULL) {
		if (field[0] == '\0') {
			continue;
		}

		if (count == 9) {
			return -1;
		}

		fields[count] = field;
		count++;
	}

	// A line saved before the idle timeout was added has seven fields
	if (count != 7 && count != 8) {
		return -1;
	}

	if (copy_mac(fields[0], record->mac, sizeof(record->mac)) != 0) {
		return -1;
	}

	for (i = 1; i < 6; i++) {
		if (!is_number(fields[i])) {
			return -1;
		}
	}

	record->session_end = strtoll(fields[1], NULL, 10);
	record->upload_rate = strtoull(fields[2], NULL, 10);
	record->download_rate = strtoull(fields[3], NULL, 10);
	record->upload_quota = strtoull(fields[4], NULL, 10);
	record->download_quota = strtoull(fields[5], NULL, 10);

	if (count == 8) {
		if (!is_number(fields[7])) {
			return -1;
		}

		record->idle_timeout = session_idle_clamp(strtoll(fields[7], NULL, 10));
	}

	if (strcmp(fields[6], "-") == 0) {
		record->custom[0] = '\0';
		return 0;
	}

	if (!is_base64(fields[6]) || strlen(fields[6]) >= sizeof(record->custom)) {
		return -1;
	}

	snprintf(record->custom, sizeof(record->custom), "%s", fields[6]);
	return 0;
}

int session_store_read(const char *path, struct session_record **records, int *count)
{
	FILE *fp;
	char line[LINE_SIZE];
	struct session_record record;
	struct session_record *list = NULL;
	struct session_record *bigger;
	int size = 0;
	int used = 0;

	*records = NULL;
	*count = 0;

	fp = fopen(path, "re");

	if (fp == NULL) {
		if (errno == ENOENT) {
			return 1;
		}

		return -1;
	}

	while (fgets(line, sizeof(line), fp) != NULL) {
		strip_newline(line);

		if (line[0] == '#' || line[0] == '\0') {
			continue;
		}

		if (parse_record(line, &record) != 0) {
			continue;
		}

		if (used == size) {
			size = (size == 0) ? 16 : size * 2;
			bigger = realloc(list, (size_t)size * sizeof(*list));

			if (bigger == NULL) {
				free(list);
				fclose(fp);
				return -1;
			}

			list = bigger;
		}

		list[used] = record;
		used++;
	}

	fclose(fp);
	*records = list;
	*count = used;
	return 0;
}

int session_record_to_auth(const struct session_record *record, time_t now, struct session_auth *auth)
{
	long long left = 0;

	memset(auth, 0, sizeof(*auth));

	if (record->session_end != 0) {
		left = record->session_end - (long long)now;

		if (left < SESSION_MIN_LEFT) {
			return 1;
		}
	}

	snprintf(auth->mac, sizeof(auth->mac), "%s", record->mac);
	auth->seconds = left;
	auth->upload_rate = record->upload_rate;
	auth->download_rate = record->download_rate;
	auth->upload_quota = record->upload_quota;
	auth->download_quota = record->download_quota;
	auth->idle_timeout = record->idle_timeout;

	if (SESSION_RESTORE_OWN_CUSTOM) {
		snprintf(auth->custom, sizeof(auth->custom), "%s", record->custom);
	} else {
		snprintf(auth->custom, sizeof(auth->custom), "%s", SESSION_RESTORE_V11_CUSTOM);
	}

	auth->restore = 1;
	return 0;
}

int session_authlog_parse(const char *line, char *mac, size_t mac_size, long long *session_end)
{
	char b64[64];
	unsigned char decoded[64];
	char text[64];
	const char *equals;
	size_t b64_len;
	size_t decoded_len = 0;

	equals = strchr(line, '=');

	if (equals == NULL) {
		return -1;
	}

	b64_len = (size_t)(equals - line);

	if (b64_len == 0 || b64_len + 4 > sizeof(b64)) {
		return -1;
	}

	memcpy(b64, line, b64_len);

	// The = padding was taken off when the line was written
	while (b64_len % 4 != 0) {
		b64[b64_len] = '=';
		b64_len++;
	}

	b64[b64_len] = '\0';

	if (codec_b64decode(b64, decoded, sizeof(decoded) - 1, &decoded_len) < 0) {
		return -1;
	}

	decoded[decoded_len] = '\0';
	snprintf(text, sizeof(text), "%s", (const char *)decoded);

	if (copy_mac(text, mac, mac_size) != 0) {
		return -1;
	}

	snprintf(text, sizeof(text), "%s", equals + 1);
	strip_newline(text);

	if (!is_number(text)) {
		return -1;
	}

	*session_end = strtoll(text, NULL, 10);
	return 0;
}

/* Split "ip:port" or "[ip6]:port" */
static int split_address(const char *address, char *host, size_t host_size, char *port, size_t port_size)
{
	const char *close;
	const char *colon;
	size_t len;

	if (address[0] == '[') {
		close = strchr(address, ']');

		if (close == NULL || close[1] != ':') {
			return -1;
		}

		len = (size_t)(close - address - 1);
		colon = close + 1;
		address++;
	} else {
		colon = strrchr(address, ':');

		if (colon == NULL) {
			return -1;
		}

		len = (size_t)(colon - address);
	}

	if (len == 0 || len + 1 > host_size || strlen(colon + 1) + 1 > port_size) {
		return -1;
	}

	memcpy(host, address, len);
	host[len] = '\0';
	snprintf(port, port_size, "%s", colon + 1);
	return 0;
}

static long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((long long)ts.tv_sec * 1000) + (ts.tv_nsec / 1000000);
}

/* Wait for the socket, up to the deadline. Returns 1 when ready, 0 on timeout or error. */
static int wait_socket(int fd, short events, long long deadline)
{
	struct pollfd pfd;
	long long left;
	int rc;

	while (1) {
		left = deadline - now_ms();

		if (left <= 0) {
			return 0;
		}

		pfd.fd = fd;
		pfd.events = events;
		pfd.revents = 0;
		rc = poll(&pfd, 1, (int)left);

		if (rc < 0 && errno == EINTR) {
			continue;
		}

		if (rc <= 0) {
			return 0;
		}

		return 1;
	}
}

int session_mhd_alive(const char *gw_address, int timeout_ms)
{
	struct addrinfo hints;
	struct addrinfo *result = NULL;
	char host[64];
	char port[16];
	char request[160];
	char reply[1024];
	long long deadline;
	size_t used = 0;
	ssize_t n;
	int error = 0;
	socklen_t error_len = sizeof(error);
	int alive = 0;
	int fd;

	if (gw_address == NULL || split_address(gw_address, host, sizeof(host), port, sizeof(port)) != 0) {
		return 0;
	}

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;

	if (getaddrinfo(host, port, &hints, &result) != 0) {
		return 0;
	}

	fd = socket(result->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);

	if (fd < 0) {
		freeaddrinfo(result);
		return 0;
	}

	deadline = now_ms() + timeout_ms;

	if (connect(fd, result->ai_addr, result->ai_addrlen) != 0) {
		if (errno != EINPROGRESS) {
			goto done;
		}

		if (!wait_socket(fd, POLLOUT, deadline)) {
			goto done;
		}

		if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &error_len) != 0 || error != 0) {
			goto done;
		}
	}

	snprintf(request, sizeof(request), "GET /mhdstatus HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", gw_address);

	if (send(fd, request, strlen(request), MSG_NOSIGNAL) != (ssize_t)strlen(request)) {
		goto done;
	}

	while (used + 1 < sizeof(reply)) {
		if (!wait_socket(fd, POLLIN, deadline)) {
			break;
		}

		n = recv(fd, reply + used, sizeof(reply) - 1 - used, 0);

		if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
			continue;
		}

		if (n <= 0) {
			break;
		}

		used += (size_t)n;
		reply[used] = '\0';

		if (strstr(reply, MHD_OK) != NULL) {
			alive = 1;
			break;
		}
	}

done:
	close(fd);
	freeaddrinfo(result);
	return alive;
}
