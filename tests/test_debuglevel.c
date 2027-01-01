/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_debuglevel.c
    @brief Host tests for debuglevel argument parsing and CLI messages
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include "debug.h"
#include "test_common.h"

static void test_parse(void)
{
	int level;

	level = 99;
	check(debuglevel_parse("0", &level) == 0 && level == 0, "0 is accepted");
	check(debuglevel_parse("1", &level) == 0 && level == 1, "1 is accepted");
	check(debuglevel_parse("2", &level) == 0 && level == 2, "2 is accepted");
	check(debuglevel_parse("3", &level) == 0 && level == 3, "3 is accepted");

	check(debuglevel_parse(NULL, &level) == 1, "a missing argument is refused");
	check(debuglevel_parse("", &level) == 1, "an empty argument is refused");
	check(debuglevel_parse("4", &level) == 1, "4 is outside 0 to 3");
	check(debuglevel_parse("-1", &level) == 1, "-1 is outside 0 to 3");
	check(debuglevel_parse("10", &level) == 1, "10 is outside 0 to 3");
	check(debuglevel_parse("abc", &level) == 1, "a non-numeric value is refused");
	check(debuglevel_parse("2x", &level) == 1, "a number with trailing text is refused");
	check(debuglevel_parse("03", &level) == 1, "a leading zero is refused");
	check(debuglevel_parse(" 1", &level) == 1, "leading space is refused");
}

static void test_format(void)
{
	char out[128];
	int rc;

	rc = debuglevel_format_reply("1", "", out, sizeof(out));
	check(rc == 0 && strcmp(out, "Debug level is 1.\n") == 0, "no argument: show the current level");

	rc = debuglevel_format_reply("0", "", out, sizeof(out));
	check(rc == 0 && strcmp(out, "Debug level is 0.\n") == 0, "no argument: level 0");

	rc = debuglevel_format_reply("Yes", "2", out, sizeof(out));
	check(rc == 0 && strcmp(out, "Debug level set to 2.\n") == 0, "a valid set is confirmed");

	rc = debuglevel_format_reply("No", "9", out, sizeof(out));
	check(rc == 1 && strcmp(out, "Debug level must be 0 to 3.\n") == 0, "a value outside 0 to 3 is refused");

	rc = debuglevel_format_reply("No", "abc", out, sizeof(out));
	check(rc == 1 && strcmp(out, "Debug level must be 0 to 3.\n") == 0, "a non-numeric value is refused with the same message");

	rc = debuglevel_format_reply("No", "", out, sizeof(out));
	check(rc == 1 && strstr(out, "to .") == NULL, "the refusal does not leave a blank value");

	rc = debuglevel_format_reply("xyz", "2", out, sizeof(out));
	check(rc == -1, "an unexpected reply is abnormal");
}

int main(void)
{
	test_parse();
	test_format();
	return finish("debuglevel");
}
