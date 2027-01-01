/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file codec.c
    @brief URL and HTML entity encoding, base64 and string padding
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    The legacy functions copy the script's method: each sed or awk
    substitution is applied to the whole string in turn, in the same order.
    That keeps the script's quirks, for example htmlentityencode turns "
    into &quot&#59; because the ; of &quot; is encoded by the next step.
    The script runs each step on "$(echo "$buffer" | sed ...)", which drops
    trailing newlines, so trailing newlines are dropped here too.
*/

#include <stdlib.h>
#include <string.h>

#include "codec.h"

struct replacement {
	const char *from;
	const char *to;
};

static const struct replacement legacy_urlencode[] = {
	{"%", "%25"},
	/* sed \s: space, tab, carriage return, form feed and vertical tab. Newlines separate sed lines. */
	{" ", "%20"},
	{"\t", "%20"},
	{"\r", "%20"},
	{"\f", "%20"},
	{"\v", "%20"},
	{"\"", "%22"},
	{">", "%3E"},
	{"<", "%3C"},
	{"'", "%27"},
	{"`", "%60"},
	{"$", "%24"},
	{NULL, NULL}
};

static const struct replacement legacy_urldecode[] = {
	{"%22", "\""},
	{"%3E", ">"},
	{"%3C", "<"},
	{"%27", "'"},
	{"%60", "`"},
	{"%25", "%"},
	{"%24", "$"},
	{"%20", " "},
	{NULL, NULL}
};

static const struct replacement legacy_htmlentityencode[] = {
	{"\"", "&quot;"},
	{";", "&#59;"},
	{">", "&gt;"},
	{"<", "&lt;"},
	{"%", "&#37;"},
	{"'", "&#39;"},
	{"`", "&#96;"},
	{"?", "&#63;"},
	{"$", "&#36;"},
	{"/", "&#47;"},
	{"\\", "&#92;"},
	{NULL, NULL}
};

static const struct replacement legacy_htmlentitydecode[] = {
	{"&quot;", "\""},
	{"&#59;", ";"},
	{"&gt;", ">"},
	{"&lt;", "<"},
	{"&#37;", "%"},
	{"&#39;", "'"},
	{"&#96;", "`"},
	{"&#63;", "?"},
	{"&#36;", "$"},
	{"&#47;", "/"},
	{"&#92;", "\\"},
	{NULL, NULL}
};

/* Copy src to out without its trailing newlines */
static int copy_without_trailing_newlines(const char *src, char *out, size_t out_size)
{
	size_t len = strlen(src);

	while (len > 0 && src[len - 1] == '\n') {
		len--;
	}

	if (len + 1 > out_size) {
		return -1;
	}

	memcpy(out, src, len);
	out[len] = '\0';

	return 0;
}

/* Replace every from with to in buf, left to right, like sed s/from/to/g */
static int replace_all(char *buf, size_t buf_size, const char *from, const char *to)
{
	size_t from_len = strlen(from);
	size_t to_len = strlen(to);
	size_t len = strlen(buf);
	size_t in = 0;
	size_t used = 0;
	char *tmp;

	tmp = malloc(buf_size);

	if (tmp == NULL) {
		return -1;
	}

	while (in < len) {
		if (strncmp(buf + in, from, from_len) == 0) {
			if (used + to_len + 1 > buf_size) {
				free(tmp);
				return -1;
			}

			memcpy(tmp + used, to, to_len);
			used += to_len;
			in += from_len;
		} else {
			if (used + 2 > buf_size) {
				free(tmp);
				return -1;
			}

			tmp[used] = buf[in];
			used++;
			in++;
		}
	}

	tmp[used] = '\0';
	memcpy(buf, tmp, used + 1);
	free(tmp);

	return 0;
}

static int apply_replacements(const struct replacement *list, const char *src, char *out, size_t out_size)
{
	int i;

	if (out_size == 0) {
		return -1;
	}

	if (copy_without_trailing_newlines(src, out, out_size) != 0) {
		out[0] = '\0';
		return -1;
	}

	for (i = 0; list[i].from != NULL; i++) {
		if (replace_all(out, out_size, list[i].from, list[i].to) != 0) {
			out[0] = '\0';
			return -1;
		}
	}

	return 0;
}

int codec_legacy_urlencode(const char *src, char *out, size_t out_size)
{
	return apply_replacements(legacy_urlencode, src, out, out_size);
}

int codec_legacy_urldecode(const char *src, char *out, size_t out_size)
{
	return apply_replacements(legacy_urldecode, src, out, out_size);
}

int codec_legacy_htmlentityencode(const char *src, char *out, size_t out_size)
{
	return apply_replacements(legacy_htmlentityencode, src, out, out_size);
}

int codec_legacy_htmlentitydecode(const char *src, char *out, size_t out_size)
{
	return apply_replacements(legacy_htmlentitydecode, src, out, out_size);
}

static int is_unreserved(unsigned char c)
{
	if (c >= 'A' && c <= 'Z') {
		return 1;
	}

	if (c >= 'a' && c <= 'z') {
		return 1;
	}

	if (c >= '0' && c <= '9') {
		return 1;
	}

	if (c == '-' || c == '.' || c == '_' || c == '~') {
		return 1;
	}

	return 0;
}

int codec_url_encode(const char *src, char *out, size_t out_size)
{
	const char digits[] = "0123456789ABCDEF";
	const unsigned char *p = (const unsigned char *)src;
	size_t used = 0;

	if (out_size == 0) {
		return -1;
	}

	while (*p != '\0') {
		if (is_unreserved(*p)) {
			if (used + 2 > out_size) {
				out[0] = '\0';
				return -1;
			}

			out[used] = (char)*p;
			used++;
		} else {
			if (used + 4 > out_size) {
				out[0] = '\0';
				return -1;
			}

			out[used] = '%';
			out[used + 1] = digits[*p >> 4];
			out[used + 2] = digits[*p & 0x0f];
			used += 3;
		}

		p++;
	}

	out[used] = '\0';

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

int codec_url_decode(const char *src, char *out, size_t out_size)
{
	size_t len = strlen(src);
	size_t used = 0;
	size_t i = 0;
	int high;
	int low;

	if (out_size == 0) {
		return -1;
	}

	while (i < len) {
		if (used + 2 > out_size) {
			out[0] = '\0';
			return -1;
		}

		high = -1;
		low = -1;

		if (src[i] == '%' && i + 2 < len) {
			high = hex_digit(src[i + 1]);
			low = hex_digit(src[i + 2]);
		}

		if (high >= 0 && low >= 0) {
			out[used] = (char)((high << 4) | low);
			i += 3;
		} else {
			out[used] = src[i];
			i++;
		}

		used++;
	}

	out[used] = '\0';

	return 0;
}

int codec_b64encode(const unsigned char *src, size_t len, char *out, size_t out_size)
{
	const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t needed = ((len + 2) / 3) * 4 + 1;
	size_t used = 0;
	size_t i;
	unsigned int v;

	if (needed > out_size) {
		if (out_size > 0) {
			out[0] = '\0';
		}

		return -1;
	}

	for (i = 0; i < len; i += 3) {
		v = (unsigned int)src[i] << 16;

		if (i + 1 < len) {
			v = v | ((unsigned int)src[i + 1] << 8);
		}

		if (i + 2 < len) {
			v = v | (unsigned int)src[i + 2];
		}

		out[used] = alphabet[(v >> 18) & 0x3f];
		out[used + 1] = alphabet[(v >> 12) & 0x3f];

		if (i + 1 < len) {
			out[used + 2] = alphabet[(v >> 6) & 0x3f];
		} else {
			out[used + 2] = '=';
		}

		if (i + 2 < len) {
			out[used + 3] = alphabet[v & 0x3f];
		} else {
			out[used + 3] = '=';
		}

		used += 4;
	}

	out[used] = '\0';

	return 0;
}

/* The value of one base64 character, -2 for padding, -1 for anything else */
static int b64_value(unsigned char c)
{
	if (c >= 'A' && c <= 'Z') {
		return c - 'A';
	}

	if (c >= 'a' && c <= 'z') {
		return c - 'a' + 26;
	}

	if (c >= '0' && c <= '9') {
		return c - '0' + 52;
	}

	if (c == '+') {
		return 62;
	}

	if (c == '/') {
		return 63;
	}

	if (c == '=') {
		return -2;
	}

	return -1;
}

int codec_b64decode(const char *src, unsigned char *out, size_t out_size, size_t *out_len)
{
	const unsigned char *p = (const unsigned char *)src;
	unsigned int bits = 0;
	int count = 0;
	int pad = 0;
	size_t used = 0;
	int v;

	if (out_len != NULL) {
		*out_len = 0;
	}

	if (out_size == 0) {
		return -1;
	}

	while (*p != '\0') {
		v = b64_value(*p);
		p++;

		if (v == -1) {
			continue;
		}

		if (v == -2) {
			pad++;
			v = 0;
		}

		bits = (bits << 6) | (unsigned int)v;
		count++;

		if (count < 4) {
			continue;
		}

		/* A full group of four characters gives three bytes, less one for each = */
		if (used + (size_t)(3 - pad) + 1 > out_size) {
			out[used] = '\0';
			return -1;
		}

		out[used] = (unsigned char)(bits >> 16);
		used++;

		if (pad < 2) {
			out[used] = (unsigned char)(bits >> 8);
			used++;
		}

		if (pad < 1) {
			out[used] = (unsigned char)bits;
			used++;
		}

		bits = 0;
		count = 0;
		pad = 0;
	}

	out[used] = '\0';

	if (out_len != NULL) {
		*out_len = used;
	}

	return 0;
}

int codec_pad_string(const char *hand, const char *pad, const char *str, char *out, size_t out_size)
{
	size_t pad_len = strlen(pad);
	size_t str_len = strlen(str);
	size_t fill = 0;

	if (strcmp(hand, "left") != 0 && strcmp(hand, "right") != 0) {
		return -1;
	}

	if (str_len < pad_len) {
		fill = pad_len - str_len;
	}

	if (str_len + fill + 1 > out_size) {
		if (out_size > 0) {
			out[0] = '\0';
		}

		return -1;
	}

	/* The script uses ${p:${#m}}: the part of pad after the first strlen(str) characters */
	if (strcmp(hand, "left") == 0) {
		memcpy(out, pad + str_len, fill);
		memcpy(out + fill, str, str_len);
	} else {
		memcpy(out, str, str_len);
		memcpy(out + str_len, pad + str_len, fill);
	}

	out[str_len + fill] = '\0';

	return 0;
}

int codec_pair_ok(const char *str, const char *sep)
{
	const char *at;
	const char *value;
	size_t sep_len;

	if (str == NULL || sep == NULL) {
		return 0;
	}

	sep_len = strlen(sep);

	if (sep_len == 0) {
		return 0;
	}

	at = strstr(str, sep);

	if (at == NULL || at == str) {
		return 0;
	}

	value = at + sep_len;

	if (*value == '\0') {
		return 0;
	}

	if (strncmp(value, sep, sep_len) == 0) {
		return 0;
	}

	return 1;
}
