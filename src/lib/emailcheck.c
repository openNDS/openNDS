/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file emailcheck.c
    @brief The check on an email address typed on the login page
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "emailcheck.h"

/* The providers where the old portal asked for at least 6 characters before the @ */
static const char *const BIG_PROVIDERS[] = {
	"gmail",
	"googlemail",
	"google",
	"yahoo",
	"aol",
	"hotmail",
	"live",
	"mail",
	"email",
	"mac",
	"me",
	NULL
};

static int local_char_ok(char c)
{
	if (c >= 'a' && c <= 'z') {
		return 1;
	}

	if (c >= 'A' && c <= 'Z') {
		return 1;
	}

	if (c >= '0' && c <= '9') {
		return 1;
	}

	if (c == '.' || c == '_' || c == '%' || c == '+' || c == '-') {
		return 1;
	}

	return 0;
}

static int label_char_ok(char c)
{
	if (c >= 'a' && c <= 'z') {
		return 1;
	}

	if (c >= 'A' && c <= 'Z') {
		return 1;
	}

	if (c >= '0' && c <= '9') {
		return 1;
	}

	if (c == '-') {
		return 1;
	}

	return 0;
}

/* Labels separated by single dots, each 1 to 63 of letters, digits and -, not starting or ending with - */
static int domain_ok(const char *domain, int need_dot)
{
	size_t i;
	size_t start = 0;
	size_t len = strlen(domain);
	int dots = 0;

	if (len == 0) {
		return 0;
	}

	for (i = 0; i <= len; i++) {
		if (i == len || domain[i] == '.') {
			size_t label_len = i - start;

			if (label_len == 0 || label_len > 63) {
				return 0;
			}

			if (domain[start] == '-' || domain[i - 1] == '-') {
				return 0;
			}

			if (i < len) {
				dots++;
			}

			start = i + 1;
		} else if (!label_char_ok(domain[i])) {
			return 0;
		}
	}

	if (need_dot && dots == 0) {
		return 0;
	}

	return 1;
}

int emailcheck_syntax_ok(const char *addr)
{
	const char *at;
	size_t len;
	size_t local_len;
	size_t i;

	if (addr == NULL) {
		return 0;
	}

	len = strlen(addr);

	if (len == 0 || len > EMAILCHECK_ADDR_MAX) {
		return 0;
	}

	at = strchr(addr, '@');

	if (at == NULL || strchr(at + 1, '@') != NULL) {
		return 0;
	}

	local_len = (size_t)(at - addr);

	if (local_len == 0 || local_len > EMAILCHECK_LOCAL_MAX) {
		return 0;
	}

	if (addr[0] == '.' || addr[local_len - 1] == '.') {
		return 0;
	}

	for (i = 0; i < local_len; i++) {
		if (!local_char_ok(addr[i])) {
			return 0;
		}

		if (addr[i] == '.' && i + 1 < local_len && addr[i + 1] == '.') {
			return 0;
		}
	}

	return domain_ok(at + 1, 1);
}

static void lower_copy(const char *text, size_t len, char *out)
{
	size_t i;

	for (i = 0; i < len; i++) {
		out[i] = (char)tolower((unsigned char)text[i]);
	}

	out[len] = '\0';
}

int emailcheck_split(const char *addr, char *local, char *domain, char *provider)
{
	const char *at;
	const char *dot;
	size_t len;

	if (addr == NULL || strlen(addr) > EMAILCHECK_ADDR_MAX) {
		return -1;
	}

	at = strrchr(addr, '@');

	if (at == NULL) {
		return -1;
	}

	lower_copy(addr, (size_t)(at - addr), local);
	lower_copy(at + 1, strlen(at + 1), domain);

	dot = strchr(domain, '.');

	if (dot == NULL) {
		len = strlen(domain);
	} else {
		len = (size_t)(dot - domain);
	}

	memcpy(provider, domain, len);
	provider[len] = '\0';
	return 0;
}

int emailcheck_length_ok(const char *local, const char *provider)
{
	int i;

	if (strlen(local) < 2) {
		return 0;
	}

	if (strlen(provider) < 2) {
		return 0;
	}

	for (i = 0; BIG_PROVIDERS[i] != NULL; i++) {
		if (strcmp(provider, BIG_PROVIDERS[i]) == 0 && strlen(local) < 6) {
			return 0;
		}
	}

	return 1;
}

void emailcheck_lists_init(struct emailcheck_lists *lists)
{
	memset(lists, 0, sizeof(*lists));
}

static void list_free(struct emailcheck_list *list)
{
	int i;

	for (i = 0; i < list->count; i++) {
		free(list->entry[i]);
	}

	free(list->entry);
	memset(list, 0, sizeof(*list));
}

void emailcheck_lists_free(struct emailcheck_lists *lists)
{
	list_free(&lists->shipped);
	list_free(&lists->blocked);
	list_free(&lists->allowed);
	emailcheck_lists_init(lists);
}

static int list_add(struct emailcheck_list *list, const char *entry)
{
	char **bigger;
	int size;

	if (list->count == list->size) {
		size = list->size == 0 ? 64 : list->size * 2;
		bigger = realloc(list->entry, sizeof(char *) * (size_t)size);

		if (bigger == NULL) {
			return -1;
		}

		list->entry = bigger;
		list->size = size;
	}

	list->entry[list->count] = strdup(entry);

	if (list->entry[list->count] == NULL) {
		return -1;
	}

	list->count++;
	return 0;
}

static int part_ok(const char *text)
{
	size_t i;

	if (text[0] == '\0') {
		return 0;
	}

	for (i = 0; text[i] != '\0'; i++) {
		if (!local_char_ok(text[i])) {
			return 0;
		}
	}

	return 1;
}

/* Is the (lower case) entry one of the forms the lists take? */
static int entry_ok(const char *entry)
{
	if (strncmp(entry, "user:", 5) == 0) {
		return strlen(entry + 5) <= EMAILCHECK_LOCAL_MAX && part_ok(entry + 5);
	}

	if (strncmp(entry, "provider:", 9) == 0) {
		return domain_ok(entry + 9, 0) && strchr(entry + 9, '.') == NULL;
	}

	if (strncmp(entry, "domain:*.", 9) == 0) {
		return domain_ok(entry + 9, 0);
	}

	if (strncmp(entry, "domain:", 7) == 0) {
		return domain_ok(entry + 7, 0);
	}

	return emailcheck_syntax_ok(entry);
}

static void warn_entry(void (*warn)(const char *text), const char *why, const char *entry)
{
	char text[256];

	if (warn == NULL) {
		return;
	}

	snprintf(text, sizeof(text), "email block list: %s [%.160s], so it is ignored", why, entry);
	warn(text);
}

int emailcheck_lists_add_text(struct emailcheck_lists *lists, const char *text, int is_operator, void (*warn)(const char *text))
{
	const char *p = text;
	int added = 0;

	while (p != NULL && *p != '\0') {
		const char *end = strchr(p, '\n');
		const char *hash;
		size_t len;
		size_t start = 0;
		char line[EMAILCHECK_ENTRY_MAX + 2];
		char *entry;
		int allow = 0;
		int too_long = 0;

		if (end == NULL) {
			len = strlen(p);
		} else {
			len = (size_t)(end - p);
		}

		// A # starts a comment, also after an entry
		hash = memchr(p, '#', len);

		if (hash != NULL) {
			len = (size_t)(hash - p);
		}

		while (start < len && (p[start] == ' ' || p[start] == '\t')) {
			start++;
		}

		while (len > start && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r')) {
			len--;
		}

		if (len - start > EMAILCHECK_ENTRY_MAX) {
			too_long = 1;
			len = start + EMAILCHECK_ENTRY_MAX;
		}

		lower_copy(p + start, len - start, line);
		entry = line;

		if (end == NULL) {
			p = NULL;
		} else {
			p = end + 1;
		}

		if (entry[0] == '\0') {
			continue;
		}

		if (too_long) {
			warn_entry(warn, "an entry is too long", entry);
			continue;
		}

		if (strncmp(entry, "allow:", 6) == 0) {
			if (!is_operator) {
				continue;
			}

			allow = 1;
			entry += 6;
		}

		if (!entry_ok(entry)) {
			warn_entry(warn, "an entry is not good", entry);
			continue;
		}

		if (lists->total >= EMAILCHECK_ENTRIES_MAX) {
			warn_entry(warn, "more than 5000 entries", entry);
			continue;
		}

		if (!is_operator) {
			if (list_add(&lists->shipped, entry) != 0) {
				break;
			}
		} else if (allow) {
			if (list_add(&lists->allowed, entry) != 0) {
				break;
			}
		} else {
			if (list_add(&lists->blocked, entry) != 0) {
				break;
			}
		}

		lists->total++;
		added++;
	}

	return added;
}

static int compare_entries(const void *a, const void *b)
{
	const char *const *x = a;
	const char *const *y = b;

	return strcmp(*x, *y);
}

static void list_sort(struct emailcheck_list *list)
{
	int i;
	int kept = 0;

	if (list->count == 0) {
		return;
	}

	qsort(list->entry, (size_t)list->count, sizeof(char *), compare_entries);

	for (i = 0; i < list->count; i++) {
		if (kept > 0 && strcmp(list->entry[kept - 1], list->entry[i]) == 0) {
			free(list->entry[i]);
		} else {
			list->entry[kept] = list->entry[i];
			kept++;
		}
	}

	list->count = kept;
}

void emailcheck_lists_sort(struct emailcheck_lists *lists)
{
	list_sort(&lists->shipped);
	list_sort(&lists->blocked);
	list_sort(&lists->allowed);
}

/* Read a file of at most max bytes. Returns the text (the caller frees it), or NULL. */
static char *read_list_file(const char *path, size_t max, size_t *len, time_t *mtime, void (*warn)(const char *text))
{
	FILE *fp;
	struct stat st;
	char *text;
	size_t got;
	char msg[256];

	*len = 0;
	*mtime = 0;

	if (path == NULL || stat(path, &st) != 0) {
		return NULL;
	}

	*mtime = st.st_mtime;
	fp = fopen(path, "r");

	if (fp == NULL) {
		return NULL;
	}

	text = malloc(max + 1);

	if (text == NULL) {
		fclose(fp);
		return NULL;
	}

	got = fread(text, 1, max, fp);
	text[got] = '\0';

	if (got == max && fgetc(fp) != EOF && warn != NULL) {
		snprintf(msg, sizeof(msg), "email block list: %s is more than %d KB together with the other list, so the rest is ignored", path, EMAILCHECK_BYTES_MAX / 1024);
		warn(msg);
	}

	fclose(fp);
	*len = got;
	return text;
}

int emailcheck_lists_load(struct emailcheck_lists *lists, const char *shipped_path, const char *operator_path, void (*warn)(const char *text))
{
	char *text;
	size_t len;
	size_t left = EMAILCHECK_BYTES_MAX;
	int found = 0;
	time_t mtime;

	emailcheck_lists_free(lists);

	text = read_list_file(shipped_path, left, &len, &mtime, warn);
	lists->shipped_mtime = mtime;

	if (text != NULL) {
		found++;
		left -= len;
		lists->bytes += len;
		emailcheck_lists_add_text(lists, text, 0, warn);
		free(text);
	}

	text = read_list_file(operator_path, left, &len, &mtime, warn);
	lists->operator_mtime = mtime;

	if (text != NULL) {
		found++;
		lists->bytes += len;
		emailcheck_lists_add_text(lists, text, 1, warn);
		free(text);
	}

	emailcheck_lists_sort(lists);

	if (found == 0) {
		return -1;
	}

	return 0;
}

static int list_has(const struct emailcheck_list *list, const char *key)
{
	if (list->count == 0) {
		return 0;
	}

	return bsearch(&key, list->entry, (size_t)list->count, sizeof(char *), compare_entries) != NULL;
}

/* Blocked by the operator, or by the shipped list and not allowed by the operator */
static int key_blocked(const struct emailcheck_lists *lists, const char *key)
{
	if (list_has(&lists->blocked, key)) {
		return 1;
	}

	if (list_has(&lists->shipped, key) && !list_has(&lists->allowed, key)) {
		return 1;
	}

	return 0;
}

static int try_key(const struct emailcheck_lists *lists, const char *key, char *entry, size_t entry_size)
{
	if (!key_blocked(lists, key)) {
		return 0;
	}

	if (entry != NULL && entry_size > 0) {
		snprintf(entry, entry_size, "%s", key);
	}

	return 1;
}

int emailcheck_listed(const struct emailcheck_lists *lists, const char *addr, char *entry, size_t entry_size)
{
	char local[EMAILCHECK_ADDR_MAX + 1];
	char domain[EMAILCHECK_ADDR_MAX + 1];
	char provider[EMAILCHECK_ADDR_MAX + 1];
	char key[2 * EMAILCHECK_ADDR_MAX + 32];
	const char *parent;

	if (lists == NULL || emailcheck_split(addr, local, domain, provider) != 0) {
		return 0;
	}

	snprintf(key, sizeof(key), "%s@%s", local, domain);

	if (try_key(lists, key, entry, entry_size)) {
		return 1;
	}

	snprintf(key, sizeof(key), "user:%s", local);

	if (try_key(lists, key, entry, entry_size)) {
		return 1;
	}

	snprintf(key, sizeof(key), "provider:%s", provider);

	if (try_key(lists, key, entry, entry_size)) {
		return 1;
	}

	snprintf(key, sizeof(key), "domain:%s", domain);

	if (try_key(lists, key, entry, entry_size)) {
		return 1;
	}

	parent = strchr(domain, '.');

	while (parent != NULL) {
		snprintf(key, sizeof(key), "domain:*.%s", parent + 1);

		if (try_key(lists, key, entry, entry_size)) {
			return 1;
		}

		parent = strchr(parent + 1, '.');
	}

	return 0;
}

int emailcheck_address(const struct emailcheck_lists *lists, const char *addr, char *reason, size_t reason_size)
{
	char local[EMAILCHECK_ADDR_MAX + 1];
	char domain[EMAILCHECK_ADDR_MAX + 1];
	char provider[EMAILCHECK_ADDR_MAX + 1];
	char entry[EMAILCHECK_ENTRY_MAX + 1];

	if (reason != NULL && reason_size > 0) {
		reason[0] = '\0';
	}

	if (!emailcheck_syntax_ok(addr) || emailcheck_split(addr, local, domain, provider) != 0) {
		if (reason != NULL) {
			snprintf(reason, reason_size, "syntax");
		}

		return EMAILCHECK_SYNTAX;
	}

	if (!emailcheck_length_ok(local, provider)) {
		if (reason != NULL) {
			snprintf(reason, reason_size, "short");
		}

		return EMAILCHECK_SHORT;
	}

	if (emailcheck_listed(lists, addr, entry, sizeof(entry))) {
		if (reason != NULL) {
			snprintf(reason, reason_size, "list %s", entry);
		}

		return EMAILCHECK_LISTED;
	}

	return EMAILCHECK_OK;
}
