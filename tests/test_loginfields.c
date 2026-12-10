/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_loginfields.c
    @brief Host tests for src/lib/loginfields.c
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "lib/loginfields.h"

static int warnings;
static char last_warning[800];

static void warn_cb(const char *text)
{
	warnings++;
	snprintf(last_warning, sizeof(last_warning), "%s", text);
}

static void test_default(void)
{
	struct loginfields f;

	loginfields_default(&f);
	check(f.count == 2, "default: two fields");
	check(strcmp(f.field[0].name, "username") == 0 && f.field[0].required && f.field[0].max_len == 64, "default: username, required, 64");
	check(strcmp(f.field[1].name, "email") == 0 && f.field[1].type == LOGINFIELD_EMAIL && f.field[1].max_len == 128, "default: email, 128");
	check(strcmp(f.field[0].label, "login.username") == 0 && strcmp(f.field[1].label, "login.email") == 0, "default: labels are the language keys");
}

static void test_parse_line(void)
{
	struct loginfield f;
	char err[160];

	check(loginfields_parse_line("room|text|optional|Room number|16", &f, err, sizeof(err)) == 0, "line: all five parts");
	check(strcmp(f.name, "room") == 0 && f.type == LOGINFIELD_TEXT && !f.required && strcmp(f.label, "Room number") == 0 && f.max_len == 16, "line: parts kept");

	check(loginfields_parse_line("  phone | TEL | Required |login.phone", &f, err, sizeof(err)) == 0, "line: spaces and case are fine");
	check(strcmp(f.name, "phone") == 0 && f.type == LOGINFIELD_TEL && f.required && f.max_len == 64, "line: default length is 64");

	check(loginfields_parse_line("age|number|optional", &f, err, sizeof(err)) == 0 && strcmp(f.label, "age") == 0, "line: label defaults to the name");
	check(loginfields_parse_line("age|number|optional||", &f, err, sizeof(err)) == 0 && f.max_len == 64, "line: empty label and length use the defaults");
	check(loginfields_parse_line("news|checkbox|optional|Send me news", &f, err, sizeof(err)) == 0 && f.type == LOGINFIELD_CHECKBOX, "line: checkbox");

	check(loginfields_parse_line("room|text", &f, err, sizeof(err)) != 0, "line: too few parts");
	check(loginfields_parse_line("Room|text|optional", &f, err, sizeof(err)) != 0, "line: upper case name refused");
	check(loginfields_parse_line("1room|text|optional", &f, err, sizeof(err)) != 0, "line: name starting with a digit refused");
	check(loginfields_parse_line("ro-om|text|optional", &f, err, sizeof(err)) != 0, "line: name with - refused");
	check(loginfields_parse_line("abcdefghijklmnopqrstuvwxyzabcdefg|text|optional", &f, err, sizeof(err)) != 0, "line: name of 33 characters refused");
	check(loginfields_parse_line("abcdefghijklmnopqrstuvwxyzabcdef|text|optional", &f, err, sizeof(err)) == 0, "line: name of 32 characters accepted");
	check(loginfields_parse_line("fas|text|optional", &f, err, sizeof(err)) != 0, "line: reserved name fas refused");
	check(loginfields_parse_line("terms|checkbox|optional", &f, err, sizeof(err)) != 0, "line: reserved name terms refused");
	check(loginfields_parse_line("room|date|optional", &f, err, sizeof(err)) != 0, "line: unknown type refused");
	check(loginfields_parse_line("room|text|maybe", &f, err, sizeof(err)) != 0, "line: bad required refused");
	check(loginfields_parse_line("room|text|optional|x|0", &f, err, sizeof(err)) != 0, "line: length 0 refused");
	check(loginfields_parse_line("room|text|optional|x|129", &f, err, sizeof(err)) != 0, "line: length 129 refused");
	check(loginfields_parse_line("room|text|optional|x|12a", &f, err, sizeof(err)) != 0, "line: length with a letter refused");
	check(loginfields_parse_line("room|text|optional|x|128", &f, err, sizeof(err)) == 0 && f.max_len == 128, "line: length 128 accepted");
	check(loginfields_parse_line("room|text|optional|x|5|extra", &f, err, sizeof(err)) != 0, "line: six parts refused");
}

static void test_parse_list(void)
{
	struct loginfields f;
	char list[2048];
	int i;

	warnings = 0;
	check(loginfields_parse_list("username|text|required|login.username|64\nemail|email|required|login.email|128\n", &f, warn_cb) == 2 && warnings == 0, "list: two good lines");
	check(loginfields_parse_list("# a comment\n\nroom|text|optional\n", &f, warn_cb) == 1 && warnings == 0, "list: comments and empty lines are ignored");
	check(loginfields_parse_list(NULL, &f, warn_cb) == 0 && f.count == 0, "list: NULL gives no fields");

	warnings = 0;
	check(loginfields_parse_list("room|text|optional\nbad|nothing|optional\nroom|tel|optional\nage|number|optional", &f, warn_cb) == 2, "list: bad and duplicate lines are left out");
	check(warnings == 2 && strstr(last_warning, "already used") != NULL, "list: each one gives a warning");
	check(strcmp(f.field[0].name, "room") == 0 && f.field[0].type == LOGINFIELD_TEXT && strcmp(f.field[1].name, "age") == 0, "list: the first of a duplicate and the order are kept");

	list[0] = '\0';

	for (i = 0; i < 10; i++) {
		char one[40];

		snprintf(one, sizeof(one), "f%d|text|optional\n", i);
		strcat(list, one);
	}

	warnings = 0;
	check(loginfields_parse_list(list, &f, warn_cb) == LOGINFIELDS_MAX && warnings == 2, "list: 8 fields at most, the rest warned about");
	check(strcmp(f.field[7].name, "f7") == 0, "list: the first 8 are kept");
	check(loginfields_parse_list("room|text|optional", &f, NULL) == 1, "list: no warn callback is fine");
	check(loginfields_parse_list("nonsense", &f, NULL) == 0, "list: nothing good gives 0");
}

static void test_values(void)
{
	struct loginfield t;
	char longer[200];

	loginfields_parse_line("a|text|required|x|5", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "abcde"), "value: text at the length");
	check(!loginfields_value_ok(&t, "abcdef"), "value: text over the length");
	check(!loginfields_value_ok(&t, ""), "value: required, empty");
	check(!loginfields_value_ok(&t, NULL), "value: required, not sent");
	check(!loginfields_value_ok(&t, "ab\ncd"), "value: control character");

	loginfields_parse_line("a|text|optional", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "") && loginfields_value_ok(&t, NULL), "value: optional, empty");

	loginfields_parse_line("a|email|required", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "ann@example.com"), "value: email with @");
	check(!loginfields_value_ok(&t, "ann.example.com"), "value: email without @");

	loginfields_parse_line("a|email|optional", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, ""), "value: optional email, empty");
	check(!loginfields_value_ok(&t, "nope"), "value: optional email, filled and wrong");

	loginfields_parse_line("a|number|required", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "0123456"), "value: number digits");
	check(!loginfields_value_ok(&t, "12.5") && !loginfields_value_ok(&t, "-3") && !loginfields_value_ok(&t, "1e5"), "value: number refuses . - e");

	loginfields_parse_line("a|tel|required", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "+44 (0)20-7946 0958"), "value: tel characters");
	check(!loginfields_value_ok(&t, "0207abc"), "value: tel letters refused");

	loginfields_parse_line("a|checkbox|required", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, "yes"), "value: required checkbox ticked");
	check(!loginfields_value_ok(&t, NULL) && !loginfields_value_ok(&t, ""), "value: required checkbox not ticked");
	check(!loginfields_value_ok(&t, "on"), "value: checkbox with another value refused");

	loginfields_parse_line("a|checkbox|optional", &t, longer, sizeof(longer));
	check(loginfields_value_ok(&t, NULL) && loginfields_value_ok(&t, "yes"), "value: optional checkbox either way");
}

static void test_total(void)
{
	struct loginfields f;
	char list[512];
	char big[130];
	const char *values[LOGINFIELDS_MAX];
	int i;

	memset(big, 'a', 128);
	big[128] = '\0';
	list[0] = '\0';

	for (i = 0; i < 5; i++) {
		char one[48];

		snprintf(one, sizeof(one), "f%d|text|optional|x|128\n", i);
		strcat(list, one);
	}

	loginfields_parse_list(list, &f, NULL);

	for (i = 0; i < 5; i++) {
		values[i] = big;
	}

	check(f.count == 5 && !loginfields_values_ok(&f, values), "total: 5 x 128 is over 512 bytes");
	values[4] = "";
	check(loginfields_values_ok(&f, values), "total: 4 x 128 is exactly 512 bytes");
}

static void test_custom(void)
{
	struct loginfields d;
	struct loginfields f;
	const char *values[LOGINFIELDS_MAX];
	char out[LOGINFIELDS_CUSTOM_MAX + 1];
	char small[10];

	loginfields_default(&d);
	values[0] = "Ann Lee";
	values[1] = "ann@example.com";
	check(loginfields_custom(&d, values, 1, out, sizeof(out)) == 0 && strcmp(out, "username=Ann Lee emailaddress=ann@example.com") == 0, "custom: legacy is the values as typed");
	check(loginfields_custom(&d, values, 0, out, sizeof(out)) == 0 && strcmp(out, "username=Ann%20Lee emailaddress=ann@example.com") == 0, "custom: encoded, @ unchanged");

	loginfields_parse_list("username|text|required\nroom|text|optional\nnews|checkbox|optional\nemail|email|optional", &f, NULL);
	values[0] = "a=b&c%d";
	values[1] = NULL;
	values[2] = "yes";
	values[3] = "";
	check(loginfields_custom(&f, values, 0, out, sizeof(out)) == 0 && strcmp(out, "username=a%3Db%26c%25d room= news=yes emailaddress=") == 0, "custom: encoding, empty, checkbox, field order");
	values[2] = NULL;
	check(loginfields_custom(&f, values, 0, out, sizeof(out)) == 0 && strstr(out, "news=no") != NULL, "custom: unticked checkbox is no");
	check(loginfields_custom(&f, values, 0, small, sizeof(small)) == -1, "custom: too long for the buffer");
	check(loginfields_custom(&f, values, 0, small, 0) == -1, "custom: no buffer");
}

static void test_log(void)
{
	struct loginfields d;
	struct loginfields f;
	const char *values[LOGINFIELDS_MAX];
	char out[400];
	char small[8];

	loginfields_default(&d);
	values[0] = "Ann";
	values[1] = "ann@example.com";
	check(loginfields_log(&d, values, out, sizeof(out)) == 0 && strcmp(out, "user=Ann, email=ann@example.com") == 0, "log: default is the line login option 2 always wrote");

	loginfields_parse_list("username|text|required\nroom|text|optional\nnews|checkbox|optional", &f, NULL);
	values[1] = "12";
	values[2] = "yes";
	check(loginfields_log(&f, values, out, sizeof(out)) == 0 && strcmp(out, "user=Ann, room=12, news=yes") == 0, "log: other fields as name=value");
	values[2] = NULL;
	check(loginfields_log(&f, values, out, sizeof(out)) == 0 && strstr(out, "news=no") != NULL, "log: unticked checkbox is no");
	check(loginfields_log(&f, values, small, sizeof(small)) == -1, "log: too long for the buffer");
}

int main(void)
{
	test_default();
	test_parse_line();
	test_parse_list();
	test_values();
	test_total();
	test_custom();
	test_log();
	return finish("loginfields");
}
