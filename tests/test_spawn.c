/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_spawn.c
    @brief Host tests for src/lib/spawn.c (make test)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>

#include "lib/spawn.h"

static int failures;

static void check(int ok, const char *what)
{
	if (ok) {
		printf("ok   %s\n", what);
	} else {
		printf("FAIL %s\n", what);
		failures++;
	}
}

int main(void)
{
	char out[64];
	char small[8];
	size_t len;
	int rc;

	char *echo_argv[] = {"echo", "hello; $(id) `id` 'q'", NULL};
	char *true_argv[] = {"true", NULL};
	char *false_argv[] = {"false", NULL};
	char *missing_argv[] = {"/nonexistent/opennds-test", NULL};
	char *sleep_argv[] = {"sleep", "5", NULL};
	char *cat_argv[] = {"cat", NULL};
	char *seq_argv[] = {"seq", "1", "100000", NULL};
	char *kill_argv[] = {"sh", "-c", "kill -TERM $$", NULL};

	rc = spawn_capture(echo_argv, out, sizeof(out), &len, 2000);
	check(rc == 0, "echo exits 0");
	check(strcmp(out, "hello; $(id) `id` 'q'\n") == 0, "argument reaches the program unchanged");
	check(len == strlen(out), "out_len matches");

	rc = spawn_run(true_argv, SPAWN_NO_TIMEOUT);
	check(rc == 0, "true exits 0");

	rc = spawn_run(false_argv, 2000);
	check(rc == 1, "false exits 1");

	rc = spawn_run(missing_argv, 2000);
	check(rc == SPAWN_ERR_START, "missing program is SPAWN_ERR_START");

	rc = spawn_run(sleep_argv, 200);
	check(rc == SPAWN_ERR_TIMEOUT, "sleep 5 with 200 ms timeout is killed");

	rc = spawn_capture(sleep_argv, out, sizeof(out), NULL, 200);
	check(rc == SPAWN_ERR_TIMEOUT, "capture of sleep 5 with 200 ms timeout is killed");

	rc = spawn_pipe(cat_argv, "line one\nline two\n", out, sizeof(out), &len, 2000);
	check(rc == 0, "cat exits 0");
	check(strcmp(out, "line one\nline two\n") == 0, "stdin reaches the program");

	rc = spawn_capture(seq_argv, small, sizeof(small), &len, 5000);
	check(rc == 0, "large output does not block the program");
	check(len == sizeof(small) - 1, "large output is truncated to the buffer");
	check(strcmp(small, "1\n2\n3\n4") == 0, "truncated output is NUL terminated");

	rc = spawn_run(kill_argv, 2000);
	check(rc == SPAWN_ERR_SIGNAL, "program ended by a signal is SPAWN_ERR_SIGNAL");

	{
		char *env_argv[] = {"/bin/sh", "-c", "printf '%s|%s' \"$ONE\" \"$HOME\"", NULL};
		char *envp[] = {"ONE=$(not run)", NULL};

		rc = spawn_capture_env(env_argv, envp, out, sizeof(out), &len, 2000);
		check(rc == 0 && strcmp(out, "$(not run)|") == 0, "spawn_capture_env gives exactly the environment passed");
	}

	if (failures > 0) {
		printf("%d test(s) failed\n", failures);
		return 1;
	}

	printf("all spawn tests passed\n");
	return 0;
}
