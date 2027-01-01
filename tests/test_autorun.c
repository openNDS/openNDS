/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_autorun.c
    @brief Tests for the auto_run test-mode flag helpers
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>

#include "test_common.h"
#include "lib/autorun.h"

int main(void)
{
	char dir[] = "/tmp/opennds-autorun-XXXXXX";
	char path[256];
	char too_small[8];
	FILE *fp;
	int seen;

	check(auto_run_answer_is_yes("yes") == 1, "yes is accepted");
	check(auto_run_answer_is_yes("yes\n") == 1, "yes with a newline is accepted");
	check(auto_run_answer_is_yes("yes\r\n") == 1, "yes with CR LF is accepted");
	check(auto_run_answer_is_yes("Yes") == 0, "Yes is not accepted");
	check(auto_run_answer_is_yes("y") == 0, "y is not accepted");
	check(auto_run_answer_is_yes(" yes") == 0, "a leading space is not accepted");
	check(auto_run_answer_is_yes("") == 0, "an empty answer is not accepted");
	check(auto_run_answer_is_yes(NULL) == 0, "a null answer is not accepted");

	if (mkdtemp(dir) == NULL) {
		printf("FAIL mkdtemp: %s\n", strerror(errno));
		return 1;
	}

	check(auto_run_test_flag_path_at(dir, path, sizeof(path)) == 0, "build the flag path");
	check(strstr(path, dir) == path, "the path starts with the tmpfs");
	check(strcmp(path + strlen(dir), "/opennds/auto_run_test") == 0, "the path is <tmpfs>/opennds/auto_run_test");
	check(auto_run_test_flag_path_at(dir, too_small, sizeof(too_small)) == -1, "a short buffer is refused");
	check(auto_run_test_flag_path_at("", path, sizeof(path)) == -1, "an empty tmpfs is refused");
	check(auto_run_test_flag_path_at(NULL, path, sizeof(path)) == -1, "a null tmpfs is refused");

	if (mkdir(path, 0755) == 0) {
		/* path is the file; make the parent */
		rmdir(path);
	}

	{
		char parent[256];
		int n = snprintf(parent, sizeof(parent), "%s/opennds", dir);

		check(n > 0 && (size_t)n < sizeof(parent), "parent path fits");
		check(mkdir(parent, 0755) == 0, "create the opennds directory on the tmpfs");
	}

	seen = access(path, F_OK) == 0;
	check(seen == 0, "the flag is not there yet");

	fp = fopen(path, "w");
	check(fp != NULL, "create the flag as the helper would");

	if (fp != NULL) {
		check(fclose(fp) == 0, "close the flag");
	}

	check(access(path, F_OK) == 0, "the flag is present");
	check(unlink(path) == 0, "remove the flag");
	check(access(path, F_OK) != 0, "the flag is gone");

	{
		char parent[256];

		snprintf(parent, sizeof(parent), "%s/opennds", dir);
		rmdir(parent);
		rmdir(dir);
	}

	return failures;
}
