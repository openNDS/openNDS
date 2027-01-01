/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file autorun.c
    @brief auto_run test-mode flag on the tmpfs
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>

#include "lib/autorun.h"
#include "lib/log.h"

#define AUTO_RUN_TEST_DIR "opennds"
#define AUTO_RUN_TEST_FILE "auto_run_test"

int auto_run_test_flag_path_at(const char *tmpfs, char *out, size_t out_size)
{
	int n;

	if (tmpfs == NULL || tmpfs[0] == '\0' || out == NULL || out_size == 0) {
		return -1;
	}

	n = snprintf(out, out_size, "%s/%s/%s", tmpfs, AUTO_RUN_TEST_DIR, AUTO_RUN_TEST_FILE);

	if (n < 0 || (size_t)n >= out_size) {
		return -1;
	}

	return 0;
}

int auto_run_test_flag_path(char *out, size_t out_size)
{
	char tmpfs[128];

	if (log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs)) != 0) {
		return -1;
	}

	return auto_run_test_flag_path_at(tmpfs, out, out_size);
}

int auto_run_test_flag_present(void)
{
	char path[256];

	if (auto_run_test_flag_path(path, sizeof(path)) != 0) {
		return 0;
	}

	if (access(path, F_OK) == 0) {
		return 1;
	}

	return 0;
}

int auto_run_test_flag_create(void)
{
	char tmpfs[128];
	char dir[256];
	char path[256];
	FILE *fp;
	int n;

	if (log_tmpfs_mountpoint("/proc/mounts", tmpfs, sizeof(tmpfs)) != 0) {
		return -1;
	}

	n = snprintf(dir, sizeof(dir), "%s/%s", tmpfs, AUTO_RUN_TEST_DIR);

	if (n < 0 || (size_t)n >= sizeof(dir)) {
		return -1;
	}

	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		return -1;
	}

	if (auto_run_test_flag_path_at(tmpfs, path, sizeof(path)) != 0) {
		return -1;
	}

	fp = fopen(path, "w");

	if (fp == NULL) {
		return -1;
	}

	if (fclose(fp) != 0) {
		unlink(path);
		return -1;
	}

	return 0;
}

void auto_run_test_flag_remove(void)
{
	char path[256];

	if (auto_run_test_flag_path(path, sizeof(path)) != 0) {
		return;
	}

	unlink(path);
}

int auto_run_answer_is_yes(const char *answer)
{
	char buf[16];
	size_t len;

	if (answer == NULL) {
		return 0;
	}

	len = strlen(answer);

	if (len >= sizeof(buf)) {
		return 0;
	}

	memcpy(buf, answer, len + 1);

	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
		buf[len - 1] = '\0';
		len--;
	}

	if (strcmp(buf, "yes") == 0) {
		return 1;
	}

	return 0;
}
