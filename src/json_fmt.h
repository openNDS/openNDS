/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file json_fmt.h
    @brief Escape a string so it can be written as a JSON string value
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _JSON_FMT_H_
#define _JSON_FMT_H_

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/** @brief Write s as a quoted JSON string to fp, with the necessary escapes */
static inline void json_write_string(FILE *fp, const char *s)
{
	const unsigned char *p;

	if (s == NULL) {
		s = "";
	}

	fputc('"', fp);

	for (p = (const unsigned char *)s; *p != '\0'; p++) {
		switch (*p) {
		case '"':
			fputs("\\\"", fp);
			break;
		case '\\':
			fputs("\\\\", fp);
			break;
		case '\b':
			fputs("\\b", fp);
			break;
		case '\f':
			fputs("\\f", fp);
			break;
		case '\n':
			fputs("\\n", fp);
			break;
		case '\r':
			fputs("\\r", fp);
			break;
		case '\t':
			fputs("\\t", fp);
			break;
		default:
			if (*p < 0x20) {
				fprintf(fp, "\\u%04x", *p);
			} else {
				fputc((int)*p, fp);
			}
			break;
		}
	}

	fputc('"', fp);
}

/** @brief Escape s into out (no surrounding quotes). Returns 0, or -1 if out is too small */
static inline int json_escape(const char *s, char *out, size_t out_size)
{
	const unsigned char *p;
	size_t used = 0;
	char extra[8];
	const char *add;
	size_t add_len;
	size_t i;

	if (out == NULL || out_size == 0) {
		return -1;
	}

	if (s == NULL) {
		s = "";
	}

	out[0] = '\0';

	for (p = (const unsigned char *)s; *p != '\0'; p++) {
		switch (*p) {
		case '"':
			add = "\\\"";
			break;
		case '\\':
			add = "\\\\";
			break;
		case '\b':
			add = "\\b";
			break;
		case '\f':
			add = "\\f";
			break;
		case '\n':
			add = "\\n";
			break;
		case '\r':
			add = "\\r";
			break;
		case '\t':
			add = "\\t";
			break;
		default:
			if (*p < 0x20) {
				snprintf(extra, sizeof(extra), "\\u%04x", *p);
				add = extra;
			} else {
				extra[0] = (char)*p;
				extra[1] = '\0';
				add = extra;
			}
			break;
		}

		add_len = strlen(add);

		if (used + add_len + 1 > out_size) {
			out[used] = '\0';
			return -1;
		}

		for (i = 0; i < add_len; i++) {
			out[used + i] = add[i];
		}

		used += add_len;
	}

	out[used] = '\0';
	return 0;
}

#endif /* _JSON_FMT_H_ */
