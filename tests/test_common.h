/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_common.h
    @brief Small helpers shared by the host tests
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>
*/

#ifndef _TEST_COMMON_H_
#define _TEST_COMMON_H_

#include <stdio.h>
#include <string.h>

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

static int hex_value(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}

	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}

	return -1;
}

/* Decode lowercase hex into out. Returns the number of bytes, or -1. */
__attribute__((unused)) static int unhex(const char *hex, unsigned char *out, size_t out_size)
{
	size_t len = strlen(hex);
	size_t i;

	if (len % 2 != 0 || len / 2 > out_size) {
		return -1;
	}

	for (i = 0; i < len / 2; i++) {
		out[i] = (unsigned char)((hex_value(hex[2 * i]) << 4) | hex_value(hex[2 * i + 1]));
	}

	return (int)(len / 2);
}

static int finish(const char *name)
{
	if (failures > 0) {
		printf("%d %s test(s) failed\n", failures, name);
		return 1;
	}

	printf("all %s tests passed\n", name);
	return 0;
}

#endif /* _TEST_COMMON_H_ */
