/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file test_cfg.c
    @brief Tests for src/lib/cfg.c, which needs libuci (tests/run-sdk-tests.sh, or make test TEST_UCI=1)
    @author Copyright (C) 2026 BlueWave Projects and Services <opennds@blue-wave.net>

    Also checks that a key written by faskey_store into the shipped
    default config is read back through libuci.
*/

#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lib/cfg.h"
#include "lib/crypto.h"
#include "lib/faskey.h"
#include "test_common.h"

#ifndef DEFAULT_CONFIG
#define DEFAULT_CONFIG "linux_openwrt/opennds/files/etc/config/opennds"
#endif

static void copy_file(const char *from, const char *to)
{
	FILE *in = fopen(from, "r");
	FILE *out = fopen(to, "w");
	char buf[4096];
	size_t n;

	if (in == NULL || out == NULL) {
		perror("copy_file");
		exit(2);
	}

	while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
		fwrite(buf, 1, n, out);
	}

	fclose(in);
	fclose(out);
}

static void append_line(const char *path, const char *line)
{
	FILE *fp = fopen(path, "a");

	if (fp == NULL) {
		perror(path);
		exit(2);
	}

	fputs(line, fp);
	fclose(fp);
}

int main(void)
{
	char dir_template[] = "/tmp/opennds-test-cfg-XXXXXX";
	char *dir;
	char path[512];
	char key[FASKEY_HEX_SIZE];
	char out[256];
	char tiny[4];

	dir = mkdtemp(dir_template);

	if (dir == NULL) {
		perror("mkdtemp");
		return 2;
	}

	// The shipped config is all comments; give it one option, at the end
	snprintf(path, sizeof(path), "%s/opennds", dir);
	copy_file(DEFAULT_CONFIG, path);
	append_line(path, "\toption gatewayinterface 'br-lan'\n");

	check(cfg_get_option(dir, "opennds", "opennds", "faskey", out, sizeof(out)) == 1, "the default config has no faskey");
	check(cfg_get_option(dir, "opennds", "opennds", "gatewayinterface", out, sizeof(out)) == 0 && strcmp(out, "br-lan") == 0,
		"read gatewayinterface");
	check(cfg_get_option(dir, "missing", "opennds", "faskey", out, sizeof(out)) == -1, "a missing package is an error");
	check(cfg_get_option(dir, "opennds", "other", "faskey", out, sizeof(out)) == 1, "no section of the type is not set");
	check(cfg_get_option(dir, "opennds", "opennds", "gatewayinterface", tiny, sizeof(tiny)) == -1, "a short buffer is an error");

	check(faskey_generate(key) == 0, "generate a key");
	check(faskey_store(path, key) == 0, "store it in the default config");
	check(cfg_get_option(dir, "opennds", "opennds", "faskey", out, sizeof(out)) == 0 && strcmp(out, key) == 0,
		"libuci reads back the stored key");
	check(cfg_get_option(dir, "opennds", "opennds", "gatewayinterface", out, sizeof(out)) == 0 && strcmp(out, "br-lan") == 0,
		"the rest of the config still reads the same");

	unlink(path);
	rmdir(dir);
	return finish("cfg");
}
