/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_json_fmt.c
    @brief Host tests for JSON string escaping used by opennds status and clients
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json_fmt.h"
#include "test_common.h"

static void test_escape(void)
{
	char out[128];
	int rc;

	rc = json_escape("hello", out, sizeof(out));
	check(rc == 0 && strcmp(out, "hello") == 0, "plain text is unchanged");

	rc = json_escape("", out, sizeof(out));
	check(rc == 0 && strcmp(out, "") == 0, "an empty string stays empty");

	rc = json_escape(NULL, out, sizeof(out));
	check(rc == 0 && strcmp(out, "") == 0, "NULL is treated as empty");

	rc = json_escape("say \"hi\"", out, sizeof(out));
	check(rc == 0 && strcmp(out, "say \\\"hi\\\"") == 0, "quotes are escaped");

	rc = json_escape("a\\b", out, sizeof(out));
	check(rc == 0 && strcmp(out, "a\\\\b") == 0, "backslashes are escaped");

	rc = json_escape("a\nb\tc", out, sizeof(out));
	check(rc == 0 && strcmp(out, "a\\nb\\tc") == 0, "newline and tab are escaped");

	rc = json_escape("\x01", out, sizeof(out));
	check(rc == 0 && strcmp(out, "\\u0001") == 0, "other control characters use \\u");

	rc = json_escape("Café", out, sizeof(out));
	check(rc == 0 && strcmp(out, "Café") == 0, "UTF-8 is passed through");

	rc = json_escape("hello", out, 0);
	check(rc == -1, "a zero-size buffer is refused");

	rc = json_escape("hello", out, 3);
	check(rc == -1, "a buffer that is too small is refused");
}

static void test_write_string(void)
{
	FILE *fp;
	char buf[256];
	size_t n;

	fp = tmpfile();
	check(fp != NULL, "a temporary file can be created");

	json_write_string(fp, "say \"hi\"\n");
	fflush(fp);
	rewind(fp);
	n = fread(buf, 1, sizeof(buf) - 1, fp);
	buf[n] = '\0';
	fclose(fp);

	check(strcmp(buf, "\"say \\\"hi\\\"\\n\"") == 0, "json_write_string quotes and escapes the value");
}

int main(void)
{
	test_escape();
	test_write_string();
	return finish("json_fmt");
}
