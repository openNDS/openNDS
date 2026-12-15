/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file loginfields.c
    @brief The fields asked for by login option 2 (the UCI list login_fields)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "loginfields.h"

/* The names the portal uses in its own queries */
static const char *const RESERVED_NAMES[] = {
	"fas",
	"continue",
	"terms",
	"show_terms",
	"lang",
	"agreed",
	"welcome",
	"before",
	NULL
};

static const char *const TYPE_NAMES[] = {
	"text",
	"email",
	"tel",
	"number",
	"checkbox",
	NULL
};

/* Cut leading and trailing spaces and tabs from a copy of text */
static void trim_into(const char *text, size_t len, char *out, size_t out_size)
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

static int name_ok(const char *name)
{
	size_t i;
	size_t len = strlen(name);

	if (len == 0 || len > LOGINFIELDS_NAME_MAX) {
		return 0;
	}

	if (name[0] < 'a' || name[0] > 'z') {
		return 0;
	}

	for (i = 1; i < len; i++) {
		if (!((name[i] >= 'a' && name[i] <= 'z') || (name[i] >= '0' && name[i] <= '9') || name[i] == '_')) {
			return 0;
		}
	}

	return 1;
}

static int is_reserved(const char *name)
{
	int i;

	for (i = 0; RESERVED_NAMES[i] != NULL; i++) {
		if (strcmp(name, RESERVED_NAMES[i]) == 0) {
			return 1;
		}
	}

	return 0;
}

static int type_from_name(const char *text)
{
	char lower[16];
	size_t i;
	int t;

	if (strlen(text) >= sizeof(lower)) {
		return -1;
	}

	for (i = 0; text[i] != '\0'; i++) {
		lower[i] = (char)tolower((unsigned char)text[i]);
	}

	lower[i] = '\0';

	for (t = 0; TYPE_NAMES[t] != NULL; t++) {
		if (strcmp(lower, TYPE_NAMES[t]) == 0) {
			return t;
		}
	}

	return -1;
}

static int has_control(const char *text)
{
	size_t i;

	for (i = 0; text[i] != '\0'; i++) {
		if ((unsigned char)text[i] < 0x20 || text[i] == 0x7f) {
			return 1;
		}
	}

	return 0;
}

void loginfields_default(struct loginfields *fields)
{
	memset(fields, 0, sizeof(*fields));
	fields->count = 2;

	snprintf(fields->field[0].name, sizeof(fields->field[0].name), "username");
	fields->field[0].type = LOGINFIELD_TEXT;
	fields->field[0].required = 1;
	snprintf(fields->field[0].label, sizeof(fields->field[0].label), "login.username");
	fields->field[0].max_len = 64;

	snprintf(fields->field[1].name, sizeof(fields->field[1].name), "email");
	fields->field[1].type = LOGINFIELD_EMAIL;
	fields->field[1].required = 1;
	snprintf(fields->field[1].label, sizeof(fields->field[1].label), "login.email");
	fields->field[1].max_len = 128;
}

int loginfields_parse_line(const char *line, struct loginfield *field, char *err, size_t err_size)
{
	char part[5][256];
	const char *start = line;
	const char *bar;
	size_t len;
	int count = 0;
	int type;
	char *end;
	unsigned long max_len;

	memset(part, 0, sizeof(part));

	while (count < 5) {
		bar = strchr(start, '|');

		if (bar == NULL) {
			len = strlen(start);
		} else {
			len = (size_t)(bar - start);
		}

		trim_into(start, len, part[count], sizeof(part[count]));
		count++;

		if (bar == NULL) {
			break;
		}

		start = bar + 1;

		if (count == 5) {
			snprintf(err, err_size, "it has more than 5 parts");
			return -1;
		}
	}

	if (count < 3) {
		snprintf(err, err_size, "it needs at least name|type|required");
		return -1;
	}

	if (!name_ok(part[0])) {
		snprintf(err, err_size, "the name must be a lower case letter, then lower case letters, digits or _ (32 at most)");
		return -1;
	}

	if (is_reserved(part[0])) {
		snprintf(err, err_size, "the name %s is used by the portal", part[0]);
		return -1;
	}

	type = type_from_name(part[1]);

	if (type < 0) {
		snprintf(err, err_size, "the type must be text, email, tel, number or checkbox");
		return -1;
	}

	memset(field, 0, sizeof(*field));
	snprintf(field->name, sizeof(field->name), "%.32s", part[0]);
	field->type = type;

	if (strcasecmp(part[2], "required") == 0) {
		field->required = 1;
	} else if (strcasecmp(part[2], "optional") == 0) {
		field->required = 0;
	} else {
		snprintf(err, err_size, "the third part must be required or optional");
		return -1;
	}

	if (count >= 4 && part[3][0] != '\0') {
		if (has_control(part[3]) || strlen(part[3]) > LOGINFIELDS_LABEL_MAX) {
			snprintf(err, err_size, "the label is too long or has control characters");
			return -1;
		}

		snprintf(field->label, sizeof(field->label), "%.128s", part[3]);
	} else {
		snprintf(field->label, sizeof(field->label), "%s", field->name);
	}

	field->max_len = LOGINFIELDS_LEN_DEFAULT;

	if (count >= 5 && part[4][0] != '\0') {
		max_len = strtoul(part[4], &end, 10);

		if (*end != '\0' || max_len < 1 || max_len > LOGINFIELDS_LEN_MAX) {
			snprintf(err, err_size, "the maximum length must be a number from 1 to %d", LOGINFIELDS_LEN_MAX);
			return -1;
		}

		field->max_len = (unsigned int)max_len;
	}

	return 0;
}

int loginfields_parse_list(const char *list, struct loginfields *fields, void (*warn)(const char *text))
{
	char line[512];
	char err[160];
	char message[768];
	struct loginfield field;
	const char *start = list;
	const char *end;
	size_t len;
	int number = 0;
	int i;
	int duplicate;

	memset(fields, 0, sizeof(*fields));

	if (list == NULL) {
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
		trim_into(start, len, line, sizeof(line));

		if (end == NULL) {
			start += len;
		} else {
			start = end + 1;
		}

		if (line[0] == '\0' || line[0] == '#') {
			continue;
		}

		if (loginfields_parse_line(line, &field, err, sizeof(err)) != 0) {
			if (warn != NULL) {
				snprintf(message, sizeof(message), "login_fields entry [%s] is not used: %s", line, err);
				warn(message);
			}

			continue;
		}

		duplicate = 0;

		for (i = 0; i < fields->count; i++) {
			if (strcmp(fields->field[i].name, field.name) == 0) {
				duplicate = 1;
			}
		}

		if (duplicate) {
			if (warn != NULL) {
				snprintf(message, sizeof(message), "login_fields entry [%s] is not used: the name %s is already used", line, field.name);
				warn(message);
			}

			continue;
		}

		if (fields->count >= LOGINFIELDS_MAX) {
			if (warn != NULL) {
				snprintf(message, sizeof(message), "login_fields entry [%s] is not used: there can be %d fields at most", line, LOGINFIELDS_MAX);
				warn(message);
			}

			continue;
		}

		fields->field[fields->count] = field;
		fields->count++;
	}

	return fields->count;
}

int loginfields_value_ok(const struct loginfield *field, const char *value)
{
	size_t len;
	size_t i;
	unsigned char c;

	if (field->type == LOGINFIELD_CHECKBOX) {
		if (value == NULL || value[0] == '\0') {
			return !field->required;
		}

		return strcmp(value, "yes") == 0;
	}

	if (value == NULL || value[0] == '\0') {
		return !field->required;
	}

	len = strlen(value);

	if (len > field->max_len || has_control(value)) {
		return 0;
	}

	if (field->type == LOGINFIELD_EMAIL) {
		return strchr(value, '@') != NULL;
	}

	for (i = 0; i < len; i++) {
		c = (unsigned char)value[i];

		if (field->type == LOGINFIELD_NUMBER && !isdigit(c)) {
			return 0;
		}

		if (field->type == LOGINFIELD_TEL && !isdigit(c) && strchr(" +-()", c) == NULL) {
			return 0;
		}
	}

	return 1;
}

int loginfields_value_keep(const struct loginfield *field, const char *value)
{
	if (value == NULL || value[0] == '\0') {
		return 0;
	}

	if (field->type == LOGINFIELD_CHECKBOX) {
		return strcmp(value, "yes") == 0;
	}

	return strlen(value) <= field->max_len && !has_control(value);
}

int loginfields_values_ok(const struct loginfields *fields, const char *const *values)
{
	size_t total = 0;
	int i;

	for (i = 0; i < fields->count; i++) {
		if (!loginfields_value_ok(&fields->field[i], values[i])) {
			return 0;
		}

		if (fields->field[i].type != LOGINFIELD_CHECKBOX && values[i] != NULL) {
			total += strlen(values[i]);
		}
	}

	return total <= LOGINFIELDS_TOTAL_MAX;
}

/* Append text to out at *used. Returns 0, or -1 if it does not fit. */
static int add_text(char *out, size_t out_size, size_t *used, const char *text)
{
	size_t len = strlen(text);

	if (*used + len + 1 > out_size) {
		return -1;
	}

	memcpy(out + *used, text, len + 1);
	*used += len;
	return 0;
}

/* Append a value, with a space, = & or % written as %20, %3D, %26 or %25 unless raw */
static int add_value(char *out, size_t out_size, size_t *used, const char *value, int raw)
{
	char one[4];
	size_t i;

	for (i = 0; value[i] != '\0'; i++) {
		if (!raw && (value[i] == ' ' || value[i] == '=' || value[i] == '&' || value[i] == '%')) {
			snprintf(one, sizeof(one), "%%%02X", (unsigned char)value[i]);
		} else {
			one[0] = value[i];
			one[1] = '\0';
		}

		if (add_text(out, out_size, used, one) != 0) {
			return -1;
		}
	}

	return 0;
}

/* The text of a field's value: a checkbox is yes or no, a field that was not sent is empty */
static const char *value_text(const struct loginfield *field, const char *value)
{
	if (field->type == LOGINFIELD_CHECKBOX) {
		if (value != NULL && strcmp(value, "yes") == 0) {
			return "yes";
		}

		return "no";
	}

	if (value == NULL) {
		return "";
	}

	return value;
}

int loginfields_custom(const struct loginfields *fields, const char *const *values, int legacy, char *out, size_t out_size)
{
	const char *key;
	size_t used = 0;
	int i;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	for (i = 0; i < fields->count; i++) {
		key = fields->field[i].name;

		if (strcmp(key, "email") == 0) {
			key = "emailaddress";
		}

		if (i > 0 && add_text(out, out_size, &used, " ") != 0) {
			return -1;
		}

		if (add_text(out, out_size, &used, key) != 0 || add_text(out, out_size, &used, "=") != 0) {
			return -1;
		}

		if (add_value(out, out_size, &used, value_text(&fields->field[i], values[i]), legacy) != 0) {
			return -1;
		}
	}

	return 0;
}

int loginfields_log(const struct loginfields *fields, const char *const *values, char *out, size_t out_size)
{
	const char *key;
	size_t used = 0;
	int i;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	for (i = 0; i < fields->count; i++) {
		key = fields->field[i].name;

		if (strcmp(key, "username") == 0) {
			key = "user";
		}

		if (i > 0 && add_text(out, out_size, &used, ", ") != 0) {
			return -1;
		}

		if (add_text(out, out_size, &used, key) != 0 || add_text(out, out_size, &used, "=") != 0) {
			return -1;
		}

		if (add_text(out, out_size, &used, value_text(&fields->field[i], values[i])) != 0) {
			return -1;
		}
	}

	return 0;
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

/* Decode len bytes of a custom string value (%XX escapes) into out. Returns 0 or -1. */
static int custom_decode(const char *value, size_t len, char *out, size_t out_size)
{
	size_t used = 0;
	size_t i = 0;
	int high;
	int low;
	unsigned char c;

	if (out_size == 0) {
		return -1;
	}

	while (i < len) {
		c = (unsigned char)value[i];

		if (c == '%') {
			if (i + 2 >= len) {
				return -1;
			}

			high = hex_digit(value[i + 1]);
			low = hex_digit(value[i + 2]);

			if (high < 0 || low < 0) {
				return -1;
			}

			c = (unsigned char)((high << 4) | low);
			i += 3;
		} else {
			i++;
		}

		if (c < 0x20 || c == 0x7f) {
			return -1;
		}

		if (used + 2 > out_size) {
			return -1;
		}

		out[used] = (char)c;
		used++;
	}

	out[used] = '\0';
	return 0;
}

/* The next name=value pair of a custom string. *cursor is moved on. Returns 1, or 0 at the end. */
static int custom_next_pair(const char **cursor, const char **name, size_t *name_len, const char **value, size_t *value_len)
{
	const char *start = *cursor;
	const char *end;
	const char *equals;

	while (1) {
		while (*start == ' ') {
			start++;
		}

		if (*start == '\0') {
			*cursor = start;
			return 0;
		}

		end = strchr(start, ' ');

		if (end == NULL) {
			end = start + strlen(start);
		}

		equals = memchr(start, '=', (size_t)(end - start));

		if (equals != NULL && equals > start) {
			*name = start;
			*name_len = (size_t)(equals - start);
			*value = equals + 1;
			*value_len = (size_t)(end - equals - 1);
			*cursor = end;
			return 1;
		}

		start = end;
	}
}

int loginfields_custom_value(const char *custom, const char *name, char *out, size_t out_size)
{
	const char *cursor = custom;
	const char *key;
	const char *value;
	size_t key_len;
	size_t value_len;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	if (custom == NULL || name == NULL) {
		return -1;
	}

	while (custom_next_pair(&cursor, &key, &key_len, &value, &value_len)) {
		if (key_len == strlen(name) && strncmp(key, name, key_len) == 0) {
			if (custom_decode(value, value_len, out, out_size) != 0) {
				out[0] = '\0';
				return -1;
			}

			return 0;
		}
	}

	return -1;
}

int loginfields_custom_log(const char *custom, char *out, size_t out_size)
{
	const char *cursor = custom;
	const char *key;
	const char *value;
	char name[LOGINFIELDS_NAME_MAX + 16];
	char decoded[LOGINFIELDS_CUSTOM_MAX + 1];
	size_t key_len;
	size_t value_len;
	size_t used = 0;
	int count = 0;

	if (out_size == 0) {
		return -1;
	}

	out[0] = '\0';

	if (custom == NULL) {
		return 0;
	}

	while (custom_next_pair(&cursor, &key, &key_len, &value, &value_len)) {
		if (key_len >= sizeof(name)) {
			return -1;
		}

		memcpy(name, key, key_len);
		name[key_len] = '\0';

		if (strcmp(name, "lang") == 0) {
			continue;
		}

		if (strcmp(name, "username") == 0) {
			snprintf(name, sizeof(name), "user");
		} else if (strcmp(name, "emailaddress") == 0) {
			snprintf(name, sizeof(name), "email");
		}

		if (custom_decode(value, value_len, decoded, sizeof(decoded)) != 0) {
			out[0] = '\0';
			return -1;
		}

		if (count > 0 && add_text(out, out_size, &used, ", ") != 0) {
			return -1;
		}

		if (add_text(out, out_size, &used, name) != 0
				|| add_text(out, out_size, &used, "=") != 0
				|| add_text(out, out_size, &used, decoded) != 0) {
			return -1;
		}

		count++;
	}

	return 0;
}
