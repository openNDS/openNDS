/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file pages.c
    @brief Builds the portal pages from the templates and language files
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    This follows the design kit's tools/render.py, so a page built here is
    byte for byte the same as the kit's preview of it. The one difference
    is the status page: its time left and the download and upload rows are
    built here (time_left, data_down and data_up), so a session with no time
    limit can say so, and a quota for a direction is shown as a bar.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <stdarg.h>

#include "pages.h"
#include "brand.h"

/* The biggest template, language or terms file read */
#define PAGES_FILE_MAX (256 * 1024)

/* The most ':' separated parts in one placeholder */
#define PAGES_TOKENS_MAX 32

/* Unicode first strong isolate and pop directional isolate, in UTF-8 */
static const char FSI[] = "\xe2\x81\xa8";
static const char PDI[] = "\xe2\x81\xa9";

static const char UTF8_BOM[] = "\xef\xbb\xbf";

/* Used in attributes (lang, dir, URLs, CSS widths): escaped but not isolated */
static const char *const BARE_VALUES[] = {
	"lang",
	"dir",
	"asset_prefix",
	"form_action",
	"terms_url",
	"meter_pct",
	"meter_hidden",
	"lang_form_action",
	"langform_class",
	"terms_fallback_class",
	"terms_info_class",
	"terms_dir",
	"terms_lang",
	"continue_url",
	"code_hidden",
	"logo_url",
	"banner_url",
	"username",
	"email",
	"terms_checked",
	"before_continue_url",
	NULL
};

/* Already built markup: inserted as it is */
static const char *const TRUSTED_VALUES[] = {
	"lang_options",
	"terms_html",
	"details_html",
	"brand_text_html",
	"brand_link_html",
	"brand_style_html",
	"brand_footer_html",
	"login_fields_html",
	"login_error_html",
	"theme_fields_html",
	"theme_css_html",
	"before_continue_html",
	"data_down",
	"data_up",
	NULL
};

/* Languages whose terms translation has been reviewed: no "informational translation" notice */
static const char *const TERMS_CANONICAL[] = {
	"en",
	"de",
	NULL
};

/* A growing string. On a failed allocation, failed is set and the text is dropped. */
struct buf {
	char *data;
	size_t len;
	size_t size;
	int failed;
};

static void buf_add_len(struct buf *b, const char *text, size_t len)
{
	size_t need;
	size_t new_size;
	char *grown;

	if (b->failed) {
		return;
	}

	need = b->len + len + 1;

	if (need > b->size) {
		new_size = b->size ? b->size : 256;

		while (new_size < need) {
			new_size *= 2;
		}

		grown = realloc(b->data, new_size);

		if (grown == NULL) {
			b->failed = 1;
			return;
		}

		b->data = grown;
		b->size = new_size;
	}

	memcpy(b->data + b->len, text, len);
	b->len += len;
	b->data[b->len] = '\0';
}

static void buf_add(struct buf *b, const char *text)
{
	buf_add_len(b, text, strlen(text));
}

/* The finished string (never NULL unless an allocation failed). The caller frees it. */
static char *buf_done(struct buf *b)
{
	if (b->failed) {
		free(b->data);
		return NULL;
	}

	if (b->data == NULL) {
		return strdup("");
	}

	return b->data;
}

static int in_list(const char *const *list, const char *name)
{
	int i;

	for (i = 0; list[i] != NULL; i++) {
		if (strcmp(list[i], name) == 0) {
			return 1;
		}
	}

	return 0;
}

/* Read a whole file. Returns a NUL terminated copy, or NULL. The caller frees it. */
static char *read_file(const char *path)
{
	FILE *fp;
	struct buf b = {0};
	char chunk[4096];
	size_t got;

	fp = fopen(path, "r");

	if (fp == NULL) {
		return NULL;
	}

	while ((got = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
		buf_add_len(&b, chunk, got);

		if (b.len > PAGES_FILE_MAX) {
			b.failed = 1;
			break;
		}
	}

	fclose(fp);
	return buf_done(&b);
}

/* Skip a UTF-8 byte order mark */
static const char *skip_bom(const char *text)
{
	if (strncmp(text, UTF8_BOM, 3) == 0) {
		return text + 3;
	}

	return text;
}

static int is_file(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		return 0;
	}

	return S_ISREG(st.st_mode);
}

void pages_dict_init(struct pages_dict *dict)
{
	memset(dict, 0, sizeof(*dict));
}

void pages_dict_free(struct pages_dict *dict)
{
	size_t i;

	for (i = 0; i < dict->count; i++) {
		free(dict->keys[i]);
		free(dict->values[i]);
	}

	free(dict->keys);
	free(dict->values);
	memset(dict, 0, sizeof(*dict));
}

int pages_dict_set(struct pages_dict *dict, const char *key, const char *value)
{
	size_t i;
	size_t new_size;
	char *copy;
	char **keys;
	char **values;

	copy = strdup(value);

	if (copy == NULL) {
		return -1;
	}

	for (i = 0; i < dict->count; i++) {
		if (strcmp(dict->keys[i], key) == 0) {
			free(dict->values[i]);
			dict->values[i] = copy;
			return 0;
		}
	}

	if (dict->count == dict->size) {
		new_size = dict->size ? dict->size * 2 : 32;
		keys = realloc(dict->keys, new_size * sizeof(char *));

		if (keys == NULL) {
			free(copy);
			return -1;
		}

		dict->keys = keys;
		values = realloc(dict->values, new_size * sizeof(char *));

		if (values == NULL) {
			free(copy);
			return -1;
		}

		dict->values = values;
		dict->size = new_size;
	}

	dict->keys[dict->count] = strdup(key);

	if (dict->keys[dict->count] == NULL) {
		free(copy);
		return -1;
	}

	dict->values[dict->count] = copy;
	dict->count++;
	return 0;
}

const char *pages_dict_get(const struct pages_dict *dict, const char *key)
{
	size_t i;

	for (i = 0; i < dict->count; i++) {
		if (strcmp(dict->keys[i], key) == 0) {
			return dict->values[i];
		}
	}

	return NULL;
}

/* A value, or "" if it is missing */
static const char *value_or_empty(const struct pages_dict *dict, const char *key)
{
	const char *value = pages_dict_get(dict, key);

	if (value == NULL) {
		return "";
	}

	return value;
}

int pages_code_valid(const char *code)
{
	size_t i;

	if (code == NULL || !isalnum((unsigned char)code[0])) {
		return 0;
	}

	for (i = 0; code[i] != '\0'; i++) {
		if (i >= PAGES_CODE_MAX - 1) {
			return 0;
		}

		if (!isalnum((unsigned char)code[i]) && code[i] != '_' && code[i] != '-') {
			return 0;
		}
	}

	return 1;
}

/* Keys are [a-z0-9_.]+ */
static int key_valid(const char *key)
{
	size_t i;

	if (key[0] == '\0') {
		return 0;
	}

	for (i = 0; key[i] != '\0'; i++) {
		if (!islower((unsigned char)key[i]) && !isdigit((unsigned char)key[i]) && key[i] != '_' && key[i] != '.') {
			return 0;
		}
	}

	return 1;
}

/* Turn \\ into \ and \n into a newline, left to right. The caller frees the result. */
static char *unescape_value(const char *raw)
{
	struct buf b = {0};
	size_t i = 0;

	while (raw[i] != '\0') {
		if (raw[i] == '\\' && raw[i + 1] == '\\') {
			buf_add(&b, "\\");
			i += 2;
			continue;
		}

		if (raw[i] == '\\' && raw[i + 1] == 'n') {
			buf_add(&b, "\n");
			i += 2;
			continue;
		}

		buf_add_len(&b, raw + i, 1);
		i++;
	}

	return buf_done(&b);
}

/* Read one key=value line. Blank lines, comments and bad lines are skipped. */
static void load_line(char *line, struct pages_dict *dict)
{
	char *stripped = line;
	char *equals;
	char *key;
	char *end;
	char *value;

	while (*stripped == ' ') {
		stripped++;
	}

	if (*stripped == '\0' || *stripped == '#') {
		return;
	}

	equals = strchr(line, '=');

	if (equals == NULL) {
		return;
	}

	*equals = '\0';
	key = line;

	while (isspace((unsigned char)*key)) {
		key++;
	}

	end = key + strlen(key);

	while (end > key && isspace((unsigned char)end[-1])) {
		end--;
	}

	*end = '\0';

	if (!key_valid(key)) {
		return;
	}

	// The value is not trimmed: leading and trailing spaces matter
	value = unescape_value(equals + 1);

	if (value != NULL) {
		pages_dict_set(dict, key, value);
		free(value);
	}
}

int pages_load_strings(const char *path, struct pages_dict *dict)
{
	char *data;
	char *line;
	char *next;
	size_t len;

	data = read_file(path);

	if (data == NULL) {
		return -1;
	}

	line = (char *)skip_bom(data);

	while (line != NULL && *line != '\0') {
		next = strchr(line, '\n');

		if (next != NULL) {
			*next = '\0';
			next++;
		}

		len = strlen(line);

		while (len > 0 && line[len - 1] == '\r') {
			len--;
			line[len] = '\0';
		}

		load_line(line, dict);
		line = next;
	}

	free(data);
	return 0;
}

/* Load <dir>/<code>.txt on top of strings. Returns 1 if it was read, else 0. */
static int load_lang_file(const char *dir, const char *code, struct pages_dict *strings)
{
	char path[640];
	int len;

	if (dir == NULL || dir[0] == '\0') {
		return 0;
	}

	len = snprintf(path, sizeof(path), "%s/%s.txt", dir, code);

	if (len < 0 || (size_t)len >= sizeof(path)) {
		return 0;
	}

	if (pages_load_strings(path, strings) == 0) {
		return 1;
	}

	return 0;
}

/* A theme's language file, if it is there and passes the theme checks. Returns 1 if it was read. */
static int load_theme_lang_file(const char *theme_dir, const char *code, struct pages_dict *strings)
{
	char name[PAGES_CODE_MAX + 8];
	char path[640];
	char reason[256];

	if (theme_dir == NULL || theme_dir[0] == '\0') {
		return 0;
	}

	snprintf(name, sizeof(name), "%s.txt", code);

	if (theme_file(theme_dir, "lang", name, THEME_TEXT_MAX, path, sizeof(path), reason, sizeof(reason)) != THEME_FILE_OK) {
		return 0;
	}

	if (pages_load_strings(path, strings) == 0) {
		return 1;
	}

	return 0;
}

int pages_load_language_theme(const char *pages_dir, const char *lang_dir, const char *theme_dir, const char *code, struct pages_dict *strings)
{
	char shipped[512];
	const char *dir;
	int loaded = 0;

	snprintf(shipped, sizeof(shipped), "%s/lang", pages_dir);

	// English first, so a missing key falls back to English; the operator's file after the shipped one,
	// and the theme's after that
	loaded += load_lang_file(shipped, "en", strings);
	loaded += load_lang_file(lang_dir, "en", strings);
	loaded += load_theme_lang_file(theme_dir, "en", strings);

	if (strcmp(code, "en") != 0 && pages_code_valid(code)) {
		loaded += load_lang_file(shipped, code, strings);
		loaded += load_lang_file(lang_dir, code, strings);
		loaded += load_theme_lang_file(theme_dir, code, strings);
	}

	dir = pages_dict_get(strings, "dir");

	if (dir == NULL || (strcmp(dir, "ltr") != 0 && strcmp(dir, "rtl") != 0)) {
		pages_dict_set(strings, "dir", "ltr");
	}

	if (pages_dict_get(strings, "lang") == NULL) {
		if (islower((unsigned char)code[0]) && islower((unsigned char)code[1])) {
			pages_dict_set(strings, "lang", code);
		} else {
			pages_dict_set(strings, "lang", "en");
		}
	}

	if (pages_dict_get(strings, "name") == NULL) {
		pages_dict_set(strings, "name", code);
	}

	if (loaded > 0) {
		return 0;
	}

	return -1;
}

int pages_load_language_from(const char *pages_dir, const char *lang_dir, const char *code, struct pages_dict *strings)
{
	return pages_load_language_theme(pages_dir, lang_dir, NULL, code, strings);
}

int pages_load_language(const char *pages_dir, const char *code, struct pages_dict *strings)
{
	return pages_load_language_from(pages_dir, NULL, code, strings);
}

char *pages_escape(const char *text)
{
	struct buf b = {0};
	size_t i;

	for (i = 0; text[i] != '\0'; i++) {
		switch (text[i]) {
		case '&':
			buf_add(&b, "&amp;");
			break;
		case '<':
			buf_add(&b, "&lt;");
			break;
		case '>':
			buf_add(&b, "&gt;");
			break;
		case '"':
			buf_add(&b, "&quot;");
			break;
		case '\'':
			buf_add(&b, "&#x27;");
			break;
		default:
			buf_add_len(&b, text + i, 1);
			break;
		}
	}

	return buf_done(&b);
}

/* Wrap text in isolate marks. The caller frees the result. */
static char *isolate(const char *text)
{
	struct buf b = {0};

	buf_add(&b, FSI);
	buf_add(&b, text);
	buf_add(&b, PDI);
	return buf_done(&b);
}

/* Escape, then isolate. The caller frees the result. */
static char *escape_isolate(const char *text)
{
	char *escaped;
	char *result;

	escaped = pages_escape(text);

	if (escaped == NULL) {
		return NULL;
	}

	result = isolate(escaped);
	free(escaped);
	return result;
}

char *pages_format(const char *text, char *const *args, int nargs)
{
	struct buf b = {0};
	size_t i = 0;
	size_t start;
	long slot;

	while (text[i] != '\0') {
		if (text[i] != '%') {
			buf_add_len(&b, text + i, 1);
			i++;
			continue;
		}

		if (text[i + 1] == '%') {
			buf_add(&b, "%");
			i += 2;
			continue;
		}

		if (!isdigit((unsigned char)text[i + 1])) {
			buf_add(&b, "%");
			i++;
			continue;
		}

		// %N: N is every digit that follows
		start = i;
		i++;
		slot = 0;

		while (isdigit((unsigned char)text[i])) {
			if (slot < 100000) {
				slot = slot * 10 + (text[i] - '0');
			}

			i++;
		}

		if (slot >= 1 && slot <= nargs) {
			buf_add(&b, args[slot - 1]);
		} else {
			// No argument for this slot: leave it as it is
			buf_add_len(&b, text + start, i - start);
		}
	}

	return buf_done(&b);
}

/* A translated string, or the key itself if it is missing */
static const char *lookup(const struct pages_dict *strings, const char *key)
{
	const char *text = pages_dict_get(strings, key);

	if (text == NULL) {
		return key;
	}

	return text;
}

/* Format a translated string with arguments. The caller frees the result. */
static char *format_key(const struct pages_dict *strings, const char *key, char *const *args, int nargs)
{
	return pages_format(lookup(strings, key), args, nargs);
}

/* Split inner at each ':'. Returns the number of tokens, or -1. The caller frees the tokens. */
static int split_tokens(const char *inner, char **tokens)
{
	int count = 0;
	const char *start = inner;
	const char *colon;

	while (count < PAGES_TOKENS_MAX) {
		colon = strchr(start, ':');

		if (colon == NULL) {
			tokens[count] = strdup(start);
		} else {
			tokens[count] = strndup(start, (size_t)(colon - start));
		}

		if (tokens[count] == NULL) {
			break;
		}

		count++;

		if (colon == NULL) {
			return count;
		}

		start = colon + 1;
	}

	while (count > 0) {
		count--;
		free(tokens[count]);
	}

	return -1;
}

static void free_tokens(char **tokens, int count)
{
	int i;

	for (i = 0; i < count; i++) {
		free(tokens[i]);
	}
}

/* {{v:name}}. The caller frees the result. */
static char *resolve_value(const char *name, const struct pages_dict *values)
{
	const char *value = pages_dict_get(values, name);

	if (value == NULL) {
		return strdup("");
	}

	if (in_list(TRUSTED_VALUES, name)) {
		return strdup(value);
	}

	if (in_list(BARE_VALUES, name)) {
		return pages_escape(value);
	}

	return escape_isolate(value);
}

/* {{t:key}} and {{t:key:v:name:t:key...}}. The caller frees the result. */
static char *resolve_text(char **tokens, int count, const struct pages_dict *strings, const struct pages_dict *values)
{
	char *args[PAGES_TOKENS_MAX];
	int nargs = 0;
	int i = 2;
	const char *arg;
	char *text;
	char *result;

	while (i + 1 < count) {
		if (strcmp(tokens[i], "v") == 0) {
			arg = value_or_empty(values, tokens[i + 1]);
		} else if (strcmp(tokens[i], "t") == 0) {
			arg = lookup(strings, tokens[i + 1]);
		} else {
			break;
		}

		// Each argument is isolated, then the whole result, so "247 MB" stays together
		args[nargs] = isolate(arg);

		if (args[nargs] == NULL) {
			break;
		}

		nargs++;
		i += 2;
	}

	if (nargs == 0) {
		return pages_escape(lookup(strings, tokens[1]));
	}

	text = format_key(strings, tokens[1], args, nargs);

	for (i = 0; i < nargs; i++) {
		free(args[i]);
	}

	if (text == NULL) {
		return NULL;
	}

	result = escape_isolate(text);
	free(text);
	return result;
}

/* One placeholder (the text between {{ and }}). The caller frees the result. */
static char *resolve_placeholder(const char *inner, const struct pages_dict *strings, const struct pages_dict *values)
{
	char *tokens[PAGES_TOKENS_MAX];
	int count;
	char *result;

	count = split_tokens(inner, tokens);

	if (count < 0) {
		return strdup("");
	}

	if (count < 2 || tokens[0][0] == '\0') {
		result = strdup("");
	} else if (strcmp(tokens[0], "v") == 0 && count == 3 && strcmp(tokens[1], "field") == 0) {
		// {{v:field:<name>}}: what the visitor typed in a field of the login form
		char key[LOGINFIELDS_NAME_MAX + 8];

		snprintf(key, sizeof(key), "field:%s", tokens[2]);
		result = resolve_value(key, values);
	} else if (strcmp(tokens[0], "v") == 0) {
		result = resolve_value(tokens[1], values);
	} else if (strcmp(tokens[0], "t") == 0) {
		result = resolve_text(tokens, count, strings, values);
	} else {
		result = strdup("");
	}

	free_tokens(tokens, count);
	return result;
}

char *pages_render(const char *source, const struct pages_dict *strings, const struct pages_dict *values)
{
	struct buf b = {0};
	size_t i = 0;
	size_t j;
	char *inner;
	char *replacement;

	while (source[i] != '\0') {
		if (source[i] != '{' || source[i + 1] != '{') {
			buf_add_len(&b, source + i, 1);
			i++;
			continue;
		}

		// {{ then anything but } then }}
		j = i + 2;

		while (source[j] != '\0' && source[j] != '}') {
			j++;
		}

		if (source[j] != '}' || source[j + 1] != '}') {
			buf_add_len(&b, source + i, 1);
			i++;
			continue;
		}

		inner = strndup(source + i + 2, j - i - 2);

		if (inner == NULL) {
			b.failed = 1;
			break;
		}

		replacement = resolve_placeholder(inner, strings, values);
		free(inner);

		if (replacement == NULL) {
			b.failed = 1;
			break;
		}

		buf_add(&b, replacement);
		free(replacement);
		i = j + 2;
	}

	return buf_done(&b);
}

/* The length of a leading "1. " or "12. ", or 0 */
static size_t ordered_prefix_len(const char *line)
{
	size_t i = 0;

	if (!isdigit((unsigned char)line[0])) {
		return 0;
	}

	while (isdigit((unsigned char)line[i])) {
		i++;
	}

	if (line[i] == '.' && line[i + 1] == ' ') {
		return i + 2;
	}

	return 0;
}

static int blank_line(const char *line)
{
	size_t i;

	for (i = 0; line[i] != '\0'; i++) {
		if (!isspace((unsigned char)line[i])) {
			return 0;
		}
	}

	return 1;
}

enum terms_mode {
	TERMS_NONE,
	TERMS_P,
	TERMS_UL,
	TERMS_OL
};

static void terms_close(struct buf *b, enum terms_mode *mode)
{
	if (*mode == TERMS_P) {
		buf_add(b, "</p>\n");
	} else if (*mode == TERMS_UL) {
		buf_add(b, "</li>\n</ul>\n");
	} else if (*mode == TERMS_OL) {
		buf_add(b, "</li>\n</ol>\n");
	}

	*mode = TERMS_NONE;
}

/* A list item: open the list, or start the next item */
static void terms_item(struct buf *b, enum terms_mode *mode, enum terms_mode list, const char *text)
{
	if (*mode != list) {
		terms_close(b, mode);

		if (list == TERMS_UL) {
			buf_add(b, "<ul>\n<li>");
		} else {
			buf_add(b, "<ol>\n<li>");
		}

		*mode = list;
	} else {
		buf_add(b, "</li>\n<li>");
	}

	buf_add(b, text);
}

static void terms_line(struct buf *b, enum terms_mode *mode, const char *line)
{
	size_t prefix;

	if (line[0] == '#' && strncmp(line, "## ", 3) != 0) {
		// A comment
		return;
	}

	if (strncmp(line, "## ", 3) == 0) {
		terms_close(b, mode);
		buf_add(b, "<h2>");
		buf_add(b, line + 3);
		buf_add(b, "</h2>\n");
		return;
	}

	if (strncmp(line, "- ", 2) == 0) {
		terms_item(b, mode, TERMS_UL, line + 2);
		return;
	}

	prefix = ordered_prefix_len(line);

	if (prefix > 0) {
		terms_item(b, mode, TERMS_OL, line + prefix);
		return;
	}

	if (blank_line(line)) {
		terms_close(b, mode);
		return;
	}

	if (*mode == TERMS_UL || *mode == TERMS_OL) {
		// More text for the same list item
		buf_add(b, " ");
		buf_add(b, line);
		return;
	}

	if (*mode != TERMS_P) {
		terms_close(b, mode);
		buf_add(b, "<p>");
		*mode = TERMS_P;
		buf_add(b, line);
	} else {
		buf_add(b, " ");
		buf_add(b, line);
	}
}

char *pages_terms_markup(const char *escaped)
{
	struct buf b = {0};
	enum terms_mode mode = TERMS_NONE;
	char *copy;
	char *line;
	char *next;
	size_t len;

	copy = strdup(escaped);

	if (copy == NULL) {
		return NULL;
	}

	line = copy;

	while (line != NULL && *line != '\0') {
		next = strchr(line, '\n');

		if (next != NULL) {
			*next = '\0';
			next++;
		}

		len = strlen(line);

		while (len > 0 && line[len - 1] == '\r') {
			len--;
			line[len] = '\0';
		}

		terms_line(&b, &mode, line);
		line = next;
	}

	terms_close(&b, &mode);
	free(copy);
	return buf_done(&b);
}

int pages_find_terms(const char *pages_dir, const char *terms_dir, const char *code, char *path, size_t path_size, int *fallback)
{
	*fallback = 0;

	if (pages_code_valid(code)) {
		if (terms_dir != NULL) {
			snprintf(path, path_size, "%s/%s.txt", terms_dir, code);

			if (is_file(path)) {
				return 0;
			}
		}

		snprintf(path, path_size, "%s/terms/%s.txt", pages_dir, code);

		if (is_file(path)) {
			return 0;
		}
	}

	*fallback = 1;
	snprintf(path, path_size, "%s/terms/en.txt", pages_dir);

	if (is_file(path)) {
		return 0;
	}

	path[0] = '\0';
	return -1;
}

/* Escape the terms file, turn its markup into HTML, then fill in {{v:...}}. The caller frees the result. */
static char *render_terms_file(const char *path, const struct pages_dict *strings, const struct pages_dict *values)
{
	char *data;
	char *escaped;
	char *markup;
	char *result;

	data = read_file(path);

	if (data == NULL) {
		return NULL;
	}

	escaped = pages_escape(skip_bom(data));
	free(data);

	if (escaped == NULL) {
		return NULL;
	}

	markup = pages_terms_markup(escaped);
	free(escaped);

	if (markup == NULL) {
		return NULL;
	}

	result = pages_render(markup, strings, values);
	free(markup);
	return result;
}

static int lang_prefix(const char *lang, const char *code);

/* The CLDR plural category for n in this BCP 47 language. */
static const char *
plural_category(const char *lang, unsigned long long n)
{
	unsigned long long n10;
	unsigned long long n100;

	if (lang == NULL) {
		lang = "en";
	}

	if (lang_prefix(lang, "ja") || lang_prefix(lang, "zh") || lang_prefix(lang, "ko")
			|| lang_prefix(lang, "vi") || lang_prefix(lang, "id")) {
		return "other";
	}

	if (lang_prefix(lang, "ar")) {
		if (n == 0) {
			return "zero";
		}

		if (n == 1) {
			return "one";
		}

		if (n == 2) {
			return "two";
		}

		n100 = n % 100;

		if (n100 >= 3 && n100 <= 10) {
			return "few";
		}

		if (n100 >= 11 && n100 <= 99) {
			return "many";
		}

		return "other";
	}

	if (lang_prefix(lang, "ru") || lang_prefix(lang, "uk")) {
		n10 = n % 10;
		n100 = n % 100;

		if (n10 == 1 && n100 != 11) {
			return "one";
		}

		if (n10 >= 2 && n10 <= 4 && (n100 < 12 || n100 > 14)) {
			return "few";
		}

		return "other";
	}

	if (lang_prefix(lang, "pl")) {
		n10 = n % 10;
		n100 = n % 100;

		if (n == 1) {
			return "one";
		}

		if (n10 >= 2 && n10 <= 4 && (n100 < 12 || n100 > 14)) {
			return "few";
		}

		return "many";
	}

	if (lang_prefix(lang, "cs")) {
		if (n == 1) {
			return "one";
		}

		if (n >= 2 && n <= 4) {
			return "few";
		}

		return "other";
	}

	if (lang_prefix(lang, "ro")) {
		if (n == 1) {
			return "one";
		}

		n100 = n % 100;

		if (n == 0 || (n100 >= 2 && n100 <= 19)) {
			return "few";
		}

		return "other";
	}

	if (lang_prefix(lang, "fr")) {
		if (n == 0 || n == 1) {
			return "one";
		}

		return "other";
	}

	if (lang_prefix(lang, "ga")) {
		if (n == 1) {
			return "one";
		}

		if (n == 2) {
			return "two";
		}

		if (n >= 3 && n <= 6) {
			return "few";
		}

		if (n >= 7 && n <= 10) {
			return "many";
		}

		return "other";
	}

	if (lang_prefix(lang, "gd")) {
		if (n == 1 || n == 11) {
			return "one";
		}

		if (n == 2 || n == 12) {
			return "two";
		}

		if ((n >= 3 && n <= 10) || (n >= 13 && n <= 19)) {
			return "few";
		}

		return "other";
	}

	if (n == 1) {
		return "one";
	}

	return "other";
}

static int
lang_prefix(const char *lang, const char *code)
{
	size_t n;

	if (lang == NULL || code == NULL) {
		return 0;
	}

	n = strlen(code);

	if (strncmp(lang, code, n) != 0) {
		return 0;
	}

	return lang[n] == '\0' || lang[n] == '-';
}

/* Skip leading and trailing spaces. Sets *end to the first character after the trimmed text. */
static const char *
trim_span(const char *text, const char **end)
{
	const char *last;

	if (text == NULL) {
		*end = NULL;
		return "";
	}

	while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
		text++;
	}

	if (*text == '\0') {
		*end = text;
		return text;
	}

	last = text + strlen(text);

	while (last > text) {
		char c = last[-1];

		if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
			break;
		}

		last--;
	}

	*end = last;
	return text;
}

static int
unit_is(const char *start, const char *end, const char *word)
{
	size_t n = (size_t)(end - start);

	if (n != strlen(word)) {
		return 0;
	}

	return strncasecmp(start, word, n) == 0;
}

/* 1 if text is a duration, with *n and *fmt_key (fmt.days and so on) set. Empty is 90 days. */
static int
parse_retention(const char *text, unsigned long long *n, const char **fmt_key)
{
	const char *end;
	const char *start;
	const char *unit;
	const char *unit_end;
	char *num_end;
	unsigned long long value;

	start = trim_span(text, &end);

	if (start == end) {
		*n = 90;
		*fmt_key = "fmt.days";
		return 1;
	}

	value = strtoull(start, &num_end, 10);

	if (num_end == start) {
		return 0;
	}

	unit = num_end;

	while (unit < end && (*unit == ' ' || *unit == '\t')) {
		unit++;
	}

	unit_end = end;

	if (unit == unit_end || unit_is(unit, unit_end, "day") || unit_is(unit, unit_end, "days")) {
		*fmt_key = "fmt.days";
	} else if (unit_is(unit, unit_end, "hour") || unit_is(unit, unit_end, "hours")) {
		*fmt_key = "fmt.hours";
	} else if (unit_is(unit, unit_end, "week") || unit_is(unit, unit_end, "weeks")) {
		*fmt_key = "fmt.weeks";
	} else if (unit_is(unit, unit_end, "month") || unit_is(unit, unit_end, "months")) {
		*fmt_key = "fmt.months";
	} else if (unit_is(unit, unit_end, "year") || unit_is(unit, unit_end, "years")) {
		*fmt_key = "fmt.years";
	} else {
		return 0;
	}

	*n = value;
	return 1;
}

/* The format string for this plural form, or the unsuffixed key, or the key itself. */
static const char *
retention_format(const struct pages_dict *strings, const char *base, unsigned long long n)
{
	const char *lang;
	const char *text;
	char key[64];

	lang = pages_dict_get(strings, "lang");
	snprintf(key, sizeof(key), "%s.%s", base, plural_category(lang, n));
	text = pages_dict_get(strings, key);

	if (text != NULL) {
		return text;
	}

	text = pages_dict_get(strings, base);

	if (text != NULL) {
		return text;
	}

	return base;
}

char *
pages_format_retention(const struct pages_dict *strings, const char *text)
{
	unsigned long long n;
	const char *fmt_key;
	const char *pattern;
	char number[32];
	char *args[1];
	char *copy;
	size_t len;
	const char *start;
	const char *end;

	if (parse_retention(text, &n, &fmt_key)) {
		snprintf(number, sizeof(number), "%llu", n);
		pattern = retention_format(strings, fmt_key, n);
		args[0] = number;
		return pages_format(pattern, args, 1);
	}

	start = trim_span(text, &end);
	len = (size_t)(end - start);
	copy = malloc(len + 1);

	if (copy == NULL) {
		return NULL;
	}

	memcpy(copy, start, len);
	copy[len] = '\0';
	return copy;
}

/* The terms page values: the terms body, its notices, and the UCI fill-ins */
/*
 * The terms file for the page: the theme's own for the language, then the operator's and the
 * shipped ones (pages_find_terms). If those have only English, the theme's English wins.
 */
static int theme_terms(const struct pages_page *page, char *path, size_t path_size, int *fallback)
{
	char name[PAGES_CODE_MAX + 8];
	char reason[256];
	char theme_path[512];
	int found;

	*fallback = 0;

	if (page->theme_dir != NULL && pages_code_valid(page->code)) {
		snprintf(name, sizeof(name), "%s.txt", page->code);

		if (theme_file(page->theme_dir, "terms", name, THEME_TEXT_MAX, path, path_size, reason, sizeof(reason)) == THEME_FILE_OK) {
			return 0;
		}
	}

	found = pages_find_terms(page->pages_dir, page->terms_dir, page->code, path, path_size, fallback);

	if (page->theme_dir != NULL && (found != 0 || *fallback)) {
		if (theme_file(page->theme_dir, "terms", "en.txt", THEME_TEXT_MAX, theme_path, sizeof(theme_path), reason, sizeof(reason)) == THEME_FILE_OK) {
			snprintf(path, path_size, "%s", theme_path);
			*fallback = (strcmp(page->code, "en") != 0);
			return 0;
		}
	}

	return found;
}

static void terms_values(struct pages_page *page, const struct pages_dict *strings)
{
	struct pages_dict *values = &page->values;
	struct pages_dict english;
	const struct pages_dict *fill = strings;
	char path[512];
	char en_path[512];
	char *html = NULL;
	char *formatted;
	const char *dir;
	const char *lang;
	int fallback;
	int found;

	pages_dict_init(&english);

	if (value_or_empty(values, "operator_name")[0] == '\0') {
		pages_dict_set(values, "operator_name", value_or_empty(values, "gateway_name"));
	}

	found = theme_terms(page, path, sizeof(path), &fallback);

	// English terms take the English defaults, so "90 days" is not in another language mid sentence
	if (fallback) {
		snprintf(en_path, sizeof(en_path), "%s/lang/en.txt", page->pages_dir);

		if (pages_load_strings(en_path, &english) == 0) {
			fill = &english;
		}
	}

	if (value_or_empty(values, "contact_email")[0] == '\0') {
		pages_dict_set(values, "contact_email", lookup(fill, "terms.contact_unset"));
	}

	// A configured duration such as "30 days" is shown in the visitor's language
	formatted = pages_format_retention(fill, value_or_empty(values, "data_retention"));

	if (formatted != NULL) {
		pages_dict_set(values, "data_retention", formatted);
		free(formatted);
	} else if (value_or_empty(values, "data_retention")[0] == '\0') {
		pages_dict_set(values, "data_retention", lookup(fill, "terms.retention_unset"));
	}

	if (found == 0) {
		html = render_terms_file(path, strings, values);
	}

	if (html == NULL) {
		fallback = 1;
	}

	pages_dict_set(values, "terms_html", html ? html : "");
	free(html);

	pages_dict_set(values, "terms_fallback_class", fallback ? "" : " notice--off");

	if (!fallback && !in_list(TERMS_CANONICAL, page->code)) {
		pages_dict_set(values, "terms_info_class", "");
	} else {
		pages_dict_set(values, "terms_info_class", " notice--off");
	}

	// The terms body can be English on a right to left page
	if (fallback) {
		pages_dict_set(values, "terms_dir", "ltr");
		pages_dict_set(values, "terms_lang", "en");
	} else {
		dir = pages_dict_get(strings, "dir");
		lang = pages_dict_get(strings, "lang");
		pages_dict_set(values, "terms_dir", dir ? dir : "ltr");
		pages_dict_set(values, "terms_lang", (lang && lang[0]) ? lang : page->code);
	}

	pages_dict_free(&english);
}

/* Bytes as whole megabytes (1024 kB, as the quotas), rounded */
static unsigned long long to_mb(unsigned long long bytes)
{
	return (bytes + 512ULL * 1024ULL) / (1024ULL * 1024ULL);
}

static void set_number(struct pages_dict *values, const char *key, unsigned long long number)
{
	char text[32];

	snprintf(text, sizeof(text), "%llu", number);
	pages_dict_set(values, key, text);
}

/* A used amount or a quota: under 1 MB as KB, else MB, or whole GB when use_gb is set */
static void set_amount(struct pages_dict *values, const char *n_key, const char *unit_key, unsigned long long bytes, int use_gb)
{
	const unsigned long long kb = 1024ULL;
	const unsigned long long mb = 1024ULL * 1024ULL;
	const unsigned long long gb = 1024ULL * 1024ULL * 1024ULL;

	if (use_gb && bytes >= gb && bytes % gb == 0) {
		set_number(values, n_key, bytes / gb);
		pages_dict_set(values, unit_key, "unit.gb");
	} else if (bytes < mb) {
		set_number(values, n_key, (bytes + kb / 2) / kb);
		pages_dict_set(values, unit_key, "unit.kb");
	} else {
		set_number(values, n_key, to_mb(bytes));
		pages_dict_set(values, unit_key, "unit.mb");
	}
}

static unsigned long long usage_pct(unsigned long long used, unsigned long long quota)
{
	unsigned long long pct;

	if (quota == 0) {
		return 0;
	}

	pct = used / (quota / 100 ? quota / 100 : 1);

	if (pct > 100) {
		pct = 100;
	}

	return pct;
}

/* fmt.data of a number and a unit key, each isolated, then the whole. The caller frees the result. */
static char *data_amount(const struct pages_dict *strings, const char *n, const char *unit_key)
{
	char *args[2];
	char *text;
	char *result;

	args[0] = isolate(n);
	args[1] = isolate(lookup(strings, (unit_key && unit_key[0]) ? unit_key : "unit.mb"));
	text = format_key(strings, "fmt.data", args, 2);
	free(args[0]);
	free(args[1]);

	if (text == NULL) {
		return NULL;
	}

	result = escape_isolate(text);
	free(text);
	return result;
}

/* Bytes as isolated text (for the details list). The caller frees the result. */
static char *format_bytes(const struct pages_dict *strings, unsigned long long bytes, int use_gb)
{
	char number[32];
	const char *unit;
	const unsigned long long kb = 1024ULL;
	const unsigned long long mb = 1024ULL * 1024ULL;
	const unsigned long long gb = 1024ULL * 1024ULL * 1024ULL;
	char *args[2];
	char *text;
	char *result;

	if (use_gb && bytes >= gb && bytes % gb == 0) {
		snprintf(number, sizeof(number), "%llu", bytes / gb);
		unit = "unit.gb";
	} else if (bytes < mb) {
		snprintf(number, sizeof(number), "%llu", (bytes + kb / 2) / kb);
		unit = "unit.kb";
	} else {
		snprintf(number, sizeof(number), "%llu", to_mb(bytes));
		unit = "unit.mb";
	}

	args[0] = number;
	args[1] = (char *)lookup(strings, unit);
	text = format_key(strings, "fmt.data", args, 2);
	result = isolate(text ? text : "");
	free(text);
	return result;
}

static void set_number_keys(struct pages_dict *values, const char *quota_key, const char *n_key, const char *unit_key, const char *pct_key, unsigned long long used, unsigned long long quota)
{
	if (quota == 0) {
		pages_dict_set(values, quota_key, "none");
		set_number(values, n_key, 0);
		pages_dict_set(values, unit_key, "unit.mb");
		set_number(values, pct_key, 0);
		return;
	}

	pages_dict_set(values, quota_key, "");
	set_amount(values, n_key, unit_key, quota, 1);
	set_number(values, pct_key, usage_pct(used, quota));
}

/* The status page numbers, from the session figures */
static void status_numbers(struct pages_dict *values, const struct pages_status *status)
{
	unsigned long long minutes_left;

	if (status->seconds_left < 0) {
		pages_dict_set(values, "time_limit", "none");
		set_number(values, "hours", 0);
		set_number(values, "minutes", 0);
	} else {
		// Round up, so the last minute shows as 1 minute, not 0
		minutes_left = ((unsigned long long)status->seconds_left + 59) / 60;
		pages_dict_set(values, "time_limit", "");
		set_number(values, "hours", minutes_left / 60);
		set_number(values, "minutes", minutes_left % 60);
	}

	set_amount(values, "data_down_n", "data_down_unit", status->down_bytes, 0);
	set_amount(values, "data_up_n", "data_up_unit", status->up_bytes, 0);
	set_number_keys(values, "data_down_quota", "data_down_quota_n", "data_down_quota_unit", "data_down_pct",
		status->down_bytes, status->down_quota_bytes);
	set_number_keys(values, "data_up_quota", "data_up_quota_n", "data_up_quota_unit", "data_up_pct",
		status->up_bytes, status->up_quota_bytes);
}

/* One download or upload row: a plain amount, or a bar and "used of quota" when there is a quota */
static void status_row(struct pages_dict *values, const struct pages_dict *strings,
	const char *html_key, const char *label_key,
	const char *n_key, const char *unit_key,
	const char *quota_key, const char *quota_n_key, const char *quota_unit_key,
	const char *pct_key)
{
	struct buf b = {0};
	char *amount;
	char *quota;
	char *caption;
	char *label;
	char *args[2];
	char *html;
	const char *pct;
	const char *unit;

	unit = pages_dict_get(values, unit_key);
	amount = data_amount(strings, value_or_empty(values, n_key), unit);

	if (strcmp(value_or_empty(values, quota_key), "none") == 0) {
		// A span, so the amount is a real element (not only bidi isolates
		// as the text of a flex item, which some mobile browsers hide)
		buf_add(&b, "<span class=\"stat__value\">");
		buf_add(&b, amount ? amount : "");
		buf_add(&b, "</span>");
		html = buf_done(&b);
		pages_dict_set(values, html_key, html ? html : "");
		free(html);
		free(amount);
		return;
	}

	unit = pages_dict_get(values, quota_unit_key);
	quota = data_amount(strings, value_or_empty(values, quota_n_key), unit);
	args[0] = amount ? amount : (char *)"";
	args[1] = quota ? quota : (char *)"";
	caption = format_key(strings, "status.data_of", args, 2);
	pct = value_or_empty(values, pct_key);

	if (pct[0] == '\0') {
		pct = "0";
	}

	label = pages_escape(lookup(strings, label_key));
	buf_add(&b, "<div class=\"stat__meter\">\n            ");
	buf_add(&b, "<div class=\"meter\" role=\"progressbar\" aria-valuemin=\"0\" aria-valuemax=\"100\" aria-valuenow=\"");
	buf_add(&b, pct);
	buf_add(&b, "\" aria-label=\"");
	buf_add(&b, label ? label : "");
	buf_add(&b, "\">\n              <span class=\"meter__bar\" style=\"width: ");
	buf_add(&b, pct);
	buf_add(&b, "%\"></span>\n            </div>\n            <p class=\"meter-caption\">");
	buf_add(&b, caption ? caption : "");
	buf_add(&b, "</p>\n          </div>");
	html = buf_done(&b);
	pages_dict_set(values, html_key, html ? html : "");
	free(html);
	free(label);
	free(caption);
	free(amount);
	free(quota);
}

/* time_left, data_down and data_up for the status page */
static void status_text(struct pages_dict *values, const struct pages_dict *strings)
{
	char *args[2] = {NULL, NULL};
	char *text = NULL;
	long hours;
	long minutes;
	int i;

	hours = strtol(value_or_empty(values, "hours"), NULL, 10);
	minutes = strtol(value_or_empty(values, "minutes"), NULL, 10);

	if (strcmp(value_or_empty(values, "time_limit"), "none") == 0) {
		text = strdup(lookup(strings, "status.no_limit"));
	} else if (hours != 0 && minutes != 0) {
		args[0] = isolate(value_or_empty(values, "hours"));
		args[1] = isolate(value_or_empty(values, "minutes"));
		text = format_key(strings, "fmt.time_hm", args, 2);
	} else if (hours != 0) {
		args[0] = isolate(value_or_empty(values, "hours"));
		text = format_key(strings, "fmt.time_h", args, 1);
	} else {
		args[0] = isolate(value_or_empty(values, "minutes"));
		text = format_key(strings, "fmt.time_m", args, 1);
	}

	pages_dict_set(values, "time_left", text ? text : "");
	free(text);

	for (i = 0; i < 2; i++) {
		free(args[i]);
	}

	status_row(values, strings, "data_down", "status.downloaded",
		"data_down_n", "data_down_unit",
		"data_down_quota", "data_down_quota_n", "data_down_quota_unit",
		"data_down_pct");
	status_row(values, strings, "data_up", "status.uploaded",
		"data_up_n", "data_up_unit",
		"data_up_quota", "data_up_quota_n", "data_up_quota_unit",
		"data_up_pct");
}

/* One row of the details list: the label and the value are plain text, escaped here */
static void details_row(struct buf *b, const struct pages_dict *strings, const char *label_key, const char *value)
{
	char *label;
	char *escaped;

	label = pages_escape(lookup(strings, label_key));
	escaped = pages_escape(value);
	buf_add(b, "\n          <div class=\"fact\"><dt>");
	buf_add(b, label ? label : "");
	buf_add(b, "</dt><dd>");
	buf_add(b, escaped ? escaped : "");
	buf_add(b, "</dd></div>");
	free(label);
	free(escaped);
}

/* A details row for an address or MAC, isolated for bidirectional text. Hidden when empty. */
static void details_addr_row(struct buf *b, const struct pages_dict *strings, const char *label_key, const char *value)
{
	char *text;

	if (value == NULL || value[0] == '\0') {
		return;
	}

	text = isolate(value);
	details_row(b, strings, label_key, text ? text : "");
	free(text);
}


/* A date and time on the router's clock. For 0, the string none_key, or "-". The caller frees the result. */
static char *details_time(const struct pages_dict *strings, long long when, const char *none_key)
{
	char text[64];
	time_t t;
	struct tm tm;

	if (when <= 0 && none_key != NULL) {
		return strdup(lookup(strings, none_key));
	}

	if (when <= 0) {
		return strdup("-");
	}

	t = (time_t)when;

	if (localtime_r(&t, &tm) == NULL || strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &tm) == 0) {
		return strdup("-");
	}

	return isolate(text);
}

/*
 * "Down x, up y". kind 0: x and y are speeds; kind 1: speed limits, 0 is
 * "No limit"; kind 2: quotas in bytes, 0 is "No limit". The caller frees the result.
 */
static char *details_pair(const struct pages_dict *strings, unsigned long long down, unsigned long long up, int kind)
{
	unsigned long long values[2];
	char number[32];
	char *one;
	char *parts[2] = {NULL, NULL};
	char *args[2];
	char *text;
	int i;

	values[0] = down;
	values[1] = up;

	for (i = 0; i < 2; i++) {
		// A limit or a quota of 0 means there is none
		if (kind != 0 && values[i] == 0) {
			parts[i] = strdup(lookup(strings, "status.no_limit"));
			continue;
		}

		if (kind == 2) {
			parts[i] = format_bytes(strings, values[i], 1);
			continue;
		}

		snprintf(number, sizeof(number), "%llu", values[i]);
		args[0] = number;
		args[1] = (char *)lookup(strings, "unit.kbps");
		one = format_key(strings, "fmt.data", args, 2);
		parts[i] = isolate(one ? one : "");
		free(one);
	}

	args[0] = parts[0] ? parts[0] : (char *)"";
	args[1] = parts[1] ? parts[1] : (char *)"";
	text = format_key(strings, "fmt.updown", args, 2);
	free(parts[0]);
	free(parts[1]);
	return text;
}

/* The "More details" summary for the status page, as markup. Empty when there are no details. */
static void status_details(struct pages_dict *values, const struct pages_dict *strings, const struct pages_status *status)
{
	struct buf b = {0};
	char *summary;
	char *text;
	char *html;

	if (status == NULL
		|| (status->mac[0] == '\0' && status->ip[0] == '\0' && status->ip6[0] == '\0')
	) {
		pages_dict_set(values, "details_html", "");
		return;
	}

	summary = pages_escape(lookup(strings, "status.details"));
	buf_add(&b, "\n      <details class=\"more\">\n        <summary>");
	buf_add(&b, summary ? summary : "");
	buf_add(&b, "</summary>\n        <dl class=\"facts\">");
	free(summary);

	details_addr_row(&b, strings, "status.device", status->mac);
	details_addr_row(&b, strings, "status.ipv4", status->ip);
	details_addr_row(&b, strings, "status.ipv6", status->ip6);

	text = details_time(strings, status->session_start, NULL);
	details_row(&b, strings, "status.since", text ? text : "");
	free(text);

	text = details_time(strings, status->session_end, "status.no_limit");
	details_row(&b, strings, "status.ends", text ? text : "");
	free(text);

	text = details_pair(strings, status->down_rate_limit, status->up_rate_limit, 1);
	details_row(&b, strings, "status.speed_limit", text ? text : "");
	free(text);

	text = details_pair(strings, status->down_rate_now, status->up_rate_now, 0);
	details_row(&b, strings, "status.speed_now", text ? text : "");
	free(text);

	text = details_pair(strings, status->down_quota_bytes, status->up_quota_bytes, 2);
	details_row(&b, strings, "status.allowance", text ? text : "");
	free(text);

	buf_add(&b, "\n        </dl>\n      </details>");
	html = buf_done(&b);
	pages_dict_set(values, "details_html", html ? html : "");
	free(html);
}

/* A picture's address: brand (a file under the web root or an http(s) address), or the default file */
static void brand_picture(struct pages_dict *values, const char *key, const char *brand, const char *fallback)
{
	char url[PAGES_LINK_MAX * 2];
	const char *prefix = value_or_empty(values, "asset_prefix");

	if (brand != NULL && pages_link_ok(brand)) {
		pages_dict_set(values, key, brand);
		return;
	}

	if (brand != NULL && pages_asset_ok(brand)) {
		snprintf(url, sizeof(url), "%s%s", prefix, brand);
	} else {
		snprintf(url, sizeof(url), "%s%s", prefix, fallback);
	}

	pages_dict_set(values, key, url);
}

/* The light and dark colours of splash.css, used on narrow screens where the page background shows behind the text */
static const char LIGHT_PALETTE[] =
	"--paper: #f2eee3; --paper-2: #ebe5d5; --input: #fbf9f3; --ink: #142235; --ink-soft: #3b4a5e; "
	"--sea: #1b4f86; --accent: #a3226f; --shoal: #cfe2ea; --ok: #1f7a4d;";
static const char DARK_PALETTE[] =
	"--paper: #1c2430; --paper-2: #121820; --input: #161c26; --ink: #e8e4d8; --ink-soft: #a8b0bc; "
	"--sea: #8cb8e0; --accent: #e08ab8; --shoal: #2a3848; --ok: #6fbf90;";

/*
 * brand_style_html: a <style> block after splash.css, only for the options that are set.
 * brand_colour colours the buttons (with black or white text, whichever reads better)
 * and, in light mode, the links. brand_background_colour and brand_background_image
 * are the page background. On narrow screens the text sits on the page background,
 * so the light or dark colours are chosen to suit brand_background_colour.
 */
static void brand_style(struct pages_page *page)
{
	struct buf b = {0};
	char colour[8];
	char background[8];
	char line[PAGES_LINK_MAX * 2 + 128];
	const char *prefix = value_or_empty(&page->values, "asset_prefix");
	const char *image = page->brand_background_image;
	int have_colour;
	int have_background;
	int have_image = 0;
	char *html;

	have_colour = brand_colour_parse(page->brand_colour, colour, sizeof(colour)) == 0;
	have_background = brand_colour_parse(page->brand_background_colour, background, sizeof(background)) == 0;

	if (image != NULL && (pages_link_ok(image) || pages_asset_ok(image))) {
		have_image = 1;
	}

	if (!have_colour && !have_background && !have_image) {
		pages_dict_set(&page->values, "brand_style_html", "");
		return;
	}

	buf_add(&b, "\n  <style>");

	if (have_colour) {
		snprintf(line, sizeof(line), "\n    .btn, .btn:hover { background: %s; border-color: %s; color: %s; }",
			colour, colour, brand_text_colour(colour));
		buf_add(&b, line);

		if (!have_background || brand_colour_is_light(background)) {
			snprintf(line, sizeof(line), "\n    @media (prefers-color-scheme: light) { a { color: %s; } }", colour);
			buf_add(&b, line);
		}
	}

	if (have_background) {
		snprintf(line, sizeof(line), "\n    body { background-color: %s; }", background);
		buf_add(&b, line);
		buf_add(&b, "\n    @media (max-width: 599px) { :root { ");

		if (brand_colour_is_light(background)) {
			buf_add(&b, LIGHT_PALETTE);
		} else {
			buf_add(&b, DARK_PALETTE);
		}

		buf_add(&b, " } }");
	}

	if (have_image) {
		if (pages_link_ok(image)) {
			snprintf(line, sizeof(line), "\n    body { background-image: url(\"%s\"); ", image);
		} else {
			snprintf(line, sizeof(line), "\n    body { background-image: url(\"%s%s\"); ", prefix, image);
		}

		buf_add(&b, line);
		buf_add(&b, "background-size: cover; background-position: center; }");
	}

	buf_add(&b, "\n  </style>");
	html = buf_done(&b);
	pages_dict_set(&page->values, "brand_style_html", html ? html : "");
	free(html);
}

/* brand_footer_html: brand_footer_text, escaped and cut to BRAND_FOOTER_MAX_CHARS characters */
static void brand_footer(struct pages_page *page)
{
	struct buf b = {0};
	char text[BRAND_FOOTER_MAX_CHARS * 4 + 1];
	char *escaped;
	char *html;

	if (page->brand_footer_text == NULL || page->brand_footer_text[0] == '\0') {
		pages_dict_set(&page->values, "brand_footer_html", "");
		return;
	}

	brand_text_cut(page->brand_footer_text, BRAND_FOOTER_MAX_CHARS, text, sizeof(text));
	escaped = pages_escape(text);
	buf_add(&b, "\n      <p class=\"brand__footer\">");
	buf_add(&b, escaped ? escaped : "");
	buf_add(&b, "</p>");
	free(escaped);
	html = buf_done(&b);
	pages_dict_set(&page->values, "brand_footer_html", html ? html : "");
	free(html);
}

/* One text-like field of the login page (the first line has no indent: the placeholder is indented in the template) */
static void login_input_html(struct buf *b, const struct loginfield *f, const char *value, const struct pages_dict *strings, int with_maxlength)
{
	char number[16];
	char *label = pages_escape(lookup(strings, f->label));
	char *name = pages_escape(f->name);
	char *shown = pages_escape(value ? value : "");
	const char *type = "text";
	const char *attrs = "";

	if (f->type == LOGINFIELD_EMAIL) {
		type = "email";
		attrs = " autocomplete=\"email\" autocapitalize=\"none\" spellcheck=\"false\"";
	} else if (f->type == LOGINFIELD_TEL) {
		type = "tel";
		attrs = " autocomplete=\"tel\" inputmode=\"tel\" pattern=\"[0-9 +()-]*\"";
	} else if (f->type == LOGINFIELD_NUMBER) {
		attrs = " inputmode=\"numeric\" pattern=\"[0-9]*\"";
	} else if (strcmp(f->name, "username") == 0) {
		attrs = " autocomplete=\"username\" autocapitalize=\"none\" autocorrect=\"off\" spellcheck=\"false\"";
	}

	snprintf(number, sizeof(number), "%u", f->max_len);
	buf_add(b, "<div class=\"field\">\n          <label for=\"");
	buf_add(b, name ? name : "");
	buf_add(b, "\">");
	buf_add(b, label ? label : "");
	buf_add(b, "</label>\n          <input class=\"input\" type=\"");
	buf_add(b, type);
	buf_add(b, "\" id=\"");
	buf_add(b, name ? name : "");
	buf_add(b, "\" name=\"");
	buf_add(b, name ? name : "");
	buf_add(b, "\"");
	buf_add(b, attrs);
	buf_add(b, " value=\"");
	buf_add(b, shown ? shown : "");
	buf_add(b, "\"");

	if (with_maxlength) {
		buf_add(b, " maxlength=\"");
		buf_add(b, number);
		buf_add(b, "\"");
	}

	if (f->required) {
		buf_add(b, " required");
	}

	buf_add(b, ">\n        </div>");
	free(label);
	free(name);
	free(shown);
}

/* One checkbox of the login page, in the style of the terms box */
static void login_checkbox_html(struct buf *b, const struct loginfield *f, const char *value, const struct pages_dict *strings)
{
	char *label = pages_escape(lookup(strings, f->label));
	char *name = pages_escape(f->name);

	buf_add(b, "<label class=\"check\">\n          <input type=\"checkbox\" id=\"");
	buf_add(b, name ? name : "");
	buf_add(b, "\" name=\"");
	buf_add(b, name ? name : "");
	buf_add(b, "\" value=\"yes\"");

	if (f->required) {
		buf_add(b, " required");
	}

	if (value != NULL && strcmp(value, "yes") == 0) {
		buf_add(b, " checked");
	}

	buf_add(b, ">\n          <span>");
	buf_add(b, label ? label : "");
	buf_add(b, "</span>\n        </label>");
	free(label);
	free(name);
}

/*
 * login_fields_html (the fields of login_fields, or username and email) and login_error_html.
 * Without login_fields the two standard fields are the kit's markup, which has no maxlength.
 */
static void login_values(struct pages_page *page, const struct pages_dict *strings)
{
	struct loginfields standard;
	const struct loginfields *fields = page->login_fields;
	struct buf b = {0};
	struct buf e = {0};
	char *html;
	char *message;
	int i;

	// A theme's form may have no fields (only the terms tick)
	if (fields == NULL || (fields->count < 1 && page->theme_dir == NULL)) {
		loginfields_default(&standard);
		fields = &standard;
	}

	for (i = 0; i < fields->count; i++) {
		const char *value = NULL;

		if (i > 0) {
			buf_add(&b, "\n        ");
		}

		if (page->login_values != NULL) {
			value = page->login_values[i];
		}

		if (fields->field[i].type == LOGINFIELD_CHECKBOX) {
			login_checkbox_html(&b, &fields->field[i], value, strings);
		} else {
			login_input_html(&b, &fields->field[i], value, strings, page->login_fields != NULL);
		}
	}

	html = buf_done(&b);
	pages_dict_set(&page->values, "login_fields_html", html ? html : "");
	pages_dict_set(&page->values, "theme_fields_html", html ? html : "");
	free(html);

	if (page->login_invalid) {
		const char *key = "login.invalid";

		if (page->login_invalid == PAGES_LOGIN_EMAIL_BLOCKED) {
			key = "login.email_blocked";
		} else if (page->login_invalid == PAGES_LOGIN_BLACKLISTED) {
			key = "login.blacklisted";
		}

		message = pages_escape(lookup(strings, key));
		buf_add(&e, "\n      <div class=\"msg msg--error\">\n        <p class=\"lede\" role=\"alert\">");
		buf_add(&e, message ? message : "");
		buf_add(&e, "</p>");
		free(message);

		if (page->login_attempts_left > 0) {
			char count[16];
			char *args[1];
			char *formatted;

			snprintf(count, sizeof(count), "%d", page->login_attempts_left);
			args[0] = count;
			formatted = format_key(strings, "login.attempts_left", args, 1);
			message = pages_escape(formatted ? formatted : "");
			free(formatted);
			buf_add(&e, "\n        <p class=\"lede\">");
			buf_add(&e, message ? message : "");
			buf_add(&e, "</p>");
			free(message);
		}

		buf_add(&e, "\n      </div>");
		html = buf_done(&e);
		pages_dict_set(&page->values, "login_error_html", html ? html : "");
		free(html);
	} else {
		pages_dict_set(&page->values, "login_error_html", "");
		free(e.data);
	}
}

/* logo_url, banner_url, brand_text_html, brand_link_html, brand_style_html and brand_footer_html from the branding options */
static void brand_values(struct pages_page *page)
{
	struct buf b = {0};
	char *escaped;
	char *html;
	const char *text;

	brand_picture(&page->values, "logo_url", page->brand_logo, "images/logo.png");
	brand_picture(&page->values, "banner_url", page->brand_banner, "images/splash.jpg");

	if (page->brand_text != NULL && page->brand_text[0] != '\0') {
		escaped = pages_escape(page->brand_text);
		buf_add(&b, "\n    <p class=\"brand__text\">");
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "</p>");
		free(escaped);
	}

	html = buf_done(&b);
	pages_dict_set(&page->values, "brand_text_html", html ? html : "");
	free(html);

	memset(&b, 0, sizeof(b));

	if (page->brand_link != NULL && pages_link_ok(page->brand_link)) {
		text = page->brand_link;

		if (page->brand_link_text != NULL && page->brand_link_text[0] != '\0') {
			text = page->brand_link_text;
		}

		escaped = pages_escape(page->brand_link);
		buf_add(&b, "\n      <p class=\"brand__link\"><a href=\"");
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "\">");
		free(escaped);
		escaped = pages_escape(text);
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "</a></p>");
		free(escaped);
	}

	html = buf_done(&b);
	pages_dict_set(&page->values, "brand_link_html", html ? html : "");
	free(html);

	brand_style(page);
	brand_footer(page);
}

/* Replace each "<!-- openNDS: ... -->" comment with the hidden fields. The caller frees the result. */
static char *insert_hidden(const char *html, const char *hidden_main, const char *hidden_lang)
{
	static const char open[] = "<!-- openNDS:";
	struct buf b = {0};
	const char *at = html;
	const char *start;
	const char *end;
	const char *hidden;
	char *comment;

	while ((start = strstr(at, open)) != NULL) {
		end = strstr(start, "-->");

		if (end == NULL) {
			break;
		}

		end += 3;
		buf_add_len(&b, at, (size_t)(start - at));
		comment = strndup(start, (size_t)(end - start));

		if (comment == NULL) {
			b.failed = 1;
			break;
		}

		// The language form's comment is the one that mentions the language
		if (strstr(comment, "language") != NULL) {
			hidden = hidden_lang;
		} else {
			hidden = hidden_main;
		}

		if (hidden == NULL) {
			buf_add(&b, comment);
		} else {
			buf_add(&b, hidden);
		}

		free(comment);
		at = end;
	}

	buf_add(&b, at);
	return buf_done(&b);
}

/* Is code in found already? */
static int lang_found(const struct pages_langs *found, const char *code)
{
	int i;

	for (i = 0; i < found->count; i++) {
		if (strcmp(found->lang[i].code, code) == 0) {
			return 1;
		}
	}

	return 0;
}

/* Add the languages in folder dir that are not in found yet. Each one's lang, dir and
 * name are from its own file only: the shipped one, then the operator's on top.
 */
static void scan_lang_dir(const char *dir_path, const char *shipped, const char *lang_dir, struct pages_langs *found)
{
	struct pages_dict meta;
	struct dirent *entry;
	char code[PAGES_CODE_MAX];
	const char *value;
	size_t len;
	int loaded;
	DIR *dir;

	if (dir_path == NULL || dir_path[0] == '\0') {
		return;
	}

	dir = opendir(dir_path);

	if (dir == NULL) {
		return;
	}

	while ((entry = readdir(dir)) != NULL && found->count < PAGES_LANG_MAX) {
		len = strlen(entry->d_name);

		if (len <= 4 || len - 4 >= sizeof(code) || strcmp(entry->d_name + len - 4, ".txt") != 0) {
			continue;
		}

		memcpy(code, entry->d_name, len - 4);
		code[len - 4] = '\0';

		if (!pages_code_valid(code) || lang_found(found, code)) {
			continue;
		}

		pages_dict_init(&meta);
		loaded = load_lang_file(shipped, code, &meta);
		loaded += load_lang_file(lang_dir, code, &meta);

		if (loaded == 0) {
			pages_dict_free(&meta);
			continue;
		}

		snprintf(found->lang[found->count].code, PAGES_CODE_MAX, "%s", code);
		value = pages_dict_get(&meta, "name");
		snprintf(found->lang[found->count].name, sizeof(found->lang[0].name), "%s", (value && value[0]) ? value : code);
		value = pages_dict_get(&meta, "lang");
		snprintf(found->lang[found->count].lang, PAGES_CODE_MAX, "%s", (value && value[0]) ? value : code);
		value = pages_dict_get(&meta, "dir");

		if (value && strcmp(value, "rtl") == 0) {
			snprintf(found->lang[found->count].dir, sizeof(found->lang[0].dir), "rtl");
		} else {
			snprintf(found->lang[found->count].dir, sizeof(found->lang[0].dir), "ltr");
		}

		pages_dict_free(&meta);
		found->count++;
	}

	closedir(dir);
}

int pages_languages(const char *pages_dir, const char *allowlist, struct pages_langs *langs)
{
	return pages_languages_from(pages_dir, NULL, allowlist, langs);
}

int pages_languages_from(const char *pages_dir, const char *lang_dir, const char *allowlist, struct pages_langs *langs)
{
	struct pages_langs found;
	char shipped[512];
	char padded[512];
	int i;
	int j;

	memset(langs, 0, sizeof(*langs));
	memset(&found, 0, sizeof(found));
	snprintf(shipped, sizeof(shipped), "%s/lang", pages_dir);
	scan_lang_dir(shipped, shipped, lang_dir, &found);
	scan_lang_dir(lang_dir, shipped, lang_dir, &found);

	// All offered languages, shipped and custom: left to right ones in alphabetical order
	// by code, then right to left ones (dir=rtl) in alphabetical order by code
	while (1) {
		int best = -1;

		for (j = 0; j < found.count; j++) {
			if (found.lang[j].code[0] == '\0') {
				continue;
			}

			if (best < 0) {
				best = j;
				continue;
			}

			int j_rtl = (strcmp(found.lang[j].dir, "rtl") == 0);
			int best_rtl = (strcmp(found.lang[best].dir, "rtl") == 0);

			if (j_rtl != best_rtl) {
				if (best_rtl) {
					best = j;
				}

				continue;
			}

			if (strcmp(found.lang[j].code, found.lang[best].code) < 0) {
				best = j;
			}
		}

		if (best < 0) {
			break;
		}

		langs->lang[langs->count] = found.lang[best];
		langs->count++;
		found.lang[best].code[0] = '\0';
	}

	if (allowlist == NULL || allowlist[0] == '\0') {
		return langs->count;
	}

	// Keep only the allowed codes, in the same order
	snprintf(padded, sizeof(padded), " %s ", allowlist);
	j = 0;

	for (i = 0; i < langs->count; i++) {
		char word[PAGES_CODE_MAX + 2];

		snprintf(word, sizeof(word), " %s ", langs->lang[i].code);

		if (strstr(padded, word) != NULL) {
			langs->lang[j] = langs->lang[i];
			j++;
		}
	}

	langs->count = j;
	return langs->count;
}

char *pages_lang_options(const struct pages_langs *langs, const char *current)
{
	struct buf b = {0};
	char *code;
	char *lang;
	char *name;
	int i;

	for (i = 0; i < langs->count; i++) {
		if (i > 0) {
			buf_add(&b, "\n          ");
		}

		code = pages_escape(langs->lang[i].code);
		lang = pages_escape(langs->lang[i].lang);
		name = pages_escape(langs->lang[i].name);

		if (code == NULL || lang == NULL || name == NULL) {
			b.failed = 1;
		} else {
			buf_add(&b, "<option value=\"");
			buf_add(&b, code);
			buf_add(&b, "\" lang=\"");
			buf_add(&b, lang);
			buf_add(&b, "\" dir=\"");
			buf_add(&b, langs->lang[i].dir);
			buf_add(&b, "\"");

			if (current != NULL && strcmp(langs->lang[i].code, current) == 0) {
				buf_add(&b, " selected");
			}

			buf_add(&b, ">");
			buf_add(&b, name);
			buf_add(&b, "</option>");
		}

		free(code);
		free(lang);
		free(name);
	}

	return buf_done(&b);
}

static const char *offered_code(const struct pages_langs *langs, const char *code)
{
	int i;

	if (code == NULL || code[0] == '\0') {
		return NULL;
	}

	for (i = 0; i < langs->count; i++) {
		if (strcmp(langs->lang[i].code, code) == 0) {
			return langs->lang[i].code;
		}
	}

	return NULL;
}

/* A browser language tag that should be tried as a different offered code */
static const char *accept_alias(const char *tag)
{
	static const struct {
		const char *from;
		const char *to;
	} aliases[] = {
		{ "zh-tw", "zh-Hant" },
		{ "zh-hk", "zh-Hant" },
		{ "zh-mo", "zh-Hant" },
		{ "zh-cn", "zh-Hans" },
		{ "zh-sg", "zh-Hans" },
		{ "zh", "zh-Hans" },
		{ "no", "nb" },
		{ "no-no", "nb" },
		{ NULL, NULL }
	};
	int i;

	if (tag == NULL) {
		return NULL;
	}

	for (i = 0; aliases[i].from != NULL; i++) {
		if (strcasecmp(tag, aliases[i].from) == 0) {
			return aliases[i].to;
		}
	}

	return NULL;
}

static const char *offered_code_ci(const struct pages_langs *langs, const char *code)
{
	int i;

	if (code == NULL || code[0] == '\0') {
		return NULL;
	}

	for (i = 0; i < langs->count; i++) {
		if (strcasecmp(langs->lang[i].code, code) == 0) {
			return langs->lang[i].code;
		}
	}

	return NULL;
}

/* Match one Accept-Language tag to an offered code, or NULL */
static const char *match_accept_tag(const struct pages_langs *langs, const char *tag)
{
	char buf[PAGES_CODE_MAX];
	const char *found;
	const char *alias;
	char *cut;

	found = offered_code_ci(langs, tag);

	if (found != NULL) {
		return found;
	}

	alias = accept_alias(tag);

	if (alias != NULL) {
		found = offered_code_ci(langs, alias);

		if (found != NULL) {
			return found;
		}
	}

	if (tag == NULL || strlen(tag) >= sizeof(buf)) {
		return NULL;
	}

	snprintf(buf, sizeof(buf), "%s", tag);

	while ((cut = strrchr(buf, '-')) != NULL) {
		*cut = '\0';
		found = offered_code_ci(langs, buf);

		if (found != NULL) {
			return found;
		}

		alias = accept_alias(buf);

		if (alias != NULL) {
			found = offered_code_ci(langs, alias);

			if (found != NULL) {
				return found;
			}
		}
	}

	return NULL;
}

/* q-value as thousandths (1.0 is 1000). Returns -1 if it is not a number. */
static int parse_quality(const char *text)
{
	int whole = 0;
	int frac = 0;
	int digits = 0;
	const char *p = text;

	if (p == NULL || p[0] == '\0') {
		return -1;
	}

	if (p[0] != '0' && p[0] != '1') {
		return -1;
	}

	whole = p[0] - '0';
	p++;

	if (p[0] == '\0') {
		return whole * 1000;
	}

	if (p[0] != '.') {
		return -1;
	}

	p++;

	while (p[0] >= '0' && p[0] <= '9' && digits < 3) {
		frac = frac * 10 + (p[0] - '0');
		digits++;
		p++;
	}

	if (p[0] != '\0' && p[0] != ' ' && p[0] != '\t') {
		return -1;
	}

	while (digits < 3) {
		frac *= 10;
		digits++;
	}

	if (whole == 1 && frac != 0) {
		return -1;
	}

	return whole * 1000 + frac;
}

#define ACCEPT_TAGS_MAX 16

struct accept_tag {
	char tag[PAGES_CODE_MAX];
	int q;
	int order;
};

const char *pages_match_accept_language(const struct pages_langs *langs, const char *header)
{
	struct accept_tag tags[ACCEPT_TAGS_MAX];
	int n = 0;
	int i;
	int j;
	const char *p;
	const char *found;

	if (langs == NULL || header == NULL || header[0] == '\0') {
		return NULL;
	}

	p = header;

	while (*p != '\0' && n < ACCEPT_TAGS_MAX) {
		char token[64];
		char tag[PAGES_CODE_MAX];
		const char *semi;
		const char *qstr;
		size_t len;
		int q = 1000;
		int tlen = 0;

		while (*p == ' ' || *p == '\t' || *p == ',') {
			p++;
		}

		if (*p == '\0') {
			break;
		}

		len = 0;

		while (p[len] != '\0' && p[len] != ',') {
			len++;
		}

		if (len >= sizeof(token)) {
			p += len;
			continue;
		}

		memcpy(token, p, len);
		token[len] = '\0';
		p += len;

		semi = strchr(token, ';');

		if (semi != NULL) {
			len = (size_t)(semi - token);
			token[len] = '\0';
			qstr = strstr(semi + 1, "q=");

			if (qstr == NULL) {
				qstr = strstr(semi + 1, "Q=");
			}

			if (qstr != NULL) {
				qstr += 2;

				while (*qstr == ' ' || *qstr == '\t') {
					qstr++;
				}

				q = parse_quality(qstr);

				if (q < 0) {
					continue;
				}
			}
		}

		for (i = 0; token[i] != '\0'; i++) {
			if (token[i] == ' ' || token[i] == '\t') {
				continue;
			}

			if (tlen >= (int)sizeof(tag) - 1) {
				tlen = -1;
				break;
			}

			tag[tlen++] = token[i];
		}

		if (tlen <= 0) {
			continue;
		}

		tag[tlen] = '\0';

		if (tag[0] == '*' && tag[1] == '\0') {
			continue;
		}

		if (!pages_code_valid(tag) && accept_alias(tag) == NULL) {
			// still allow tags with more subtags than we offer, e.g. zh-Hant-TW
			int ok = 1;

			if (!isalnum((unsigned char)tag[0])) {
				ok = 0;
			}

			for (i = 0; ok && tag[i] != '\0'; i++) {
				if (!isalnum((unsigned char)tag[i]) && tag[i] != '-' && tag[i] != '_') {
					ok = 0;
				}
			}

			if (!ok) {
				continue;
			}
		}

		snprintf(tags[n].tag, sizeof(tags[n].tag), "%s", tag);
		tags[n].q = q;
		tags[n].order = n;
		n++;
	}

	// Highest q first; at the same q, the earlier tag in the header wins
	for (i = 0; i < n; i++) {
		for (j = i + 1; j < n; j++) {
			if (tags[j].q > tags[i].q || (tags[j].q == tags[i].q && tags[j].order < tags[i].order)) {
				struct accept_tag tmp = tags[i];

				tags[i] = tags[j];
				tags[j] = tmp;
			}
		}
	}

	for (i = 0; i < n; i++) {
		found = match_accept_tag(langs, tags[i].tag);

		if (found != NULL) {
			return found;
		}
	}

	return NULL;
}


const char *pages_choose_language(const struct pages_langs *langs, const char *requested, const char *remembered, const char *configured)
{
	const char *code;

	code = offered_code(langs, requested);

	if (code == NULL) {
		code = offered_code(langs, remembered);
	}

	if (code == NULL) {
		code = offered_code(langs, configured);
	}

	if (code == NULL) {
		code = offered_code(langs, "en");
	}

	if (code == NULL && langs->count > 0) {
		code = langs->lang[0].code;
	}

	if (code == NULL) {
		code = "en";
	}

	return code;
}

/* Tell the caller about a problem with a theme */
static void page_warn(const struct pages_page *page, const char *format, ...)
{
	char text[512];
	va_list args;

	if (page->warn == NULL) {
		return;
	}

	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	page->warn(text);
}

/* The template for the page. Returns 0 with the path, or -1. *from_theme is 1 for a theme's own template. */
static int find_template(const struct pages_page *page, char *path, size_t path_size, int *from_theme)
{
	char name[96];
	char reason[256];
	int rc;

	*from_theme = 0;
	snprintf(name, sizeof(name), "%s.html", page->name);

	if (page->theme_dir != NULL) {
		rc = theme_file(page->theme_dir, "templates", name, THEME_TEMPLATE_MAX, path, path_size, reason, sizeof(reason));

		if (rc == THEME_FILE_OK) {
			*from_theme = 1;
			return 0;
		}

		if (rc == THEME_FILE_REFUSED) {
			page_warn(page, "the theme template %s is not used: %s", name, reason);
		}
	}

	// The page before login is only ever a theme's own page
	if (strcmp(page->name, "before") == 0) {
		return -1;
	}

	snprintf(path, path_size, "%s/templates/%s", page->pages_dir, name);

	if (is_file(path)) {
		return 0;
	}

	if (strcmp(page->pages_dir, PAGES_DIR_DEFAULT) != 0) {
		snprintf(path, path_size, "%s/templates/%s", PAGES_DIR_DEFAULT, name);

		if (is_file(path)) {
			return 0;
		}
	}

	return -1;
}

/* theme_css_html, the field:<name> values and before_continue_html */
static void theme_values(struct pages_page *page, const struct pages_dict *strings)
{
	struct buf b = {0};
	char path[640];
	char reason[256];
	char key[LOGINFIELDS_NAME_MAX + 8];
	const char *value;
	char *escaped;
	char *html;
	int i;

	// The theme's style sheet comes after splash.css and the branding colours, so it wins
	if (page->theme_dir != NULL && theme_asset(page->theme_dir, "theme.css", path, sizeof(path), reason, sizeof(reason)) == THEME_FILE_OK) {
		escaped = pages_escape(value_or_empty(&page->values, "asset_prefix"));
		buf_add(&b, "\n  <link rel=\"stylesheet\" href=\"");
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "theme/theme.css\">");
		free(escaped);
	}

	html = buf_done(&b);
	pages_dict_set(&page->values, "theme_css_html", html ? html : "");
	free(html);

	// {{v:field:<name>}}: what the visitor typed, before and after login
	if (page->login_fields != NULL) {
		for (i = 0; i < page->login_fields->count; i++) {
			value = NULL;

			if (page->login_values != NULL) {
				value = page->login_values[i];
			}

			snprintf(key, sizeof(key), "field:%s", page->login_fields->field[i].name);
			pages_dict_set(&page->values, key, value ? value : "");
		}
	}

	// The Continue button of the page before login
	memset(&b, 0, sizeof(b));
	value = value_or_empty(&page->values, "before_continue_url");

	if (value[0] != '\0') {
		escaped = pages_escape(value);
		buf_add(&b, "<a class=\"btn\" href=\"");
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "\">");
		free(escaped);
		escaped = pages_escape(lookup(strings, "welcome.continue"));
		buf_add(&b, escaped ? escaped : "");
		buf_add(&b, "</a>");
		free(escaped);
	}

	html = buf_done(&b);
	pages_dict_set(&page->values, "before_continue_html", html ? html : "");
	free(html);
}

/* Insert text into html at offset. The caller frees the result. */
static char *insert_at(const char *html, size_t offset, const char *text)
{
	struct buf b = {0};

	buf_add_len(&b, html, offset);
	buf_add(&b, text);
	buf_add(&b, html + offset);
	return buf_done(&b);
}

/*
 * A theme login page that has neither {{v:theme_fields_html}} nor {{v:login_fields_html}} nor its
 * own input for any field: the fields go before the terms tick (or the end of the form).
 */
static char *theme_login_fields(const struct pages_page *page, const char *source, char *html)
{
	const char *at;
	const char *label;
	char wanted[LOGINFIELDS_NAME_MAX + 16];
	char *fixed;
	int i;

	if (page->login_fields == NULL || page->login_fields->count < 1) {
		return html;
	}

	if (strstr(source, "{{v:theme_fields_html}}") != NULL || strstr(source, "{{v:login_fields_html}}") != NULL) {
		return html;
	}

	for (i = 0; i < page->login_fields->count; i++) {
		snprintf(wanted, sizeof(wanted), "name=\"%s\"", page->login_fields->field[i].name);

		if (strstr(html, wanted) != NULL) {
			return html;
		}
	}

	at = strstr(html, "name=\"terms\"");
	label = NULL;

	if (at != NULL) {
		// The start of the <label> around the terms tick
		label = at;

		while (label > html && strncmp(label, "<label", 6) != 0) {
			label--;
		}

		if (strncmp(label, "<label", 6) != 0) {
			label = NULL;
		}
	}

	if (label == NULL) {
		label = strstr(html, "</form>");
	}

	if (label == NULL) {
		page_warn(page, "the theme login page has no form, so the fields cannot be shown");
		return html;
	}

	page_warn(page, "the theme login page has no {{v:theme_fields_html}}, so the fields were put before the terms tick");
	fixed = insert_at(html, (size_t)(label - html), value_or_empty(&page->values, "theme_fields_html"));

	if (fixed == NULL) {
		return html;
	}

	free(html);
	return fixed;
}

/*
 * Each form of a theme page that has no "<!-- openNDS: ... -->" comment gets one straight after
 * its <form ...> tag, so the hidden fields (the fas value) are always sent.
 */
static char *theme_form_comments(const struct pages_page *page, char *html)
{
	struct buf b = {0};
	const char *at = html;
	const char *form;
	const char *tag_end;
	const char *close;
	const char *comment;
	char *tag;
	int added = 0;

	while ((form = strstr(at, "<form")) != NULL) {
		tag_end = strchr(form, '>');

		if (tag_end == NULL) {
			break;
		}

		tag_end++;
		buf_add_len(&b, at, (size_t)(tag_end - at));
		close = strstr(tag_end, "</form>");
		comment = strstr(tag_end, "<!-- openNDS:");

		if (comment == NULL || (close != NULL && comment > close)) {
			tag = strndup(form, (size_t)(tag_end - form));

			// The language form's comment is the one that mentions the language
			if (tag != NULL && strstr(tag, "langform") != NULL) {
				buf_add(&b, "\n        <!-- openNDS: language form fields -->");
			} else {
				buf_add(&b, "\n        <!-- openNDS: form fields -->");
			}

			free(tag);
			added++;
		}

		at = tag_end;
	}

	buf_add(&b, at);

	if (added > 0) {
		page_warn(page, "the theme %s page has a form without the <!-- openNDS: ... --> comment, so the hidden fields were put after <form>", page->name);
	}

	free(html);
	return buf_done(&b);
}

/* A theme status page must keep a way to log out: without the logout form, the built-in one is added */
static char *theme_logout_form(const struct pages_page *page, const struct pages_dict *strings, char *html)
{
	struct buf b = {0};
	char wanted[600];
	char *action;
	char *label;
	char *form;
	char *fixed;
	const char *main_end;

	action = pages_escape(value_or_empty(&page->values, "form_action"));

	if (action == NULL) {
		return html;
	}

	snprintf(wanted, sizeof(wanted), "action=\"%s\"", action);

	if (strstr(html, wanted) != NULL) {
		free(action);
		return html;
	}

	label = pages_escape(lookup(strings, "status.logout"));
	buf_add(&b, "<form class=\"form\" method=\"get\" action=\"");
	buf_add(&b, action);
	buf_add(&b, "\">\n        <!-- openNDS: hidden logout fields -->\n        <button class=\"btn\" type=\"submit\">");
	buf_add(&b, label ? label : "");
	buf_add(&b, "</button>\n      </form>\n    ");
	free(label);
	free(action);
	form = buf_done(&b);

	if (form == NULL) {
		return html;
	}

	main_end = strstr(html, "</main>");

	if (main_end == NULL) {
		main_end = strstr(html, "</body>");
	}

	if (main_end == NULL) {
		main_end = html + strlen(html);
	}

	page_warn(page, "the theme status page has no logout form, so the built-in one was added");
	fixed = insert_at(html, (size_t)(main_end - html), form);
	free(form);

	if (fixed == NULL) {
		return html;
	}

	free(html);
	return fixed;
}

char *pages_render_page(struct pages_page *page)
{
	struct pages_dict strings;
	struct pages_langs none;
	const struct pages_langs *offered = page->offered;
	char path[640];
	char *source;
	char *options;
	char *html;
	char *result;
	int from_theme;

	if (offered == NULL) {
		memset(&none, 0, sizeof(none));
		offered = &none;
	}

	if (find_template(page, path, sizeof(path), &from_theme) != 0) {
		return NULL;
	}

	source = read_file(path);

	if (source == NULL) {
		return NULL;
	}

	pages_dict_init(&strings);
	pages_load_language_theme(page->pages_dir, page->lang_dir, page->theme_dir, page->code, &strings);

	pages_dict_set(&page->values, "lang", value_or_empty(&strings, "lang"));
	pages_dict_set(&page->values, "dir", value_or_empty(&strings, "dir"));

	options = pages_lang_options(offered, page->code);
	pages_dict_set(&page->values, "lang_options", options ? options : "");
	free(options);

	if (offered->count < 2) {
		pages_dict_set(&page->values, "langform_class", " langform--off");
	} else {
		pages_dict_set(&page->values, "langform_class", "");
	}

	brand_values(page);
	theme_values(page, &strings);

	if (page->status != NULL) {
		status_numbers(&page->values, page->status);
	}

	if (strcmp(page->name, "status") == 0) {
		status_text(&page->values, &strings);
		status_details(&page->values, &strings, page->status);
	}

	if (strcmp(page->name, "terms") == 0) {
		terms_values(page, &strings);
	}

	if (strcmp(page->name, "login") == 0) {
		login_values(page, &strings);
	}

	html = pages_render(skip_bom(source), &strings, &page->values);

	if (html != NULL && from_theme) {
		if (strcmp(page->name, "login") == 0) {
			html = theme_login_fields(page, skip_bom(source), html);
		}

		if (strcmp(page->name, "status") == 0) {
			html = theme_logout_form(page, &strings, html);
		}

		if (html != NULL) {
			html = theme_form_comments(page, html);
		}
	}

	free(source);
	pages_dict_free(&strings);

	if (html == NULL) {
		return NULL;
	}

	result = insert_hidden(html, page->hidden_main, page->hidden_lang);
	free(html);
	return result;
}

int pages_link_ok(const char *url)
{
	const char *host;
	size_t len;
	size_t i;
	unsigned char c;

	if (url == NULL) {
		return 0;
	}

	if (strncmp(url, "http://", 7) == 0) {
		host = url + 7;
	} else if (strncmp(url, "https://", 8) == 0) {
		host = url + 8;
	} else {
		return 0;
	}

	if (host[0] == '\0' || host[0] == '/') {
		return 0;
	}

	len = strlen(url);

	if (len >= PAGES_LINK_MAX) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		c = (unsigned char)url[i];

		if (c <= 0x20 || c == 0x7f) {
			return 0;
		}

		if (strchr("\"'<>`\\", c) != NULL) {
			return 0;
		}
	}

	return 1;
}

int pages_asset_ok(const char *path)
{
	size_t len;
	size_t i;
	char c;

	if (path == NULL || path[0] == '\0' || path[0] == '/') {
		return 0;
	}

	len = strlen(path);

	if (len >= PAGES_LINK_MAX || strstr(path, "..") != NULL) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		c = path[i];

		if (isalnum((unsigned char)c)) {
			continue;
		}

		if (c == '.' || c == '_' || c == '-' || c == '/') {
			continue;
		}

		return 0;
	}

	return 1;
}

/* The entry for mac, or -1 */
static int lang_memory_find(const struct pages_lang_memory *memory, const char *mac)
{
	int i;

	for (i = 0; i < memory->count; i++) {
		if (strcasecmp(memory->entry[i].mac, mac) == 0) {
			return i;
		}
	}

	return -1;
}

void pages_lang_memory_set(struct pages_lang_memory *memory, const char *mac, const char *code)
{
	int i;
	int oldest;

	if (memory == NULL || mac == NULL || mac[0] == '\0' || strlen(mac) >= sizeof(memory->entry[0].mac)) {
		return;
	}

	i = lang_memory_find(memory, mac);

	if (code == NULL || code[0] == '\0' || !pages_code_valid(code)) {
		// Forget it: the last entry takes its place
		if (i >= 0) {
			memory->count--;
			memory->entry[i] = memory->entry[memory->count];
		}

		return;
	}

	if (i < 0 && memory->count < PAGES_LANG_MEMORY) {
		i = memory->count;
		memory->count++;
	}

	if (i < 0) {
		oldest = 0;

		for (i = 1; i < memory->count; i++) {
			if (memory->entry[i].used < memory->entry[oldest].used) {
				oldest = i;
			}
		}

		i = oldest;
	}

	memory->clock++;
	snprintf(memory->entry[i].mac, sizeof(memory->entry[i].mac), "%s", mac);
	snprintf(memory->entry[i].code, sizeof(memory->entry[i].code), "%s", code);
	memory->entry[i].used = memory->clock;
}

int pages_lang_memory_get(struct pages_lang_memory *memory, const char *mac, char *out, size_t out_size)
{
	int i;

	if (out_size > 0) {
		out[0] = '\0';
	}

	if (memory == NULL || mac == NULL || out_size == 0) {
		return 0;
	}

	i = lang_memory_find(memory, mac);

	if (i < 0) {
		return 0;
	}

	memory->clock++;
	memory->entry[i].used = memory->clock;
	snprintf(out, out_size, "%s", memory->entry[i].code);
	return 1;
}
